// Include class declaration and configuration member variables
#include "../include/Config.h"

// Include Windows Shell API for resolving special folders (Documents, AppData, UserProfile)
#include <shlobj.h>

// Include C++17 filesystem library for directory creation and path manipulation
#include <filesystem>

// Include dynamic array container
#include <vector>

// Include standard string algorithms
#include <algorithm>

// Primary namespace encapsulating configuration settings
namespace PdfOcrStudio {

    // Safe non-throwing wrapper checking whether a filesystem path exists
    static bool PathExistsSafe(const std::filesystem::path& p) {
        // Error code absorbing any permission or I/O failure
        std::error_code ec;
        // Return true only when path exists without filesystem error
        return std::filesystem::exists(p, ec) && !ec;
    }

    // Resolves the directory containing the currently running executable safely
    static std::filesystem::path GetExecutableDir() {
        // Wide buffer receiving full module path
        WCHAR exePath[4096] = { 0 };
        // Query Win32 module filename and verify non-zero return length
        DWORD len = GetModuleFileNameW(NULL, exePath, 4096);
        // Return parent directory when lookup succeeded
        if (len > 0 && len < 4096) {
            // Convert to filesystem path and return containing folder
            return std::filesystem::path(exePath).parent_path();
        }
        // Fallback to current working directory safely
        std::error_code ec;
        // Query current working directory without throwing
        return std::filesystem::current_path(ec);
    }

    // Searches upwards from the executable directory for a relative file or folder path
    static std::wstring FindRelativeAsset(const std::filesystem::path& relPath) {
        // Begin search in the executable directory
        std::filesystem::path cur = GetExecutableDir();
        // Walk up to 5 parent directories (handles bin\x64\Release\ -> project root)
        for (int depth = 0; depth < 6; ++depth) {
            // Compose candidate path
            std::filesystem::path cand = cur / relPath;
            // Return first verified candidate
            if (PathExistsSafe(cand)) {
                // Convert verified path to wide string
                return cand.wstring();
            }
            // Stop if filesystem root reached
            if (!cur.has_parent_path() || cur == cur.parent_path()) break;
            // Step up one parent directory
            cur = cur.parent_path();
        }
        // Return empty string when asset not found
        return L"";
    }

    // Locates an executable on the system PATH using Win32 SearchPathW
    static std::wstring FindOnSystemPath(const wchar_t* exeName) {
        // Wide buffer receiving full resolved binary path
        WCHAR buf[4096] = { 0 };
        // Query Windows PATH search
        DWORD len = SearchPathW(NULL, exeName, NULL, 4096, buf, NULL);
        // Return resolved path when found
        if (len > 0 && len < 4096) {
            // Return located executable path
            return std::wstring(buf);
        }
        // Return empty string when absent from PATH
        return L"";
    }

    // Helper function to auto-detect a working Python 3 executable on the host system dynamically
    static std::wstring AutoDetectPython() {
        // Candidate absolute installation paths under %LOCALAPPDATA%\Programs\Python
        WCHAR localApp[MAX_PATH] = { 0 };
        // Query %LOCALAPPDATA% via Shell API
        if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, localApp))) {
            // Base Python user install directory
            std::filesystem::path pyBase = std::filesystem::path(localApp) / L"Programs" / L"Python";
            // Preferred Python 3.x folders ordered newest first
            const wchar_t* versions[] = { L"Python314", L"Python313", L"Python312", L"Python311", L"Python310", L"Launcher" };
            // Check each installed folder cleanly
            for (const wchar_t* ver : versions) {
                // Candidate python.exe inside version directory
                std::filesystem::path p1 = pyBase / ver / L"python.exe";
                // Return verified python.exe immediately
                if (PathExistsSafe(p1)) return p1.wstring();
                // Candidate py.exe inside Launcher directory
                std::filesystem::path p2 = pyBase / ver / L"py.exe";
                // Return verified py.exe immediately
                if (PathExistsSafe(p2)) return p2.wstring();
            }
        }
        // Check system PATH for python.exe using SearchPathW
        std::wstring onPathPy = FindOnSystemPath(L"python.exe");
        // Return verified PATH python.exe (excluding empty Windows Store stub when py.exe exists)
        if (!onPathPy.empty() && onPathPy.find(L"WindowsApps") == std::wstring::npos) {
            // Return resolved python.exe
            return onPathPy;
        }
        // Check system PATH for py.exe official launcher
        std::wstring onPathLauncher = FindOnSystemPath(L"py.exe");
        // Return verified py.exe
        if (!onPathLauncher.empty()) {
            // Return resolved py.exe
            return onPathLauncher;
        }
        // Fall back to WindowsApps python.exe if it was the only one found
        if (!onPathPy.empty()) return onPathPy;
        // Final generic fallback
        return L"py.exe";
    }

    // Thread-safe singleton accessor returning the static global Config instance
    Config& Config::Instance() {
        // Construct the single static instance on first access (Meyers Singleton pattern)
        static Config instance;
        // Return a reference to the persistent singleton instance
        return instance;
    }

    // Parses an HTTP URL string (e.g. "http://127.0.0.1:1234/v1") into host, port, and path components
    EndpointParts Config::ParseEndpointUrl(const std::wstring& url, const std::wstring& defaultHost, unsigned short defaultPort) {
        // Initialize with caller defaults
        EndpointParts parts;
        // Assign default host
        parts.host = defaultHost;
        // Assign default port
        parts.port = defaultPort;
        // Return defaults on empty URL
        if (url.empty()) return parts;

        // Strip scheme prefix ("http://" or "https://")
        std::wstring s = url;
        // Locate scheme delimiter
        size_t schemePos = s.find(L"://");
        // Advance past scheme if present
        if (schemePos != std::wstring::npos) {
            // Slice host:port/path portion
            s = s.substr(schemePos + 3);
        }
        // Split authority from optional URL path
        size_t slashPos = s.find(L'/');
        // Authority substring (host[:port])
        std::wstring authority = (slashPos == std::wstring::npos) ? s : s.substr(0, slashPos);
        // Optional base path substring
        if (slashPos != std::wstring::npos) {
            // Save base path
            parts.basePath = s.substr(slashPos);
        }
        // Split host and port on colon
        size_t colonPos = authority.rfind(L':');
        // Extract host and port when colon is present
        if (colonPos != std::wstring::npos) {
            // Host part before colon
            std::wstring h = authority.substr(0, colonPos);
            // Port part after colon
            std::wstring pStr = authority.substr(colonPos + 1);
            // Update host when non-empty
            if (!h.empty()) parts.host = h;
            // Parse numeric port safely
            try {
                // Convert port string to integer
                int pVal = std::stoi(pStr);
                // Validate port range 1..65535
                if (pVal > 0 && pVal <= 65535) {
                    // Store parsed port
                    parts.port = static_cast<unsigned short>(pVal);
                }
            } catch (...) {
                // Keep default port on malformed input
            }
        } else if (!authority.empty()) {
            // Store host-only authority
            parts.host = authority;
        }
        // Return parsed endpoint structure
        return parts;
    }

    // Returns parsed host and port for the configured LM Studio endpoint
    EndpointParts Config::GetLmStudioEndpointParts() const {
        // Acquire mutex while reading endpoint string
        std::lock_guard<std::mutex> lock(configMutex);
        // Parse configured LM Studio URL with loopback port 1234 fallback
        return ParseEndpointUrl(lmStudioEndpoint, L"127.0.0.1", 1234);
    }

    // Returns parsed host and port for the configured Ollama endpoint
    EndpointParts Config::GetOllamaEndpointParts() const {
        // Acquire mutex while reading endpoint string
        std::lock_guard<std::mutex> lock(configMutex);
        // Parse configured Ollama URL with loopback port 11434 fallback
        return ParseEndpointUrl(ollamaEndpoint, L"127.0.0.1", 11434);
    }

    // Resolves the verified path to standalone_engine.py relative to the running executable
    std::wstring Config::ResolveStandaloneScriptPath() const {
        // Check configured path first under mutex
        {
            // Lock configuration mutex
            std::lock_guard<std::mutex> lock(configMutex);
            // Accept configured script when it exists and is not legacy surya_worker.py
            if (!suryaScriptPath.empty() && suryaScriptPath.find(L"surya_worker.py") == std::wstring::npos && PathExistsSafe(suryaScriptPath)) {
                // Return verified script path
                return suryaScriptPath;
            }
        }
        // Search relative to executable directory
        std::wstring found = FindRelativeAsset(std::filesystem::path(L"scripts") / L"standalone_engine.py");
        // Return resolved path (or empty if missing)
        return found;
    }

    // Resolves the verified path to the local models/tessdata directory relative to the running executable
    std::wstring Config::ResolveTessdataDir() const {
        // Search upwards from executable directory for models\tessdata
        return FindRelativeAsset(std::filesystem::path(L"models") / L"tessdata");
    }

    // Resolves the verified path to portable tools/tesseract/tesseract.exe relative to the running executable
    std::wstring Config::ResolveTesseractExe() const {
        // Search upwards from executable directory for portable tesseract.exe
        std::wstring found = FindRelativeAsset(std::filesystem::path(L"tools") / L"tesseract" / L"tesseract.exe");
        // Return portable binary when present
        if (!found.empty()) return found;
        // Fallback: search system PATH for tesseract.exe
        return FindOnSystemPath(L"tesseract.exe");
    }

    // Thread-safe helper updating LM Studio model and persisting only when changed
    void Config::SetLmStudioVisionModel(const std::wstring& model) {
        // Skip empty model names
        if (model.empty()) return;
        // Flag tracking whether value actually changed
        bool changed = false;
        // Update under mutex
        {
            // Lock configuration mutex
            std::lock_guard<std::mutex> lock(configMutex);
            // Compare with current value
            if (lmStudioVisionModel != model) {
                // Assign new model identifier
                lmStudioVisionModel = model;
                // Mark changed
                changed = true;
            }
        }
        // Persist INI only when value changed (avoids redundant 15-call INI disk flushes per page)
        if (changed) Save();
    }

    // Thread-safe helper updating Ollama model and persisting only when changed
    void Config::SetOllamaVisionModel(const std::wstring& model) {
        // Skip empty model names
        if (model.empty()) return;
        // Flag tracking whether value actually changed
        bool changed = false;
        // Update under mutex
        {
            // Lock configuration mutex
            std::lock_guard<std::mutex> lock(configMutex);
            // Compare with current value
            if (ollamaVisionModel != model) {
                // Assign new model identifier
                ollamaVisionModel = model;
                // Mark changed
                changed = true;
            }
        }
        // Persist INI only when value changed
        if (changed) Save();
    }

    // Constructor initializing default endpoints, model names, memory bounds, and disk paths
    Config::Config() {
        // Buffer to receive resolved shell directory paths
        WCHAR path[MAX_PATH] = { 0 };
        // Query the Windows Shell for the user's personal Documents folder path
        if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_MYDOCUMENTS, NULL, 0, path))) {
            // Construct default output directory under Documents\PdfOcrStudio
            outputFolder = std::wstring(path) + L"\\PdfOcrStudio";
        } else {
            // Fallback relative folder inside executable directory
            outputFolder = (GetExecutableDir() / L"Output").wstring();
        }

        // Detect and assign the active Python runtime binary path dynamically
        pythonExecutablePath = AutoDetectPython();

        // Resolve standalone_engine.py relative to the executable without hardcoded developer paths
        suryaScriptPath = FindRelativeAsset(std::filesystem::path(L"scripts") / L"standalone_engine.py");

        // Set default Gemma fine-tuned translation model identifier
        gemmaTranslationModel = L"google/gemma-4-12b-qat";
        // Set default LM Studio multimodal vision model identifier
        lmStudioVisionModel = L"google/gemma-4-12b-qat";
        // Set default Ollama multimodal vision model identifier (5.1 GiB, fits 100% in 8GB VRAM)
        ollamaVisionModel = L"minicpm-v:latest";

        // Dynamically detect LM Studio CLI path via %USERPROFILE% and PATH
        lmsCliPath.clear();
        // Buffer to hold user profile directory
        WCHAR userProf[MAX_PATH] = { 0 };
        // Query shell for user profile folder (%USERPROFILE%)
        if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROFILE, NULL, 0, userProf))) {
            // Construct standard path to lms.exe in .lmstudio\bin
            std::filesystem::path lmsP = std::filesystem::path(userProf) / L".lmstudio" / L"bin" / L"lms.exe";
            // If found, assign lmsCliPath
            if (PathExistsSafe(lmsP)) lmsCliPath = lmsP.wstring();
        }
        // Fallback to PATH lookup for lms.exe
        if (lmsCliPath.empty()) lmsCliPath = FindOnSystemPath(L"lms.exe");

        // Dynamically detect Ollama executable path via %LOCALAPPDATA% and PATH
        ollamaExePath.clear();
        // Buffer to hold local app data directory
        WCHAR localApp[MAX_PATH] = { 0 };
        // Query shell for %LOCALAPPDATA%
        if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, localApp))) {
            // Construct standard path to ollama.exe under Programs\Ollama
            std::filesystem::path oP = std::filesystem::path(localApp) / L"Programs" / L"Ollama" / L"ollama.exe";
            // If found, assign ollamaExePath
            if (PathExistsSafe(oP)) ollamaExePath = oP.wstring();
        }
        // Fallback to PATH lookup for ollama.exe
        if (ollamaExePath.empty()) ollamaExePath = FindOnSystemPath(L"ollama.exe");

        // Load persisted settings from disk INI file
        Load();
    }

    // Resolves the absolute path to the configuration INI file stored in %APPDATA%
    std::wstring Config::GetConfigFilePath() const {
        // Buffer to receive the roaming Application Data folder path
        WCHAR appData[MAX_PATH] = { 0 };
        // Query the Windows Shell for %APPDATA%
        if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, appData))) {
            // Construct the path to the PdfOcrStudio subfolder
            std::filesystem::path p = std::filesystem::path(appData) / L"PdfOcrStudio";
            // Error code preventing uncaught filesystem exceptions
            std::error_code ec;
            // Ensure the directory exists on disk safely
            std::filesystem::create_directories(p, ec);
            // Return the full path to config.ini inside that directory
            return (p / L"config.ini").wstring();
        }
        // Fallback relative path inside executable directory if shell folder query fails
        return (GetExecutableDir() / L"config.ini").wstring();
    }

    // Creates and returns the temporary scratch directory used for caching extracted page images
    std::wstring Config::GetTempWorkingDir() const {
        // Buffer to receive the system temporary folder path
        WCHAR tempPath[MAX_PATH] = { 0 };
        // Query the Windows API for the current user's TEMP folder path and check return length
        DWORD len = GetTempPathW(MAX_PATH, tempPath);
        // Base directory path
        std::filesystem::path base = (len > 0 && len < MAX_PATH) ? std::filesystem::path(tempPath) : GetExecutableDir();
        // Construct path to the dedicated PdfOcrStudio_Cache subfolder
        std::filesystem::path p = base / L"PdfOcrStudio_Cache";
        // Error code preventing uncaught filesystem exceptions
        std::error_code ec;
        // Create the directory on disk if it does not already exist
        std::filesystem::create_directories(p, ec);
        // Return the directory path as a wide string
        return p.wstring();
    }

    // Reads user preferences and paths from the config.ini file
    void Config::Load() {
        // Resolve INI path outside lock
        std::wstring ini = GetConfigFilePath();
        // If the configuration file does not exist, save current defaults and exit
        if (!PathExistsSafe(ini)) {
            // Save defaults
            Save();
            // Return early
            return;
        }

        // Acquire configuration mutex for thread-safe reload
        std::lock_guard<std::mutex> lock(configMutex);

        // Reusable string buffer for INI values
        WCHAR buf[1024] = { 0 };

        // Read LM Studio endpoint URL
        GetPrivateProfileStringW(L"Endpoints", L"LmStudio", lmStudioEndpoint.c_str(), buf, 1024, ini.c_str());
        // Assign retrieved endpoint string
        lmStudioEndpoint = buf;

        // Read Ollama endpoint URL
        GetPrivateProfileStringW(L"Endpoints", L"Ollama", ollamaEndpoint.c_str(), buf, 1024, ini.c_str());
        // Assign retrieved endpoint string
        ollamaEndpoint = buf;

        // Read Ollama vision model identifier
        GetPrivateProfileStringW(L"Models", L"OllamaVision", ollamaVisionModel.c_str(), buf, 1024, ini.c_str());
        // Assign retrieved model string
        ollamaVisionModel = buf;

        // Read LM Studio vision model identifier
        GetPrivateProfileStringW(L"Models", L"LmStudioVision", lmStudioVisionModel.c_str(), buf, 1024, ini.c_str());
        // Assign retrieved model string
        lmStudioVisionModel = buf;
        // Auto-heal legacy or invalid model designations
        if (lmStudioVisionModel.empty() || lmStudioVisionModel == L"gemma-4-12b-indian-legal" || lmStudioVisionModel.find(L"paligemma") != std::wstring::npos) {
            // Update to verified vision model
            lmStudioVisionModel = L"google/gemma-4-12b-qat";
        }

        // Read Gemma legal translation model identifier
        GetPrivateProfileStringW(L"Models", L"GemmaTranslation", gemmaTranslationModel.c_str(), buf, 1024, ini.c_str());
        // Assign retrieved model string
        gemmaTranslationModel = buf;
        // Auto-heal legacy translation model identifiers
        if (gemmaTranslationModel.empty() || gemmaTranslationModel == L"gemma-2-9b-it" || gemmaTranslationModel == L"gemma-4-12b-indian-legal") {
            // Update to verified translation model
            gemmaTranslationModel = L"google/gemma-4-12b-qat";
        }

        // Read path to LM Studio CLI binary
        GetPrivateProfileStringW(L"Paths", L"LmsCli", lmsCliPath.c_str(), buf, 1024, ini.c_str());
        // Keep retrieved path only if it exists on this machine
        if (PathExistsSafe(buf)) lmsCliPath = buf;

        // Read path to Ollama executable binary
        GetPrivateProfileStringW(L"Paths", L"OllamaExe", ollamaExePath.c_str(), buf, 1024, ini.c_str());
        // Keep retrieved path only if it exists on this machine
        if (PathExistsSafe(buf)) ollamaExePath = buf;

        // Read path to standalone worker Python script
        GetPrivateProfileStringW(L"Paths", L"SuryaScript", suryaScriptPath.c_str(), buf, 1024, ini.c_str());
        // Assign retrieved path
        suryaScriptPath = buf;

        // Read path to Python interpreter binary
        GetPrivateProfileStringW(L"Paths", L"PythonExe", pythonExecutablePath.c_str(), buf, 1024, ini.c_str());
        // Assign retrieved path
        pythonExecutablePath = buf;

        // Auto-heal Python executable path if it is generic or points to an invalid file
        if (pythonExecutablePath == L"py.exe" || pythonExecutablePath == L"python.exe" || !PathExistsSafe(pythonExecutablePath)) {
            // Run dynamic auto-detection routine to locate installed Python
            pythonExecutablePath = AutoDetectPython();
        }

        // Auto-heal script path by upgrading legacy worker names to standalone_engine.py
        if (suryaScriptPath.empty() || suryaScriptPath.find(L"surya_worker.py") != std::wstring::npos || !PathExistsSafe(suryaScriptPath)) {
            // Resolve script relative to executable
            suryaScriptPath = FindRelativeAsset(std::filesystem::path(L"scripts") / L"standalone_engine.py");
        }

        // Read output folder path from INI
        GetPrivateProfileStringW(L"Paths", L"OutputFolder", outputFolder.c_str(), buf, 1024, ini.c_str());
        // Assign retrieved output folder string when non-empty
        if (buf[0] != L'\0') outputFolder = buf;

        // Read target DPI setting integer from INI
        targetDpi = GetPrivateProfileIntW(L"Processing", L"TargetDpi", targetDpi, ini.c_str());
        // Clamp DPI strictly into valid 220..350 range for sharp Devanagari matras
        targetDpi = std::clamp(targetDpi, 220, 350);

        // Read maximum working set RAM limit in MB and clamp to safe 256..4096 MB bounds
        int memMb = GetPrivateProfileIntW(L"Processing", L"MaxMemoryMb", (int)maxMemoryWorkingSetMb, ini.c_str());
        // Assign clamped memory bound
        maxMemoryWorkingSetMb = static_cast<uint64_t>(std::clamp(memMb, 256, 4096));

        // Read streaming batch page count and clamp to 1..4 pages
        streamBatchPageCount = std::clamp((int)GetPrivateProfileIntW(L"Processing", L"StreamBatchPages", streamBatchPageCount, ini.c_str()), 1, 4);

        // Read auto-launch services flag
        autoLaunchServices = GetPrivateProfileIntW(L"Processing", L"AutoLaunchServices", autoLaunchServices ? 1 : 0, ini.c_str()) != 0;

        // Read preserve table grid flag
        preserveTableGrid = GetPrivateProfileIntW(L"Processing", L"PreserveTableGrid", preserveTableGrid ? 1 : 0, ini.c_str()) != 0;

        // Read and bounds-validate default target language enum value
        int langInt = GetPrivateProfileIntW(L"Preferences", L"Language", (int)defaultLanguage, ini.c_str());
        // Clamp enum to valid SupportedLanguage range
        defaultLanguage = (langInt >= 0 && langInt <= (int)SupportedLanguage::Kannada) ? static_cast<SupportedLanguage>(langInt) : SupportedLanguage::AutoDetect;

        // Read and bounds-validate preferred OCR engine enum value
        int engInt = GetPrivateProfileIntW(L"Preferences", L"Engine", (int)preferredEngine, ini.c_str());
        // Clamp enum to valid OcrEngineType range
        preferredEngine = (engInt >= 0 && engInt <= (int)OcrEngineType::TesseractOffline) ? static_cast<OcrEngineType>(engInt) : OcrEngineType::AutoBest;

        // Read auto-translation flag boolean
        autoTranslateToEnglish = GetPrivateProfileIntW(L"Preferences", L"AutoTranslate", autoTranslateToEnglish ? 1 : 0, ini.c_str()) != 0;
    }

    // Persists all current configuration member variables to config.ini in %APPDATA%
    void Config::Save() {
        // Resolve absolute INI file path
        std::wstring ini = GetConfigFilePath();
        // Acquire configuration mutex while writing all INI fields
        std::lock_guard<std::mutex> lock(configMutex);
        // Write LM Studio endpoint string
        WritePrivateProfileStringW(L"Endpoints", L"LmStudio", lmStudioEndpoint.c_str(), ini.c_str());
        // Write Ollama endpoint string
        WritePrivateProfileStringW(L"Endpoints", L"Ollama", ollamaEndpoint.c_str(), ini.c_str());
        // Write Ollama vision model identifier
        WritePrivateProfileStringW(L"Models", L"OllamaVision", ollamaVisionModel.c_str(), ini.c_str());
        // Write LM Studio vision model identifier
        WritePrivateProfileStringW(L"Models", L"LmStudioVision", lmStudioVisionModel.c_str(), ini.c_str());
        // Write Gemma legal translation model identifier
        WritePrivateProfileStringW(L"Models", L"GemmaTranslation", gemmaTranslationModel.c_str(), ini.c_str());
        // Write LM Studio CLI binary path
        WritePrivateProfileStringW(L"Paths", L"LmsCli", lmsCliPath.c_str(), ini.c_str());
        // Write Ollama binary path
        WritePrivateProfileStringW(L"Paths", L"OllamaExe", ollamaExePath.c_str(), ini.c_str());
        // Write standalone worker script path
        WritePrivateProfileStringW(L"Paths", L"SuryaScript", suryaScriptPath.c_str(), ini.c_str());
        // Write Python interpreter path
        WritePrivateProfileStringW(L"Paths", L"PythonExe", pythonExecutablePath.c_str(), ini.c_str());
        // Write target output folder path
        WritePrivateProfileStringW(L"Paths", L"OutputFolder", outputFolder.c_str(), ini.c_str());
        // Write target rasterization DPI setting
        WritePrivateProfileStringW(L"Processing", L"TargetDpi", std::to_wstring(targetDpi).c_str(), ini.c_str());
        // Write maximum working set RAM bound in MB
        WritePrivateProfileStringW(L"Processing", L"MaxMemoryMb", std::to_wstring(maxMemoryWorkingSetMb).c_str(), ini.c_str());
        // Write streaming batch page count
        WritePrivateProfileStringW(L"Processing", L"StreamBatchPages", std::to_wstring(streamBatchPageCount).c_str(), ini.c_str());
        // Write auto-launch services preference flag
        WritePrivateProfileStringW(L"Processing", L"AutoLaunchServices", autoLaunchServices ? L"1" : L"0", ini.c_str());
        // Write preserve table grid preference flag
        WritePrivateProfileStringW(L"Processing", L"PreserveTableGrid", preserveTableGrid ? L"1" : L"0", ini.c_str());
        // Write default language enum value
        WritePrivateProfileStringW(L"Preferences", L"Language", std::to_wstring((int)defaultLanguage).c_str(), ini.c_str());
        // Write preferred OCR engine enum value
        WritePrivateProfileStringW(L"Preferences", L"Engine", std::to_wstring((int)preferredEngine).c_str(), ini.c_str());
        // Write auto-translate preference flag
        WritePrivateProfileStringW(L"Preferences", L"AutoTranslate", autoTranslateToEnglish ? L"1" : L"0", ini.c_str());
    }

} // namespace PdfOcrStudio
