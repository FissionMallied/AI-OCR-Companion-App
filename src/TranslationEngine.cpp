// Include translation engine header declaration
#include "../include/TranslationEngine.h"

// Include global configuration header for dynamic endpoints and model IDs
#include "../include/Config.h"

// Include DOCX builder header for in-place Word document translation
#include "../include/DocxBuilder.h"

// Include OCR model manager header for static Markdown parsing
#include "../include/OcrModelManager.h"

// Include core Windows API declarations
#include <windows.h>

// Include WinHTTP API declarations for local AI REST communication
#include <winhttp.h>

// Include standard C++ containers, streams, and algorithms
#include <sstream>
#include <iomanip>
#include <vector>
#include <algorithm>

// Link against WinHTTP library
#pragma comment(lib, "winhttp.lib")

// Primary namespace encapsulating translation and NLP components
namespace PdfOcrStudio {

    // Converts a UTF-16 wide string to UTF-8 safely checking Win32 error return codes
    static std::string WideToUtf8(const std::wstring& wstr) {
        if (wstr.empty()) return "";
        int len = WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), static_cast<int>(wstr.size()), NULL, 0, NULL, NULL);
        if (len <= 0) return "";
        std::string out(static_cast<size_t>(len), '\0');
        int written = WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), static_cast<int>(wstr.size()), &out[0], len, NULL, NULL);
        if (written <= 0) return "";
        return out;
    }

    // Converts a UTF-8 string to UTF-16 wide string safely checking Win32 error return codes
    static std::wstring Utf8ToWide(const std::string& str) {
        if (str.empty()) return L"";
        int len = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), static_cast<int>(str.size()), NULL, 0);
        if (len <= 0) return L"";
        std::wstring out(static_cast<size_t>(len), L'\0');
        int written = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), static_cast<int>(str.size()), &out[0], len);
        if (written <= 0) return L"";
        return out;
    }

    // Fast reserved JSON string escaper handling quotes, backslashes, and control bytes
    static std::string JsonEscape(const std::string& s) {
        std::string out;
        out.reserve(s.size() + 32);
        for (unsigned char c : s) {
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) {
                        char hexBuf[8];
                        snprintf(hexBuf, sizeof(hexBuf), "\\u%04x", static_cast<unsigned int>(c));
                        out += hexBuf;
                    } else {
                        out.push_back(static_cast<char>(c));
                    }
                    break;
            }
        }
        return out;
    }

    // Validates 4 contiguous ASCII hexadecimal characters at offset
    static bool IsFourHex(const std::string& s, size_t offset) {
        if (offset + 4 > s.size()) return false;
        for (size_t k = 0; k < 4; ++k) {
            unsigned char ch = static_cast<unsigned char>(s[offset + k]);
            if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))) return false;
        }
        return true;
    }

    // Extracts an unescaped JSON string field starting at startOffset (properly handles UTF-16 surrogate pairs and skips null keys)
    static std::string ExtractJsonField(const std::string& json, const std::string& fieldName, size_t startOffset = 0) {
        std::string key = "\"" + fieldName + "\"";
        size_t searchCur = startOffset;
        while (searchCur < json.size()) {
            size_t pos = json.find(key, searchCur);
            if (pos == std::string::npos) return "";
            searchCur = pos + key.size();

            size_t p = searchCur;
            while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) ++p;
            if (p >= json.size() || json[p] != ':') continue;
            ++p;
            while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) ++p;
            if (p >= json.size() || json[p] != '"') continue;
            ++p;

            std::string val;
            bool inEscape = false;
            for (size_t i = p; i < json.size(); ++i) {
                char c = json[i];
                if (inEscape) {
                    if (c == 'n') val += '\n';
                    else if (c == 'r') val += '\r';
                    else if (c == 't') val += '\t';
                    else if (c == '"') val += '"';
                    else if (c == '\\') val += '\\';
                    else if (c == '/') val += '/';
                    else if (c == 'b') val += '\b';
                    else if (c == 'f') val += '\f';
                    else if (c == 'u' && IsFourHex(json, i + 1)) {
                        unsigned long u1 = std::stoul(json.substr(i + 1, 4), nullptr, 16);
                        i += 4;
                        // Ignore NUL bytes; pair UTF-16 high+low surrogates cleanly
                        if (u1 == 0) {
                            // Skip NUL
                        } else if (u1 >= 0xD800 && u1 <= 0xDBFF && i + 6 < json.size() &&
                                   json[i + 1] == '\\' && json[i + 2] == 'u' && IsFourHex(json, i + 3)) {
                            unsigned long u2 = std::stoul(json.substr(i + 3, 4), nullptr, 16);
                            if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                                std::wstring pairWs;
                                pairWs.push_back(static_cast<wchar_t>(u1));
                                pairWs.push_back(static_cast<wchar_t>(u2));
                                val += WideToUtf8(pairWs);
                                i += 6;
                            }
                        } else if (u1 < 0xD800 || u1 > 0xDFFF) {
                            val += WideToUtf8(std::wstring(1, static_cast<wchar_t>(u1)));
                        }
                    } else {
                        val += c;
                    }
                    inEscape = false;
                } else if (c == '\\') {
                    inEscape = true;
                } else if (c == '"') {
                    return val;
                } else {
                    val += c;
                }
            }
            return val;
        }
        return "";
    }

    // Strips only outer ```markdown ... ``` wrapper fences safely (handles max_tokens truncation and never deletes document body!)
    static std::string CleanExtractedMarkdown(const std::string& raw) {
        size_t first = raw.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) return "";
        size_t last = raw.find_last_not_of(" \t\r\n");
        std::string s = raw.substr(first, last - first + 1);

        // Strip outer wrapper fence when response starts with ``` (even if truncated without closing ```)
        if (s.rfind("```", 0) == 0) {
            size_t nl = s.find('\n');
            if (nl != std::string::npos) {
                s = s.substr(nl + 1);
            } else {
                return "";
            }
            // Trim matching trailing closing fence if present
            size_t endNonWs = s.find_last_not_of(" \t\r\n");
            if (endNonWs != std::string::npos && endNonWs >= 2 && s.substr(endNonWs - 2, 3) == "```") {
                s = s.substr(0, endNonWs - 2);
            }
            size_t f2 = s.find_first_not_of(" \t\r\n");
            if (f2 == std::string::npos) return "";
            size_t l2 = s.find_last_not_of(" \t\r\n");
            return s.substr(f2, l2 - f2 + 1);
        }

        // Only strip leading boilerplate preamble if it appears at the VERY START (offset 0) of the response
        static const char* leadingPrefixes[] = {
            "**Translation:**\r\n", "**Translation:**\n",
            "Final Translation:\r\n", "Final Translation:\n",
            "English Translation:\r\n", "English Translation:\n",
            "Translated Document:\r\n", "Translated Document:\n"
        };
        for (const char* pref : leadingPrefixes) {
            size_t plen = strlen(pref);
            if (s.rfind(pref, 0) == 0) {
                return s.substr(plen);
            }
        }
        return s;
    }

    // Extracts the actually-loaded LM Studio model ID from /api/v0/models using brace-depth balancing
    static std::string FindLoadedLmStudioModelId(const std::string& body) {
        size_t searchFrom = 0;
        while (searchFrom < body.size()) {
            size_t s1 = body.find("\"state\": \"loaded\"", searchFrom);
            size_t s2 = body.find("\"state\":\"loaded\"", searchFrom);
            size_t statePos = (s1 != std::string::npos && (s2 == std::string::npos || s1 < s2)) ? s1 : s2;
            if (statePos == std::string::npos) break;

            int depth = 0;
            size_t blockStart = std::string::npos;
            for (size_t i = statePos; i > 0; --i) {
                char c = body[i - 1];
                if (c == '}') depth++;
                else if (c == '{') {
                    if (depth == 0) { blockStart = i - 1; break; }
                    depth--;
                }
            }
            depth = 0;
            size_t blockEnd = std::string::npos;
            for (size_t i = statePos; i < body.size(); ++i) {
                char c = body[i];
                if (c == '{') depth++;
                else if (c == '}') {
                    if (depth == 0) { blockEnd = i; break; }
                    depth--;
                }
            }
            if (blockStart != std::string::npos && blockEnd != std::string::npos && blockEnd > blockStart) {
                std::string obj = body.substr(blockStart, blockEnd - blockStart + 1);
                std::string id = ExtractJsonField(obj, "id");
                if (!id.empty() && id.find("embed") == std::string::npos) return id;
            }
            searchFrom = statePos + 15;
        }
        return "";
    }

    // Constructor opening one persistent NO_PROXY WinHTTP session for fast localhost translation
    TranslationEngine::TranslationEngine() {
        // Create persistent NO_PROXY WinHTTP session (avoids corporate PAC stalls and per-request handle churn!)
        m_hWinHttpSession = WinHttpOpen(L"PdfOcrStudioTranslation/2.0", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }

    // Destructor closing persistent WinHTTP session cleanly
    TranslationEngine::~TranslationEngine() {
        if (m_hWinHttpSession) {
            WinHttpCloseHandle(static_cast<HINTERNET>(m_hWinHttpSession));
            m_hWinHttpSession = nullptr;
        }
    }

    // Invalidates cached backend discovery state
    void TranslationEngine::InvalidateBackendCache() {
        std::lock_guard<std::mutex> lock(m_cacheMutex);
        m_cachedBackend = 0;
        m_cachedModelId.clear();
        m_cacheTickMs = 0;
    }

    // Low-level HTTP POST reusing persistent NO_PROXY session, checking status codes, and capping response size
    bool TranslationEngine::HttpPost(
        const std::wstring& host,
        unsigned short port,
        const std::wstring& path,
        const std::string& jsonPayload,
        std::string& outResponse,
        DWORD timeoutMs
    ) {
        // Clear output buffer upfront so early failure never leaves stale content
        outResponse.clear();
        HINTERNET hSession = static_cast<HINTERNET>(m_hWinHttpSession);
        bool ownsSession = false;
        if (!hSession || (host != L"127.0.0.1" && host != L"localhost")) {
            DWORD accessType = (host == L"127.0.0.1" || host == L"localhost") ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_DEFAULT_PROXY;
            hSession = WinHttpOpen(L"PdfOcrStudioTranslation/2.0", accessType, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
            if (!hSession) return false;
            ownsSession = true;
        }

        HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), port, 0);
        if (!hConnect) {
            if (ownsSession) WinHttpCloseHandle(hSession);
            return false;
        }

        HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"POST", path.c_str(), NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
        if (!hRequest) {
            WinHttpCloseHandle(hConnect);
            if (ownsSession) WinHttpCloseHandle(hSession);
            return false;
        }

        // Apply per-request timeouts on hRequest
        WinHttpSetTimeouts(hRequest, 10000, 10000, timeoutMs, timeoutMs);

        LPCWSTR headers = L"Content-Type: application/json; charset=utf-8\r\n";
        BOOL bSend = WinHttpSendRequest(
            hRequest,
            headers,
            static_cast<DWORD>(wcslen(headers)),
            const_cast<char*>(jsonPayload.data()),
            static_cast<DWORD>(jsonPayload.size()),
            static_cast<DWORD>(jsonPayload.size()),
            0
        );
        if (!bSend || !WinHttpReceiveResponse(hRequest, NULL)) {
            WinHttpCloseHandle(hRequest);
            WinHttpCloseHandle(hConnect);
            if (ownsSession) WinHttpCloseHandle(hSession);
            return false;
        }

        // Check HTTP status code safely
        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        bool hasStatus = WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                             WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX) == TRUE;

        // Read response with fixed stack buffer and 16MB safety cap
        std::string respBody;
        constexpr size_t kMaxBytes = 16ULL * 1024ULL * 1024ULL;
        char buffer[16384];
        DWORD avail = 0;
        while (respBody.size() < kMaxBytes && WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
            DWORD toRead = (avail < sizeof(buffer)) ? avail : static_cast<DWORD>(sizeof(buffer));
            DWORD bytesRead = 0;
            if (WinHttpReadData(hRequest, buffer, toRead, &bytesRead) && bytesRead > 0) {
                respBody.append(buffer, bytesRead);
            } else {
                break;
            }
        }

        outResponse = std::move(respBody);

        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        if (ownsSession) WinHttpCloseHandle(hSession);
        return (hasStatus && statusCode == 200 && !outResponse.empty());
    }

    // Low-level HTTP GET verifying HTTP 2xx status using persistent WinHTTP session
    std::string TranslationEngine::HttpGetText(
        const std::wstring& host,
        unsigned short port,
        const std::wstring& path,
        DWORD timeoutMs
    ) {
        HINTERNET hSession = static_cast<HINTERNET>(m_hWinHttpSession);
        bool ownsSession = false;
        if (!hSession || (host != L"127.0.0.1" && host != L"localhost")) {
            DWORD accessType = (host == L"127.0.0.1" || host == L"localhost") ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_DEFAULT_PROXY;
            hSession = WinHttpOpen(L"PdfOcrStudioTransGet/2.0", accessType, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
            if (!hSession) return "";
            ownsSession = true;
        }

        HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), port, 0);
        if (!hConnect) {
            if (ownsSession) WinHttpCloseHandle(hSession);
            return "";
        }

        HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path.c_str(), NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
        if (!hRequest) {
            WinHttpCloseHandle(hConnect);
            if (ownsSession) WinHttpCloseHandle(hSession);
            return "";
        }

        WinHttpSetTimeouts(hRequest, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

        std::string body;
        constexpr size_t kMaxBytes = 8ULL * 1024ULL * 1024ULL;
        if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(hRequest, NULL)) {
            DWORD statusCode = 0;
            DWORD statusSize = sizeof(statusCode);
            bool statusOk = WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                                WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX) &&
                            (statusCode >= 200 && statusCode < 300);
            if (statusOk) {
                char buf[8192];
                DWORD dwSize = 0;
                while (body.size() < kMaxBytes && WinHttpQueryDataAvailable(hRequest, &dwSize) && dwSize > 0) {
                    DWORD toRead = (dwSize < sizeof(buf)) ? dwSize : static_cast<DWORD>(sizeof(buf));
                    DWORD dwRead = 0;
                    if (WinHttpReadData(hRequest, buf, toRead, &dwRead) && dwRead > 0) {
                        body.append(buf, dwRead);
                    } else {
                        break;
                    }
                }
            }
        }

        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        if (ownsSession) WinHttpCloseHandle(hSession);
        return body;
    }

    // Dispatches translation request to cached active LM Studio or Ollama backend (uses actually-loaded model & fixes short-content CoT bug!)
    bool TranslationEngine::CallAiApi(
        const std::string& systemPrompt,
        const std::string& userPrompt,
        std::string& outResponse,
        LogCallback logger
    ) {
        // Resolve configured endpoints dynamically
        EndpointParts lmsEp = Config::Instance().GetLmStudioEndpointParts();
        EndpointParts olEp = Config::Instance().GetOllamaEndpointParts();

        // Check cached backend discovery (valid for 60 seconds, invalidated immediately on HTTP error)
        int backend = 0;
        std::string activeModel;
        {
            std::lock_guard<std::mutex> lock(m_cacheMutex);
            ULONGLONG now = GetTickCount64();
            if (m_cachedBackend != 0 && !m_cachedModelId.empty() && (now - m_cacheTickMs) < 60000ULL) {
                backend = m_cachedBackend;
                activeModel = m_cachedModelId;
            }
        }

        // Probe LM Studio / Ollama only when cache is cold or expired
        if (backend == 0) {
            // Check LM Studio for an actively loaded VRAM model (use the ACTUALLY loaded ID to prevent dual-model JIT OOM!)
            std::string lmsModelsBody = HttpGetText(lmsEp.host, lmsEp.port, L"/api/v0/models", 2500);
            std::string loadedLmsId = FindLoadedLmStudioModelId(lmsModelsBody);
            if (!loadedLmsId.empty()) {
                backend = 1;
                activeModel = loadedLmsId;
            } else {
                // Probe Ollama only when LM Studio is not holding GPU VRAM
                std::string tagsBody = HttpGetText(olEp.host, olEp.port, L"/api/tags", 2500);
                if (!tagsBody.empty()) {
                    std::vector<std::string> installedTags;
                    // O(N) scan using startOffset (eliminates O(N^2) substr copies!)
                    size_t pos = 0;
                    while (pos < tagsBody.size()) {
                        size_t kPos = tagsBody.find("\"name\"", pos);
                        if (kPos == std::string::npos) break;
                        std::string tagVal = ExtractJsonField(tagsBody, "name", kPos);
                        if (!tagVal.empty() && tagVal.find("embed") == std::string::npos) {
                            installedTags.push_back(tagVal);
                        }
                        pos = kPos + 6;
                    }
                    if (!installedTags.empty()) {
                        auto findTag = [&](const std::string& cand) -> std::string {
                            if (cand.empty() || cand.find('/') != std::string::npos) return "";
                            for (const auto& t : installedTags) {
                                if (_stricmp(t.c_str(), cand.c_str()) == 0) return t;
                                if (_stricmp(t.c_str(), (cand + ":latest").c_str()) == 0) return t;
                            }
                            return "";
                        };
                        // Prefer text-strong Gemma-4 12B for legal English translation before vision-only models!
                        activeModel = findTag("gemma4:12b");
                        if (activeModel.empty()) activeModel = findTag("gemma4");
                        if (activeModel.empty()) {
                            std::wstring cfgOl;
                            {
                                std::lock_guard<std::mutex> cfgLock(Config::Instance().configMutex);
                                cfgOl = Config::Instance().ollamaVisionModel;
                            }
                            activeModel = findTag(WideToUtf8(cfgOl));
                        }
                        if (activeModel.empty()) activeModel = findTag("qwen2.5vl");
                        if (activeModel.empty()) activeModel = findTag("minicpm-v");
                        if (activeModel.empty()) activeModel = installedTags.front();
                        backend = 2;
                    }
                }
            }
            if (backend != 0) {
                std::lock_guard<std::mutex> lock(m_cacheMutex);
                m_cachedBackend = backend;
                m_cachedModelId = activeModel;
                m_cacheTickMs = GetTickCount64();
            }
        }

        // Priority 1: LM Studio OpenAI-compatible endpoint
        if (backend == 1) {
            auto buildLmsPayload = [&](bool disableReasoning) -> std::string {
                return std::string("{\n") +
                    "  \"model\": \"" + JsonEscape(activeModel) + "\",\n" +
                    "  \"temperature\": 0.1,\n" +
                    "  \"repeat_penalty\": 1.04,\n" +
                    (disableReasoning ? "  \"reasoning_effort\": \"none\",\n" : "") +
                    "  \"max_tokens\": 2048,\n" +
                    "  \"messages\": [\n" +
                    "    {\"role\": \"system\", \"content\": \"" + JsonEscape(systemPrompt) + "\"},\n" +
                    "    {\"role\": \"user\", \"content\": \"" + JsonEscape(userPrompt) + "\"}\n" +
                    "  ]\n" +
                    "}";
            };

            std::string rawHttpResp;
            bool success = HttpPost(lmsEp.host, lmsEp.port, L"/v1/chat/completions", buildLmsPayload(true), rawHttpResp, 240000);
            if (!success && rawHttpResp.find("reasoning_effort") != std::string::npos) {
                rawHttpResp.clear();
                success = HttpPost(lmsEp.host, lmsEp.port, L"/v1/chat/completions", buildLmsPayload(false), rawHttpResp, 240000);
            }
            if (success && !rawHttpResp.empty()) {
                // Accept ANY non-empty primary content immediately (fixes short legal terms being overwritten by CoT reasoning!)
                std::string content = ExtractJsonField(rawHttpResp, "content");
                if (!content.empty()) {
                    outResponse = CleanExtractedMarkdown(content);
                    return !outResponse.empty();
                }
                // Only inspect reasoning_content when primary content is completely empty
                std::string reasoning = ExtractJsonField(rawHttpResp, "reasoning_content");
                if (!reasoning.empty()) {
                    outResponse = CleanExtractedMarkdown(reasoning);
                    return !outResponse.empty();
                }
            }
            // Invalidate cache on LM Studio error and report diagnostic
            InvalidateBackendCache();
            if (logger) logger(L"[Translation] LM Studio request failed; falling back if offline.");
            return false;
        }

        // Priority 2: Ollama native /api/generate using native "system" JSON field
        if (backend == 2) {
            std::string lowerModel = activeModel;
            for (char& ch : lowerModel) ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
            bool isThinking = (lowerModel.find("gemma4") != std::string::npos || lowerModel.find("qwen3") != std::string::npos);

            auto buildOllamaPayload = [&](bool sendThinkFalse) -> std::string {
                return std::string("{\n") +
                    "  \"model\": \"" + JsonEscape(activeModel) + "\",\n" +
                    "  \"system\": \"" + JsonEscape(systemPrompt) + "\",\n" +
                    "  \"prompt\": \"" + JsonEscape(userPrompt) + "\",\n" +
                    (sendThinkFalse ? "  \"think\": false,\n" : "") +
                    "  \"stream\": false,\n" +
                    "  \"options\": {\"temperature\": 0.1, \"repeat_penalty\": 1.04, \"num_ctx\": 4096, \"num_predict\": 2048}\n" +
                    "}";
            };

            std::string rawHttpResp;
            bool success = HttpPost(olEp.host, olEp.port, L"/api/generate", buildOllamaPayload(isThinking), rawHttpResp, 180000);
            // Retry once without "think" if an older Ollama version rejected that option
            if (!success && isThinking) {
                rawHttpResp.clear();
                success = HttpPost(olEp.host, olEp.port, L"/api/generate", buildOllamaPayload(false), rawHttpResp, 180000);
            }
            if (success && !rawHttpResp.empty()) {
                std::string content = ExtractJsonField(rawHttpResp, "response");
                if (!content.empty()) {
                    outResponse = CleanExtractedMarkdown(content);
                    return !outResponse.empty();
                }
            }
            InvalidateBackendCache();
            if (logger) logger(L"[Translation] Ollama request failed.");
            return false;
        }

        return false;
    }

    // Standalone offline legal translation replacement engine using static longest-first glossary & all 7 Indic numeral scripts
    std::wstring TranslationEngine::ApplyLegalGlossaryFallback(const std::wstring& sourceText) {
        if (sourceText.empty()) return L"";

        // Static once-initialized glossary sorted strictly longest-first (fixes "वादी" corrupting "प्रतिवादी"!)
        static const std::vector<std::pair<std::wstring, std::wstring>> s_glossary = []() {
            std::vector<std::pair<std::wstring, std::wstring>> g = {
                { L"माननीय उच्च न्यायालय इलाहाबाद", L"Hon'ble High Court of Judicature at Allahabad" },
                { L"माननीय उच्च न्यायालय", L"Hon'ble High Court of Judicature" },
                { L"अपर मुख्य स्थायी अधिवक्ता", L"Additional Chief Standing Counsel" },
                { L"मुख्य स्थायी अधिवक्ता", L"Chief Standing Counsel" },
                { L"प्रकीर्ण याचिका संख्या", L"Miscellaneous Writ Petition No." },
                { L"संलग्नकों का विवरण", L"INDEX / PARTICULARS OF ANNEXURES" },
                { L"उत्तर प्रदेश सरकार", L"Government of Uttar Pradesh" },
                { L"उत्तर प्रदेश राज्य", L"State of Uttar Pradesh" },
                { L"शपथपूर्वक कथन", L"Solemn Affirmation / Statement" },
                { L"सत्य निष्ठा से", L"Solemnly" },
                { L"संलग्नक संख्या", L"Annexure No." },
                { L"लखनऊ खण्डपीठ", L"Lucknow Bench" },
                { L"विपक्षी संख्या", L"Opposite Party No." },
                { L"याचिका संख्या", L"Writ Petition No." },
                { L"प्रतिशपथ पत्र", L"Counter Affidavit" },
                { L"उच्च न्यायालय", L"High Court" },
                { L"अपील संख्या", L"Appeal No." },
                { L"पृष्ठ संख्या", L"Page No." },
                { L"भारत सरकार", L"Government of India" },
                { L"वाद संख्या", L"Suit No." },
                { L"प्रतिवादी", L"Defendant / Respondent" },
                { L"शपथायुक्त", L"Oath Commissioner" },
                { L"शपथकर्ता", L"Deponent" },
                { L"इलाहाबाद", L"Allahabad" },
                { L"शपथ पत्र", L"Affidavit" },
                { L"शपथपत्र", L"Affidavit" },
                { L"अधिवक्ता", L"Counsel / Advocate" },
                { L"न्यायालय", L"Court" },
                { L"प्रार्थना", L"Prayer" },
                { L"संलग्नक", L"Annexure" },
                { L"सत्यापन", L"Verification" },
                { L"प्रस्तर", L"Paragraph" },
                { L"विपक्षी", L"Opposite Party / Respondent" },
                { L"क्र०सं०", L"S.No." },
                { L"क्र.सं.", L"S.No." },
                { L"दिनांक", L"Dated" },
                { L"विवरण", L"Particulars / Description" },
                { L"यह कि", L"That" },
                { L"लिपिक", L"Clerk" },
                { L"स्थान", L"Place" },
                { L"बनाम", L"Versus" },
                { L"पृष्ठ", L"Page" },
                { L"याची", L"Petitioner" },
                { L"वादी", L"Plaintiff" },
                { L"ह०/-", L"Sd/-" },
                { L"ह०", L"Sd/-" }
            };
            // Sort strictly descending by source term length so longer compounds ALWAYS match first
            std::sort(g.begin(), g.end(), [](const auto& a, const auto& b) {
                return a.first.size() > b.first.size();
            });
            return g;
        }();

        // Single-pass left-to-right scan so replaced English text is never re-matched and compounds never split
        std::wstring result;
        result.reserve(sourceText.size() + sourceText.size() / 4);
        size_t i = 0;
        while (i < sourceText.size()) {
            bool matched = false;
            for (const auto& entry : s_glossary) {
                const auto& term = entry.first;
                if (i + term.size() <= sourceText.size() && sourceText.compare(i, term.size(), term) == 0) {
                    // Check word-boundary safety: avoid corrupting mid-word stems when next char is a Devanagari letter/matra
                    bool boundaryOk = true;
                    if (i + term.size() < sourceText.size()) {
                        wchar_t nextCh = sourceText[i + term.size()];
                        if (nextCh >= 0x0900 && nextCh <= 0x0963) boundaryOk = false;
                    }
                    if (boundaryOk) {
                        result += entry.second;
                        i += term.size();
                        matched = true;
                        break;
                    }
                }
            }
            if (!matched) {
                wchar_t ch = sourceText[i++];
                // Convert digits across ALL 7 Indic script blocks to standard ASCII 0-9
                if (ch >= 0x0966 && ch <= 0x096F) ch = L'0' + (ch - 0x0966);      // Devanagari
                else if (ch >= 0x09E6 && ch <= 0x09EF) ch = L'0' + (ch - 0x09E6); // Bengali
                else if (ch >= 0x0A66 && ch <= 0x0A6F) ch = L'0' + (ch - 0x0A66); // Gurmukhi
                else if (ch >= 0x0AE6 && ch <= 0x0AEF) ch = L'0' + (ch - 0x0AE6); // Gujarati
                else if (ch >= 0x0BE6 && ch <= 0x0BEF) ch = L'0' + (ch - 0x0BE6); // Tamil
                else if (ch >= 0x0C66 && ch <= 0x0C6F) ch = L'0' + (ch - 0x0C66); // Telugu
                else if (ch >= 0x0CE6 && ch <= 0x0CEF) ch = L'0' + (ch - 0x0CE6); // Kannada
                result.push_back(ch);
            }
        }
        return result;
    }

    // Translates Markdown/text to formal legal English with cross-page sliding context and automatic chunking for long pages
    bool TranslationEngine::TranslateToEnglish(
        const std::wstring& sourceText,
        SupportedLanguage sourceLang,
        std::wstring& outEnglishText,
        LogCallback logger,
        const std::wstring& previousPageContext
    ) {
        if (sourceText.empty()) {
            outEnglishText.clear();
            return true;
        }

        std::string srcLangName = (sourceLang == SupportedLanguage::AutoDetect)
            ? "Indian language (Hindi / Marathi / Punjabi / Gujarati / Bangla / Tamil / Telugu / Kannada)"
            : WideToUtf8(LanguageToString(sourceLang));

        std::string systemPrompt =
            "You are an expert official translator for the High Court of Judicature. "
            "Translate the following " + srcLangName + " document text into formal, accurate English legal and official terminology.\n"
            "STRICT STRUCTURE & FORMATTING RULES:\n"
            "1. Preserve every Markdown heading (`# `, `## `, `### `), inline `**bold**` label, and exact paragraph/clause numbering (`1.`, `1-`, `(a)`).\n"
            "2. Preserve all Markdown pipe tables (`| Col 1 | Col 2 |` + `|---|---|`) with the EXACT same row and column count, keeping blank cells as `|   |`.\n"
            "3. Preserve all dates, reference/case numbers, amounts, seals (`[Stamp: ...]`), and right-aligned signature lines (`Sd/-`, `DEPONENT`, `Advocate`). Shorten long dotted leader lines to `...`.\n"
            "4. Enclose ONLY the final translated Markdown document inside a single ```markdown ... ``` block without commentary.";

        // Append cross-page sliding context for consistent legal party terminology & multi-page table continuity
        if (!previousPageContext.empty()) {
            std::string prevUtf8 = WideToUtf8(previousPageContext);
            if (prevUtf8.size() > 500) {
                size_t cut = prevUtf8.size() - 500;
                while (cut < prevUtf8.size() && (static_cast<unsigned char>(prevUtf8[cut]) & 0xC0) == 0x80) ++cut;
                prevUtf8 = prevUtf8.substr(cut);
            }
            systemPrompt += "\n\nREAD-ONLY PREVIOUS PAGE CONTEXT (Keep party names and table terminology 100% consistent; do NOT translate or repeat this context):\n" + prevUtf8;
        }

        // Split long pages (> 2200 wide chars) along paragraph boundaries so output NEVER hits the 2048-token truncation ceiling!
        std::vector<std::wstring> chunks;
        if (sourceText.size() <= 2200) {
            chunks.push_back(sourceText);
        } else {
            std::wstringstream ss(sourceText);
            std::wstring line;
            std::wstring curChunk;
            while (std::getline(ss, line)) {
                if (!curChunk.empty() && curChunk.size() + line.size() + 1 > 2000 && (line.empty() || line[0] != L'|')) {
                    chunks.push_back(curChunk);
                    curChunk.clear();
                }
                if (!curChunk.empty()) curChunk += L"\n";
                curChunk += line;
            }
            if (!curChunk.empty()) chunks.push_back(curChunk);
        }

        if (logger) {
            logger(L"[Translation] Translating to formal legal English (" + std::to_wstring(chunks.size()) + L" chunk(s))...");
        }

        std::wstringstream mergedOut;
        bool allAiSucceeded = true;
        for (size_t ci = 0; ci < chunks.size(); ++ci) {
            std::string utf8Response;
            bool ok = CallAiApi(systemPrompt, WideToUtf8(chunks[ci]), utf8Response, logger);
            if (ok && !utf8Response.empty()) {
                if (ci > 0) mergedOut << L"\n\n";
                mergedOut << Utf8ToWide(utf8Response);
            } else {
                allAiSucceeded = false;
                break;
            }
        }

        if (allAiSucceeded) {
            outEnglishText = mergedOut.str();
            if (logger) logger(L"[Translation] Legal English translation generated via local AI model.");
            return true;
        }

        // Reliable offline glossary fallback (clearly logged so caller knows AI was offline)
        if (logger) logger(L"[Translation] AI Engine offline or timed out. Applying High Court legal glossary fallback...");
        outEnglishText = ApplyLegalGlossaryFallback(sourceText);
        return true;
    }

    // Translates a batch of plain-text DOCX paragraphs in a single LLM request (zero raw Markdown markers!)
    bool TranslationEngine::TranslatePlainTextBatch(
        const std::vector<std::wstring>& paragraphs,
        SupportedLanguage sourceLang,
        std::vector<std::wstring>& outTranslated,
        LogCallback logger
    ) {
        outTranslated.clear();
        if (paragraphs.empty()) return true;
        outTranslated.resize(paragraphs.size());

        std::string srcLangName = (sourceLang == SupportedLanguage::AutoDetect)
            ? "Indian language"
            : WideToUtf8(LanguageToString(sourceLang));

        // Strict plain-text batch protocol: zero Markdown asterisks/hashes so XML <w:t> stays clean!
        const std::string systemPrompt =
            "You are an official High Court legal translator translating " + srcLangName + " text into formal legal English.\n"
            "INPUT FORMAT: Numbered lines starting with `[1] `, `[2] `, etc.\n"
            "OUTPUT RULES (CRITICAL):\n"
            "1. Output EXACTLY the same numbered lines `[1] ...`, `[2] ...` in the same order.\n"
            "2. Output PLAIN TEXT ONLY — do NOT add Markdown (`**`, `#`, `*`, `|`, or code fences).\n"
            "3. Preserve dates, case numbers, rupee amounts, and legal abbreviations cleanly. No commentary.";

        // Assemble numbered batch payload
        std::ostringstream userSs;
        for (size_t i = 0; i < paragraphs.size(); ++i) {
            // Replace embedded newlines inside a single paragraph with spaces so 1 line = 1 paragraph
            std::wstring cleanP = paragraphs[i];
            for (wchar_t& ch : cleanP) {
                if (ch == L'\r' || ch == L'\n') ch = L' ';
            }
            userSs << "[" << (i + 1) << "] " << WideToUtf8(cleanP) << "\n";
        }

        std::string rawResp;
        if (CallAiApi(systemPrompt, userSs.str(), rawResp, logger) && !rawResp.empty()) {
            // Parse numbered lines `[k] translated text` back into outTranslated[k - 1]
            std::istringstream iss(rawResp);
            std::string line;
            size_t parsedCount = 0;
            while (std::getline(iss, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                size_t lb = line.find('[');
                size_t rb = (lb != std::string::npos) ? line.find(']', lb + 1) : std::string::npos;
                if (lb == 0 && rb != std::string::npos && rb > 1) {
                    try {
                        size_t idx = std::stoul(line.substr(1, rb - 1));
                        if (idx >= 1 && idx <= paragraphs.size()) {
                            size_t txtStart = rb + 1;
                            if (txtStart < line.size() && line[txtStart] == ' ') txtStart++;
                            std::wstring tr = Utf8ToWide(line.substr(txtStart));
                            if (!tr.empty()) {
                                outTranslated[idx - 1] = tr;
                                parsedCount++;
                            }
                        }
                    } catch (...) {}
                }
            }
            // Accept batch if at least 70% of paragraphs parsed cleanly; fill any missed slots via glossary fallback
            if (parsedCount * 10 >= paragraphs.size() * 7) {
                for (size_t i = 0; i < paragraphs.size(); ++i) {
                    if (outTranslated[i].empty()) outTranslated[i] = ApplyLegalGlossaryFallback(paragraphs[i]);
                }
                return true;
            }
        }

        // Offline fallback per paragraph
        for (size_t i = 0; i < paragraphs.size(); ++i) {
            outTranslated[i] = ApplyLegalGlossaryFallback(paragraphs[i]);
        }
        return false;
    }

    // Translates page text to English while propagating cross-page sliding context AND preserving spatial layout geometry!
    bool TranslationEngine::TranslatePageElements(
        PageContent& page,
        SupportedLanguage sourceLang,
        LogCallback logger
    ) {
        std::wstring fullTrans;
        // Pass cross-page sliding context into translation for consistent party & table terminology across pages!
        if (!TranslateToEnglish(page.fullExtractedText, sourceLang, fullTrans, logger, page.previousPageContext)) {
            return false;
        }
        page.translatedText = fullTrans;

        // Parse translated Markdown into structured elements AND transplant Stage-1 spatial geometry from page.elements!
        PageContent parsedTrans;
        OcrModelManager::ParseFormattedMarkdownToElements(fullTrans, parsedTrans);

        // Copy exact detected table column twips from original source tables onto translated tables
        std::vector<std::vector<int>> sourceTableGrids;
        for (const auto& srcElem : page.elements) {
            if (srcElem.isTable && !srcElem.table.gridColsTwips.empty()) {
                sourceTableGrids.push_back(srcElem.table.gridColsTwips);
            }
        }
        size_t tIdx = 0;
        for (auto& dstElem : parsedTrans.elements) {
            if (dstElem.isTable && tIdx < sourceTableGrids.size()) {
                size_t maxCols = 0;
                for (const auto& r : dstElem.table.rows) {
                    if (r.cells.size() > maxCols) maxCols = r.cells.size();
                }
                if (sourceTableGrids[tIdx].size() == maxCols) {
                    dstElem.table.gridColsTwips = sourceTableGrids[tIdx];
                }
                tIdx++;
            }
        }

        // Preserve left indentation and split tab-stop anchors when translated element count aligns with source elements
        if (parsedTrans.elements.size() == page.elements.size()) {
            for (size_t i = 0; i < page.elements.size(); ++i) {
                if (!page.elements[i].isTable && !parsedTrans.elements[i].isTable) {
                    parsedTrans.elements[i].text.leftIndentPt = page.elements[i].text.leftIndentPt;
                    parsedTrans.elements[i].text.splitPosPt = page.elements[i].text.splitPosPt;
                }
            }
        }

        // Store geometry-enriched translated elements directly on PageContent for DocxBuilder
        page.translatedElements = std::move(parsedTrans.elements);
        return true;
    }

    // Translates an existing .docx file directly by unpacking XML, batch-translating text nodes, and repacking
    bool TranslationEngine::TranslateWordDocument(
        const std::wstring& inputDocxPath,
        const std::wstring& outputDocxPath,
        SupportedLanguage sourceLang,
        ProgressCallback progress,
        LogCallback logger
    ) {
        if (logger) logger(L"Starting Word document translation: " + inputDocxPath);
        DocxBuilder builder;
        return builder.TranslateDocxFile(inputDocxPath, outputDocxPath, *this, sourceLang, progress, logger);
    }

} // namespace PdfOcrStudio
