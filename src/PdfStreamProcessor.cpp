// Include PDF stream processor header declaration
#include "../include/PdfStreamProcessor.h"

// Include global configuration header
#include "../include/Config.h"

// Include core Windows API declarations
#include <windows.h>

// Include Process Status API (PSAPI) for working set memory monitoring and trimming
#include <psapi.h>

// Include C++17 filesystem library for safe directory and file management
#include <filesystem>

// Include file stream and string stream libraries
#include <fstream>
#include <sstream>
#include <iomanip>
#include <functional>

// Instruct MSVC linker to link against psapi.lib for memory metrics
#pragma comment(lib, "psapi.lib")

// Primary namespace encapsulating PDF OCR and Word processing components
namespace PdfOcrStudio {

    // Safe helper extracting a positive integer JSON field value by key name
    static int ExtractPositiveJsonInt(const std::string& json, const std::string& key) {
        // Construct quoted key search token
        std::string token = "\"" + key + "\"";
        // Find key occurrence
        size_t pos = json.find(token);
        // Return -1 if key absent
        if (pos == std::string::npos) return -1;
        // Find colon separator after key
        size_t colon = json.find(':', pos + token.size());
        // Return -1 if colon absent
        if (colon == std::string::npos) return -1;
        // Skip leading whitespace after colon
        size_t i = colon + 1;
        // Advance past spaces and tabs
        while (i < json.size() && (json[i] == ' ' || json[i] == '\t')) ++i;
        // Capture contiguous ASCII digits
        size_t start = i;
        // Advance across digits
        while (i < json.size() && json[i] >= '0' && json[i] <= '9') ++i;
        // Return -1 if no digits found
        if (i == start) return -1;
        // Convert safely inside try/catch to guard against integer overflow
        try {
            // Parse integer string
            return std::stoi(json.substr(start, i - start));
        } catch (...) {
            // Return invalid sentinel on overflow
            return -1;
        }
    }

    // Constructor initializing a unique PID-scoped session cache directory
    PdfStreamProcessor::PdfStreamProcessor() {
        // Resolve base temporary cache folder
        std::wstring baseTemp = Config::Instance().GetTempWorkingDir();
        // Scope this process instance to its own PID subfolder so concurrent app instances never collide
        m_cacheDirectory = baseTemp + L"\\sess_" + std::to_wstring(GetCurrentProcessId());
        // Error code absorbing any filesystem creation error
        std::error_code ec;
        // Ensure session cache directory exists safely
        std::filesystem::create_directories(m_cacheDirectory, ec);
    }

    // Destructor shutting down persistent Python worker and cleaning up session cache files
    PdfStreamProcessor::~PdfStreamProcessor() {
        // Stop persistent Python worker cleanly first so it releases all file handles
        m_pyWorker.Shutdown();
        // Remove session temporary files and Stage-1 folders
        CleanupCache();
    }

    // Signals cancellation flag for active background page extraction loops
    void PdfStreamProcessor::RequestCancel() {
        // Store atomic true flag
        m_cancelRequested.store(true);
    }

    // Resets cancellation flag explicitly before launching a new OCR or DOCX translation workflow
    void PdfStreamProcessor::ResetCancel() {
        // Clear atomic cancellation flag
        m_cancelRequested.store(false);
    }

    // Checks whether a cancellation request has been raised
    bool PdfStreamProcessor::IsCanceled() const {
        // Load atomic flag state
        return m_cancelRequested.load();
    }

    // Returns the active per-session cache directory path
    std::wstring PdfStreamProcessor::GetSessionCacheDir() const {
        // Return PID-scoped session cache directory
        return m_cacheDirectory;
    }

    // Queries current process working set RAM consumption via Windows PSAPI
    uint64_t PdfStreamProcessor::GetCurrentMemoryUsageBytes() const {
        // Structure receiving process memory counters
        PROCESS_MEMORY_COUNTERS pmc = { 0 };
        // Query memory statistics for the current process
        if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
            // Return working set size in bytes
            return static_cast<uint64_t>(pmc.WorkingSetSize);
        }
        // Return 0 if query failed
        return 0;
    }

    // Recursively deletes cached page JPEGs and Stage-1 subdirectories without aborting on a single locked file
    void PdfStreamProcessor::CleanupCache() {
        // Error code preventing uncaught filesystem exceptions
        std::error_code ec;
        // Abort early if session directory does not exist
        if (!std::filesystem::exists(m_cacheDirectory, ec) || ec) return;
        // Iterate top-level entries inside our session folder
        for (const auto& entry : std::filesystem::directory_iterator(m_cacheDirectory, ec)) {
            // Break if directory enumeration encountered an error
            if (ec) break;
            // Per-entry error code so one locked file never aborts cleanup of remaining files/subdirectories
            std::error_code rmEc;
            // Recursively remove both files and stage1_p* / PDF-hash subdirectories
            std::filesystem::remove_all(entry.path(), rmEc);
        }
    }

    // Computes a deterministic cache subdirectory tag from PDF path, file size, mtime, and DPI
    std::wstring PdfStreamProcessor::ComputeCacheSubdirTag(const std::wstring& pdfPath, int targetDpi) const {
        // Combine canonical path, file size, and last-write timestamp into a 64-bit hash
        std::error_code ec;
        // Query file size safely
        uint64_t fSize = std::filesystem::file_size(pdfPath, ec);
        // Zero size if unavailable
        if (ec) fSize = 0;
        // Clear error code
        ec.clear();
        // Query file write time safely
        auto fTime = std::filesystem::last_write_time(pdfPath, ec);
        // Convert file time to tick count
        int64_t mtimeTicks = ec ? 0 : static_cast<int64_t>(fTime.time_since_epoch().count());
        // Hash string identity
        size_t h1 = std::hash<std::wstring>{}(pdfPath);
        // Mix size, mtime, and DPI into hash
        size_t h2 = h1 ^ (std::hash<uint64_t>{}(fSize) * 0x9e3779b97f4a7c15ULL) ^ (std::hash<int64_t>{}(mtimeTicks) << 1);
        // Format concise folder tag including DPI
        std::wstringstream ss;
        // Write hex hash and DPI suffix
        ss << L"pdf_" << std::hex << h2 << std::dec << L"_dpi" << targetDpi;
        // Return deterministic cache subdirectory name
        return ss.str();
    }

    // Fast metadata inspection of the PDF file (page count, size) without loading entire file into RAM
    bool PdfStreamProcessor::InspectPdf(const std::wstring& filePath, DocumentModel& outModel, LogCallback logger) {
        // Respect any cancellation requested before inspection starts (do NOT silently clear cancel flag!)
        if (m_cancelRequested.load()) return false;

        // Open file read-only with full sharing flags so PDFs open in readers or OneDrive sync do not fail
        HANDLE hFile = CreateFileW(
            filePath.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            NULL,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            NULL
        );
        // Verify file opened cleanly
        if (hFile == INVALID_HANDLE_VALUE) {
            // Log exact opening failure
            if (logger) logger(L"Error: Cannot open PDF file: " + filePath);
            // Return failure
            return false;
        }

        // Retrieve exact 64-bit file size (supports 1GB+ and 4GB+ PDFs cleanly)
        LARGE_INTEGER fileSizeLi = { 0 };
        // Query file size
        if (!GetFileSizeEx(hFile, &fileSizeLi)) {
            // Close handle on failure
            CloseHandle(hFile);
            // Return failure
            return false;
        }
        // Close file handle immediately
        CloseHandle(hFile);

        // Reject zero-byte files
        if (fileSizeLi.QuadPart <= 0) {
            // Log empty file error
            if (logger) logger(L"Error: Selected PDF file is empty (0 bytes).");
            // Return failure
            return false;
        }

        // Populate document metadata
        outModel.sourcePdfPath = filePath;
        outModel.fileSizeInBytes = static_cast<uint64_t>(fileSizeLi.QuadPart);
        // Compute file size in megabytes
        double sizeInMb = static_cast<double>(outModel.fileSizeInBytes) / (1024.0 * 1024.0);

        // Log confirmation of file loading and streaming mode activation
        if (logger) {
            // Format log message
            std::wstringstream ss;
            // Format size to 2 decimal places
            ss << L"PDF File Loaded. Size: " << std::fixed << std::setprecision(2) << sizeInMb
               << L" MB (Streaming mode active for large files up to 1GB+)";
            // Emit log line
            logger(ss.str());
        }

        // Initialize page count to invalid sentinel
        int pageCount = 0;

        // Priority 1: Use persistent Python worker (instant, keeps PyMuPDF document handle cached open for page extraction!)
        std::string reqJson = "{\"cmd\":\"inspect\",\"pdf\":\"" + WorkerEscapeJson(WorkerWideToUtf8(filePath)) + "\"}";
        // Response JSON line buffer
        std::string respJson;
        // Send inspect command with 20-second hard timeout
        if (m_pyWorker.SendRequest(reqJson, respJson, 20000)) {
            // Verify worker reported ok:true
            if (respJson.find("\"ok\": true") != std::string::npos || respJson.find("\"ok\":true") != std::string::npos) {
                // Parse totalPages safely
                pageCount = ExtractPositiveJsonInt(respJson, "totalPages");
            }
        }

        // Priority 2: Fallback one-shot CLI inspect if persistent worker could not start
        if (pageCount <= 0) {
            // Resolve Python binary and script path dynamically
            std::wstring pythonExe;
            {
                // Lock config mutex
                std::lock_guard<std::mutex> lock(Config::Instance().configMutex);
                // Copy Python binary path
                pythonExe = Config::Instance().pythonExecutablePath;
            }
            // Resolve standalone_engine.py relative to executable
            std::wstring script = Config::Instance().ResolveStandaloneScriptPath();

            // Only launch fallback CLI when script path exists
            if (!script.empty()) {
                // Build safely quoted command line
                std::wstring cmd;
                // Check for py.exe launcher
                if (pythonExe.find(L"py.exe") != std::wstring::npos || pythonExe == L"py") {
                    // Add -3 version selector
                    cmd = QuoteWin32Arg(pythonExe) + L" -3 " + QuoteWin32Arg(script) + L" inspect --pdf " + QuoteWin32Arg(filePath);
                } else {
                    // Direct python.exe invocation
                    cmd = QuoteWin32Arg(pythonExe) + L" " + QuoteWin32Arg(script) + L" inspect --pdf " + QuoteWin32Arg(filePath);
                }

                // Create pipe for stdout capture
                SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
                HANDLE hReadPipe = NULL, hWritePipe = NULL;
                if (CreatePipe(&hReadPipe, &hWritePipe, &sa, 0)) {
                    // Prevent parent read end from being inherited
                    SetHandleInformation(hReadPipe, HANDLE_FLAG_INHERIT, 0);
                    // Configure STARTUPINFO
                    STARTUPINFOW si = { sizeof(si) };
                    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
                    si.wShowWindow = SW_HIDE;
                    si.hStdOutput = hWritePipe;
                    si.hStdError = hWritePipe;
                    // Mutable command buffer
                    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
                    cmdBuf.push_back(L'\0');
                    // Launch child process
                    PROCESS_INFORMATION pi = { 0 };
                    BOOL created = CreateProcessW(NULL, cmdBuf.data(), NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
                    // Close write end in parent immediately
                    CloseHandle(hWritePipe);
                    // Poll pipe non-blockingly with 15-second hard deadline (prevents ReadFile deadlock!)
                    if (created) {
                        // Accumulate stdout
                        std::string output;
                        // Hard 15-second deadline
                        ULONGLONG deadline = GetTickCount64() + 15000ULL;
                        // Read buffer
                        char buf[2048];
                        // Poll until process finishes and pipe empties or timeout expires
                        while (true) {
                            // Check available pipe bytes
                            DWORD avail = 0;
                            // Non-blocking peek
                            if (PeekNamedPipe(hReadPipe, NULL, 0, NULL, &avail, NULL) && avail > 0) {
                                // Bytes read
                                DWORD br = 0;
                                // Clamp read size
                                DWORD toRead = (avail < sizeof(buf)) ? avail : static_cast<DWORD>(sizeof(buf));
                                // Read available data
                                if (ReadFile(hReadPipe, buf, toRead, &br, NULL) && br > 0) {
                                    // Append bytes
                                    output.append(buf, br);
                                    // Continue draining
                                    continue;
                                }
                            }
                            // Check if child exited
                            DWORD exitCode = 0;
                            if (GetExitCodeProcess(pi.hProcess, &exitCode) && exitCode != STILL_ACTIVE) {
                                // Drain any remaining bytes after exit
                                DWORD availAfter = 0;
                                while (PeekNamedPipe(hReadPipe, NULL, 0, NULL, &availAfter, NULL) && availAfter > 0) {
                                    DWORD br = 0;
                                    DWORD toRead = (availAfter < sizeof(buf)) ? availAfter : static_cast<DWORD>(sizeof(buf));
                                    if (!ReadFile(hReadPipe, buf, toRead, &br, NULL) || br == 0) break;
                                    output.append(buf, br);
                                }
                                // Break cleanly
                                break;
                            }
                            // Check hard timeout
                            if (GetTickCount64() >= deadline) {
                                // Kill hung inspector so no zombie process remains
                                TerminateProcess(pi.hProcess, 1);
                                WaitForSingleObject(pi.hProcess, 1000);
                                // Break out
                                break;
                            }
                            // Sleep briefly
                            Sleep(10);
                        }
                        // Close process and thread handles
                        CloseHandle(pi.hProcess);
                        CloseHandle(pi.hThread);
                        // Parse totalPages safely from stdout JSON
                        pageCount = ExtractPositiveJsonInt(output, "totalPages");
                    }
                    // Close read pipe handle
                    CloseHandle(hReadPipe);
                }
            }
        }

        // Fail honestly when PDF inspection failed instead of fabricating a 1-page blank document
        if (pageCount <= 0) {
            // Log clear diagnostic error
            if (logger) logger(L"[Error] Failed to inspect PDF (corrupted, password-protected, or PyMuPDF unavailable).");
            // Return failure cleanly
            return false;
        }

        // Populate document model page structure
        outModel.totalPages = pageCount;
        outModel.pages.clear();
        outModel.pages.resize(static_cast<size_t>(pageCount));
        // Initialize 1-based page numbers and source PDF path on every page
        for (int i = 0; i < pageCount; ++i) {
            // Assign 1-based page index
            outModel.pages[i].pageNumber = i + 1;
            // Attach source PDF path for Stage-1 native vector text inspection
            outModel.pages[i].sourcePdfPath = filePath;
        }

        // Log confirmation of cataloged pages
        if (logger) {
            // Format catalog summary
            std::wstringstream ss;
            ss << L"Document cataloged: " << pageCount << L" total pages detected.";
            // Emit log line
            logger(ss.str());
        }

        // Return success
        return true;
    }

    // Extracts an individual page as a high-resolution JPEG image in streaming mode
    bool PdfStreamProcessor::ExtractPageImage(const std::wstring& pdfPath, int pageIndex, int targetDpi, std::wstring& outImagePath, LogCallback logger) {
        // Check cancellation flag before extracting
        if (m_cancelRequested.load()) return false;

        // Clamp requested rasterization DPI within safe memory-bounded range (150..350 DPI)
        int effectiveDpi = (targetDpi < 150) ? 150 : ((targetDpi > 350) ? 350 : targetDpi);

        // Scope output path by unique PDF identity hash and DPI so different PDFs or DPIs never collide
        std::wstring subDir = m_cacheDirectory + L"\\" + ComputeCacheSubdirTag(pdfPath, effectiveDpi);
        // Ensure PDF-scoped subdirectory exists safely
        std::error_code ec;
        std::filesystem::create_directories(subDir, ec);

        // Construct destination image path inside PDF+DPI-scoped cache directory
        std::wstringstream ss;
        ss << subDir << L"\\page_" << pageIndex << L".jpg";
        // Assign output image path
        outImagePath = ss.str();

        // Reuse cached image safely ONLY when it matches this exact session, PDF hash, and DPI
        if (std::filesystem::exists(outImagePath, ec) && !ec) {
            // Query file size without throwing
            uint64_t cachedSz = std::filesystem::file_size(outImagePath, ec);
            // Return immediately when non-empty valid cache hit found
            if (!ec && cachedSz > 0) return true;
        }

        // Enforce working set RAM guard cleanly (without 50ms blocking Sleep thrashing!)
        uint64_t currentMemMb = GetCurrentMemoryUsageBytes() / (1024ULL * 1024ULL);
        // Trim only when working set materially exceeds configured cap
        if (currentMemMb > Config::Instance().maxMemoryWorkingSetMb + 64ULL) {
            // Log memory guard trigger
            if (logger) logger(L"[Memory Guard] Working set exceeded cap (" + std::to_wstring(currentMemMb) + L" MB), trimming unused pages...");
            // Trim inactive working set pages non-blockingly
            EmptyWorkingSet(GetCurrentProcess());
        }

        // Priority 1: Dispatch extract-page to persistent Python worker (0ms cold start + cached open PDF handle!)
        std::ostringstream reqSs;
        // Assemble JSON request line
        reqSs << "{\"cmd\":\"extract-page\","
              << "\"pdf\":\"" << WorkerEscapeJson(WorkerWideToUtf8(pdfPath)) << "\","
              << "\"page\":" << pageIndex << ","
              << "\"dpi\":" << effectiveDpi << ","
              << "\"out\":\"" << WorkerEscapeJson(WorkerWideToUtf8(outImagePath)) << "\"}";
        // Response JSON line buffer
        std::string respJson;
        // Invoke persistent worker with 45-second hard timeout
        if (m_pyWorker.SendRequest(reqSs.str(), respJson, 45000)) {
            // Verify worker reported ok:true and output JPEG is present and non-empty
            if ((respJson.find("\"ok\": true") != std::string::npos || respJson.find("\"ok\":true") != std::string::npos) &&
                std::filesystem::exists(outImagePath, ec) && !ec && std::filesystem::file_size(outImagePath, ec) > 0 && !ec) {
                // Return success immediately
                return true;
            }
        }

        // Priority 2: Fallback one-shot CLI extract-page with strict timeout and TerminateProcess cleanup
        std::wstring pythonExe;
        {
            // Lock config mutex
            std::lock_guard<std::mutex> lock(Config::Instance().configMutex);
            // Read Python binary path
            pythonExe = Config::Instance().pythonExecutablePath;
        }
        // Resolve standalone_engine.py relative to executable
        std::wstring script = Config::Instance().ResolveStandaloneScriptPath();
        // Fail cleanly if script missing
        if (script.empty()) return false;

        // Build safely quoted command line
        std::wstring cmd;
        if (pythonExe.find(L"py.exe") != std::wstring::npos || pythonExe == L"py") {
            // Invoke via py.exe -3 launcher
            cmd = QuoteWin32Arg(pythonExe) + L" -3 " + QuoteWin32Arg(script) + L" extract-page";
        } else {
            // Direct python.exe invocation
            cmd = QuoteWin32Arg(pythonExe) + L" " + QuoteWin32Arg(script) + L" extract-page";
        }
        // Append arguments with Win32 quoting
        cmd += L" --pdf " + QuoteWin32Arg(pdfPath) +
               L" --page " + std::to_wstring(pageIndex) +
               L" --dpi " + std::to_wstring(effectiveDpi) +
               L" --out " + QuoteWin32Arg(outImagePath);

        // Create mutable command buffer
        std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
        cmdBuf.push_back(L'\0');

        // Configure hidden child startup info
        STARTUPINFOW si = { sizeof(si) };
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        // Process info struct
        PROCESS_INFORMATION pi = { 0 };
        // Launch one-shot fallback process
        if (CreateProcessW(NULL, cmdBuf.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            // Wait up to 45 seconds for page extraction
            DWORD waitRes = WaitForSingleObject(pi.hProcess, 45000);
            // Terminate hung child cleanly so it cannot write concurrently to outImagePath later
            if (waitRes != WAIT_OBJECT_0) {
                // Kill timed-out extractor
                TerminateProcess(pi.hProcess, 1);
                WaitForSingleObject(pi.hProcess, 1000);
            }
            // Query process exit code
            DWORD exitCode = 1;
            GetExitCodeProcess(pi.hProcess, &exitCode);
            // Close OS handles
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            // Verify exit code 0 and non-empty file safely
            if (waitRes == WAIT_OBJECT_0 && exitCode == 0 &&
                std::filesystem::exists(outImagePath, ec) && !ec &&
                std::filesystem::file_size(outImagePath, ec) > 0 && !ec) {
                // Return success
                return true;
            }
        }

        // Return failure
        return false;
    }

} // namespace PdfOcrStudio
