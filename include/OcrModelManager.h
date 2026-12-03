// Ensure this header file is included only once during compilation
#pragma once

// Include common application types, languages, and engine enums
#include "Common.h"

// Include persistent Python worker client for 0ms-overhead Stage-1 analysis and crop-boxes
#include "PythonWorkerClient.h"

// Include standard C++ string library
#include <string>

// Include standard C++ vector container
#include <vector>

// Include standard C++ map container
#include <map>

// Include mutex library for synchronizing daemon handles and VRAM cache state
#include <mutex>

// Primary namespace encapsulating all OCR model management and dynamic routing logic
namespace PdfOcrStudio {

    // Describes the capabilities, language support, and layout fidelity of a registered OCR model
    struct ModelCapability {
        // Unique internal string identifier for this model (e.g. "surya-ocr-indic")
        std::wstring modelId;
        // Human-readable friendly name shown in the UI combo boxes
        std::wstring displayName;
        // Collection of languages this model can accurately recognize
        std::vector<SupportedLanguage> supportedLanguages;
        // True if this model supports structured table and grid detection
        bool supportsTableLayout = true;
        // True if this model returns bounding box coordinates for each text line
        bool supportsBoundingBoxes = true;
        // Subjective or benchmarked accuracy rating on Indic and court pleadings (1.0 to 5.0)
        float accuracyRating = 4.8f;
        // Detailed textual description of this model's strengths and architectures
        std::wstring description;
    };

    // Manages enumeration, health checking, dynamic routing, and execution of local and standalone OCR models
    class OcrModelManager {
    public:
        // Constructor initializing model capability registry
        OcrModelManager();

        // Destructor terminating any child daemon handles if needed
        ~OcrModelManager();

        // Returns a list of all registered OCR models and their script capabilities
        std::vector<ModelCapability> GetAvailableModels() const;

        // Probes localhost ports 11434 (Ollama) and 1234 (LM Studio) to determine running status
        ServiceHealth CheckServices();

        // Queries the LM Studio /v1/models endpoint to enumerate all locally downloaded LLM/VLM models
        std::vector<std::wstring> GetLmStudioModels();

        // Queries the Ollama /api/tags endpoint to enumerate all locally installed models
        std::vector<std::wstring> GetOllamaModels();

        // Commands LM Studio CLI (lms load) to load a designated model into GPU VRAM
        bool LoadLmStudioModel(const std::wstring& modelName, LogCallback logger = nullptr);

        // Warm-loads a designated model into Ollama memory via an API completion probe
        bool LoadOllamaModel(const std::wstring& modelName, LogCallback logger = nullptr);

        // Queries LM Studio's active session to retrieve the identifier of the loaded model
        std::wstring GetCurrentlyLoadedLmStudioModel() const;

        // Verifies whether a specific target model is currently loaded in LM Studio VRAM
        bool IsLmStudioModelLoaded(const std::wstring& targetModel = L"") const;

        // Releases Ollama GPU memory allocation by setting keep_alive to 0
        void ReleaseOllamaVram();

        // Unloads models from LM Studio using the lms unload command to free GPU memory
        void ReleaseLmStudioVram();

        // Verifies Ollama is running; if not, automatically launches the daemon in the background
        bool EnsureOllamaRunning(LogCallback logger = nullptr);

        // Verifies LM Studio headless server is running; if not, launches lms server start
        bool EnsureLmStudioRunning(const std::wstring& targetModel = L"", LogCallback logger = nullptr);

        // Evaluates language and selects the optimal OCR engine type (Surya/EasyOCR vs Gemma Vision)
        OcrEngineType SelectBestModelForLanguage(SupportedLanguage lang) const;

        // Performs OCR on a single page image using the selected or auto-routed engine
        bool PerformOcr(
            const std::wstring& imagePath,
            SupportedLanguage targetLang,
            OcrEngineType requestedEngine,
            PageContent& outPageContent,
            LogCallback logger = nullptr
        );

        // Overloaded OCR method permitting user specification of a custom model identifier
        bool PerformOcr(
            const std::wstring& imagePath,
            SupportedLanguage targetLang,
            OcrEngineType requestedEngine,
            const std::wstring& specificModelName,
            PageContent& outPageContent,
            LogCallback logger = nullptr
        );

        // Parses structured Markdown text (pipes, headers, alignments) into PageContent elements (stateless)
        static void ParseFormattedMarkdownToElements(const std::wstring& markdownText, PageContent& outContent);

        // Executes Stage-1 local hybrid analysis (native vector text, Tesseract word OCR, table lines, bands, draft markdown)
        bool RunStage1Analysis(
            const std::wstring& pdfPath,
            int pageNumber,
            const std::wstring& imagePath,
            SupportedLanguage lang,
            const std::wstring& outDir,
            std::map<std::string, std::string>& outSummary,
            std::wstring& outDraftMarkdown,
            std::wstring& outHintText,
            LogCallback logger = nullptr
        );

        // Parses layout.tsv rows into structured PageContent elements with spatial anchors
        bool LoadLayoutTsvToPageContent(
            const std::wstring& layoutTsvPath,
            PageContent& outContent
        );

        // Enriches existing PageContent table elements with detected table column grid twips
        void EnrichPageElementsFromLayoutTsv(
            const std::wstring& layoutTsvPath,
            PageContent& outContent
        );

        // Runs a lightweight crop-zoom self-verification pass on low-confidence numbers and legal citations
        void PerformNumericSelfVerification(
            const std::wstring& imagePath,
            const std::wstring& stageDir,
            OcrEngineType activeEngine,
            const std::wstring& activeModel,
            PageContent& pageContent,
            LogCallback logger = nullptr
        );

        // Extracts the last 3 non-empty lines or active table headers in forward order as sliding context for the next page
        void ComputeTrailingContext(PageContent& pageContent);

        // Shuts down the persistent Stage-1 Python worker cleanly
        void ShutdownWorker();

    private:
        // Registry storing capability profiles for each supported OCR engine
        std::vector<ModelCapability> m_registeredModels;

        // Mutex guarding daemon process handles and cached VRAM/model state
        mutable std::mutex m_stateMutex;

        // Process handle for an automatically spawned LM Studio daemon
        HANDLE m_hLmStudioProcess = NULL;

        // Process handle for an automatically spawned Ollama daemon
        HANDLE m_hOllamaProcess = NULL;

        // Persistent WinHTTP session handle reused across localhost probes and inference calls
        void* m_hWinHttpSession = nullptr;

        // Tracks which AI engine currently owns GPU VRAM to avoid redundant per-page eviction probes
        OcrEngineType m_activeVramEngine = OcrEngineType::AutoBest;

        // Cached verified LM Studio loaded model ID to skip redundant /api/v0/models probes per page
        std::wstring m_cachedLmStudioLoadedModel;

        // Cached resolved Ollama model tag to skip redundant /api/tags lookups per page
        std::string m_cachedOllamaModelTag;

        // Persistent Python worker for Stage-1 analyze-page, crop-boxes, and offline EasyOCR
        PythonWorkerClient m_pyWorker;

        // Populates m_registeredModels with capability metadata
        void InitModelRegistry();

        // Dispatches page image (or band crop) to Ollama Vision API
        bool RunOllamaVisionBackend(
            const std::wstring& imagePath,
            SupportedLanguage lang,
            PageContent& outContent,
            LogCallback logger,
            const std::wstring& specificModel = L"",
            const std::wstring& previousPageContext = L"",
            const std::wstring& stage1Hint = L"",
            const std::string* preEncodedB64 = nullptr
        );

        // Dispatches page image (or band crop) to LM Studio Vision API
        bool RunLmStudioVisionBackend(
            const std::wstring& imagePath,
            SupportedLanguage lang,
            PageContent& outContent,
            LogCallback logger,
            const std::wstring& specificModel = L"",
            const std::wstring& previousPageContext = L"",
            const std::wstring& stage1Hint = L"",
            const std::string* preEncodedB64 = nullptr
        );

        // Sends a tiny zoomed crop image to the active Vision AI to verify a suspect numeric/citation token
        bool VerifyZoomedCropWithVision(
            const std::wstring& cropPath,
            const std::wstring& suspectToken,
            OcrEngineType activeEngine,
            const std::wstring& activeModel,
            std::wstring& outVerifiedToken
        );

        // Invokes standalone_engine.py with EasyOCR for fully offline Indic recognition (using persistent worker)
        bool RunStandaloneIndicBackend(
            const std::wstring& imagePath,
            SupportedLanguage lang,
            PageContent& outContent,
            LogCallback logger
        );

        // Fallback OCR backend reporting honest failure when no OCR engine produced text
        bool RunFallbackNativeBackend(
            const std::wstring& imagePath,
            SupportedLanguage lang,
            PageContent& outContent,
            LogCallback logger
        );

        // Sends an HTTP POST request with a JSON payload using WinHTTP (NO_PROXY on loopback)
        bool HttpPostJson(
            const std::wstring& host,
            unsigned short port,
            const std::wstring& path,
            const std::string& jsonPayload,
            std::string& outResponse,
            DWORD timeoutMs = 120000
        );

        // Fast TCP/HTTP socket probe verifying HTTP 200 status from a daemon endpoint
        bool ProbeEndpoint(const std::wstring& host, unsigned short port, const std::wstring& path) const;
    };

} // namespace PdfOcrStudio
