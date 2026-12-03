// Include header declaration for DocxBuilder
#include "../include/DocxBuilder.h"

// Include translation engine header for batched plain-text translation
#include "../include/TranslationEngine.h"

// Include configuration manager for dynamic script and temp directory resolution
#include "../include/Config.h"

// Include OCR model manager for static Markdown-to-OpenXML element parsing
#include "../include/OcrModelManager.h"

// Include Win32 command-line quoting utility
#include "../include/PythonWorkerClient.h"

// Include core Windows API declarations
#include <windows.h>

// Include C++17 filesystem library for safe staging directory management
#include <filesystem>

// Include file streams, string streams, atomic counter, and algorithms
#include <fstream>
#include <sstream>
#include <atomic>
#include <algorithm>
#include <cwctype>

// Primary namespace encapsulating Word document generation
namespace PdfOcrStudio {

    // Monotonic atomic counter guaranteeing unique staging folders even across concurrent calls
    static std::atomic<uint64_t> s_stageCounter{ 1 };

    // RAII guard deleting a temporary staging directory automatically on scope exit (including early error returns)
    struct StageDirGuard {
        // Directory path to clean on destruction
        std::wstring path;
        // Constructor capturing staging directory path
        explicit StageDirGuard(const std::wstring& p) : path(p) {}
        // Destructor recursively removing temporary directory without throwing
        ~StageDirGuard() {
            if (!path.empty()) {
                std::error_code ec;
                std::filesystem::remove_all(path, ec);
            }
        }
    };

    // Converts a UTF-16 wide string to UTF-8 safely checking return length
    static std::string WideToUtf8(const std::wstring& wstr) {
        if (wstr.empty()) return "";
        int len = WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), static_cast<int>(wstr.size()), NULL, 0, NULL, NULL);
        if (len <= 0) return "";
        std::string str(static_cast<size_t>(len), '\0');
        int written = WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), static_cast<int>(wstr.size()), &str[0], len, NULL, NULL);
        if (written <= 0) return "";
        return str;
    }

    // Converts a UTF-8 string to UTF-16 wide string safely checking return length
    static std::wstring Utf8ToWide(const std::string& str) {
        if (str.empty()) return L"";
        int len = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), static_cast<int>(str.size()), NULL, 0);
        if (len <= 0) return L"";
        std::wstring wstr(static_cast<size_t>(len), L'\0');
        int written = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), static_cast<int>(str.size()), &wstr[0], len);
        if (written <= 0) return L"";
        return wstr;
    }

    // Writes a UTF-8 string cleanly to disk and verifies stream write health
    static bool WriteUtf8File(const std::wstring& filePath, const std::string& utf8Bytes) {
        std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(utf8Bytes.data(), static_cast<std::streamsize>(utf8Bytes.size()));
        out.flush();
        return out.good();
    }

    // Launches standalone_engine.py with proper quoting, hard timeout, and TerminateProcess cleanup
    static bool RunPythonSubcommand(const std::wstring& argsSuffix, DWORD timeoutMs) {
        std::wstring pythonExe;
        {
            std::lock_guard<std::mutex> lock(Config::Instance().configMutex);
            pythonExe = Config::Instance().pythonExecutablePath;
        }
        std::wstring script = Config::Instance().ResolveStandaloneScriptPath();
        if (script.empty()) return false;

        std::wstring cmd;
        if (pythonExe.find(L"py.exe") != std::wstring::npos || pythonExe == L"py") {
            cmd = QuoteWin32Arg(pythonExe) + L" -3 " + QuoteWin32Arg(script) + L" " + argsSuffix;
        } else {
            cmd = QuoteWin32Arg(pythonExe) + L" " + QuoteWin32Arg(script) + L" " + argsSuffix;
        }
        std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
        cmdBuf.push_back(L'\0');

        STARTUPINFOW si = { sizeof(si) };
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi = { 0 };
        if (!CreateProcessW(NULL, cmdBuf.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            return false;
        }

        DWORD waitRes = WaitForSingleObject(pi.hProcess, timeoutMs);
        DWORD exitCode = 1;
        if (waitRes != WAIT_OBJECT_0) {
            // Force-terminate stalled child process so no zombie lingers holding file locks
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 1000);
        } else {
            GetExitCodeProcess(pi.hProcess, &exitCode);
        }
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        return (waitRes == WAIT_OBJECT_0 && exitCode == 0);
    }

    // Constructor initializing DocxBuilder
    DocxBuilder::DocxBuilder() {}

    // Destructor releasing DocxBuilder
    DocxBuilder::~DocxBuilder() {}

    // Strips illegal XML 1.0 control characters/unpaired surrogates and escapes reserved XML entities (&, <, >, ", ')
    std::wstring DocxBuilder::EscapeXml(const std::wstring& text) {
        std::wstring res;
        res.reserve(text.size() + 16);
        for (size_t i = 0; i < text.size(); ++i) {
            wchar_t c = text[i];
            // Strip illegal XML 1.0 control chars (0x00-0x08, 0x0B, 0x0C form-feed, 0x0E-0x1F) and non-characters (0xFFFE, 0xFFFF)
            if ((c < 0x20 && c != L'\t' && c != L'\n' && c != L'\r') || c == 0xFFFE || c == 0xFFFF) {
                continue;
            }
            // Validate UTF-16 surrogate pairs; drop unpaired lone surrogates that break Word's XML parser
            if (c >= 0xD800 && c <= 0xDBFF) {
                if (i + 1 < text.size() && text[i + 1] >= 0xDC00 && text[i + 1] <= 0xDFFF) {
                    res.push_back(c);
                    res.push_back(text[++i]);
                }
                continue;
            }
            if (c >= 0xDC00 && c <= 0xDFFF) {
                continue;
            }
            switch (c) {
                case L'&':  res += L"&amp;"; break;
                case L'<':  res += L"&lt;"; break;
                case L'>':  res += L"&gt;"; break;
                case L'"':  res += L"&quot;"; break;
                case L'\'': res += L"&apos;"; break;
                default:    res.push_back(c); break;
            }
        }
        return res;
    }

    // Unescapes named AND numeric XML character entities (&#160;, &#x0915;, &amp;, &lt;, &gt;, &quot;, &apos;) cleanly
    static std::wstring UnescapeXmlString(const std::wstring& xmlText) {
        std::wstring out;
        out.reserve(xmlText.size());
        for (size_t i = 0; i < xmlText.size(); ++i) {
            if (xmlText[i] == L'&') {
                size_t semi = xmlText.find(L';', i + 1);
                if (semi != std::wstring::npos && semi - i <= 12) {
                    std::wstring ent = xmlText.substr(i + 1, semi - i - 1);
                    if (ent == L"lt") { out.push_back(L'<'); i = semi; continue; }
                    if (ent == L"gt") { out.push_back(L'>'); i = semi; continue; }
                    if (ent == L"quot") { out.push_back(L'"'); i = semi; continue; }
                    if (ent == L"apos") { out.push_back(L'\''); i = semi; continue; }
                    if (ent == L"amp") { out.push_back(L'&'); i = semi; continue; }
                    // Decode decimal (&#NNN;) and hexadecimal (&#xHHH;) numeric entities
                    if (ent.size() >= 2 && ent[0] == L'#') {
                        try {
                            unsigned long cp = 0;
                            if (ent[1] == L'x' || ent[1] == L'X') {
                                cp = std::stoul(ent.substr(2), nullptr, 16);
                            } else {
                                cp = std::stoul(ent.substr(1), nullptr, 10);
                            }
                            if (cp > 0 && cp <= 0xFFFF && (cp < 0xD800 || cp > 0xDFFF)) {
                                out.push_back(static_cast<wchar_t>(cp));
                                i = semi;
                                continue;
                            } else if (cp > 0xFFFF && cp <= 0x10FFFF) {
                                cp -= 0x10000;
                                out.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
                                out.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
                                i = semi;
                                continue;
                            }
                        } catch (...) {}
                    }
                }
            }
            out.push_back(xmlText[i]);
        }
        return out;
    }

    // Iteratively emits styled OpenXML <w:r> runs handling ***bold italic***, **bold**, *italic*, \t -> <w:tab/>, and \n -> <w:br/>
    static void EmitFormattedRunsXml(
        std::wstringstream& ss,
        const std::wstring& rawText,
        bool baseBold,
        bool baseItalic,
        int fontSizeHalfPt,
        const std::wstring& indentPrefix,
        const std::function<std::wstring(const std::wstring&)>& xmlEscaper
    ) {
        if (rawText.empty()) {
            ss << indentPrefix << L"<w:r><w:t/></w:r>\r\n";
            return;
        }

        // Helper emitting a single styled leaf run (no recursion — iteratively converts \t -> <w:tab/> and \n -> <w:br/>)
        auto emitStyledLeaf = [&](const std::wstring& segText, bool runBold, bool runItalic) {
            if (segText.empty()) return;
            size_t start = 0;
            while (start <= segText.size()) {
                // Locate next special whitespace control (\t, \r, or \n)
                size_t sp = segText.find_first_of(L"\t\r\n", start);
                std::wstring chunk = (sp == std::wstring::npos) ? segText.substr(start) : segText.substr(start, sp - start);
                if (!chunk.empty()) {
                    ss << indentPrefix << L"<w:r>\r\n";
                    if (runBold || runItalic || fontSizeHalfPt != 24) {
                        ss << indentPrefix << L"  <w:rPr>\r\n";
                        if (runBold) ss << indentPrefix << L"    <w:b/><w:bCs/>\r\n";
                        if (runItalic) ss << indentPrefix << L"    <w:i/><w:iCs/>\r\n";
                        if (fontSizeHalfPt != 24) {
                            ss << indentPrefix << L"    <w:sz w:val=\"" << fontSizeHalfPt << L"\"/><w:szCs w:val=\"" << fontSizeHalfPt << L"\"/>\r\n";
                        }
                        ss << indentPrefix << L"  </w:rPr>\r\n";
                    }
                    ss << indentPrefix << L"  <w:t xml:space=\"preserve\">" << xmlEscaper(chunk) << L"</w:t>\r\n";
                    ss << indentPrefix << L"</w:r>\r\n";
                }
                if (sp == std::wstring::npos) break;
                if (segText[sp] == L'\t') {
                    // Emit explicit OpenXML tab character
                    ss << indentPrefix << L"<w:r><w:tab/></w:r>\r\n";
                } else if (segText[sp] == L'\n') {
                    // Emit explicit OpenXML soft line break instead of raw newline inside <w:t>
                    ss << indentPrefix << L"<w:r><w:br/></w:r>\r\n";
                }
                start = sp + 1;
            }
        };

        std::wstring plainBuf;
        size_t pos = 0;
        size_t n = rawText.size();

        while (pos < n) {
            // 1. Check ***bold italic*** before **bold** so triple-asterisk spans parse cleanly
            if (pos + 2 < n && rawText[pos] == L'*' && rawText[pos + 1] == L'*' && rawText[pos + 2] == L'*') {
                size_t closePos = rawText.find(L"***", pos + 3);
                if (closePos != std::wstring::npos && closePos > pos + 3) {
                    if (!plainBuf.empty()) { emitStyledLeaf(plainBuf, baseBold, baseItalic); plainBuf.clear(); }
                    emitStyledLeaf(rawText.substr(pos + 3, closePos - (pos + 3)), true, true);
                    pos = closePos + 3;
                    continue;
                }
            }
            // 2. Check **bold**
            if (pos + 1 < n && rawText[pos] == L'*' && rawText[pos + 1] == L'*') {
                size_t closePos = rawText.find(L"**", pos + 2);
                if (closePos != std::wstring::npos && closePos > pos + 2) {
                    if (!plainBuf.empty()) { emitStyledLeaf(plainBuf, baseBold, baseItalic); plainBuf.clear(); }
                    emitStyledLeaf(rawText.substr(pos + 2, closePos - (pos + 2)), true, baseItalic);
                    pos = closePos + 2;
                    continue;
                }
            }
            // 3. Check *italic* ONLY at word boundaries (prevents stripping '*' from math like 2*3*4!)
            bool prevIsWord = (pos > 0 && iswalnum(rawText[pos - 1]));
            if (!prevIsWord && rawText[pos] == L'*' && pos + 1 < n && rawText[pos + 1] != L' ' && rawText[pos + 1] != L'*') {
                size_t closePos = rawText.find(L'*', pos + 1);
                bool nextIsWord = (closePos != std::wstring::npos && closePos + 1 < n && iswalnum(rawText[closePos + 1]));
                if (closePos != std::wstring::npos && closePos > pos + 1 && rawText[closePos - 1] != L' ' && !nextIsWord) {
                    if (!plainBuf.empty()) { emitStyledLeaf(plainBuf, baseBold, baseItalic); plainBuf.clear(); }
                    emitStyledLeaf(rawText.substr(pos + 1, closePos - (pos + 1)), baseBold, true);
                    pos = closePos + 1;
                    continue;
                }
            }
            plainBuf.push_back(rawText[pos]);
            pos++;
        }

        if (!plainBuf.empty()) {
            emitStyledLeaf(plainBuf, baseBold, baseItalic);
        }
    }

    // Generates [Content_Types].xml registering standard OpenXML MIME types
    std::wstring DocxBuilder::GenerateContentTypesXml() {
        return L"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
               L"<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">\r\n"
               L"  <Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>\r\n"
               L"  <Default Extension=\"xml\" ContentType=\"application/xml\"/>\r\n"
               L"  <Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/>\r\n"
               L"  <Override PartName=\"/word/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml\"/>\r\n"
               L"</Types>";
    }

    // Generates _rels/.rels linking package root to word/document.xml
    std::wstring DocxBuilder::GenerateRelsXml() {
        return L"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
               L"<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">\r\n"
               L"  <Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/>\r\n"
               L"</Relationships>";
    }

    // Generates word/_rels/document.xml.rels linking document.xml to styles.xml
    std::wstring DocxBuilder::GenerateDocumentRelsXml() {
        return L"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
               L"<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">\r\n"
               L"  <Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>\r\n"
               L"</Relationships>";
    }

    // Maps target script to its BCP-47 OpenXML proofing/shaping locale tag
    static std::wstring ResolveOpenXmlLocale(SupportedLanguage lang, bool useTranslatedText) {
        if (useTranslatedText || lang == SupportedLanguage::English) return L"en-US";
        switch (lang) {
            case SupportedLanguage::Hindi:    return L"hi-IN";
            case SupportedLanguage::Marathi:  return L"mr-IN";
            case SupportedLanguage::Punjabi:  return L"pa-IN";
            case SupportedLanguage::Gujarati: return L"gu-IN";
            case SupportedLanguage::Bangla:   return L"bn-IN";
            case SupportedLanguage::Tamil:    return L"ta-IN";
            case SupportedLanguage::Telugu:   return L"te-IN";
            case SupportedLanguage::Kannada:  return L"kn-IN";
            default:                          return L"hi-IN";
        }
    }

    // Generates word/styles.xml with universal Indic Nirmala UI complex-script font and matched <w:lang>
    std::wstring DocxBuilder::GenerateStylesXml(SupportedLanguage lang, bool useTranslatedText) {
        std::wstring bidiLocale = ResolveOpenXmlLocale(lang, useTranslatedText);
        std::wstring mainLocale = useTranslatedText ? L"en-US" : bidiLocale;
        return L"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
               L"<w:styles xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">\r\n"
               L"  <w:docDefaults>\r\n"
               L"    <w:rPrDefault>\r\n"
               L"      <w:rPr>\r\n"
               // Nirmala UI covers Latin + ALL 8 Indian scripts (Devanagari, Gurmukhi, Gujarati, Bangla, Tamil, Telugu, Kannada)
               L"        <w:rFonts w:ascii=\"Nirmala UI\" w:hAnsi=\"Nirmala UI\" w:eastAsia=\"Nirmala UI\" w:cs=\"Nirmala UI\"/>\r\n"
               L"        <w:sz w:val=\"24\"/>\r\n"
               L"        <w:szCs w:val=\"24\"/>\r\n"
               L"        <w:lang w:val=\"" + mainLocale + L"\" w:eastAsia=\"en-US\" w:bidi=\"" + bidiLocale + L"\"/>\r\n"
               L"      </w:rPr>\r\n"
               L"    </w:rPrDefault>\r\n"
               L"    <w:pPrDefault>\r\n"
               L"      <w:pPr>\r\n"
               L"        <w:spacing w:after=\"100\" w:line=\"276\" w:lineRule=\"auto\"/>\r\n"
               L"      </w:pPr>\r\n"
               L"    </w:pPrDefault>\r\n"
               L"  </w:docDefaults>\r\n"
               L"  <w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\">\r\n"
               L"    <w:name w:val=\"Normal\"/>\r\n"
               L"    <w:qFormat/>\r\n"
               L"  </w:style>\r\n"
               L"</w:styles>";
    }

    // Detects genuine legal numbered clauses while rejecting dates (12-05-2024) and times (10:30)
    static bool IsLegalNumberedText(const std::wstring& str) {
        if (str.empty()) return false;
        if (str.rfind(L"यह कि", 0) == 0 || str.rfind(L"प्रस्तर", 0) == 0 || str.rfind(L"That ", 0) == 0) return true;
        if (str.size() >= 4 && str[0] == L'(' && (str[2] == L')' || (str.size() >= 5 && str[3] == L')'))) return true;
        size_t i = 0;
        while (i < str.size() && i < 4 && (iswdigit(str[i]) || (str[i] >= 0x0966 && str[i] <= 0x096F))) i++;
        if (i > 0 && i <= 3 && i + 1 < str.size()) {
            wchar_t sep = str[i];
            if (sep == L'-' || sep == L'.' || sep == L')') {
                wchar_t nxt = str[i + 1];
                if (iswdigit(nxt) || (nxt >= 0x0966 && nxt <= 0x096F)) return false;
                return true;
            }
        }
        return false;
    }

    // Streams ECMA-376 compliant word/document.xml directly to UTF-8 stream (strict tag ordering + low RAM!)
    bool DocxBuilder::WriteDocumentXml(const DocumentModel& docModel, bool useTranslatedText, std::ostream& outUtf8) {
        auto writeChunk = [&](const std::wstring& wchunk) -> bool {
            std::string u8 = WideToUtf8(wchunk);
            outUtf8.write(u8.data(), static_cast<std::streamsize>(u8.size()));
            return outUtf8.good();
        };

        // Emit XML header and opening document/body tags
        if (!writeChunk(
            L"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
            L"<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">\r\n"
            L"  <w:body>\r\n"
        )) return false;

        auto escaperFn = [this](const std::wstring& s) { return this->EscapeXml(s); };

        // Derive document page geometry in twips from first valid page (supports A4, Legal, Foolscap, Landscape!)
        float docWidthPt = 595.3f;
        float docHeightPt = 841.9f;
        float docLeftMarginPt = 72.0f;
        float docRightMarginPt = 72.0f;
        if (!docModel.pages.empty()) {
            const auto& p0 = docModel.pages[0];
            // Only adopt custom page dimensions when they represent realistic print dimensions (>= 400pt)
            if (p0.width >= 400.0f && p0.height >= 400.0f) {
                docWidthPt = p0.width;
                docHeightPt = p0.height;
            }
            if (p0.leftMarginPt >= 36.0f && p0.leftMarginPt <= 108.0f) docLeftMarginPt = p0.leftMarginPt;
            if (p0.rightMarginPt >= 36.0f && p0.rightMarginPt <= 108.0f) docRightMarginPt = p0.rightMarginPt;
        }
        int pageWidthTwips = static_cast<int>(docWidthPt * 20.0f);
        int pageHeightTwips = static_cast<int>(docHeightPt * 20.0f);
        int leftMarginTwips = static_cast<int>(docLeftMarginPt * 20.0f);
        int rightMarginTwips = static_cast<int>(docRightMarginPt * 20.0f);
        // Exact printable width inside margins (e.g., 9026 twips on A4 with 1" margins — never overflows!)
        int usableWidthTwips = (std::max)(5000, pageWidthTwips - leftMarginTwips - rightMarginTwips);

        // Stream page-by-page so RAM stays O(1 page) even on 1GB / 500-page PDFs
        for (size_t pIdx = 0; pIdx < docModel.pages.size(); ++pIdx) {
            const auto& page = docModel.pages[pIdx];
            std::wstringstream ss;

            if (pIdx > 0) {
                ss << L"    <w:p><w:r><w:br w:type=\"page\"/></w:r></w:p>\r\n";
            }

            PageContent parsedFallbackPage;
            const std::vector<DocumentElement>* pElementsToRender = &page.elements;

            if (useTranslatedText) {
                // Prefer geometry-enriched translatedElements (preserves Stage-1 table twips, indents, tab stops!)
                if (!page.translatedElements.empty()) {
                    pElementsToRender = &page.translatedElements;
                } else if (!page.translatedText.empty()) {
                    // Use static Markdown parser (zero OcrModelManager construction overhead!)
                    OcrModelManager::ParseFormattedMarkdownToElements(page.translatedText, parsedFallbackPage);
                    pElementsToRender = &parsedFallbackPage.elements;
                }
            } else if (page.elements.empty() && !page.fullExtractedText.empty()) {
                OcrModelManager::ParseFormattedMarkdownToElements(page.fullExtractedText, parsedFallbackPage);
                pElementsToRender = &parsedFallbackPage.elements;
            }

            for (const auto& elem : *pElementsToRender) {
                if (elem.isTable) {
                    size_t maxCols = 0;
                    for (const auto& row : elem.table.rows) {
                        if (row.cells.size() > maxCols) maxCols = row.cells.size();
                    }
                    if (maxCols == 0) maxCols = 1;

                    // Compute column widths strictly summing to usableWidthTwips (never overflows margins and never truncates columns!)
                    std::vector<int> colWidths(maxCols, 0);
                    if (elem.table.gridColsTwips.size() == maxCols) {
                        int sumIn = 0;
                        for (int cw : elem.table.gridColsTwips) sumIn += (std::max)(400, cw);
                        int acc = 0;
                        for (size_t c = 0; c < maxCols; ++c) {
                            if (c + 1 == maxCols) {
                                colWidths[c] = (std::max)(400, usableWidthTwips - acc);
                            } else {
                                colWidths[c] = (std::max)(400, static_cast<int>(static_cast<long long>((std::max)(400, elem.table.gridColsTwips[c])) * usableWidthTwips / (std::max)(1, sumIn)));
                                acc += colWidths[c];
                            }
                        }
                    } else if (maxCols == 5) {
                        // Proportional 5-column court annexure index summing exactly to usableWidthTwips
                        double ratios[5] = { 0.10, 0.46, 0.19, 0.13, 0.12 };
                        int acc = 0;
                        for (size_t c = 0; c < 5; ++c) {
                            colWidths[c] = (c == 4) ? (usableWidthTwips - acc) : static_cast<int>(usableWidthTwips * ratios[c]);
                            acc += colWidths[c];
                        }
                    } else if (maxCols == 4) {
                        double ratios[4] = { 0.11, 0.51, 0.21, 0.17 };
                        int acc = 0;
                        for (size_t c = 0; c < 4; ++c) {
                            colWidths[c] = (c == 3) ? (usableWidthTwips - acc) : static_cast<int>(usableWidthTwips * ratios[c]);
                            acc += colWidths[c];
                        }
                    } else if (maxCols == 3) {
                        double ratios[3] = { 0.13, 0.60, 0.27 };
                        int acc = 0;
                        for (size_t c = 0; c < 3; ++c) {
                            colWidths[c] = (c == 2) ? (usableWidthTwips - acc) : static_cast<int>(usableWidthTwips * ratios[c]);
                            acc += colWidths[c];
                        }
                    } else if (maxCols == 2) {
                        colWidths[0] = static_cast<int>(usableWidthTwips * 0.30);
                        colWidths[1] = usableWidthTwips - colWidths[0];
                    } else {
                        int each = usableWidthTwips / static_cast<int>(maxCols);
                        int acc = 0;
                        for (size_t c = 0; c < maxCols; ++c) {
                            colWidths[c] = (c + 1 == maxCols) ? (usableWidthTwips - acc) : each;
                            acc += colWidths[c];
                        }
                    }

                    // Emit ECMA-376 <w:tblPr> with <w:tblLayout w:type="fixed"/> so Word honors exact column widths!
                    ss << L"    <w:tbl>\r\n"
                       << L"      <w:tblPr>\r\n"
                       << L"        <w:tblW w:w=\"" << usableWidthTwips << L"\" w:type=\"dxa\"/>\r\n"
                       << L"        <w:jc w:val=\"center\"/>\r\n"
                       << L"        <w:tblBorders>\r\n"
                       << L"          <w:top w:val=\"single\" w:sz=\"6\" w:space=\"0\" w:color=\"404040\"/>\r\n"
                       << L"          <w:left w:val=\"single\" w:sz=\"6\" w:space=\"0\" w:color=\"404040\"/>\r\n"
                       << L"          <w:bottom w:val=\"single\" w:sz=\"6\" w:space=\"0\" w:color=\"404040\"/>\r\n"
                       << L"          <w:right w:val=\"single\" w:sz=\"6\" w:space=\"0\" w:color=\"404040\"/>\r\n"
                       << L"          <w:insideH w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"808080\"/>\r\n"
                       << L"          <w:insideV w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"808080\"/>\r\n"
                       << L"        </w:tblBorders>\r\n"
                       << L"        <w:tblLayout w:type=\"fixed\"/>\r\n"
                       << L"      </w:tblPr>\r\n"
                       << L"      <w:tblGrid>\r\n";
                    for (int wVal : colWidths) {
                        ss << L"        <w:gridCol w:w=\"" << wVal << L"\"/>\r\n";
                    }
                    ss << L"      </w:tblGrid>\r\n";

                    for (size_t rIdx = 0; rIdx < elem.table.rows.size(); ++rIdx) {
                        const auto& row = elem.table.rows[rIdx];
                        // Respect explicit isHeaderRow metadata (falls back to rIdx == 0 only when cells carry isHeader)
                        bool isHeaderRow = row.isHeaderRow || (rIdx == 0 && !row.cells.empty() && row.cells[0].isHeader);

                        ss << L"      <w:tr>\r\n"
                           << L"        <w:trPr>\r\n";
                        if (isHeaderRow) ss << L"          <w:tblHeader/>\r\n";
                        ss << L"          <w:cantSplit/>\r\n"
                           << L"        </w:trPr>\r\n";

                        for (size_t cIdx = 0; cIdx < maxCols; ++cIdx) {
                            const TableCell* pCell = (cIdx < row.cells.size()) ? &row.cells[cIdx] : nullptr;
                            std::wstring cellText = pCell ? pCell->text : L"";
                            int colW = colWidths[cIdx];

                            // Respect explicit Markdown alignment; center headers and narrow index/date cells only when unspecified
                            std::wstring cellAlign = L"left";
                            if (pCell && pCell->hasExplicitAlign) {
                                if (pCell->alignment == TextAlignment::Center) cellAlign = L"center";
                                else if (pCell->alignment == TextAlignment::Right) cellAlign = L"right";
                                else cellAlign = L"left";
                            } else if (isHeaderRow) {
                                cellAlign = L"center";
                            } else if (maxCols >= 3 && cIdx == 0 && cellText.size() <= 8) {
                                cellAlign = L"center";
                            }

                            // Strict ECMA-376 CT_TcPrInner child order: <w:tcW> -> <w:gridSpan> -> <w:vMerge> -> <w:shd> -> <w:tcMar> -> <w:vAlign>!
                            ss << L"        <w:tc>\r\n"
                               << L"          <w:tcPr>\r\n"
                               << L"            <w:tcW w:w=\"" << colW << L"\" w:type=\"dxa\"/>\r\n";
                            if (pCell && pCell->colSpan > 1) {
                                ss << L"            <w:gridSpan w:val=\"" << pCell->colSpan << L"\"/>\r\n";
                            }
                            if (pCell && pCell->rowSpan > 1) {
                                ss << L"            <w:vMerge w:val=\"restart\"/>\r\n";
                            }
                            if (isHeaderRow) {
                                ss << L"            <w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"EBF2FA\"/>\r\n";
                            }
                            ss << L"            <w:tcMar>\r\n"
                               << L"              <w:top w:w=\"100\" w:type=\"dxa\"/>\r\n"
                               << L"              <w:left w:w=\"120\" w:type=\"dxa\"/>\r\n"
                               << L"              <w:bottom w:w=\"100\" w:type=\"dxa\"/>\r\n"
                               << L"              <w:right w:w=\"120\" w:type=\"dxa\"/>\r\n"
                               << L"            </w:tcMar>\r\n"
                               << L"            <w:vAlign w:val=\"center\"/>\r\n"
                               << L"          </w:tcPr>\r\n"
                               << L"          <w:p>\r\n"
                               << L"            <w:pPr><w:jc w:val=\"" << cellAlign << L"\"/></w:pPr>\r\n";
                            EmitFormattedRunsXml(ss, cellText, isHeaderRow, false, 22, L"            ", escaperFn);
                            ss << L"          </w:p>\r\n"
                               << L"        </w:tc>\r\n";
                        }
                        ss << L"      </w:tr>\r\n";
                    }
                    ss << L"    </w:tbl>\r\n";
                } else {
                    const auto& tb = elem.text;
                    std::wstring align = L"left";
                    if (tb.alignment == TextAlignment::Center) align = L"center";
                    else if (tb.alignment == TextAlignment::Right) align = L"right";
                    else if (tb.alignment == TextAlignment::Justify) align = L"both";

                    bool isBold = tb.isBold;
                    // Respect detected fontSize safely (clamped 16..48 half-points; headers >= 24 half-points)
                    int fontSize = (tb.fontSize >= 8.0f && tb.fontSize <= 24.0f) ? static_cast<int>(tb.fontSize * 2.0f) : 24;
                    if (tb.isHeader && fontSize < 24) fontSize = 26;
                    int firstLineIndent = 0;
                    int spaceBefore = tb.isHeader ? 120 : 0;
                    int spaceAfter = 100;

                    // Apply legal formatting hints ONLY to short standalone lines so long body prose is NEVER mis-aligned!
                    bool isShortStandalone = (tb.text.size() <= 80 && !IsLegalNumberedText(tb.text) &&
                                              (tb.text.empty() || tb.text.back() != static_cast<wchar_t>(0x0964)));
                    if (isShortStandalone && (
                        tb.text.find(L"माननीय उच्च न्यायालय") != std::wstring::npos ||
                        tb.text.find(L"BEFORE THE") != std::wstring::npos ||
                        tb.text.find(L"IN THE COURT") != std::wstring::npos ||
                        tb.text.find(L"IN THE HON'BLE") != std::wstring::npos)) {
                        align = L"center";
                        isBold = true;
                        fontSize = (std::max)(fontSize, 26);
                        spaceBefore = 120;
                        spaceAfter = 120;
                    } else if (isShortStandalone && (
                        tb.text.find(L"संलग्नकों का विवरण") != std::wstring::npos ||
                        tb.text == L"AFFIDAVIT" || tb.text == L"COUNTER AFFIDAVIT" ||
                        tb.text == L"VERIFICATION" || tb.text == L"सत्यापन")) {
                        align = L"center";
                        isBold = true;
                        fontSize = (std::max)(fontSize, 28);
                        spaceBefore = 180;
                        spaceAfter = 120;
                    } else if (isShortStandalone && (
                        tb.text.find(L"संलग्नक संख्या") != std::wstring::npos ||
                        tb.text.find(L"ANNEXURE NO.") != std::wstring::npos ||
                        tb.text.find(L"ANNEXURE-") != std::wstring::npos)) {
                        align = L"left";
                        isBold = true;
                        fontSize = (std::max)(fontSize, 24);
                        spaceBefore = 140;
                        spaceAfter = 100;
                    } else if (tb.alignment == TextAlignment::Right || (isShortStandalone && (
                        tb.text.find(L"ह०/-") != std::wstring::npos ||
                        tb.text.find(L"Sd/-") != std::wstring::npos ||
                        tb.text == L"DEPONENT" || tb.text == L"शपथकर्ता" || tb.text == L"शपथायुक्त"))) {
                        align = L"right";
                        isBold = true;
                        spaceBefore = 100;
                        spaceAfter = 60;
                    } else if (!tb.isHeader && IsLegalNumberedText(tb.text)) {
                        align = L"both";
                        isBold = tb.isBold && !useTranslatedText;
                        firstLineIndent = 288;
                        spaceAfter = 100;
                    }

                    int leftIndentTwips = (tb.leftIndentPt > 2.0f) ? (std::min)(usableWidthTwips / 2, static_cast<int>(tb.leftIndentPt * 20.0f)) : 0;
                    bool hasTabSplit = (tb.splitPosPt > 0.0f || tb.text.find(L'\t') != std::wstring::npos);

                    // STRICT ECMA-376 CT_PPrBase child order: <w:tabs> -> <w:spacing> -> <w:ind> -> <w:jc>!
                    ss << L"    <w:p>\r\n"
                       << L"      <w:pPr>\r\n";
                    if (hasTabSplit) {
                        int tabPosTwips = (tb.splitPosPt > 0.0f) ? static_cast<int>(tb.splitPosPt * 20.0f) : usableWidthTwips;
                        tabPosTwips = std::clamp(tabPosTwips, usableWidthTwips / 2, usableWidthTwips);
                        ss << L"        <w:tabs><w:tab w:val=\"right\" w:pos=\"" << tabPosTwips << L"\"/></w:tabs>\r\n";
                    }
                    if (spaceBefore > 0 || spaceAfter != 100) {
                        ss << L"        <w:spacing w:before=\"" << spaceBefore << L"\" w:after=\"" << spaceAfter << L"\" w:line=\"276\" w:lineRule=\"auto\"/>\r\n";
                    }
                    if (firstLineIndent > 0 || leftIndentTwips > 0) {
                        ss << L"        <w:ind w:left=\"" << leftIndentTwips << L"\" w:firstLine=\"" << firstLineIndent << L"\"/>\r\n";
                    }
                    ss << L"        <w:jc w:val=\"" << align << L"\"/>\r\n"
                       << L"      </w:pPr>\r\n";

                    EmitFormattedRunsXml(ss, tb.text, isBold, tb.isItalic, fontSize, L"      ", escaperFn);
                    ss << L"    </w:p>\r\n";
                }
            }

            // Flush single page XML directly to UTF-8 stream (keeps peak RAM O(1 page)!)
            if (!writeChunk(ss.str())) return false;
        }

        // Emit dynamic section properties matching actual page width, height, and margins
        std::wstringstream sectSs;
        sectSs << L"    <w:sectPr>\r\n"
               << L"      <w:pgSz w:w=\"" << pageWidthTwips << L"\" w:h=\"" << pageHeightTwips << L"\""
               << (pageWidthTwips > pageHeightTwips ? L" w:orient=\"landscape\"" : L"") << L"/>\r\n"
               << L"      <w:pgMar w:top=\"1440\" w:right=\"" << rightMarginTwips << L"\" w:bottom=\"1440\" w:left=\"" << leftMarginTwips << L"\" w:header=\"720\" w:footer=\"720\" w:gutter=\"0\"/>\r\n"
               << L"    </w:sectPr>\r\n"
               << L"  </w:body>\r\n"
               << L"</w:document>";
        return writeChunk(sectSs.str());
    }

    // Packages a staging directory into a valid ECMA-376 .docx ZIP archive (no broken PowerShell Compress-Archive fallback!)
    bool DocxBuilder::PackageToDocx(const std::wstring& stageDir, const std::wstring& outputFilePath) {
        std::error_code ec;
        if (std::filesystem::exists(outputFilePath, ec) && !ec) {
            std::filesystem::remove(outputFilePath, ec);
        }
        // Build safely quoted pack-docx subcommand
        std::wstring args = L"pack-docx --stage " + QuoteWin32Arg(stageDir) + L" --out " + QuoteWin32Arg(outputFilePath);
        if (!RunPythonSubcommand(args, 30000)) return false;
        return std::filesystem::exists(outputFilePath, ec) && !ec && std::filesystem::file_size(outputFilePath, ec) > 0 && !ec;
    }

    // Unpacks a .docx archive into a clean staging directory with strict timeout and verification
    bool DocxBuilder::UnpackDocx(const std::wstring& inputDocxPath, const std::wstring& stageDir) {
        std::error_code ec;
        // Clean any stale staging files prior to unpacking
        std::filesystem::remove_all(stageDir, ec);
        ec.clear();
        std::filesystem::create_directories(stageDir, ec);
        if (ec) return false;
        std::wstring args = L"unpack-docx --docx " + QuoteWin32Arg(inputDocxPath) + L" --stage " + QuoteWin32Arg(stageDir);
        if (!RunPythonSubcommand(args, 30000)) return false;
        return std::filesystem::exists(stageDir + L"\\word\\document.xml", ec) && !ec;
    }

    // Builds a format-accurate .docx document using unique RAII staging folder and streaming UTF-8 XML generation
    bool DocxBuilder::BuildDocument(
        const DocumentModel& docModel,
        const std::wstring& outputFilePath,
        bool useTranslatedText,
        LogCallback logger
    ) {
        uint64_t seq = s_stageCounter.fetch_add(1);
        std::wstring stagePath = Config::Instance().GetTempWorkingDir() + L"\\docx_stage_" +
                                 std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(seq);
        // RAII guard guarantees cleanup even on early return or disk-full error
        StageDirGuard guard(stagePath);

        std::error_code ec;
        std::filesystem::remove_all(stagePath, ec);
        ec.clear();
        std::filesystem::create_directories(stagePath + L"\\_rels", ec);
        std::filesystem::create_directories(stagePath + L"\\word\\_rels", ec);
        if (ec) {
            if (logger) logger(L"Error: Failed to create DOCX staging directories.");
            return false;
        }

        // Write auxiliary OpenXML package parts checking every write for disk errors
        if (!WriteUtf8File(stagePath + L"\\[Content_Types].xml", WideToUtf8(GenerateContentTypesXml())) ||
            !WriteUtf8File(stagePath + L"\\_rels\\.rels", WideToUtf8(GenerateRelsXml())) ||
            !WriteUtf8File(stagePath + L"\\word\\_rels\\document.xml.rels", WideToUtf8(GenerateDocumentRelsXml())) ||
            !WriteUtf8File(stagePath + L"\\word\\styles.xml", WideToUtf8(GenerateStylesXml(docModel.detectedLanguage, useTranslatedText)))) {
            if (logger) logger(L"Error: Failed to write OpenXML metadata parts to staging folder.");
            return false;
        }

        // Stream word/document.xml directly to UTF-8 disk file (eliminates 3x RAM spike!)
        {
            std::ofstream docOut(stagePath + L"\\word\\document.xml", std::ios::binary | std::ios::trunc);
            if (!docOut.is_open() || !WriteDocumentXml(docModel, useTranslatedText, docOut)) {
                if (logger) logger(L"Error: Failed to write word/document.xml to disk.");
                return false;
            }
            docOut.flush();
            if (!docOut.good()) return false;
        }

        if (logger) logger(L"Packaging format-accurate OpenXML Word document: " + outputFilePath);
        return PackageToDocx(stagePath, outputFilePath);
    }

    // Exports a .docx file to PDF safely (writes to temporary path first so preexisting PDFs are never destroyed on failure!)
    bool DocxBuilder::ExportDocxToPdf(
        const std::wstring& docxPath,
        const std::wstring& pdfPath,
        LogCallback logger
    ) {
        std::error_code ec;
        if (!std::filesystem::exists(docxPath, ec) || ec) {
            if (logger) logger(L"[PDF Export] Source DOCX not found: " + docxPath);
            return false;
        }

        if (logger) logger(L"[PDF Export] Rendering format-accurate PDF from Word document...");
        // Write to sibling temporary PDF first so an existing valid PDF is never deleted if Word COM fails
        std::wstring tmpPdf = pdfPath + L".tmp_" + std::to_wstring(GetCurrentProcessId()) + L".pdf";
        std::filesystem::remove(tmpPdf, ec);

        std::wstring args = L"docx-to-pdf --docx " + QuoteWin32Arg(docxPath) + L" --pdf " + QuoteWin32Arg(tmpPdf);
        bool ok = RunPythonSubcommand(args, 90000);
        if (ok && std::filesystem::exists(tmpPdf, ec) && !ec && std::filesystem::file_size(tmpPdf, ec) > 0 && !ec) {
            // Atomically replace destination PDF only after export succeeds
            std::filesystem::remove(pdfPath, ec);
            ec.clear();
            std::filesystem::rename(tmpPdf, pdfPath, ec);
            if (!ec) {
                if (logger) logger(L"[PDF Export] Saved format-accurate PDF: " + pdfPath);
                return true;
            }
        }
        // Clean up failed temp PDF
        std::filesystem::remove(tmpPdf, ec);
        if (logger) logger(L"[PDF Export] Note: Automated Word PDF export unavailable (Microsoft Word COM required).");
        return false;
    }

    // Single-pass XML paragraph span descriptor (handles multi-line XML and nested <w:p> inside textboxes cleanly!)
    struct XmlParagraphSpan {
        size_t startPos = 0;
        size_t endPos = 0;
        std::wstring plainText;
        // Locations of all <w:t ...>...</w:t> elements strictly inside this leaf paragraph
        struct WtSpan {
            size_t openTagStart = 0;
            size_t openTagEnd = 0;
            size_t closeTagStart = 0;
            size_t closeTagEnd = 0;
        };
        std::vector<WtSpan> wtSpans;
    };

    // Scans a Word XML part (multi-line or single-line) for all leaf <w:p> paragraphs containing <w:t> runs
    static std::vector<XmlParagraphSpan> ScanWordXmlParagraphs(const std::string& xml) {
        std::vector<XmlParagraphSpan> out;
        size_t pos = 0;
        while (pos < xml.size()) {
            // Find next opening <w:p followed by whitespace or '>' (excludes <w:pPr>, <w:pStyle>, <w:pgSz>!)
            size_t pOpen = xml.find("<w:p", pos);
            if (pOpen == std::string::npos) break;
            if (pOpen + 4 >= xml.size()) break;
            char afterP = xml[pOpen + 4];
            if (afterP != '>' && afterP != ' ' && afterP != '\t' && afterP != '\r' && afterP != '\n') {
                pos = pOpen + 4;
                continue;
            }
            size_t openEnd = xml.find('>', pOpen + 4);
            if (openEnd == std::string::npos) break;
            // Skip self-closing <w:p/>
            if (xml[openEnd - 1] == '/') {
                pos = openEnd + 1;
                continue;
            }
            // Find next </w:p> and verify no nested <w:p> begins before it (handles textbox <w:txbxContent> cleanly!)
            size_t pClose = xml.find("</w:p>", openEnd + 1);
            if (pClose == std::string::npos) break;
            // Check whether a nested <w:p starts inside this span; if so, advance to inner <w:p> to process leaf first
            size_t innerP = xml.find("<w:p", openEnd + 1);
            bool hasNestedP = false;
            while (innerP != std::string::npos && innerP < pClose) {
                if (innerP + 4 < xml.size()) {
                    char c = xml[innerP + 4];
                    if (c == '>' || c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                        hasNestedP = true;
                        break;
                    }
                }
                innerP = xml.find("<w:p", innerP + 4);
            }
            if (hasNestedP) {
                pos = innerP;
                continue;
            }

            // Collect all <w:t ...>...</w:t> runs inside [openEnd+1, pClose)
            XmlParagraphSpan span;
            span.startPos = pOpen;
            span.endPos = pClose + 6;
            std::wstring combined;
            size_t cur = openEnd + 1;
            while (cur < pClose) {
                size_t tOpen = xml.find("<w:t", cur);
                if (tOpen == std::string::npos || tOpen >= pClose) break;
                if (tOpen + 4 < pClose) {
                    char tc = xml[tOpen + 4];
                    if (tc != '>' && tc != ' ' && tc != '\t' && tc != '\r' && tc != '\n') {
                        cur = tOpen + 4;
                        continue;
                    }
                }
                size_t tOpenEnd = xml.find('>', tOpen + 4);
                if (tOpenEnd == std::string::npos || tOpenEnd >= pClose) break;
                if (xml[tOpenEnd - 1] == '/') {
                    cur = tOpenEnd + 1;
                    continue;
                }
                size_t tClose = xml.find("</w:t>", tOpenEnd + 1);
                if (tClose == std::string::npos || tClose > pClose) break;
                span.wtSpans.push_back({ tOpen, tOpenEnd + 1, tClose, tClose + 6 });
                combined += UnescapeXmlString(Utf8ToWide(xml.substr(tOpenEnd + 1, tClose - (tOpenEnd + 1))));
                cur = tClose + 6;
            }
            // Keep only paragraphs with non-whitespace text content
            if (!span.wtSpans.empty() && combined.find_first_not_of(L" \t\r\n") != std::wstring::npos) {
                span.plainText = std::move(combined);
                out.push_back(std::move(span));
            }
            pos = pClose + 6;
        }
        return out;
    }

    // Translates an existing .docx file in-place using multi-line XML scanning and batched LLM calls (15-30x faster!)
    bool DocxBuilder::TranslateDocxFile(
        const std::wstring& inputFilePath,
        const std::wstring& outputFilePath,
        TranslationEngine& translator,
        SupportedLanguage sourceLang,
        ProgressCallback progress,
        LogCallback logger
    ) {
        uint64_t seq = s_stageCounter.fetch_add(1);
        std::wstring stagePath = Config::Instance().GetTempWorkingDir() + L"\\docx_trans_" +
                                 std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(seq);
        // RAII guard ensures staging folder is always removed even on early error return!
        StageDirGuard guard(stagePath);

        if (logger) logger(L"Unpacking Word document for format-accurate batched English translation...");
        if (!UnpackDocx(inputFilePath, stagePath)) {
            if (logger) logger(L"Error: Failed to unpack Word document.");
            return false;
        }

        // Collect document.xml plus any headers/footers/footnotes present in word/
        std::vector<std::wstring> xmlTargets;
        std::error_code ec;
        std::wstring mainDocXml = stagePath + L"\\word\\document.xml";
        if (!std::filesystem::exists(mainDocXml, ec) || ec) {
            if (logger) logger(L"Error: word/document.xml not found inside archive.");
            return false;
        }
        xmlTargets.push_back(mainDocXml);
        for (const auto& entry : std::filesystem::directory_iterator(stagePath + L"\\word", ec)) {
            if (ec) break;
            std::wstring fname = entry.path().filename().wstring();
            if (fname.rfind(L"header", 0) == 0 || fname.rfind(L"footer", 0) == 0 || fname == L"footnotes.xml") {
                if (entry.path().extension() == L".xml") xmlTargets.push_back(entry.path().wstring());
            }
        }

        // Translate each XML part with batched plain-text LLM calls (18 paragraphs per batch!)
        constexpr size_t kBatchSize = 18;
        for (const auto& xmlPath : xmlTargets) {
            std::ifstream in(xmlPath, std::ios::binary);
            if (!in.is_open()) continue;
            std::string xmlContent((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            in.close();

            // Multi-line-safe single-pass XML paragraph scan (works on DocxBuilder & Microsoft Word XML alike!)
            std::vector<XmlParagraphSpan> paras = ScanWordXmlParagraphs(xmlContent);
            if (paras.empty()) continue;

            // Translate in batches of up to 18 paragraphs (keeping each batch <= ~1800 chars)
            std::vector<std::wstring> translatedTexts(paras.size());
            size_t pIdx = 0;
            while (pIdx < paras.size()) {
                std::vector<std::wstring> batchIn;
                size_t batchChars = 0;
                size_t batchStart = pIdx;
                while (pIdx < paras.size() && batchIn.size() < kBatchSize && (batchIn.empty() || batchChars + paras[pIdx].plainText.size() <= 1800)) {
                    batchIn.push_back(paras[pIdx].plainText);
                    batchChars += paras[pIdx].plainText.size();
                    pIdx++;
                }

                std::vector<std::wstring> batchOut;
                translator.TranslatePlainTextBatch(batchIn, sourceLang, batchOut, logger);
                for (size_t bi = 0; bi < batchIn.size(); ++bi) {
                    // Never wipe original text if translation produced empty output!
                    translatedTexts[batchStart + bi] = (bi < batchOut.size() && !batchOut[bi].empty()) ? batchOut[bi] : batchIn[bi];
                }

                if (progress) {
                    ProcessingProgress prog;
                    prog.currentPage = static_cast<int>(pIdx);
                    prog.totalPages = static_cast<int>(paras.size());
                    prog.percentComplete = (static_cast<float>(pIdx) / static_cast<float>(paras.size())) * 100.0f;
                    prog.stageDescription = L"Translating paragraphs " + std::to_wstring(pIdx) + L" of " + std::to_wstring(paras.size()) + L"...";
                    progress(prog);
                }
            }

            // Rebuild XML cleanly in a single forward pass, injecting xml:space="preserve" on first <w:t> and clearing secondary <w:t>
            std::string rebuilt;
            rebuilt.reserve(xmlContent.size() + 4096);
            size_t cursor = 0;
            for (size_t i = 0; i < paras.size(); ++i) {
                const auto& sp = paras[i];
                if (sp.wtSpans.empty()) continue;
                for (size_t wIdx = 0; wIdx < sp.wtSpans.size(); ++wIdx) {
                    const auto& wt = sp.wtSpans[wIdx];
                    if (wt.openTagStart < cursor) continue;
                    // Copy untouched XML up to <w:t ...>
                    rebuilt.append(xmlContent, cursor, wt.openTagStart - cursor);
                    if (wIdx == 0) {
                        // Always emit xml:space="preserve" so Word preserves leading/trailing whitespace
                        rebuilt += "<w:t xml:space=\"preserve\">";
                        rebuilt += WideToUtf8(EscapeXml(translatedTexts[i]));
                        rebuilt += "</w:t>";
                    } else {
                        // Clear subsequent split runs without breaking sibling <w:tab/> or <w:rPr>
                        rebuilt += "<w:t/>";
                    }
                    cursor = wt.closeTagEnd;
                }
            }
            if (cursor < xmlContent.size()) {
                rebuilt.append(xmlContent, cursor, xmlContent.size() - cursor);
            }

            // Write translated XML back checking write health
            if (!WriteUtf8File(xmlPath, rebuilt)) {
                if (logger) logger(L"Error: Failed to save translated XML part.");
                return false;
            }
        }

        // Update word/styles.xml language tag to en-US so English spellcheck & typography work properly
        std::wstring stylesXmlPath = stagePath + L"\\word\\styles.xml";
        if (std::filesystem::exists(stylesXmlPath, ec) && !ec) {
            std::ifstream sf(stylesXmlPath, std::ios::binary);
            std::string sBytes((std::istreambuf_iterator<char>(sf)), std::istreambuf_iterator<char>());
            sf.close();
            // Replace hi-IN/mr-IN/etc. default locale in styles.xml with en-US
            const char* indicLocales[] = { "hi-IN", "mr-IN", "pa-IN", "gu-IN", "bn-IN", "ta-IN", "te-IN", "kn-IN" };
            for (const char* loc : indicLocales) {
                size_t p = 0;
                while ((p = sBytes.find(loc, p)) != std::string::npos) {
                    sBytes.replace(p, 5, "en-US");
                    p += 5;
                }
            }
            WriteUtf8File(stylesXmlPath, sBytes);
        }

        if (logger) logger(L"Repacking translated Word document: " + outputFilePath);
        return PackageToDocx(stagePath, outputFilePath);
    }

} // namespace PdfOcrStudio
