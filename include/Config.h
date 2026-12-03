// Ensure this header file is included only once during compilation
#pragma once

// Include common application types, language enums, and engine definitions
#include "Common.h"

// Include standard C++ string library for configuration paths and endpoints
#include <string>

// Include mutex library for thread-safe configuration access across UI and worker threads
#include <mutex>

// Primary namespace encapsulating all configuration and application settings
namespace PdfOcrStudio {

    // Parsed HTTP endpoint components (host, port, base path)
    struct EndpointParts {
        // Target hostname or loopback IP address
        std::wstring host = L"127.0.0.1";
        // Target TCP port number
        unsigned short port = 1234;
        // Optional URL path prefix (e.g. "/v1")
        std::wstring basePath;
    };

    // Singleton configuration manager handling persistence, file paths, endpoints, and RAM bounds
    class Config {
    public:
        // Returns the global thread-safe singleton instance of Config
        static Config& Instance();

        // Mutex protecting concurrent reads/writes of configuration fields between UI and worker threads
        mutable std::mutex configMutex;

        // Parses an HTTP URL string (e.g. "http://127.0.0.1:1234/v1") into host, port, and path components
        static EndpointParts ParseEndpointUrl(const std::wstring& url, const std::wstring& defaultHost, unsigned short defaultPort);

        // Returns parsed host and port for the configured LM Studio endpoint
        EndpointParts GetLmStudioEndpointParts() const;

        // Returns parsed host and port for the configured Ollama endpoint
        EndpointParts GetOllamaEndpointParts() const;

        // Resolves the verified path to standalone_engine.py relative to the running executable
        std::wstring ResolveStandaloneScriptPath() const;

        // Resolves the verified path to the local models/tessdata directory relative to the running executable
        std::wstring ResolveTessdataDir() const;

        // Resolves the verified path to portable tools/tesseract/tesseract.exe relative to the running executable
        std::wstring ResolveTesseractExe() const;

        // Thread-safe helper updating LM Studio model and persisting only when changed
        void SetLmStudioVisionModel(const std::wstring& model);

        // Thread-safe helper updating Ollama model and persisting only when changed
        void SetOllamaVisionModel(const std::wstring& model);

        // Local HTTP REST API endpoint for LM Studio (OpenAI-compatible)
        std::wstring lmStudioEndpoint = L"http://127.0.0.1:1234/v1";

        // Local HTTP REST API endpoint for Ollama daemon
        std::wstring ollamaEndpoint = L"http://127.0.0.1:11434";

        // Default multimodal vision model identifier used when routing requests to Ollama (5.1 GiB, 100% GPU resident on 8GB VRAM)
        std::wstring ollamaVisionModel = L"minicpm-v:latest";

        // Default multimodal vision model identifier used when routing requests to LM Studio
        std::wstring lmStudioVisionModel = L"google/gemma-4-12b-qat";

        // Model identifier designated for legal translation to English
        std::wstring gemmaTranslationModel = L"google/gemma-4-12b-qat";

        // Full filesystem path to the LM Studio CLI binary (lms.exe)
        std::wstring lmsCliPath = L"C:\\Users\\fissi\\.lmstudio\\bin\\lms.exe";

        // Full filesystem path to the Ollama server binary (ollama.exe)
        std::wstring ollamaExePath = L"C:\\Users\\fissi\\AppData\\Local\\Programs\\Ollama\\ollama.exe";

        // Full filesystem path to the standalone Python worker engine script (standalone_engine.py)
        std::wstring suryaScriptPath;

        // Path or executable name of the Python runtime used to execute standalone worker scripts
        std::wstring pythonExecutablePath = L"py.exe";

        // Flag indicating whether to automatically spawn background AI daemons if not running
        bool autoLaunchServices = true;

        // Strict working set memory bound (in MB) to prevent out-of-memory crashes on 1GB+ PDFs
        uint64_t maxMemoryWorkingSetMb = 512;

        // Number of pages to render and process concurrently in streaming mode (1 page for strict RAM safety)
        int streamBatchPageCount = 1;

        // Rendering resolution in DPI for PDF rasterization (250 DPI provides sharp Indic ligatures & matras)
        int targetDpi = 250;

        // Default language selection for OCR document routing
        SupportedLanguage defaultLanguage = SupportedLanguage::AutoDetect;

        // Preferred OCR engine selection (AutoBest, Ollama, LM Studio, Standalone Indic, or Native)
        OcrEngineType preferredEngine = OcrEngineType::AutoBest;

        // Flag specifying whether to automatically run English legal translation after OCR completes
        bool autoTranslateToEnglish = false;

        // Flag specifying whether to preserve table column and cell borders in OpenXML generation
        bool preserveTableGrid = true;

        // Target filesystem directory where output .docx and .pdf files will be saved
        std::wstring outputFolder;

        // Loads configuration values from %APPDATA%\PdfOcrStudio\config.ini
        void Load();

        // Saves current configuration values to %APPDATA%\PdfOcrStudio\config.ini
        void Save();

        // Returns a unique temporary directory path used for streaming page extraction and staging
        std::wstring GetTempWorkingDir() const;

    private:
        // Private constructor enforcing the singleton design pattern
        Config();

        // Helper function returning the absolute path to the config.ini file in AppData
        std::wstring GetConfigFilePath() const;
    };

} // namespace PdfOcrStudio
