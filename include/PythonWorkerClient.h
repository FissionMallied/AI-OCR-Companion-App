// Ensure this header file is included only once during compilation
#pragma once

// Strip rarely-used Windows header declarations
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

// Include core Windows API declarations for CreateProcessW, pipes, and synchronization
#include <windows.h>

// Include application configuration header for resolving Python and script paths
#include "Config.h"

// Include standard C++ string, mutex, vector, and filesystem libraries
#include <string>
#include <mutex>
#include <vector>
#include <filesystem>
#include <sstream>
#include <iomanip>

// Primary namespace encapsulating PDF OCR Studio components
namespace PdfOcrStudio {

    // Properly quotes a Windows CRT command-line argument handling trailing backslashes and embedded quotes
    inline std::wstring QuoteWin32Arg(const std::wstring& arg) {
        // Empty arguments must be quoted explicitly
        if (arg.empty()) return L"\"\"";
        // Check whether quoting is needed (whitespace, tabs, or quotes)
        bool needsQuotes = (arg.find_first_of(L" \t\n\v\"") != std::wstring::npos);
        // Fast path when no special characters appear
        if (!needsQuotes) return arg;
        // Build escaped quoted string
        std::wstring out = L"\"";
        // Iterate through input characters tracking consecutive backslashes
        for (size_t i = 0; i < arg.size(); ++i) {
            // Count consecutive backslashes
            size_t bsCount = 0;
            // Advance through consecutive backslashes
            while (i < arg.size() && arg[i] == L'\\') {
                // Increment backslash counter
                ++bsCount;
                // Advance cursor
                ++i;
            }
            // If backslashes reached the end of the string, double them before closing quote
            if (i == arg.size()) {
                // Append doubled backslashes
                out.append(bsCount * 2, L'\\');
                // End loop
                break;
            // If backslashes precede a double quote, double them and escape the quote
            } else if (arg[i] == L'"') {
                // Append doubled backslashes plus escape backslash and quote
                out.append(bsCount * 2 + 1, L'\\');
                // Append literal quote
                out.push_back(L'"');
            // Otherwise emit backslashes literally followed by current character
            } else {
                // Append literal backslashes
                out.append(bsCount, L'\\');
                // Append regular character
                out.push_back(arg[i]);
            }
        }
        // Close quoted argument
        out.push_back(L'"');
        // Return safely quoted command-line argument
        return out;
    }

    // Converts a UTF-16 wide string to UTF-8 safely
    inline std::string WorkerWideToUtf8(const std::wstring& wstr) {
        // Return empty string on empty input
        if (wstr.empty()) return "";
        // Query required byte length
        int len = WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), static_cast<int>(wstr.size()), NULL, 0, NULL, NULL);
        // Guard against conversion failure
        if (len <= 0) return "";
        // Allocate UTF-8 string
        std::string out(static_cast<size_t>(len), '\0');
        // Perform UTF-16 to UTF-8 conversion
        WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), static_cast<int>(wstr.size()), &out[0], len, NULL, NULL);
        // Return converted UTF-8 string
        return out;
    }

    // Escapes a UTF-8 string for safe JSON serialization
    inline std::string WorkerEscapeJson(const std::string& s) {
        // Reserve approximate escaped capacity
        std::string out;
        // Pre-allocate buffer
        out.reserve(s.size() + 16);
        // Escape control and special JSON characters
        for (unsigned char c : s) {
            // Switch on reserved characters
            switch (c) {
                // Escape double quote
                case '"': out += "\\\""; break;
                // Escape backslash
                case '\\': out += "\\\\"; break;
                // Escape backspace
                case '\b': out += "\\b"; break;
                // Escape form feed
                case '\f': out += "\\f"; break;
                // Escape newline
                case '\n': out += "\\n"; break;
                // Escape carriage return
                case '\r': out += "\\r"; break;
                // Escape tab
                case '\t': out += "\\t"; break;
                // Handle other bytes
                default:
                    // Escape ASCII control bytes < 0x20
                    if (c < 0x20) {
                        // Format as \u00XX
                        char hexBuf[8];
                        // Write lowercase hex escape
                        snprintf(hexBuf, sizeof(hexBuf), "\\u%04x", static_cast<unsigned int>(c));
                        // Append escape sequence
                        out += hexBuf;
                    } else {
                        // Append regular UTF-8 byte
                        out.push_back(static_cast<char>(c));
                    }
                    break;
            }
        }
        // Return escaped JSON string
        return out;
    }

    // Persistent JSON-line IPC client managing a long-lived `standalone_engine.py serve` worker process
    class PythonWorkerClient {
    public:
        // Constructor initializing invalid handles
        PythonWorkerClient() = default;

        // Destructor ensuring clean shutdown of the persistent worker child process
        ~PythonWorkerClient() {
            // Terminate or gracefully stop worker process
            Shutdown();
        }

        // Non-copyable RAII resource owner
        PythonWorkerClient(const PythonWorkerClient&) = delete;
        // Non-assignable RAII resource owner
        PythonWorkerClient& operator=(const PythonWorkerClient&) = delete;

        // Sends one JSON request line to the persistent worker and reads one JSON response line with hard timeout
        bool SendRequest(const std::string& jsonLine, std::string& outResponseLine, DWORD timeoutMs = 45000) {
            // Serialize IPC calls on this worker instance
            std::lock_guard<std::mutex> lock(m_mutex);
            // Clear previous output
            outResponseLine.clear();
            // Ensure persistent worker is alive (spawning on first call or after a crash)
            if (!EnsureStartedLocked()) {
                // Worker could not be started
                return false;
            }
            // Append newline delimiter to JSON request
            std::string wire = jsonLine + "\n";
            // Write complete payload to worker stdin pipe
            DWORD totalWritten = 0;
            // Loop until all bytes are written
            while (totalWritten < wire.size()) {
                // Chunk bytes written
                DWORD written = 0;
                // Write bytes to stdin handle
                if (!WriteFile(m_hStdinWrite, wire.data() + totalWritten, static_cast<DWORD>(wire.size() - totalWritten), &written, NULL) || written == 0) {
                    // Pipe broken; reset worker and retry once
                    ShutdownLocked(true);
                    // Attempt single clean respawn
                    if (!EnsureStartedLocked()) return false;
                    // Reset written counter
                    totalWritten = 0;
                    // Retry single write
                    if (!WriteFile(m_hStdinWrite, wire.data(), static_cast<DWORD>(wire.size()), &written, NULL) || written != wire.size()) {
                        // Respawned pipe write failed
                        ShutdownLocked(true);
                        // Return failure
                        return false;
                    }
                    // Break out of retry loop
                    break;
                }
                // Advance written byte offset
                totalWritten += written;
            }
            // Read one newline-delimited JSON response line respecting hard timeout (no indefinite ReadFile hang!)
            if (!ReadLineWithTimeoutLocked(outResponseLine, timeoutMs)) {
                // Kill hung worker cleanly so no zombie process remains
                ShutdownLocked(true);
                // Return timeout/failure
                return false;
            }
            // Return true when non-empty response line received
            return !outResponseLine.empty();
        }

        // Gracefully stops the worker process (or force-terminates on timeout)
        void Shutdown() {
            // Acquire worker mutex
            std::lock_guard<std::mutex> lock(m_mutex);
            // Perform locked shutdown
            ShutdownLocked(false);
        }

    private:
        // Mutex serializing stdin/stdout pipe access on this worker
        std::mutex m_mutex;
        // Handle to persistent Python child process
        HANDLE m_hProcess = NULL;
        // Handle to persistent Python primary thread
        HANDLE m_hThread = NULL;
        // Parent write end of child stdin pipe
        HANDLE m_hStdinWrite = NULL;
        // Parent read end of child stdout pipe
        HANDLE m_hStdoutRead = NULL;
        // Residual buffered bytes read beyond the last newline
        std::string m_readBuffer;

        // Spawns `standalone_engine.py serve` if not already running and waits for its {"ready":true} handshake
        bool EnsureStartedLocked() {
            // Check whether existing child process is still alive
            if (m_hProcess != NULL) {
                // Poll process exit code non-blockingly
                DWORD exitCode = 0;
                // If process is still active, reuse it immediately
                if (GetExitCodeProcess(m_hProcess, &exitCode) && exitCode == STILL_ACTIVE) {
                    // Return ready
                    return true;
                }
                // Clean up exited process handles
                ShutdownLocked(true);
            }

            // Resolve Python executable and script path dynamically from Config
            std::wstring pythonExe;
            {
                // Lock config mutex to read python path safely
                std::lock_guard<std::mutex> cfgLock(Config::Instance().configMutex);
                // Copy Python binary path
                pythonExe = Config::Instance().pythonExecutablePath;
            }
            // Resolve verified standalone_engine.py path
            std::wstring scriptPath = Config::Instance().ResolveStandaloneScriptPath();
            // Abort if script cannot be located
            if (scriptPath.empty()) return false;

            // Create pipes with NON-inheritable handles initially, then mark only child ends inheritable
            SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
            // Child stdin pipe handles
            HANDLE hChildStdinRead = NULL, hChildStdinWrite = NULL;
            // Child stdout pipe handles
            HANDLE hChildStdoutRead = NULL, hChildStdoutWrite = NULL;
            // Create stdin pipe
            if (!CreatePipe(&hChildStdinRead, &hChildStdinWrite, &sa, 0)) return false;
            // Create stdout pipe
            if (!CreatePipe(&hChildStdoutRead, &hChildStdoutWrite, &sa, 0)) {
                // Close stdin handles on failure
                CloseHandle(hChildStdinRead);
                CloseHandle(hChildStdinWrite);
                return false;
            }
            // Prevent parent ends from being inherited by child
            SetHandleInformation(hChildStdinWrite, HANDLE_FLAG_INHERIT, 0);
            SetHandleInformation(hChildStdoutRead, HANDLE_FLAG_INHERIT, 0);

            // Build safely quoted command line
            std::wstring cmd;
            // Check whether launcher is py.exe
            if (pythonExe.find(L"py.exe") != std::wstring::npos || pythonExe == L"py") {
                // Pass -3 to official Python launcher
                cmd = QuoteWin32Arg(pythonExe) + L" -3 -u " + QuoteWin32Arg(scriptPath) + L" serve";
            } else {
                // Direct python.exe invocation with unbuffered stdio (-u)
                cmd = QuoteWin32Arg(pythonExe) + L" -u " + QuoteWin32Arg(scriptPath) + L" serve";
            }

            // Mutable command buffer for CreateProcessW
            std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
            // Append null terminator
            cmdBuf.push_back(L'\0');

            // Use STARTUPINFOEXW + PROC_THREAD_ATTRIBUTE_HANDLE_LIST to inherit ONLY our 2 pipe handles (zero EOF deadlocks!)
            HANDLE inheritList[2] = { hChildStdinRead, hChildStdoutWrite };
            // Query required attribute list size
            SIZE_T attrSize = 0;
            // Initial query call
            InitializeProcThreadAttributeList(NULL, 1, 0, &attrSize);
            // Allocate attribute list buffer
            std::vector<BYTE> attrBuf(attrSize);
            // Pointer to typed attribute list
            LPPROC_THREAD_ATTRIBUTE_LIST pAttrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
            // Track whether extended startup attributes initialized cleanly
            bool hasAttrList = (attrSize > 0 && InitializeProcThreadAttributeList(pAttrList, 1, 0, &attrSize) &&
                                UpdateProcThreadAttribute(pAttrList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inheritList, sizeof(inheritList), NULL, NULL));

            // Configure extended startup info
            STARTUPINFOEXW siex = { 0 };
            // Set structure size depending on extended attribute availability
            siex.StartupInfo.cb = hasAttrList ? sizeof(STARTUPINFOEXW) : sizeof(STARTUPINFOW);
            // Redirect stdin/stdout and hide console window
            siex.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
            // Hide console window
            siex.StartupInfo.wShowWindow = SW_HIDE;
            // Assign child stdin
            siex.StartupInfo.hStdInput = hChildStdinRead;
            // Assign child stdout
            siex.StartupInfo.hStdOutput = hChildStdoutWrite;
            // Route child stderr to NUL so stderr output never corrupts JSON stdout lines
            siex.StartupInfo.hStdError = NULL;
            // Attach attribute list when available
            if (hasAttrList) siex.lpAttributeList = pAttrList;

            // Process creation flags
            DWORD createFlags = CREATE_NO_WINDOW | (hasAttrList ? EXTENDED_STARTUPINFO_PRESENT : 0);
            // Child process info struct
            PROCESS_INFORMATION pi = { 0 };
            // Launch persistent worker process
            BOOL ok = CreateProcessW(NULL, cmdBuf.data(), NULL, NULL, TRUE, createFlags, NULL, NULL, &siex.StartupInfo, &pi);

            // Destroy attribute list if initialized
            if (hasAttrList) DeleteProcThreadAttributeList(pAttrList);
            // Close child-side pipe handles in parent immediately
            CloseHandle(hChildStdinRead);
            CloseHandle(hChildStdoutWrite);

            // Handle launch failure
            if (!ok) {
                // Close parent-side pipe handles
                CloseHandle(hChildStdinWrite);
                CloseHandle(hChildStdoutRead);
                // Return failure
                return false;
            }

            // Store live handles
            m_hProcess = pi.hProcess;
            m_hThread = pi.hThread;
            m_hStdinWrite = hChildStdinWrite;
            m_hStdoutRead = hChildStdoutRead;
            m_readBuffer.clear();

            // Wait up to 15 seconds for {"ready":true} startup banner
            std::string readyLine;
            // Read initial readiness line
            if (!ReadLineWithTimeoutLocked(readyLine, 15000) || readyLine.find("\"ready\"") == std::string::npos) {
                // Worker failed handshake; clean up immediately
                ShutdownLocked(true);
                // Return failure
                return false;
            }
            // Worker is alive and ready
            return true;
        }

        // Reads one newline-terminated UTF-8 line from m_hStdoutRead using PeekNamedPipe polling for hard timeout safety
        bool ReadLineWithTimeoutLocked(std::string& outLine, DWORD timeoutMs) {
            // Capture deadline tick count
            ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(timeoutMs);
            // Temporary read chunk buffer
            char chunk[4096];
            // Loop until newline found or timeout reached
            while (true) {
                // Check if read buffer already contains a complete line
                size_t nlPos = m_readBuffer.find('\n');
                // Return buffered line immediately when found
                if (nlPos != std::string::npos) {
                    // Extract line excluding newline
                    outLine = m_readBuffer.substr(0, nlPos);
                    // Trim trailing carriage return if present
                    if (!outLine.empty() && outLine.back() == '\r') outLine.pop_back();
                    // Remove consumed line from read buffer
                    m_readBuffer.erase(0, nlPos + 1);
                    // Return success
                    return true;
                }
                // Check timeout expiration
                if (GetTickCount64() >= deadline) {
                    // Timed out waiting for worker response
                    return false;
                }
                // Peek pipe non-blockingly so ReadFile can never deadlock indefinitely
                DWORD bytesAvail = 0;
                // Query available bytes in stdout pipe
                if (!PeekNamedPipe(m_hStdoutRead, NULL, 0, NULL, &bytesAvail, NULL)) {
                    // Pipe broken or child closed stdout
                    return false;
                }
                // Read available bytes immediately when present
                if (bytesAvail > 0) {
                    // Clamp read length to chunk buffer size
                    DWORD toRead = (bytesAvail < sizeof(chunk)) ? bytesAvail : static_cast<DWORD>(sizeof(chunk));
                    // Bytes actually read
                    DWORD bytesRead = 0;
                    // Perform non-blocking read of available bytes
                    if (!ReadFile(m_hStdoutRead, chunk, toRead, &bytesRead, NULL) || bytesRead == 0) {
                        // Pipe closed
                        return false;
                    }
                    // Append chunk to line buffer
                    m_readBuffer.append(chunk, bytesRead);
                } else {
                    // Check whether child process exited unexpectedly
                    DWORD exitCode = 0;
                    // Abort early if child terminated without outputting a line
                    if (m_hProcess != NULL && GetExitCodeProcess(m_hProcess, &exitCode) && exitCode != STILL_ACTIVE) {
                        // Child crashed or exited
                        return false;
                    }
                    // Sleep briefly (5ms) to avoid busy spinning
                    Sleep(5);
                }
            }
        }

        // Closes pipes and terminates child process cleanly
        void ShutdownLocked(bool forceKill) {
            // Request graceful quit before closing stdin if not force-killing
            if (!forceKill && m_hStdinWrite != NULL && m_hProcess != NULL) {
                // Quit JSON line
                const char* quitMsg = "{\"cmd\":\"quit\"}\n";
                // Bytes written
                DWORD written = 0;
                // Send quit command
                WriteFile(m_hStdinWrite, quitMsg, static_cast<DWORD>(strlen(quitMsg)), &written, NULL);
            }
            // Close stdin write pipe
            if (m_hStdinWrite != NULL) {
                // Close handle
                CloseHandle(m_hStdinWrite);
                // Clear handle
                m_hStdinWrite = NULL;
            }
            // Close stdout read pipe
            if (m_hStdoutRead != NULL) {
                // Close handle
                CloseHandle(m_hStdoutRead);
                // Clear handle
                m_hStdoutRead = NULL;
            }
            // Wait briefly for clean exit, then force-terminate so no zombie Python process lingers
            if (m_hProcess != NULL) {
                // Wait up to 500ms if graceful shutdown requested
                if (forceKill || WaitForSingleObject(m_hProcess, 500) != WAIT_OBJECT_0) {
                    // Force-terminate child process
                    TerminateProcess(m_hProcess, 1);
                    // Wait for OS cleanup
                    WaitForSingleObject(m_hProcess, 1000);
                }
                // Close process handle
                CloseHandle(m_hProcess);
                // Clear handle
                m_hProcess = NULL;
            }
            // Close primary thread handle
            if (m_hThread != NULL) {
                // Close handle
                CloseHandle(m_hThread);
                // Clear handle
                m_hThread = NULL;
            }
            // Clear residual buffer
            m_readBuffer.clear();
        }
    };

} // namespace PdfOcrStudio
