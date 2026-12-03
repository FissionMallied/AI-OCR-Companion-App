// Ensure this header file is included only once during compilation
#pragma once

// Include common application types, document elements, and callbacks
#include "Common.h"

// Include standard C++ string, vector, and mutex libraries
#include <string>
#include <vector>
#include <mutex>

// Primary namespace encapsulating all translation and NLP components
namespace PdfOcrStudio {

    // Engine for performing formal legal English translation using local LLMs (Gemma) or offline glossaries
    class TranslationEngine {
    public:
        // Constructor initializing persistent loopback WinHTTP session and backend cache
        TranslationEngine();

        // Destructor releasing persistent WinHTTP session resources
        ~TranslationEngine();

        // Translates raw Markdown/text to formal legal English with optional cross-page sliding context and auto-chunking
        bool TranslateToEnglish(
            const std::wstring& sourceText,
            SupportedLanguage sourceLang,
            std::wstring& outEnglishText,
            LogCallback logger = nullptr,
            const std::wstring& previousPageContext = L""
        );

        // Translates a batch of plain-text DOCX paragraphs in a single LLM request (15-30x faster, zero raw Markdown!)
        bool TranslatePlainTextBatch(
            const std::vector<std::wstring>& paragraphs,
            SupportedLanguage sourceLang,
            std::vector<std::wstring>& outTranslated,
            LogCallback logger = nullptr
        );

        // Translates page content to English while preserving spatial layout anchors (table twips, indents, tab stops)
        bool TranslatePageElements(
            PageContent& page,
            SupportedLanguage sourceLang,
            LogCallback logger = nullptr
        );

        // Translates an existing .docx file directly by unpacking XML, batch-translating text nodes, and repacking
        bool TranslateWordDocument(
            const std::wstring& inputDocxPath,
            const std::wstring& outputDocxPath,
            SupportedLanguage sourceLang,
            ProgressCallback progress = nullptr,
            LogCallback logger = nullptr
        );

        // Standalone offline legal translation replacement engine using longest-first High Court terms and Indic numerals
        static std::wstring ApplyLegalGlossaryFallback(const std::wstring& sourceText);

        // Invalidates cached backend/model probe state (call if user switches AI host or loads a new model)
        void InvalidateBackendCache();

    private:
        // Persistent NO_PROXY WinHTTP session handle reused across localhost translation calls
        void* m_hWinHttpSession = nullptr;

        // Mutex guarding cached backend discovery state
        std::mutex m_cacheMutex;

        // Cached active backend (0 = unknown, 1 = LM Studio, 2 = Ollama)
        int m_cachedBackend = 0;

        // Cached active model identifier for the discovered backend
        std::string m_cachedModelId;

        // Tick timestamp when backend cache was last refreshed
        ULONGLONG m_cacheTickMs = 0;

        // Constructs the system and user JSON prompt and dispatches to the active local LLM API
        bool CallAiApi(
            const std::string& systemPrompt,
            const std::string& userPrompt,
            std::string& outResponse,
            LogCallback logger = nullptr
        );

        // Low-level HTTP POST routine using persistent WinHTTP session (NO_PROXY on loopback)
        bool HttpPost(
            const std::wstring& host,
            unsigned short port,
            const std::wstring& path,
            const std::string& jsonPayload,
            std::string& outResponse,
            DWORD timeoutMs = 60000
        );

        // Low-level HTTP GET routine verifying HTTP 2xx status using persistent WinHTTP session
        std::string HttpGetText(
            const std::wstring& host,
            unsigned short port,
            const std::wstring& path,
            DWORD timeoutMs = 2500
        );
    };

} // namespace PdfOcrStudio
