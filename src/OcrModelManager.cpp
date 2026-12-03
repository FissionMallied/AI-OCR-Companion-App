// Include OCR model manager header declaration
#include "../include/OcrModelManager.h"

// Include global application configuration header
#include "../include/Config.h"

// Include core Windows API declarations
#include <windows.h>

// Include Toolhelp32 process snapshot APIs for process enumeration and termination
#include <tlhelp32.h>

// Include COM runtime declarations for IStream and GUID operations
#include <objbase.h>

// Include GDI+ headers for image manipulation and JPEG re-encoding
#include <gdiplus.h>

// Include WinHTTP declarations for network communication with AI backends
#include <winhttp.h>

// Include wide character classification functions like iswdigit
#include <cwctype>

// Include C++17 filesystem library for path validation and existence checks
#include <filesystem>

// Include file stream library for disk I/O operations
#include <fstream>

// Include string stream library for string building and parsing
#include <sstream>

// Include I/O manipulators for hex formatting of JSON characters
#include <iomanip>

// Include regular expression library for pattern matching
#include <regex>

// Include standard I/O stream declarations
#include <iostream>

// Include smart pointer memory utilities like std::unique_ptr
#include <memory>

// Instruct MSVC linker to link against WinHTTP library
#pragma comment(lib, "winhttp.lib")

// Instruct MSVC linker to link against GDI+ library
#pragma comment(lib, "gdiplus.lib")

// Instruct MSVC linker to link against Windows Unicode Normalization library for Indic NFC canonicalization
#pragma comment(lib, "normaliz.lib")

// Primary namespace encapsulating PDF OCR and Word processing components
namespace PdfOcrStudio {

    // Encodes a binary byte vector into a standard Base64 ASCII string
    static std::string Base64Encode(const std::vector<unsigned char>& data) {
        // Standard Base64 character lookup table (64 symbols)
        static const char s_chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        // Destination string holding Base64 encoded result
        std::string ret;
        // Pre-allocate required string capacity: ceil(size/3)*4
        ret.reserve(((data.size() + 2) / 3) * 4);
        // Bit accumulator holding accumulated bit values
        int val = 0;
        // Bit shift tracker initialized to -6
        int valb = -6;
        // Iterate through each byte of input binary data
        for (unsigned char c : data) {
            // Shift accumulator left 8 bits and append new byte
            val = (val << 8) + c;
            // Advance bit counter by 8 bits
            valb += 8;
            // While at least 6 bits are available for a Base64 character
            while (valb >= 0) {
                // Extract 6 bits and look up corresponding Base64 character
                ret.push_back(s_chars[(val >> valb) & 0x3F]);
                // Decrement bit counter by 6 bits
                valb -= 6;
            }
        }
        // Handle remaining bits if input data size was not divisible by 3
        if (valb > -6) {
            // Output final Base64 character padded with zeros
            ret.push_back(s_chars[((val << 8) >> (valb + 8)) & 0x3F]);
        }
        // Append '=' padding characters until string length is multiple of 4
        while (ret.size() % 4) {
            // Add padding byte
            ret.push_back('=');
        }
        // Return completed Base64 string
        return ret;
    }

    // Converts a UTF-8 encoded string to a UTF-16 wide string
    static std::wstring Utf8ToWide(const std::string& str) {
        // Return empty wide string if input string is empty
        if (str.empty()) return L"";
        // Calculate the required length for the wide character buffer
        int len = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), NULL, 0);
        // Pre-allocate wide string buffer
        std::wstring wstr(len, 0);
        // Perform character conversion from UTF-8 to UTF-16
        MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), &wstr[0], len);
        // Return converted wide character string
        return wstr;
    }

    // Converts a UTF-16 wide character string to a UTF-8 encoded string
    static std::string WideToUtf8(const std::wstring& wstr) {
        // Return empty string if input wide string is empty
        if (wstr.empty()) return "";
        // Calculate the required length for the UTF-8 byte buffer
        int len = WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), (int)wstr.size(), NULL, 0, NULL, NULL);
        // Pre-allocate destination UTF-8 string buffer
        std::string str(len, 0);
        // Perform character conversion from UTF-16 to UTF-8
        WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), (int)wstr.size(), &str[0], len, NULL, NULL);
        // Return converted UTF-8 string
        return str;
    }

    // Canonicalizes a UTF-16 string to Unicode Normalization Form C (NFC) for crisp Devanagari/Indic shaping
    static std::wstring NormalizeUnicodeNfc(const std::wstring& input) {
        // Return empty string immediately
        if (input.empty()) return input;
        // Estimate required normalized output length
        int estLen = NormalizeString(NormalizationC, input.c_str(), static_cast<int>(input.size()), NULL, 0);
        // Fallback to original string if normalization query failed
        if (estLen <= 0) return input;
        // Allocate destination buffer with small headroom
        std::wstring out(static_cast<size_t>(estLen + 8), L'\0');
        // Execute Unicode NFC normalization
        int actualLen = NormalizeString(NormalizationC, input.c_str(), static_cast<int>(input.size()), &out[0], static_cast<int>(out.size()));
        // Resize on success or fall back to original
        if (actualLen > 0) {
            // Trim buffer to exact normalized length
            out.resize(static_cast<size_t>(actualLen));
            // Return NFC-normalized wide string
            return out;
        }
        // Return original string on error
        return input;
    }

    // Safely truncates the head of a UTF-8 string to at most maxBytes without splitting multi-byte Indic codepoints
    static std::string TruncateUtf8Head(const std::string& utf8, size_t maxBytes) {
        // Return unchanged when already within budget
        if (utf8.size() <= maxBytes) return utf8;
        // Start at byte cap
        size_t cut = maxBytes;
        // Walk backwards across UTF-8 continuation bytes (10xxxxxx) to land cleanly on a codepoint boundary
        while (cut > 0 && (static_cast<unsigned char>(utf8[cut]) & 0xC0) == 0x80) {
            // Step back one byte
            --cut;
        }
        // Return valid UTF-8 prefix
        return utf8.substr(0, cut);
    }

    // Safely keeps the tail of a UTF-8 string up to maxBytes without splitting multi-byte Indic codepoints
    static std::string TruncateUtf8Tail(const std::string& utf8, size_t maxBytes) {
        // Return unchanged when already within budget
        if (utf8.size() <= maxBytes) return utf8;
        // Start at tail offset
        size_t start = utf8.size() - maxBytes;
        // Advance past any mid-character UTF-8 continuation bytes (10xxxxxx)
        while (start < utf8.size() && (static_cast<unsigned char>(utf8[start]) & 0xC0) == 0x80) {
            // Advance one byte
            ++start;
        }
        // Return valid UTF-8 suffix
        return utf8.substr(start);
    }

    // Escapes special characters in a string for safe embedding within JSON payloads (fast reserved std::string)
    static std::string EscapeJsonString(const std::string& input) {
        // Destination string with pre-allocated capacity
        std::string out;
        // Reserve input size plus headroom for escapes
        out.reserve(input.size() + 32);
        // Iterate through each byte of the input string
        for (unsigned char c : input) {
            // Check character value against special JSON escape characters
            switch (c) {
                // Escape double quotation marks
                case '"': out += "\\\""; break;
                // Escape backslash characters
                case '\\': out += "\\\\"; break;
                // Escape backspace control characters
                case '\b': out += "\\b"; break;
                // Escape form feed control characters
                case '\f': out += "\\f"; break;
                // Escape newline characters
                case '\n': out += "\\n"; break;
                // Escape carriage return characters
                case '\r': out += "\\r"; break;
                // Escape horizontal tab characters
                case '\t': out += "\\t"; break;
                // Default handler for all other characters
                default:
                    // Check if character is a non-printable ASCII control character
                    if (c < 0x20) {
                        // Format character as standard 4-digit hexadecimal unicode escape sequence (\u00xx)
                        char hexBuf[8];
                        // Write lowercase hex escape
                        snprintf(hexBuf, sizeof(hexBuf), "\\u%04x", static_cast<unsigned int>(c));
                        // Append escape sequence
                        out += hexBuf;
                    } else {
                        // Append standard printable character or UTF-8 byte directly
                        out.push_back(static_cast<char>(c));
                    }
                    // Terminate switch statement
                    break;
            }
        }
        // Return escaped JSON string
        return out;
    }

    // Retrieves and caches the GDI+ JPEG encoder CLSID once across the process lifetime
    static bool GetCachedJpegEncoderClsid(CLSID* pClsid) {
        // Static cached CLSID value
        static CLSID s_jpegClsid = {};
        // Static initialization flag
        static bool s_found = false;
        // Static once-flag for thread-safe one-time codec enumeration
        static std::once_flag s_once;
        // Enumerate installed GDI+ encoders once
        std::call_once(s_once, []() {
            // Encoder count and byte size
            UINT num = 0, size = 0;
            // Query codec array size
            Gdiplus::GetImageEncodersSize(&num, &size);
            // Abort if no codecs available
            if (size == 0) return;
            // Allocate codec descriptor buffer
            std::vector<BYTE> buf(size);
            // Cast to ImageCodecInfo array
            Gdiplus::ImageCodecInfo* pCodecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
            // Fetch codec descriptors
            if (Gdiplus::GetImageEncoders(num, size, pCodecs) != Gdiplus::Ok) return;
            // Search for image/jpeg MIME type
            for (UINT j = 0; j < num; ++j) {
                // Match JPEG MIME type
                if (wcscmp(pCodecs[j].MimeType, L"image/jpeg") == 0) {
                    // Cache JPEG CLSID
                    s_jpegClsid = pCodecs[j].Clsid;
                    // Mark cached
                    s_found = true;
                    // Break loop
                    break;
                }
            }
        });
        // Copy cached CLSID on success
        if (s_found) *pClsid = s_jpegClsid;
        // Return discovery status
        return s_found;
    }

    // Prepares, downscales, compresses to JPEG, and encodes an image into a Base64 string for Vision AI
    static bool PrepareOptimizedImageBase64(const std::wstring& imagePath, int maxDim, std::string& outBase64) {
        // Open source image from disk using GDI+ Bitmap
        Gdiplus::Bitmap orig(imagePath.c_str());
        // Check if GDI+ failed to load the image file
        if (orig.GetLastStatus() != Gdiplus::Ok) {
            // Fallback: Attempt direct raw binary file read
            std::ifstream f(imagePath, std::ios::binary);
            // Return failure if file cannot be opened
            if (!f) return false;
            // Read entire raw binary file into byte buffer
            std::vector<unsigned char> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            // Encode raw byte buffer to Base64 string
            outBase64 = Base64Encode(data);
            // Return true if encoded string is non-empty
            return !outBase64.empty();
        }

        // Retrieve original image width and height in pixels
        UINT origW = orig.GetWidth();
        UINT origH = orig.GetHeight();
        // Guard against zero-dimension corrupt images
        if (origW == 0 || origH == 0) return false;
        // Determine largest dimension
        UINT maxSide = (origW > origH) ? origW : origH;

        // Fast zero-recompression path: if source is already a .jpg within maxDim, base64-encode disk bytes directly
        std::wstring extLower = std::filesystem::path(imagePath).extension().wstring();
        // Convert extension to lowercase
        for (auto& ch : extLower) ch = std::towlower(ch);
        // Skip decode/re-encode if already JPEG within dimension limit
        if ((extLower == L".jpg" || extLower == L".jpeg") && (maxDim <= 0 || maxSide <= static_cast<UINT>(maxDim))) {
            // Read existing high-quality JPEG directly without double-compression artifacts
            std::ifstream f(imagePath, std::ios::binary);
            // Verify stream opened
            if (f) {
                // Load bytes
                std::vector<unsigned char> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                // Base64 encode directly
                outBase64 = Base64Encode(data);
                // Return immediately on success
                if (!outBase64.empty()) return true;
            }
        }

        // Pointer to bitmap that will be compressed and encoded
        Gdiplus::Bitmap* pToEncode = &orig;
        // Smart pointer holding downscaled bitmap if resizing is required
        std::unique_ptr<Gdiplus::Bitmap> pResized;

        // Check if image exceeds maximum allowed dimension and maxDim is positive
        if (maxSide > static_cast<UINT>(maxDim) && maxDim > 0) {
            // Calculate proportional scaling factor
            float scale = static_cast<float>(maxDim) / static_cast<float>(maxSide);
            // Calculate scaled width clamped to >= 1 to prevent 0-pixel GDI+ failure on extreme aspect ratios
            UINT newW = (std::max)(1U, static_cast<UINT>(origW * scale));
            // Calculate scaled height clamped to >= 1
            UINT newH = (std::max)(1U, static_cast<UINT>(origH * scale));
            // Create new bitmap with scaled dimensions and 24-bit RGB pixel format
            pResized = std::make_unique<Gdiplus::Bitmap>(newW, newH, PixelFormat24bppRGB);
            // Verify bitmap allocation succeeded
            if (pResized->GetLastStatus() != Gdiplus::Ok) return false;
            // Create GDI+ graphics context bound to resized bitmap
            Gdiplus::Graphics g(pResized.get());
            // Set high quality bicubic interpolation mode for smooth downscaling
            g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            // Draw original bitmap into resized surface at new dimensions
            g.DrawImage(&orig, 0, 0, static_cast<INT>(newW), static_cast<INT>(newH));
            // Update encoding pointer to point to resized bitmap
            pToEncode = pResized.get();
        }

        // Retrieve cached JPEG encoder CLSID
        CLSID clsidJpeg = {};
        // Query cached JPEG encoder
        if (!GetCachedJpegEncoderClsid(&clsidJpeg)) {
            // Fallback: Open raw file if JPEG encoder is unavailable
            std::ifstream f(imagePath, std::ios::binary);
            if (!f) return false;
            std::vector<unsigned char> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            outBase64 = Base64Encode(data);
            return !outBase64.empty();
        }

        // Configure JPEG encoder quality to 92% to preserve crisp Devanagari matras
        Gdiplus::EncoderParameters encoderParams = {};
        encoderParams.Count = 1;
        encoderParams.Parameter[0].Guid = Gdiplus::EncoderQuality;
        encoderParams.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
        encoderParams.Parameter[0].NumberOfValues = 1;
        ULONG quality = 92;
        encoderParams.Parameter[0].Value = &quality;

        // Create an in-memory COM stream backed by HGLOBAL
        IStream* pStream = nullptr;
        if (CreateStreamOnHGlobal(NULL, TRUE, &pStream) != S_OK || !pStream) return false;

        // Save image to memory stream using JPEG encoder
        Gdiplus::Status st = pToEncode->Save(pStream, &clsidJpeg, &encoderParams);
        if (st != Gdiplus::Ok) {
            // Release memory stream on error
            pStream->Release();
            return false;
        }

        // Zero-initialize STATSTG and verify Stat() HRESULT before reading cbSize (prevents garbage allocation crash!)
        STATSTG stat = {};
        if (FAILED(pStream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart == 0 || stat.cbSize.QuadPart > (64ULL * 1024ULL * 1024ULL)) {
            // Release stream on invalid size
            pStream->Release();
            return false;
        }
        // Extract validated byte size
        ULONG sz = static_cast<ULONG>(stat.cbSize.QuadPart);

        // Seek stream back to offset 0
        LARGE_INTEGER liZero = { 0 };
        if (FAILED(pStream->Seek(liZero, STREAM_SEEK_SET, NULL))) {
            // Release stream on seek error
            pStream->Release();
            return false;
        }

        // Allocate byte buffer for compressed JPEG data
        std::vector<unsigned char> buf(sz);
        // Variable receiving actual bytes read
        ULONG bytesRead = 0;
        // Read compressed bytes and check HRESULT
        HRESULT hrRead = pStream->Read(buf.data(), sz, &bytesRead);
        // Always release memory stream
        pStream->Release();
        // Verify read succeeded and produced bytes
        if (FAILED(hrRead) || bytesRead == 0) return false;
        // Trim buffer to actual bytes read
        buf.resize(bytesRead);

        // Encode compressed JPEG byte buffer into Base64 string
        outBase64 = Base64Encode(buf);
        // Return true if Base64 string is non-empty
        return !outBase64.empty();
    }

    // Helper validating whether a 4-character slice contains strictly ASCII hexadecimal digits
    static bool IsFourHexDigits(const std::string& s, size_t offset) {
        // Verify bounds
        if (offset + 4 > s.size()) return false;
        // Inspect all 4 characters
        for (size_t k = 0; k < 4; ++k) {
            // Extract byte
            unsigned char ch = static_cast<unsigned char>(s[offset + k]);
            // Verify hex range
            if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))) return false;
        }
        // All 4 chars are valid hex digits
        return true;
    }

    // Parses a JSON string starting at startOffset and extracts the unescaped string value of fieldName (handles UTF-16 surrogate pairs)
    static std::string ExtractJsonStringField(const std::string& json, const std::string& fieldName, size_t startOffset = 0) {
        // Construct search pattern with quoted field name
        std::string pattern = "\"" + fieldName + "\"";
        // Search starting at startOffset (avoids O(N^2) json.substr copies)
        size_t searchCur = startOffset;
        // Loop so a null or non-string occurrence of the key does not abort scanning later valid keys
        while (searchCur < json.size()) {
            // Search for field name pattern
            size_t pos = json.find(pattern, searchCur);
            // Return empty string if field name was not found
            if (pos == std::string::npos) return "";
            // Advance search cursor for next potential iteration
            searchCur = pos + pattern.length();

            // Advance position past field name pattern
            size_t p = searchCur;
            // Skip whitespace characters between key and colon
            while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) p++;
            // Verify colon separator exists (if not, pattern occurred inside a string value — keep searching!)
            if (p >= json.size() || json[p] != ':') continue;
            // Advance past colon
            p++;
            // Skip whitespace between colon and opening quote
            while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) p++;
            // Verify opening quote exists (if null/number/object, continue searching)
            if (p >= json.size() || json[p] != '"') continue;
            // Advance past opening quote
            p++;

            // String receiving unescaped extracted value
            std::string val;
            // Flag tracking escape state
            bool inEscape = false;
            // Iterate through string literal characters
            for (size_t i = p; i < json.size(); ++i) {
                // Current character
                char c = json[i];
                // Handle escape sequence
                if (inEscape) {
                    // Handle standard JSON single-character escapes
                    if (c == 'n') val += '\n';
                    else if (c == 'r') val += '\r';
                    else if (c == 't') val += '\t';
                    else if (c == '"') val += '"';
                    else if (c == '\\') val += '\\';
                    else if (c == '/') val += '/';
                    else if (c == 'b') val += '\b';
                    else if (c == 'f') val += '\f';
                    // Handle 4-digit Unicode escape (\uXXXX) including UTF-16 surrogate pairs (\uD800..\uDBFF + \uDC00..\uDFFF)
                    else if (c == 'u' && IsFourHexDigits(json, i + 1)) {
                        // Parse 16-bit code unit
                        unsigned long u1 = std::stoul(json.substr(i + 1, 4), nullptr, 16);
                        // Advance past 4 hex digits
                        i += 4;
                        // Skip embedded NUL escapes (\u0000)
                        if (u1 == 0) {
                            // Ignore NUL injection
                        // Combine UTF-16 high+low surrogate pairs before converting to UTF-8
                        } else if (u1 >= 0xD800 && u1 <= 0xDBFF && i + 6 < json.size() &&
                                   json[i + 1] == '\\' && json[i + 2] == 'u' && IsFourHexDigits(json, i + 3)) {
                            // Parse low surrogate
                            unsigned long u2 = std::stoul(json.substr(i + 3, 4), nullptr, 16);
                            // Check valid low surrogate range
                            if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                                // Construct 2-unit UTF-16 surrogate pair
                                std::wstring pairWs;
                                pairWs.push_back(static_cast<wchar_t>(u1));
                                pairWs.push_back(static_cast<wchar_t>(u2));
                                // Convert valid surrogate pair cleanly to 4-byte UTF-8
                                val += WideToUtf8(pairWs);
                                // Advance past low surrogate escape
                                i += 6;
                            }
                        } else if (u1 < 0xD800 || u1 > 0xDFFF) {
                            // Convert single BMP codepoint cleanly to UTF-8
                            std::wstring ws(1, static_cast<wchar_t>(u1));
                            val += WideToUtf8(ws);
                        }
                    } else {
                        // Append unhandled escaped character
                        val += c;
                    }
                    // Reset escape flag
                    inEscape = false;
                } else if (c == '\\') {
                    // Enter escape state
                    inEscape = true;
                } else if (c == '"') {
                    // Closing quote reached
                    return val;
                } else {
                    // Append regular character
                    val += c;
                }
            }
            // Return partially decoded value if string hit EOF
            return val;
        }
        // Not found
        return "";
    }

    // Parses a JSON string and extracts the integer value of a specific numeric field (supports signed values)
    static int ExtractJsonIntField(const std::string& json, const std::string& fieldName) {
        // Construct quoted JSON key search pattern
        std::string pattern = "\"" + fieldName + "\"";
        // Locate key in JSON payload
        size_t pos = json.find(pattern);
        // Return -1 if field key does not exist
        if (pos == std::string::npos) return -1;
        // Advance past key pattern
        pos += pattern.length();
        // Skip whitespace before colon
        while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) pos++;
        // Verify colon separator exists
        if (pos >= json.size() || json[pos] != ':') return -1;
        // Advance past colon
        pos++;
        // Skip whitespace before optional sign or digits
        while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) pos++;
        // Check optional negative sign
        bool neg = false;
        if (pos < json.size() && json[pos] == '-') {
            // Record negative flag
            neg = true;
            // Advance past minus sign
            pos++;
        }
        // Check if a valid digit is present
        if (pos >= json.size() || json[pos] < '0' || json[pos] > '9') return -1;
        // Accumulate integer value across contiguous digits
        long long result = 0;
        // Loop over ASCII digits
        while (pos < json.size() && json[pos] >= '0' && json[pos] <= '9') {
            // Multiply by 10 and add current digit
            result = (result * 10) + (json[pos] - '0');
            // Advance character index
            pos++;
        }
        // Return signed integer value
        return static_cast<int>(neg ? -result : result);
    }

    // Performs a lightweight HTTP GET request using NO_PROXY on loopback, checking HTTP 200 status and capping response size
    static std::string HttpGetString(const std::wstring& host, unsigned short port, const std::wstring& path, DWORD timeoutMs = 4000) {
        // Use NO_PROXY for loopback so corporate/system proxy PAC rules never stall localhost calls
        DWORD accessType = (host == L"127.0.0.1" || host == L"localhost") ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_DEFAULT_PROXY;
        // Open WinHTTP session handle
        HINTERNET hSession = WinHttpOpen(L"PdfOcrStudioGet/1.0", accessType, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        // Return empty string if session failed to open
        if (!hSession) return "";
        // Configure resolve, connect, send, and receive timeouts
        WinHttpSetTimeouts(hSession, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
        // Connect to target localhost port
        HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), port, 0);
        // Check connection handle validity
        if (!hConnect) {
            // Close session handle
            WinHttpCloseHandle(hSession);
            // Return empty string
            return "";
        }
        // Open HTTP GET request handle
        HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path.c_str(), NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
        // Check request handle validity
        if (!hRequest) {
            // Close connection and session handles
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            return "";
        }
        // Accumulator for downloaded HTTP body bytes
        std::string body;
        // Maximum safe response body cap (16 MB) to guard 512 MB working set limit
        constexpr size_t kMaxRespBytes = 16ULL * 1024ULL * 1024ULL;
        // Dispatch GET request and await response headers
        if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(hRequest, NULL)) {
            // Verify HTTP status code is 2xx before trusting response body
            DWORD statusCode = 0;
            DWORD statusSize = sizeof(statusCode);
            bool statusOk = WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                                WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX) &&
                            (statusCode >= 200 && statusCode < 300);
            // Read body only when HTTP 2xx status confirmed
            if (statusOk) {
                // Reusable fixed 8KB read buffer (avoids per-chunk heap allocation)
                char buf[8192];
                // Track available chunk size
                DWORD dwSize = 0;
                // Read response stream until EOF or size cap
                while (body.size() < kMaxRespBytes && WinHttpQueryDataAvailable(hRequest, &dwSize) && dwSize > 0) {
                    // Clamp chunk read to buffer size
                    DWORD toRead = (dwSize < sizeof(buf)) ? dwSize : static_cast<DWORD>(sizeof(buf));
                    // Track actual bytes downloaded
                    DWORD dwDownloaded = 0;
                    // Read chunk from HTTP response
                    if (WinHttpReadData(hRequest, buf, toRead, &dwDownloaded) && dwDownloaded > 0) {
                        // Append chunk to response string
                        body.append(buf, dwDownloaded);
                    } else {
                        // Stop loop on read error
                        break;
                    }
                }
            }
        }
        // Close request, connection, and session handles cleanly
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        // Return complete response body
        return body;
    }

    // Validates and normalizes a model identifier intended for LM Studio so cross-engine tags and UI labels are rejected
    static std::wstring SanitizeLmStudioModelName(const std::wstring& requested) {
        // Helper checking whether a candidate model name belongs to LM Studio rather than Ollama or UI placeholders
        auto isValidLms = [](const std::wstring& m) -> bool {
            // Reject empty strings
            if (m.empty()) return false;
            // Reject UI auto-router, standalone EasyOCR, and offline Tesseract labels
            if (_wcsicmp(m.c_str(), L"Harmonious") == 0 ||
                _wcsicmp(m.c_str(), L"EasyOCR") == 0 ||
                _wcsicmp(m.c_str(), L"Tesseract") == 0) return false;
            // Reject Ollama colon-tagged identifiers (e.g., gemma4:12b or minicpm-v:latest) that lack '/'
            if (m.find(L':') != std::wstring::npos && m.find(L'/') == std::wstring::npos) return false;
            // Reject bare Ollama model names
            if (_wcsicmp(m.c_str(), L"minicpm-v") == 0 || _wcsicmp(m.c_str(), L"qwen2.5vl") == 0) return false;
            // Candidate is valid for LM Studio
            return true;
        };
        // Use requested model if valid for LM Studio
        if (isValidLms(requested)) return requested;
        // Read configured default LM Studio model safely under mutex
        std::wstring cfgLms;
        {
            // Lock config mutex
            std::lock_guard<std::mutex> lock(Config::Instance().configMutex);
            // Copy configured model name
            cfgLms = Config::Instance().lmStudioVisionModel;
        }
        // Return configured default when valid
        if (isValidLms(cfgLms)) return cfgLms;
        // Final fallback to verified Gemma-4 12B QAT vision model
        return L"google/gemma-4-12b-qat";
    }

    // Queries Ollama /api/tags and resolves a valid, locally installed Ollama vision model name
    static std::string ResolveInstalledOllamaModel(const std::wstring& requested) {
        // Helper checking whether a candidate string could be an Ollama model name (not an LM Studio '/' path)
        auto isValidOllamaCandidate = [](const std::string& m) -> bool {
            // Reject empty strings
            if (m.empty()) return false;
            // Reject LM Studio publisher/model identifiers containing forward slash
            if (m.find('/') != std::string::npos) return false;
            // Reject UI placeholder and offline tool labels
            if (_stricmp(m.c_str(), "Harmonious") == 0 ||
                _stricmp(m.c_str(), "EasyOCR") == 0 ||
                _stricmp(m.c_str(), "Tesseract") == 0) return false;
            // Valid Ollama candidate
            return true;
        };

        // Resolve configured Ollama host/port dynamically
        EndpointParts ep = Config::Instance().GetOllamaEndpointParts();
        // Fetch installed Ollama models catalog from /api/tags
        std::string tagsJson = HttpGetString(ep.host, ep.port, L"/api/tags", 3000);
        // Vector storing exact installed model names reported by Ollama
        std::vector<std::string> installed;
        // Scan tagsJson in O(N) using startOffset (eliminating O(N^2) substr copies!)
        size_t searchPos = 0;
        while (searchPos < tagsJson.size()) {
            // Find next "name" property
            size_t keyPos = tagsJson.find("\"name\"", searchPos);
            // Stop when no more "name" keys exist
            if (keyPos == std::string::npos) break;
            // Extract string value directly from keyPos without copying suffix
            std::string nameVal = ExtractJsonStringField(tagsJson, "name", keyPos);
            // Add non-empty model tag to installed list
            if (!nameVal.empty()) installed.push_back(nameVal);
            // Advance search cursor past current key
            searchPos = keyPos + 6;
        }

        // Helper matching a candidate name against installed tags (exact match or :latest tag match)
        auto matchInstalled = [&](const std::string& candidate) -> std::string {
            // Skip invalid candidates
            if (!isValidOllamaCandidate(candidate)) return "";
            // First pass: exact case-insensitive match
            for (const auto& inst : installed) {
                if (_stricmp(inst.c_str(), candidate.c_str()) == 0) return inst;
            }
            // Second pass: match bare name against "<candidate>:latest" or family prefix before ':'
            std::string withLatest = candidate + ":latest";
            for (const auto& inst : installed) {
                if (_stricmp(inst.c_str(), withLatest.c_str()) == 0) return inst;
                size_t colon = inst.find(':');
                if (colon != std::string::npos && _stricmp(inst.substr(0, colon).c_str(), candidate.c_str()) == 0) {
                    return inst;
                }
            }
            return "";
        };

        // 1. Try matching caller's requested model against installed Ollama tags
        std::string reqUtf8 = WideToUtf8(requested);
        std::string matched = matchInstalled(reqUtf8);
        if (!matched.empty()) return matched;

        // 2. Try matching configured default Ollama vision model safely under mutex
        std::wstring cfgOllama;
        {
            std::lock_guard<std::mutex> lock(Config::Instance().configMutex);
            cfgOllama = Config::Instance().ollamaVisionModel;
        }
        std::string cfgUtf8 = WideToUtf8(cfgOllama);
        matched = matchInstalled(cfgUtf8);
        if (!matched.empty()) return matched;

        // 3. Auto-select best installed 8GB-VRAM-friendly vision model in priority order
        const char* preferredFamilies[] = { "minicpm-v", "qwen2.5vl", "gemma4", "llava" };
        for (const char* fam : preferredFamilies) {
            matched = matchInstalled(fam);
            if (!matched.empty()) return matched;
        }

        // 4. Fall back to first installed model in Ollama if any exist
        if (!installed.empty()) return installed.front();
        // 5. Offline default if /api/tags returned nothing
        return isValidOllamaCandidate(cfgUtf8) ? cfgUtf8 : "minicpm-v:latest";
    }

    // Strips outer ```markdown ... ``` wrapper fences cleanly without deleting prose around an inner fenced snippet
    static std::string StripOuterMarkdownFence(const std::string& text) {
        // Trim leading whitespace
        size_t first = text.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) return "";
        // Trim trailing whitespace
        size_t last = text.find_last_not_of(" \t\r\n");
        std::string s = text.substr(first, last - first + 1);
        // Only strip when the entire response is wrapped in an opening ``` fence
        if (s.rfind("```", 0) == 0) {
            // Find end of opening fence header line
            size_t nl = s.find('\n');
            if (nl != std::string::npos) {
                // Remove opening ```markdown line
                s = s.substr(nl + 1);
            } else {
                // Single-line empty fence
                return "";
            }
            // Strip matching trailing ``` closing fence if present (also handles max_tokens truncation gracefully!)
            size_t endNonWs = s.find_last_not_of(" \t\r\n");
            if (endNonWs != std::string::npos && endNonWs >= 2 && s.substr(endNonWs - 2, 3) == "```") {
                // Trim closing fence
                s = s.substr(0, endNonWs - 2);
            }
            // Trim final whitespace
            size_t f2 = s.find_first_not_of(" \t\r\n");
            if (f2 == std::string::npos) return "";
            size_t l2 = s.find_last_not_of(" \t\r\n");
            return s.substr(f2, l2 - f2 + 1);
        }
        // Return untouched content when response is not wrapped in outer fences
        return s;
    }

    // Extracts Markdown document content from AI model thinking and reasoning tags (used only when content is empty)
    static std::string ExtractMarkdownFromReasoning(const std::string& text) {
        // First check if response itself is cleanly wrapped in outer code fences
        size_t firstNonWs = text.find_first_not_of(" \t\r\n");
        if (firstNonWs != std::string::npos && text.compare(firstNonWs, 3, "```") == 0) {
            // Strip outer fence cleanly (handles truncated output lacking closing ``` too!)
            return StripOuterMarkdownFence(text);
        }
        // Find markdown code block fence with 'markdown' language identifier
        size_t mdStart = text.find("```markdown");
        if (mdStart != std::string::npos) {
            mdStart += 11;
            if (mdStart < text.size() && text[mdStart] == '\r') mdStart++;
            if (mdStart < text.size() && text[mdStart] == '\n') mdStart++;
            size_t mdEnd = text.find("```", mdStart);
            // Return up to closing fence or EOF if truncated
            return (mdEnd != std::string::npos) ? text.substr(mdStart, mdEnd - mdStart) : text.substr(mdStart);
        }
        // Find generic code block start fence
        size_t codeStart = text.find("```");
        if (codeStart != std::string::npos) {
            codeStart += 3;
            while (codeStart < text.size() && text[codeStart] != '\n' && text[codeStart] != '\r') codeStart++;
            if (codeStart < text.size() && text[codeStart] == '\r') codeStart++;
            if (codeStart < text.size() && text[codeStart] == '\n') codeStart++;
            size_t codeEnd = text.find("```", codeStart);
            return (codeEnd != std::string::npos) ? text.substr(codeStart, codeEnd - codeStart) : text.substr(codeStart);
        }
        // Return full raw text if no fences were found
        return text;
    }

    // Constructs OcrModelManager, initializes persistent loopback WinHTTP session, and populates capability registry
    OcrModelManager::OcrModelManager() {
        // Open one persistent NO_PROXY WinHTTP session reused across all localhost Vision AI requests
        m_hWinHttpSession = WinHttpOpen(L"PdfOcrStudio/2.0", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        // Initialize internal registry with known OCR models and their capabilities
        InitModelRegistry();
    }

    // Destructor: shuts down persistent worker, WinHTTP session, and active process handles
    OcrModelManager::~OcrModelManager() {
        // Stop persistent Python Stage-1 worker cleanly
        m_pyWorker.Shutdown();
        // Close persistent WinHTTP session handle
        if (m_hWinHttpSession) {
            // Release WinHTTP session
            WinHttpCloseHandle(static_cast<HINTERNET>(m_hWinHttpSession));
            // Clear handle pointer
            m_hWinHttpSession = nullptr;
        }
        // Close process handles safely under mutex
        std::lock_guard<std::mutex> lock(m_stateMutex);
        // Check if LM Studio process handle is open
        if (m_hLmStudioProcess) {
            CloseHandle(m_hLmStudioProcess);
            m_hLmStudioProcess = NULL;
        }
        // Check if Ollama process handle is open
        if (m_hOllamaProcess) {
            CloseHandle(m_hOllamaProcess);
            m_hOllamaProcess = NULL;
        }
    }

    // Explicitly shuts down the persistent Python worker process
    void OcrModelManager::ShutdownWorker() {
        // Stop persistent Stage-1 Python worker cleanly
        m_pyWorker.Shutdown();
    }

    // Initializes the catalog of all supported local AI and native OCR engines
    void OcrModelManager::InitModelRegistry() {
        // Clear existing registered models list
        m_registeredModels.clear();

        // 1. Ollama Vision AI capability registration
        ModelCapability ollama;
        // Unique identifier string for Ollama vision engine
        ollama.modelId = L"ollama-vision";
        // User-facing display name showing model architecture
        ollama.displayName = L"Ollama Vision AI (Local minicpm-v / qwen2.5vl / gemma4:12b)";
        // List of all supported Indian Indic scripts and English
        ollama.supportedLanguages = {
            SupportedLanguage::Hindi, SupportedLanguage::English, SupportedLanguage::Marathi,
            SupportedLanguage::Punjabi, SupportedLanguage::Gujarati, SupportedLanguage::Bangla,
            SupportedLanguage::Tamil, SupportedLanguage::Telugu, SupportedLanguage::Kannada
        };
        // Flag indicating model understands complex multi-row/column tables
        ollama.supportsTableLayout = true;
        // Flag indicating model detects spatial document layout
        ollama.supportsBoundingBoxes = true;
        // Benchmark accuracy score on legal Devanagari text
        ollama.accuracyRating = 4.95f;
        // Explanatory description of engine architecture
        ollama.description = L"Local high-accuracy multimodal vision model running via Ollama background service.";
        // Register Ollama capability in models collection
        m_registeredModels.push_back(ollama);

        // 2. LM Studio Vision AI capability registration
        ModelCapability lms;
        // Unique identifier string for LM Studio vision engine
        lms.modelId = L"lmstudio-vision";
        // User-facing display name
        lms.displayName = L"LM Studio Vision AI (google/gemma-4-12b-qat default)";
        // Supported languages for LM Studio multilingual Gemma-4 / Qwen vision models
        lms.supportedLanguages = {
            SupportedLanguage::Hindi, SupportedLanguage::English, SupportedLanguage::Marathi,
            SupportedLanguage::Punjabi, SupportedLanguage::Gujarati, SupportedLanguage::Bangla,
            SupportedLanguage::Tamil, SupportedLanguage::Telugu, SupportedLanguage::Kannada
        };
        // Flag indicating table support
        lms.supportsTableLayout = true;
        // Flag indicating spatial bounding support
        lms.supportsBoundingBoxes = true;
        // Accuracy rating for legal documents
        lms.accuracyRating = 4.95f;
        // Engine description
        lms.description = L"Local vision server powered by LM Studio with native Devanagari & legal fine-tuning.";
        // Register LM Studio capability in models collection
        m_registeredModels.push_back(lms);

        // 3. Standalone Indic AI (PyMuPDF + EasyOCR CRAFT) capability registration
        ModelCapability standalone;
        // Unique identifier string for Standalone engine
        standalone.modelId = L"standalone-indic";
        // User-facing display name
        standalone.displayName = L"Standalone Indic AI (EasyOCR Devanagari + CRAFT)";
        // Supported Indic languages and scripts
        standalone.supportedLanguages = {
            SupportedLanguage::Hindi, SupportedLanguage::Marathi, SupportedLanguage::Punjabi,
            SupportedLanguage::Gujarati, SupportedLanguage::Bangla, SupportedLanguage::Tamil,
            SupportedLanguage::Telugu, SupportedLanguage::Kannada, SupportedLanguage::English
        };
        // Table layout capability flag
        standalone.supportsTableLayout = true;
        // Spatial bounding box capability flag
        standalone.supportsBoundingBoxes = true;
        // Benchmark accuracy rating
        standalone.accuracyRating = 4.70f;
        // Engine description
        standalone.description = L"In-process PyMuPDF + EasyOCR deep learning models running fully offline.";
        // Register Standalone Indic capability in models collection
        m_registeredModels.push_back(standalone);

        // 4. Windows Native OCR Fallback capability registration
        ModelCapability nativeOcr;
        // Unique identifier string for Windows native OCR
        nativeOcr.modelId = L"windows-native";
        // User-facing display name
        nativeOcr.displayName = L"Windows Native OCR (Built-in Fallback)";
        // Supported languages (English only)
        nativeOcr.supportedLanguages = { SupportedLanguage::English };
        // Table layout flag (false for simple OCR)
        nativeOcr.supportsTableLayout = false;
        // Bounding box support
        nativeOcr.supportsBoundingBoxes = true;
        // Accuracy score
        nativeOcr.accuracyRating = 3.80f;
        // Engine description
        nativeOcr.description = L"Windows built-in offline OCR engine. Requires no model downloads.";
        // Register Windows Native capability in models collection
        m_registeredModels.push_back(nativeOcr);
    }

    // Returns a copy of all registered model capability records
    std::vector<ModelCapability> OcrModelManager::GetAvailableModels() const {
        // Return registered models collection
        return m_registeredModels;
    }

    // Sends a lightweight HTTP GET request verifying HTTP 2xx status on an AI server endpoint (NO_PROXY on loopback)
    bool OcrModelManager::ProbeEndpoint(const std::wstring& host, unsigned short port, const std::wstring& path) const {
        // Reuse persistent NO_PROXY WinHTTP session when probing loopback
        HINTERNET hSession = static_cast<HINTERNET>(m_hWinHttpSession);
        // Track whether we opened a temporary session
        bool ownsSession = false;
        // Open fallback session if persistent handle is unavailable or non-loopback
        if (!hSession || (host != L"127.0.0.1" && host != L"localhost")) {
            // Select NO_PROXY for loopback
            DWORD accessType = (host == L"127.0.0.1" || host == L"localhost") ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_DEFAULT_PROXY;
            // Open temporary WinHTTP session
            hSession = WinHttpOpen(L"PdfOcrStudioProbe/2.0", accessType, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
            // Abort on failure
            if (!hSession) return false;
            // Mark temporary ownership
            ownsSession = true;
        }

        // Connect to target host and port
        HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), port, 0);
        // Check if connection attempt failed
        if (!hConnect) {
            if (ownsSession) WinHttpCloseHandle(hSession);
            return false;
        }

        // Open HTTP GET request to target URL path
        HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path.c_str(), NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
        // Check if request initialization failed
        if (!hRequest) {
            WinHttpCloseHandle(hConnect);
            if (ownsSession) WinHttpCloseHandle(hSession);
            return false;
        }

        // Apply fast 2000ms probe timeouts directly on this request handle (thread-safe on shared session!)
        WinHttpSetTimeouts(hRequest, 2000, 2000, 2000, 2000);

        // Send HTTP probe request and verify HTTP 2xx status code
        bool ok = false;
        if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(hRequest, NULL)) {
            // Query numeric HTTP status code
            DWORD statusCode = 0;
            DWORD statusSize = sizeof(statusCode);
            // Accept only 2xx responses (reject 404/500 error pages!)
            if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
                // Confirm HTTP 2xx
                ok = (statusCode >= 200 && statusCode < 300);
            }
        }

        // Close request and connection handles
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        // Close temporary session if opened locally
        if (ownsSession) WinHttpCloseHandle(hSession);
        // Return verified reachability flag
        return ok;
    }

    // Checks current health and operational status of Ollama and LM Studio services using configured endpoints
    ServiceHealth OcrModelManager::CheckServices() {
        // Structure to receive status information
        ServiceHealth h;
        // Resolve configured endpoints
        EndpointParts olEp = Config::Instance().GetOllamaEndpointParts();
        EndpointParts lmsEp = Config::Instance().GetLmStudioEndpointParts();
        // Check if Ollama service is active
        h.isOllamaRunning = ProbeEndpoint(olEp.host, olEp.port, L"/api/tags");
        // Check if LM Studio local server is active
        h.isLmStudioRunning = ProbeEndpoint(lmsEp.host, lmsEp.port, L"/v1/models");
        // Read configured Ollama vision model name safely under mutex
        {
            std::lock_guard<std::mutex> lock(Config::Instance().configMutex);
            h.ollamaModel = Config::Instance().ollamaVisionModel;
        }
        // Only query LM Studio loaded model when LM Studio is actually online (eliminates 4s offline double-stall!)
        if (h.isLmStudioRunning) {
            h.lmStudioModel = GetCurrentlyLoadedLmStudioModel();
        }
        // Return populated health status
        return h;
    }

    // Returns a list of supported LM Studio vision model identifiers (queries live /v1/models with curated fallback)
    std::vector<std::wstring> OcrModelManager::GetLmStudioModels() {
        // Resolve configured LM Studio endpoint
        EndpointParts lmsEp = Config::Instance().GetLmStudioEndpointParts();
        // Attempt live query of /v1/models
        std::string body = HttpGetString(lmsEp.host, lmsEp.port, L"/v1/models", 2500);
        // Vector accumulating discovered model IDs
        std::vector<std::wstring> liveModels;
        // Extract each "id" field cleanly
        size_t pos = 0;
        while (pos < body.size()) {
            size_t kPos = body.find("\"id\"", pos);
            if (kPos == std::string::npos) break;
            std::string id = ExtractJsonStringField(body, "id", kPos);
            if (!id.empty() && id.find("embed") == std::string::npos) {
                liveModels.push_back(Utf8ToWide(id));
            }
            pos = kPos + 4;
        }
        // Return live models when available
        if (!liveModels.empty()) return liveModels;
        // Fallback curated list when server is offline
        return {
            L"google/gemma-4-12b-qat",
            L"google/gemma-4-e4b",
            L"gemma-3-27b-it-qat",
            L"qwen/qwen3.6-27b",
            L"mistralai/devstral-small-2-2512"
        };
    }

    // Returns a list of installed Ollama vision model identifiers (queries live /api/tags with curated fallback)
    std::vector<std::wstring> OcrModelManager::GetOllamaModels() {
        // Resolve configured Ollama endpoint
        EndpointParts olEp = Config::Instance().GetOllamaEndpointParts();
        // Attempt live query of /api/tags
        std::string body = HttpGetString(olEp.host, olEp.port, L"/api/tags", 2500);
        // Vector accumulating discovered model tags
        std::vector<std::wstring> liveModels;
        // Extract each "name" field cleanly
        size_t pos = 0;
        while (pos < body.size()) {
            size_t kPos = body.find("\"name\"", pos);
            if (kPos == std::string::npos) break;
            std::string name = ExtractJsonStringField(body, "name", kPos);
            if (!name.empty()) liveModels.push_back(Utf8ToWide(name));
            pos = kPos + 6;
        }
        // Return live tags when available
        if (!liveModels.empty()) return liveModels;
        // Fallback curated list when Ollama is offline
        return { L"minicpm-v", L"gemma4:12b", L"qwen2.5vl" };
    }

    // Queries the LM Studio /api/v0/models endpoint to retrieve the active model loaded in VRAM
    std::wstring OcrModelManager::GetCurrentlyLoadedLmStudioModel() const {
        // Resolve configured LM Studio endpoint
        EndpointParts lmsEp = Config::Instance().GetLmStudioEndpointParts();
        // Fetch live models state JSON from LM Studio v0 management API
        std::string body = HttpGetString(lmsEp.host, lmsEp.port, L"/api/v0/models", 3000);
        // Return empty string if server did not return a JSON body
        if (body.empty()) return L"";

        // Scan through all loaded model entries in the JSON array using brace-depth tracking (handles nested JSON objects!)
        size_t searchFrom = 0;
        while (searchFrom < body.size()) {
            size_t s1 = body.find("\"state\": \"loaded\"", searchFrom);
            size_t s2 = body.find("\"state\":\"loaded\"", searchFrom);
            size_t statePos = (s1 != std::string::npos && (s2 == std::string::npos || s1 < s2)) ? s1 : s2;
            if (statePos == std::string::npos) break;

            // Walk backward with brace-depth balancing to find enclosing model object start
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
            // Walk forward with brace-depth balancing to find enclosing model object end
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
            // Extract balanced model object and parse its id
            if (blockStart != std::string::npos && blockEnd != std::string::npos && blockEnd > blockStart) {
                std::string modelObj = body.substr(blockStart, blockEnd - blockStart + 1);
                std::string loadedId = ExtractJsonStringField(modelObj, "id");
                if (!loadedId.empty()) return Utf8ToWide(loadedId);
            }
            searchFrom = statePos + 15;
        }
        return L"";
    }

    // Verifies whether a specific target model is currently loaded in LM Studio VRAM within safe 8GB-GPU context bounds
    bool OcrModelManager::IsLmStudioModelLoaded(const std::wstring& targetModel) const {
        // Resolve configured LM Studio endpoint
        EndpointParts lmsEp = Config::Instance().GetLmStudioEndpointParts();
        // Fetch live models state JSON from LM Studio v0 management API
        std::string body = HttpGetString(lmsEp.host, lmsEp.port, L"/api/v0/models", 3000);
        if (body.empty()) return false;

        // Scan through loaded model entries with balanced brace-depth extraction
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
                std::string modelObj = body.substr(blockStart, blockEnd - blockStart + 1);
                std::wstring loaded = Utf8ToWide(ExtractJsonStringField(modelObj, "id"));
                int loadedCtx = ExtractJsonIntField(modelObj, "loaded_context_length");

                bool idMatches = false;
                if (!loaded.empty()) {
                    if (targetModel.empty()) idMatches = true;
                    else if (_wcsicmp(loaded.c_str(), targetModel.c_str()) == 0) idMatches = true;
                    else if (loaded.find(targetModel) != std::wstring::npos || targetModel.find(loaded) != std::wstring::npos) idMatches = true;
                }
                if (idMatches) {
                    if (loadedCtx > 8192) return false;
                    return true;
                }
            }
            searchFrom = statePos + 15;
        }
        return false;
    }

    // Completely frees Ollama GPU VRAM allocations cleanly before switching VRAM ownership to LM Studio
    void OcrModelManager::ReleaseOllamaVram() {
        // Resolve configured Ollama endpoint
        EndpointParts olEp = Config::Instance().GetOllamaEndpointParts();
        // Track whether any active Ollama VRAM allocation was evicted
        bool evictedAny = false;

        // Check if Ollama daemon is responding
        if (ProbeEndpoint(olEp.host, olEp.port, L"/api/tags")) {
            // Query /api/ps to discover active models holding Ollama VRAM
            std::string psJson = HttpGetString(olEp.host, olEp.port, L"/api/ps", 2500);
            std::vector<std::string> modelsToEvict;
            // Scan in O(N) using startOffset (eliminates O(N^2) substr copies!)
            size_t searchPos = 0;
            while (searchPos < psJson.size()) {
                size_t keyPos = psJson.find("\"name\"", searchPos);
                if (keyPos == std::string::npos) break;
                std::string activeName = ExtractJsonStringField(psJson, "name", keyPos);
                if (!activeName.empty()) {
                    modelsToEvict.push_back(activeName);
                    evictedAny = true;
                }
                searchPos = keyPos + 6;
            }

            // Send graceful keep_alive: 0 unload requests with properly escaped JSON model names
            for (const auto& m : modelsToEvict) {
                std::string payload = "{\"model\":\"" + EscapeJsonString(m) + "\",\"keep_alive\":0}";
                std::string dummy;
                HttpPostJson(olEp.host, olEp.port, L"/api/generate", payload, dummy, 4000);
            }

            // Give Ollama 600ms to release CUDA buffers gracefully before checking for stuck runner processes
            if (evictedAny) {
                Sleep(600);
                // Re-check /api/ps — only force-terminate llama-server.exe if graceful unload failed!
                std::string psAfter = HttpGetString(olEp.host, olEp.port, L"/api/ps", 1500);
                if (psAfter.find("\"name\"") != std::string::npos) {
                    HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
                    if (hSnap != INVALID_HANDLE_VALUE) {
                        PROCESSENTRY32W pe = {};
                        pe.dwSize = sizeof(pe);
                        if (Process32FirstW(hSnap, &pe)) {
                            do {
                                if (_wcsicmp(pe.szExeFile, L"llama-server.exe") == 0) {
                                    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
                                    if (hProc) {
                                        WCHAR szImgPath[MAX_PATH] = { 0 };
                                        DWORD dwSize = MAX_PATH;
                                        if (QueryFullProcessImageNameW(hProc, 0, szImgPath, &dwSize)) {
                                            std::wstring imgLower(szImgPath);
                                            for (auto& ch : imgLower) ch = std::towlower(ch);
                                            if (imgLower.find(L"ollama") != std::wstring::npos) {
                                                TerminateProcess(hProc, 0);
                                            }
                                        }
                                        CloseHandle(hProc);
                                    }
                                }
                            } while (Process32NextW(hSnap, &pe));
                        }
                        CloseHandle(hSnap);
                    }
                    // Allow WDDM to reclaim terminated runner pages
                    Sleep(600);
                }
            }
        }

        // Invalidate cached Ollama VRAM ownership state
        std::lock_guard<std::mutex> lock(m_stateMutex);
        if (m_activeVramEngine == OcrEngineType::OllamaVision) {
            m_activeVramEngine = OcrEngineType::AutoBest;
        }
        m_cachedOllamaModelTag.clear();
    }

    // Unloads all models from LM Studio GPU VRAM via lms CLI command
    void OcrModelManager::ReleaseLmStudioVram() {
        // Skip CLI invocation if LM Studio has no loaded model resident in VRAM
        if (GetCurrentlyLoadedLmStudioModel().empty()) {
            // Clear cached LM Studio VRAM state
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_cachedLmStudioLoadedModel.clear();
            if (m_activeVramEngine == OcrEngineType::LmStudioVision) m_activeVramEngine = OcrEngineType::AutoBest;
            return;
        }
        // Retrieve configured path to lms CLI tool safely under mutex
        std::wstring cliPath;
        {
            std::lock_guard<std::mutex> cfgLock(Config::Instance().configMutex);
            cliPath = Config::Instance().lmsCliPath;
        }
        // Check existence safely with std::error_code
        std::error_code ec;
        if (cliPath.empty() || !std::filesystem::exists(cliPath, ec) || ec) cliPath = L"lms.exe";
        // Construct safely quoted command line
        std::wstring cmd = QuoteWin32Arg(cliPath) + L" unload --all";
        std::vector<wchar_t> buf(cmd.begin(), cmd.end());
        buf.push_back(L'\0');

        STARTUPINFOW si = { sizeof(si) };
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi = { 0 };
        if (CreateProcessW(NULL, buf.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            // Wait up to 10 seconds and terminate on timeout so no CLI zombie lingers
            if (WaitForSingleObject(pi.hProcess, 10000) == WAIT_TIMEOUT) {
                TerminateProcess(pi.hProcess, 1);
                WaitForSingleObject(pi.hProcess, 1000);
            }
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            Sleep(600);
        }
        // Clear cached LM Studio VRAM state
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_cachedLmStudioLoadedModel.clear();
        if (m_activeVramEngine == OcrEngineType::LmStudioVision) m_activeVramEngine = OcrEngineType::AutoBest;
    }

    // Loads a specific vision AI model into LM Studio VRAM with configured 4k GPU accelerated context
    bool OcrModelManager::LoadLmStudioModel(const std::wstring& modelName, LogCallback logger) {
        // Normalize and validate LM Studio target model identifier
        std::wstring target = SanitizeLmStudioModelName(modelName);

        // Ensure LM Studio HTTP server is running (pass L"" so EnsureLmStudioRunning does not recurse!)
        if (!EnsureLmStudioRunning(L"", logger)) {
            if (logger) logger(L"[LM Studio] Error: LM Studio server is not responding.");
            return false;
        }

        // Verify if the requested model is already loaded in VRAM within safe 4k/8k GPU context bounds
        if (IsLmStudioModelLoaded(target)) {
            // Update active model setting cleanly (writes INI only if changed!)
            Config::Instance().SetLmStudioVisionModel(target);
            {
                std::lock_guard<std::mutex> lock(m_stateMutex);
                m_activeVramEngine = OcrEngineType::LmStudioVision;
                m_cachedLmStudioLoadedModel = target;
            }
            if (logger) logger(L"[LM Studio] Model " + target + L" is already loaded and ready in GPU VRAM (4k Context)!");
            return true;
        }

        // Evict competing Ollama VRAM only if not already owned exclusively by LM Studio
        {
            OcrEngineType curOwner;
            {
                std::lock_guard<std::mutex> lock(m_stateMutex);
                curOwner = m_activeVramEngine;
            }
            if (curOwner != OcrEngineType::LmStudioVision) ReleaseOllamaVram();
        }

        // Unload any other model or oversized-context instance from LM Studio before loading fresh 4k instance
        ReleaseLmStudioVram();

        if (logger) logger(L"[LM Studio] Loading model into GPU VRAM (4k GPU Accelerated Context): " + target + L"...");

        // Retrieve lms CLI path safely
        std::wstring cliPath;
        {
            std::lock_guard<std::mutex> cfgLock(Config::Instance().configMutex);
            cliPath = Config::Instance().lmsCliPath;
        }
        std::error_code ec;
        if (cliPath.empty() || !std::filesystem::exists(cliPath, ec) || ec) cliPath = L"lms.exe";

        // Build safely quoted CLI command: lms load <target> -c 4096 --parallel 1 --gpu max -y
        std::wstring loadCmd = QuoteWin32Arg(cliPath) + L" load " + QuoteWin32Arg(target) + L" -c 4096 --parallel 1 --gpu max -y";
        std::vector<wchar_t> loadBuf(loadCmd.begin(), loadCmd.end());
        loadBuf.push_back(L'\0');

        STARTUPINFOW si = { sizeof(si) };
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi = { 0 };

        if (!CreateProcessW(NULL, loadBuf.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            if (logger) logger(L"[LM Studio] Failed to spawn 'lms load' process.");
            return false;
        }

        // Wait up to 180 seconds for model weights to load into GPU memory
        DWORD waitRes = WaitForSingleObject(pi.hProcess, 180000);
        DWORD exitCode = 1;
        GetExitCodeProcess(pi.hProcess, &exitCode);
        if (waitRes == WAIT_TIMEOUT) {
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 1000);
        }
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);

        // Poll endpoint for up to 20 seconds confirming model has reached "loaded" state in VRAM
        bool modelReady = false;
        for (int i = 0; i < 20; ++i) {
            if (IsLmStudioModelLoaded(target)) {
                modelReady = true;
                break;
            }
            if (exitCode != 0 && i >= 2) break;
            Sleep(1000);
        }

        if (modelReady) {
            Config::Instance().SetLmStudioVisionModel(target);
            {
                std::lock_guard<std::mutex> lock(m_stateMutex);
                m_activeVramEngine = OcrEngineType::LmStudioVision;
                m_cachedLmStudioLoadedModel = target;
            }
            if (logger) logger(L"[LM Studio] Model " + target + L" successfully loaded into GPU VRAM (4k Context, 100% GPU)!");
            return true;
        } else {
            if (logger) logger(L"[LM Studio] Error: Could not load model '" + target + L"' into GPU VRAM (exit code " + std::to_wstring(exitCode) + L").");
            return false;
        }
    }

    // Pre-warms and loads an Ollama vision model into GPU VRAM
    bool OcrModelManager::LoadOllamaModel(const std::wstring& modelName, LogCallback logger) {
        if (!EnsureOllamaRunning(logger)) {
            if (logger) logger(L"[Ollama] Error: Ollama service is not running.");
            return false;
        }

        // Resolve requested model against actually installed Ollama tags
        std::string resolvedUtf8 = ResolveInstalledOllamaModel(modelName);
        std::wstring target = Utf8ToWide(resolvedUtf8);
        if (logger) logger(L"[Ollama] Pre-warming model into GPU VRAM: " + target + L"...");

        // Resolve configured Ollama endpoint
        EndpointParts olEp = Config::Instance().GetOllamaEndpointParts();
        // Construct properly escaped keep_alive payload
        std::string jsonPayload = "{\"model\":\"" + EscapeJsonString(resolvedUtf8) + "\",\"keep_alive\":\"10m\"}";
        std::string response;
        bool ok = HttpPostJson(olEp.host, olEp.port, L"/api/generate", jsonPayload, response, 90000);
        if (ok) {
            Config::Instance().SetOllamaVisionModel(target);
            {
                std::lock_guard<std::mutex> lock(m_stateMutex);
                m_activeVramEngine = OcrEngineType::OllamaVision;
                m_cachedOllamaModelTag = resolvedUtf8;
            }
            if (logger) logger(L"[Ollama] Model " + target + L" loaded into GPU VRAM successfully!");
            return true;
        }
        std::string errMsg = ExtractJsonStringField(response, "error");
        if (logger && !errMsg.empty()) logger(L"[Ollama] Error loading model: " + Utf8ToWide(errMsg));
        return false;
    }

    // Ensures Ollama daemon process is running (avoids redundant per-page LM Studio VRAM eviction probes!)
    bool OcrModelManager::EnsureOllamaRunning(LogCallback logger) {
        // Fast path: if Ollama already owns active VRAM and responds, skip eviction storm!
        bool needEvictLms = false;
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            needEvictLms = (m_activeVramEngine != OcrEngineType::OllamaVision);
        }
        if (needEvictLms) {
            // Free LM Studio VRAM allocations only when switching VRAM ownership to Ollama
            ReleaseLmStudioVram();
        }

        // Resolve configured Ollama endpoint
        EndpointParts olEp = Config::Instance().GetOllamaEndpointParts();
        // Check if Ollama service is already active and responding
        if (ProbeEndpoint(olEp.host, olEp.port, L"/api/tags")) {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_activeVramEngine = OcrEngineType::OllamaVision;
            return true;
        }

        // Check if auto-launching background services is permitted
        if (!Config::Instance().autoLaunchServices) {
            if (logger) logger(L"[Ollama] Service not running, and auto-launch is disabled.");
            return false;
        }

        if (logger) logger(L"[Ollama] Launching Ollama background service...");

        // Retrieve configured path to ollama.exe safely
        std::wstring exePath;
        {
            std::lock_guard<std::mutex> cfgLock(Config::Instance().configMutex);
            exePath = Config::Instance().ollamaExePath;
        }
        std::error_code ec;
        if (exePath.empty() || !std::filesystem::exists(exePath, ec) || ec) exePath = L"ollama.exe";

        // Build safely quoted command line
        std::wstring cmd = QuoteWin32Arg(exePath) + L" serve";
        std::vector<wchar_t> cmdBuffer(cmd.begin(), cmd.end());
        cmdBuffer.push_back(L'\0');

        STARTUPINFOW si = { sizeof(si) };
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi = { 0 };
        if (!CreateProcessW(NULL, cmdBuffer.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            if (logger) logger(L"[Ollama] Failed to create process: " + exePath);
            return false;
        }

        CloseHandle(pi.hThread);
        // Close any previously stored handle before overwriting (fixes handle leak!)
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            if (m_hOllamaProcess) CloseHandle(m_hOllamaProcess);
            m_hOllamaProcess = pi.hProcess;
        }

        // Poll endpoint for up to 15 seconds waiting for service startup
        for (int i = 0; i < 15; ++i) {
            Sleep(1000);
            if (ProbeEndpoint(olEp.host, olEp.port, L"/api/tags")) {
                std::lock_guard<std::mutex> lock(m_stateMutex);
                m_activeVramEngine = OcrEngineType::OllamaVision;
                if (logger) logger(L"[Ollama] Service is now active and ready!");
                return true;
            }
        }

        if (logger) logger(L"[Ollama] Timed out waiting for Ollama service to respond.");
        return false;
    }

    // Ensures LM Studio local inference server is running and targetModel loaded (uses VRAM ownership cache to skip per-page probes!)
    bool OcrModelManager::EnsureLmStudioRunning(const std::wstring& targetModel, LogCallback logger) {
        // Resolve sanitized model name upfront
        std::wstring modelToLoad = targetModel.empty() ? L"" : SanitizeLmStudioModelName(targetModel);
        // Fast path: if LM Studio already owns active VRAM and cached loaded model matches, skip per-page probe/eviction storm!
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            if (m_activeVramEngine == OcrEngineType::LmStudioVision &&
                !m_cachedLmStudioLoadedModel.empty() &&
                (modelToLoad.empty() || _wcsicmp(m_cachedLmStudioLoadedModel.c_str(), modelToLoad.c_str()) == 0)) {
                return true;
            }
        }

        // Evict competing Ollama VRAM only when switching VRAM ownership into LM Studio
        bool needEvictOllama = false;
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            needEvictOllama = (m_activeVramEngine != OcrEngineType::LmStudioVision);
        }
        if (needEvictOllama) {
            ReleaseOllamaVram();
        }

        // Resolve configured LM Studio endpoint
        EndpointParts lmsEp = Config::Instance().GetLmStudioEndpointParts();
        // Check if LM Studio server is already running
        bool serverRunning = ProbeEndpoint(lmsEp.host, lmsEp.port, L"/api/v0/models") ||
                             ProbeEndpoint(lmsEp.host, lmsEp.port, L"/v1/models");

        if (!serverRunning) {
            if (!Config::Instance().autoLaunchServices) {
                if (logger) logger(L"[LM Studio] Server not running, and auto-launch is disabled.");
                return false;
            }

            if (logger) logger(L"[LM Studio] Launching LM Studio server via CLI...");

            std::wstring cliPath;
            {
                std::lock_guard<std::mutex> cfgLock(Config::Instance().configMutex);
                cliPath = Config::Instance().lmsCliPath;
            }
            std::error_code ec;
            if (cliPath.empty() || !std::filesystem::exists(cliPath, ec) || ec) cliPath = L"lms.exe";

            // Build safely quoted launch command
            std::wstring cmd = QuoteWin32Arg(cliPath) + L" server start";
            std::vector<wchar_t> cmdBuffer(cmd.begin(), cmd.end());
            cmdBuffer.push_back(L'\0');

            STARTUPINFOW si = { sizeof(si) };
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION pi = { 0 };
            if (!CreateProcessW(NULL, cmdBuffer.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
                if (logger) logger(L"[LM Studio] Failed to launch server process: " + cliPath);
                return false;
            }

            CloseHandle(pi.hThread);
            // Close any previously stored handle before overwriting (fixes handle leak!)
            {
                std::lock_guard<std::mutex> lock(m_stateMutex);
                if (m_hLmStudioProcess) CloseHandle(m_hLmStudioProcess);
                m_hLmStudioProcess = pi.hProcess;
            }

            // Poll endpoint for up to 15 seconds
            for (int i = 0; i < 15; ++i) {
                Sleep(1000);
                if (ProbeEndpoint(lmsEp.host, lmsEp.port, L"/api/v0/models") ||
                    ProbeEndpoint(lmsEp.host, lmsEp.port, L"/v1/models")) {
                    serverRunning = true;
                    if (logger) logger(L"[LM Studio] Server successfully started and responding!");
                    break;
                }
            }
        }

        if (!serverRunning) {
            if (logger) logger(L"[LM Studio] Timed out waiting for LM Studio server to respond.");
            return false;
        }

        // Only load a model when caller explicitly supplied a non-empty targetModel
        if (!modelToLoad.empty()) {
            if (!IsLmStudioModelLoaded(modelToLoad)) {
                if (!LoadLmStudioModel(modelToLoad, logger)) return false;
            } else {
                // Record verified loaded model in cache so subsequent pages skip /api/v0/models probes
                std::lock_guard<std::mutex> lock(m_stateMutex);
                m_activeVramEngine = OcrEngineType::LmStudioVision;
                m_cachedLmStudioLoadedModel = modelToLoad;
            }
        }
        return true;
    }

    // Sends an HTTP POST request with a JSON payload reusing the persistent NO_PROXY WinHTTP session
    bool OcrModelManager::HttpPostJson(
        const std::wstring& host,
        unsigned short port,
        const std::wstring& path,
        const std::string& jsonPayload,
        std::string& outResponse,
        DWORD timeoutMs
    ) {
        // Clear output buffer upfront so early failures never leave stale response data
        outResponse.clear();
        // Reuse persistent NO_PROXY WinHTTP session for loopback calls
        HINTERNET hSession = static_cast<HINTERNET>(m_hWinHttpSession);
        bool ownsSession = false;
        if (!hSession || (host != L"127.0.0.1" && host != L"localhost")) {
            DWORD accessType = (host == L"127.0.0.1" || host == L"localhost") ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_DEFAULT_PROXY;
            hSession = WinHttpOpen(L"PdfOcrStudio/2.0", accessType, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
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

        // Apply per-request timeouts on hRequest (thread-safe on shared WinHTTP session)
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
        if (!bSend) {
            DWORD sendErr = GetLastError();
            WinHttpCloseHandle(hRequest);
            WinHttpCloseHandle(hConnect);
            if (ownsSession) WinHttpCloseHandle(hSession);
            SetLastError(sendErr);
            return false;
        }

        BOOL bRecv = WinHttpReceiveResponse(hRequest, NULL);
        if (!bRecv) {
            DWORD recvErr = GetLastError();
            WinHttpCloseHandle(hRequest);
            WinHttpCloseHandle(hConnect);
            if (ownsSession) WinHttpCloseHandle(hSession);
            SetLastError(recvErr);
            return false;
        }

        // Query HTTP status code and check WinHttpQueryHeaders return value
        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        bool hasStatus = WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                             WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX) == TRUE;

        // Read response body with fixed 16KB buffer and 32MB safety cap
        std::string responseBody;
        constexpr size_t kMaxPostRespBytes = 32ULL * 1024ULL * 1024ULL;
        char buffer[16384];
        DWORD bytesAvailable = 0;
        while (responseBody.size() < kMaxPostRespBytes && WinHttpQueryDataAvailable(hRequest, &bytesAvailable) && bytesAvailable > 0) {
            DWORD toRead = (bytesAvailable < sizeof(buffer)) ? bytesAvailable : static_cast<DWORD>(sizeof(buffer));
            DWORD bytesRead = 0;
            if (WinHttpReadData(hRequest, buffer, toRead, &bytesRead) && bytesRead > 0) {
                responseBody.append(buffer, bytesRead);
            } else {
                break;
            }
        }

        outResponse = std::move(responseBody);

        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        if (ownsSession) WinHttpCloseHandle(hSession);
        return (hasStatus && statusCode == 200 && !outResponse.empty());
    }

    // Automatically selects the best OCR model engine based on cached VRAM owner or configured service endpoints
    OcrEngineType OcrModelManager::SelectBestModelForLanguage(SupportedLanguage lang) const {
        // Fast path: reuse currently active VRAM engine without issuing per-page probes
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            if (m_activeVramEngine == OcrEngineType::LmStudioVision || m_activeVramEngine == OcrEngineType::OllamaVision) {
                return m_activeVramEngine;
            }
        }
        // Probe configured LM Studio endpoint first
        EndpointParts lmsEp = Config::Instance().GetLmStudioEndpointParts();
        if (ProbeEndpoint(lmsEp.host, lmsEp.port, L"/v1/models")) {
            return OcrEngineType::LmStudioVision;
        }
        // Probe configured Ollama endpoint second
        EndpointParts olEp = Config::Instance().GetOllamaEndpointParts();
        if (ProbeEndpoint(olEp.host, olEp.port, L"/api/tags")) {
            return OcrEngineType::OllamaVision;
        }
        // Default to LM Studio Vision engine
        return OcrEngineType::LmStudioVision;
    }

    // Overload 1: Performs OCR on an image file using default model name
    bool OcrModelManager::PerformOcr(
        const std::wstring& imagePath,
        SupportedLanguage targetLang,
        OcrEngineType requestedEngine,
        PageContent& outPageContent,
        LogCallback logger
    ) {
        // Forward call to full overload with empty specific model name
        return PerformOcr(imagePath, targetLang, requestedEngine, L"", outPageContent, logger);
    }

    // Unescapes TSV text encoded by hybrid_pipeline.tsv_escape (\\t -> \t, \\n -> \n, \\\\ -> \\)
    static std::string UnescapeTsvText(const std::string& raw) {
        // Output unescaped UTF-8 string
        std::string out;
        // Pre-allocate capacity
        out.reserve(raw.size());
        // Walk characters interpreting backslash escapes
        for (size_t i = 0; i < raw.size(); ++i) {
            // Check escape prefix
            if (raw[i] == '\\' && i + 1 < raw.size()) {
                // Next escaped token
                char nxt = raw[++i];
                // Restore tab character (used for split left-right headers)
                if (nxt == 't') out.push_back('\t');
                // Restore newline character
                else if (nxt == 'n') out.push_back('\n');
                // Restore literal backslash
                else if (nxt == '\\') out.push_back('\\');
                // Preserve unrecognized escape literally
                else { out.push_back('\\'); out.push_back(nxt); }
            } else {
                // Append normal byte
                out.push_back(raw[i]);
            }
        }
        // Return unescaped string
        return out;
    }

    // Splits a single TSV line strictly on '\t' preserving exact column positions (including empty columns)
    static std::vector<std::string> SplitTsvFields(const std::string& line) {
        // Result vector of fields
        std::vector<std::string> fields;
        // Strip trailing CR if present
        std::string clean = line;
        if (!clean.empty() && clean.back() == '\r') clean.pop_back();
        // Split on tab characters
        size_t start = 0;
        while (true) {
            size_t tab = clean.find('\t', start);
            if (tab == std::string::npos) {
                fields.push_back(clean.substr(start));
                break;
            }
            fields.push_back(clean.substr(start, tab - start));
            start = tab + 1;
        }
        // Return parsed fields
        return fields;
    }

    // Executes Stage-1 local hybrid analysis (native vector text, Tesseract word OCR, table lines, bands, draft markdown)
    bool OcrModelManager::RunStage1Analysis(
        const std::wstring& pdfPath,
        int pageNumber,
        const std::wstring& imagePath,
        SupportedLanguage lang,
        const std::wstring& outDir,
        std::map<std::string, std::string>& outSummary,
        std::wstring& outDraftMarkdown,
        std::wstring& outHintText,
        LogCallback logger
    ) {
        // Clear output containers before execution so stale values cannot bleed through
        outSummary.clear();
        outDraftMarkdown.clear();
        outHintText.clear();

        // Clean any stale Stage-1 folder from a previous PDF before creating fresh directory
        std::error_code ec;
        std::filesystem::remove_all(outDir, ec);
        ec.clear();
        std::filesystem::create_directories(outDir, ec);

        // Resolve local tessdata directory and portable tesseract.exe dynamically relative to executable
        std::wstring tessdataDir = Config::Instance().ResolveTessdataDir();
        std::wstring tesseractExe = Config::Instance().ResolveTesseractExe();
        // Convert target language enum to ISO code string
        std::string langCode = LanguageToCode(lang);

        // Log pre-analysis start
        if (logger) logger(L"[Stage 1] Running local pre-analysis (Native PDF Text + Tesseract OCR + Table Lines)...");

        // Priority 1: Use persistent Python worker (0ms cold start + cached open PDF handle!)
        bool workerOk = false;
        {
            std::ostringstream reqSs;
            // Construct analyze-page JSON request passing pdfPath and 1-based pageNumber
            reqSs << "{\"cmd\":\"analyze-page\","
                  << "\"pdf\":\"" << WorkerEscapeJson(WorkerWideToUtf8(pdfPath)) << "\","
                  << "\"page\":" << (pageNumber > 0 ? pageNumber : 1) << ","
                  << "\"image\":\"" << WorkerEscapeJson(WorkerWideToUtf8(imagePath)) << "\","
                  << "\"lang\":\"" << WorkerEscapeJson(langCode) << "\","
                  << "\"outdir\":\"" << WorkerEscapeJson(WorkerWideToUtf8(outDir)) << "\","
                  << "\"tessdata\":\"" << WorkerEscapeJson(WorkerWideToUtf8(tessdataDir)) << "\","
                  << "\"tesseract\":\"" << WorkerEscapeJson(WorkerWideToUtf8(tesseractExe)) << "\"}";
            std::string respJson;
            // Invoke persistent worker with 45-second hard timeout
            if (m_pyWorker.SendRequest(reqSs.str(), respJson, 45000)) {
                workerOk = (respJson.find("\"ok\": true") != std::string::npos || respJson.find("\"ok\":true") != std::string::npos);
            }
        }

        // Priority 2: One-shot CLI fallback with proper quoting, exit-code check, and TerminateProcess on timeout
        if (!workerOk) {
            std::wstring pythonExe;
            {
                std::lock_guard<std::mutex> lock(Config::Instance().configMutex);
                pythonExe = Config::Instance().pythonExecutablePath;
            }
            std::wstring script = Config::Instance().ResolveStandaloneScriptPath();
            if (script.empty()) return false;

            // Assemble safely quoted CLI command including --pdf and --page
            std::wstring cmd;
            if (pythonExe.find(L"py.exe") != std::wstring::npos || pythonExe == L"py") {
                cmd = QuoteWin32Arg(pythonExe) + L" -3 " + QuoteWin32Arg(script) + L" analyze-page";
            } else {
                cmd = QuoteWin32Arg(pythonExe) + L" " + QuoteWin32Arg(script) + L" analyze-page";
            }
            if (!pdfPath.empty()) {
                cmd += L" --pdf " + QuoteWin32Arg(pdfPath) + L" --page " + std::to_wstring(pageNumber > 0 ? pageNumber : 1);
            }
            cmd += L" --image " + QuoteWin32Arg(imagePath) +
                   L" --lang " + QuoteWin32Arg(Utf8ToWide(langCode)) +
                   L" --outdir " + QuoteWin32Arg(outDir);
            if (!tessdataDir.empty()) cmd += L" --tessdata " + QuoteWin32Arg(tessdataDir);
            if (!tesseractExe.empty()) cmd += L" --tesseract " + QuoteWin32Arg(tesseractExe);

            std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
            cmdBuf.push_back(L'\0');

            STARTUPINFOW si = { sizeof(si) };
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION pi = { 0 };
            if (!CreateProcessW(NULL, cmdBuf.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
                return false;
            }
            // Wait up to 45 seconds and kill hung child cleanly on timeout
            DWORD waitRes = WaitForSingleObject(pi.hProcess, 45000);
            DWORD exitCode = 1;
            if (waitRes != WAIT_OBJECT_0) {
                TerminateProcess(pi.hProcess, 1);
                WaitForSingleObject(pi.hProcess, 1000);
            } else {
                GetExitCodeProcess(pi.hProcess, &exitCode);
            }
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            // Abort cleanly if one-shot CLI failed with non-zero exit code
            if (waitRes != WAIT_OBJECT_0 || exitCode != 0) return false;
        }

        // Read summary.tsv from output directory safely
        std::wstring summaryPath = outDir + L"\\summary.tsv";
        if (std::filesystem::exists(summaryPath, ec) && !ec) {
            std::ifstream sf(summaryPath);
            std::string line;
            while (std::getline(sf, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                size_t tab = line.find('\t');
                if (tab != std::string::npos) {
                    outSummary[line.substr(0, tab)] = line.substr(tab + 1);
                }
            }
        }

        // Read draft.md from output directory safely
        std::wstring draftPath = outDir + L"\\draft.md";
        if (std::filesystem::exists(draftPath, ec) && !ec) {
            std::ifstream df(draftPath, std::ios::binary);
            std::string mdBytes((std::istreambuf_iterator<char>(df)), std::istreambuf_iterator<char>());
            outDraftMarkdown = NormalizeUnicodeNfc(Utf8ToWide(mdBytes));
        }

        // Prefer native text hint for scan_text_layer pages, otherwise clean filtered Tesseract hint
        std::wstring nativeHintPath = outDir + L"\\hint_native.txt";
        std::wstring tessHintPath = outDir + L"\\hint_tess.txt";
        std::wstring hintPath = (std::filesystem::exists(nativeHintPath, ec) && !ec && std::filesystem::file_size(nativeHintPath, ec) > 0) ? nativeHintPath : tessHintPath;
        if (std::filesystem::exists(hintPath, ec) && !ec) {
            std::ifstream hf(hintPath, std::ios::binary);
            std::string hBytes((std::istreambuf_iterator<char>(hf)), std::istreambuf_iterator<char>());
            outHintText = NormalizeUnicodeNfc(Utf8ToWide(hBytes));
        }

        // Log pre-analysis summary
        if (logger && !outSummary.empty()) {
            std::wstringstream ss;
            ss << L"[Stage 1 Complete] Mode: " << Utf8ToWide(outSummary["mode"])
               << L" | Tesseract Conf: " << Utf8ToWide(outSummary["tessConf"]) << L"%"
               << L" | Lines: " << Utf8ToWide(outSummary["rows"])
               << L" | Tables: " << Utf8ToWide(outSummary["tables"])
               << L" | Bands: " << Utf8ToWide(outSummary["bands"]);
            logger(ss.str());
        }

        // Return true only when valid summary or draft was actually produced
        return (!outSummary.empty() || !outDraftMarkdown.empty());
    }

    // Parses layout.tsv PAGE/L records into structured PageContent elements with exact margins, tab stops, and typography
    bool OcrModelManager::LoadLayoutTsvToPageContent(
        const std::wstring& layoutTsvPath,
        PageContent& outContent
    ) {
        // Verify that layout file exists safely
        std::error_code ec;
        if (!std::filesystem::exists(layoutTsvPath, ec) || ec) return false;
        std::ifstream lf(layoutTsvPath);
        if (!lf.is_open()) return false;

        // Clear existing page elements before populating
        outContent.elements.clear();
        // Track detected body font size for header promotion
        float bodyPt = 11.5f;

        std::string line;
        while (std::getline(lf, line)) {
            if (line.empty()) continue;
            // Parse strictly on '\t' so spaces inside text never break column alignment
            std::vector<std::string> cols = SplitTsvFields(line);
            if (cols.empty()) continue;
            const std::string& tag = cols[0];

            // Handle PAGE record: PAGE, leftNorm, rightEdgeNorm, bodyPt, pageWpt, pageHpt
            if (tag == "PAGE" && cols.size() >= 6) {
                try {
                    float leftNorm = std::stof(cols[1]);
                    float rightEdgeNorm = std::stof(cols[2]);
                    bodyPt = std::stof(cols[3]);
                    float wPt = std::stof(cols[4]);
                    float hPt = std::stof(cols[5]);
                    if (wPt > 50.0f && hPt > 50.0f) {
                        outContent.width = wPt;
                        outContent.height = hPt;
                    }
                    // Left margin is leftNorm * width; right margin is (1.0 - rightEdgeNorm) * width (fixes wrong rightMarginPt!)
                    outContent.leftMarginPt = (std::max)(18.0f, (std::min)(144.0f, leftNorm * outContent.width));
                    outContent.rightMarginPt = (std::max)(18.0f, (std::min)(144.0f, (1.0f - rightEdgeNorm) * outContent.width));
                } catch (...) {}
            // Handle L record: L, ri, x0, y0, x1, y1, font, conf, bold, align, splitNorm, tableIdx, escapedText
            } else if (tag == "L" && cols.size() >= 13) {
                try {
                    float x0Norm = std::stof(cols[2]);
                    float y0Norm = std::stof(cols[3]);
                    float x1Norm = std::stof(cols[4]);
                    float y1Norm = std::stof(cols[5]);
                    float ptSize = std::stof(cols[6]);
                    float conf = std::stof(cols[7]);
                    int isBoldInt = std::stoi(cols[8]);
                    char alignCh = cols[9].empty() ? 'L' : cols[9][0];
                    float splitNorm = std::stof(cols[10]);
                    int tableIdx = std::stoi(cols[11]);
                    // Skip lines belonging to tables (tables are loaded cleanly from draft.md + T records)
                    if (tableIdx >= 0) continue;
                    // Unescape TSV text so \t becomes a real tab character for DocxBuilder split-header rendering!
                    std::wstring rowText = NormalizeUnicodeNfc(Utf8ToWide(UnescapeTsvText(cols[12])));
                    if (rowText.empty()) continue;

                    TextBlock tb;
                    tb.text = rowText;
                    tb.x0 = x0Norm * outContent.width;
                    tb.y0 = y0Norm * outContent.height;
                    tb.x1 = x1Norm * outContent.width;
                    tb.y1 = y1Norm * outContent.height;
                    tb.fontSize = (ptSize >= 7.0f && ptSize <= 36.0f) ? ptSize : bodyPt;
                    // Clamp negative unknown confidence (-1.0) safely to 1.0
                    tb.confidence = (conf >= 0.0f) ? (std::min)(1.0f, conf / 100.0f) : 1.0f;
                    tb.isBold = (isBoldInt != 0);
                    // Promote noticeably larger lines to headers so DocxBuilder preserves detected font size
                    tb.isHeader = (tb.fontSize >= bodyPt * 1.15f);
                    // Convert normalized split fraction (0..1) to points relative to printable area
                    tb.splitPosPt = (splitNorm > 0.0f && splitNorm < 1.0f) ? (splitNorm * outContent.width - outContent.leftMarginPt) : -1.0f;
                    // Calculate paragraph indentation relative to left page margin
                    if (tb.x0 > outContent.leftMarginPt + 4.0f) {
                        tb.leftIndentPt = tb.x0 - outContent.leftMarginPt;
                    }
                    // Map alignment character
                    if (alignCh == 'C') tb.alignment = TextAlignment::Center;
                    else if (alignCh == 'R') tb.alignment = TextAlignment::Right;
                    else if (alignCh == 'J') tb.alignment = TextAlignment::Justify;
                    else tb.alignment = TextAlignment::Left;

                    DocumentElement de;
                    de.isTable = false;
                    de.text = tb;
                    outContent.elements.push_back(de);
                } catch (...) {}
            }
        }
        return !outContent.elements.empty();
    }

    // Enriches existing PageContent table elements with exact proportional column widths (in OpenXML twips) from layout.tsv T records
    void OcrModelManager::EnrichPageElementsFromLayoutTsv(
        const std::wstring& layoutTsvPath,
        PageContent& outContent
    ) {
        // Verify that layout file exists safely
        std::error_code ec;
        if (!std::filesystem::exists(layoutTsvPath, ec) || ec) return;
        std::ifstream lf(layoutTsvPath);
        if (!lf.is_open()) return;

        // Compute usable printable page width in twips (pageWidthPt - leftMargin - rightMargin) * 20
        float pageW = (outContent.width > 100.0f) ? outContent.width : 595.0f;
        float leftM = (outContent.leftMarginPt >= 18.0f && outContent.leftMarginPt <= 144.0f) ? outContent.leftMarginPt : 72.0f;
        float rightM = (outContent.rightMarginPt >= 18.0f && outContent.rightMarginPt <= 144.0f) ? outContent.rightMarginPt : 72.0f;
        // Printable width in twips (A4 with 1" margins = 9026 twips)
        int usableTwips = static_cast<int>((std::max)(300.0f, pageW - leftM - rightM) * 20.0f);

        // Container holding computed proportional column widths (in twips) for each detected table
        std::vector<std::vector<int>> detectedTables;
        std::string line;
        while (std::getline(lf, line)) {
            if (line.empty()) continue;
            std::vector<std::string> cols = SplitTsvFields(line);
            // Parse PAGE record first so usableTwips matches real page dimensions
            if (cols.size() >= 6 && cols[0] == "PAGE") {
                try {
                    float lNorm = std::stof(cols[1]);
                    float rEdge = std::stof(cols[2]);
                    float wPt = std::stof(cols[4]);
                    float hPt = std::stof(cols[5]);
                    if (wPt > 100.0f && hPt > 100.0f) {
                        outContent.width = wPt;
                        outContent.height = hPt;
                        outContent.leftMarginPt = (std::max)(18.0f, (std::min)(144.0f, lNorm * wPt));
                        outContent.rightMarginPt = (std::max)(18.0f, (std::min)(144.0f, (1.0f - rEdge) * wPt));
                        usableTwips = static_cast<int>((std::max)(300.0f, wPt - outContent.leftMarginPt - outContent.rightMarginPt) * 20.0f);
                    }
                } catch (...) {}
            // Parse exact 8-field T record: T, ti, x0, y0, x1, y1, cols_fracs_csv, rows_fracs_csv
            } else if (cols.size() >= 7 && cols[0] == "T") {
                // Parse normalized vertical column boundary X fractions (e.g. "0.30325,0.40975,0.58225,...")
                std::vector<float> xs;
                std::istringstream cws(cols[6]);
                std::string tok;
                while (std::getline(cws, tok, ',')) {
                    try { xs.push_back(std::stof(tok)); } catch (...) {}
                }
                // Convert >= 2 boundary X positions into proportional column widths summing to usableTwips
                if (xs.size() >= 2) {
                    float totalSpan = xs.back() - xs.front();
                    if (totalSpan > 0.05f) {
                        std::vector<int> colWidths;
                        int runningSum = 0;
                        for (size_t c = 0; c + 1 < xs.size(); ++c) {
                            float frac = (xs[c + 1] - xs[c]) / totalSpan;
                            int wTwips = (std::max)(480, static_cast<int>(frac * usableTwips));
                            colWidths.push_back(wTwips);
                            runningSum += wTwips;
                        }
                        // Normalize sum cleanly to exact usableTwips so tables never overflow page margins
                        if (runningSum > 0 && !colWidths.empty()) {
                            int adjustedSum = 0;
                            for (size_t c = 0; c < colWidths.size(); ++c) {
                                if (c + 1 == colWidths.size()) {
                                    colWidths[c] = (std::max)(480, usableTwips - adjustedSum);
                                } else {
                                    colWidths[c] = (std::max)(480, static_cast<int>(static_cast<long long>(colWidths[c]) * usableTwips / runningSum));
                                    adjustedSum += colWidths[c];
                                }
                            }
                            detectedTables.push_back(colWidths);
                        }
                    }
                }
            }
        }

        if (detectedTables.empty()) return;

        // Assign detected proportional twip grids ONLY when column count matches (prevents truncating cells!)
        size_t tIdx = 0;
        for (auto& elem : outContent.elements) {
            if (elem.isTable && tIdx < detectedTables.size()) {
                size_t maxCols = 0;
                for (const auto& r : elem.table.rows) {
                    if (r.cells.size() > maxCols) maxCols = r.cells.size();
                }
                if (detectedTables[tIdx].size() == maxCols) {
                    elem.table.gridColsTwips = detectedTables[tIdx];
                }
                tIdx++;
            }
        }
    }

    // Sends a tiny zoomed crop image to the active Vision AI to verify a suspect numeric/date/citation token
    bool OcrModelManager::VerifyZoomedCropWithVision(
        const std::wstring& cropPath,
        const std::wstring& suspectToken,
        OcrEngineType activeEngine,
        const std::wstring& activeModel,
        std::wstring& outVerifiedToken
    ) {
        // Only run zoom-check when a Vision LLM engine is active
        if (activeEngine != OcrEngineType::LmStudioVision && activeEngine != OcrEngineType::OllamaVision) return false;
        // Encode small crop image without aggressive downscaling
        std::string b64Crop;
        if (!PrepareOptimizedImageBase64(cropPath, 1024, b64Crop)) return false;

        // Ultra-concise verification prompt requesting ONLY the exact text in the cropped box
        std::string prompt =
            "Read the exact digits, date, or number shown in this zoomed document crop. "
            "Stage-1 OCR guessed: \"" + WideToUtf8(suspectToken) + "\". "
            "Output ONLY the exact characters visible in the crop (no explanation, no quotes, no markdown).";

        std::string respJson;
        std::string content;
        if (activeEngine == OcrEngineType::LmStudioVision) {
            EndpointParts lmsEp = Config::Instance().GetLmStudioEndpointParts();
            std::string modelUtf8 = EscapeJsonString(WideToUtf8(SanitizeLmStudioModelName(activeModel)));
            std::ostringstream ss;
            ss << "{\"model\":\"" << modelUtf8 << "\",\"messages\":[{\"role\":\"user\",\"content\":["
               << "{\"type\":\"text\",\"text\":\"" << EscapeJsonString(prompt) << "\"},"
               << "{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:image/jpeg;base64," << b64Crop << "\"}}]}],"
               << "\"temperature\":0.0,\"reasoning_effort\":\"none\",\"max_tokens\":48}";
            if (!HttpPostJson(lmsEp.host, lmsEp.port, L"/v1/chat/completions", ss.str(), respJson, 30000)) return false;
            content = StripOuterMarkdownFence(ExtractJsonStringField(respJson, "content"));
        } else {
            EndpointParts olEp = Config::Instance().GetOllamaEndpointParts();
            std::string modelUtf8;
            {
                std::lock_guard<std::mutex> lock(m_stateMutex);
                modelUtf8 = m_cachedOllamaModelTag;
            }
            if (modelUtf8.empty()) modelUtf8 = ResolveInstalledOllamaModel(activeModel);
            bool isThink = (modelUtf8.find("gemma4") != std::string::npos || modelUtf8.find("qwen3") != std::string::npos);
            std::ostringstream ss;
            ss << "{\"model\":\"" << EscapeJsonString(modelUtf8) << "\",\"prompt\":\"" << EscapeJsonString(prompt)
               << "\",\"images\":[\"" << b64Crop << "\"]," << (isThink ? "\"think\":false," : "")
               << "\"stream\":false,\"options\":{\"temperature\":0.0,\"num_ctx\":2048,\"num_predict\":48}}";
            if (!HttpPostJson(olEp.host, olEp.port, L"/api/generate", ss.str(), respJson, 30000)) return false;
            content = StripOuterMarkdownFence(ExtractJsonStringField(respJson, "response"));
        }

        // Trim whitespace and reject multi-line/hallucinated answers
        size_t s = content.find_first_not_of(" \t\r\n\"'");
        if (s == std::string::npos) return false;
        size_t e = content.find_last_not_of(" \t\r\n\"'");
        std::string trimmed = content.substr(s, e - s + 1);
        if (trimmed.empty() || trimmed.size() > 48 || trimmed.find('\n') != std::string::npos) return false;
        outVerifiedToken = NormalizeUnicodeNfc(Utf8ToWide(trimmed));
        return !outVerifiedToken.empty();
    }

    // Runs a real crop-zoom self-verification pass on low-confidence numeric/date/citation spans from layout.tsv W records
    void OcrModelManager::PerformNumericSelfVerification(
        const std::wstring& imagePath,
        const std::wstring& stageDir,
        OcrEngineType activeEngine,
        const std::wstring& activeModel,
        PageContent& pageContent,
        LogCallback logger
    ) {
        if (pageContent.fullExtractedText.empty()) return;

        // Regex matching ASCII + Devanagari digits (०-९), dates, rupee amounts, and case/section numbers
        static const std::wregex s_numEntity(L"[0-9\u0966-\u096F]{2,}([./:-][0-9\u0966-\u096F]+)*");
        // Parse W (Word) records from layout.tsv to find low-confidence numeric spans (including inside tables!)
        struct SuspectSpan {
            float x0, y0, x1, y1, conf;
            std::wstring text;
        };
        std::vector<SuspectSpan> suspects;
        std::wstring layoutPath = stageDir + L"\\layout.tsv";
        std::error_code ec;
        if (std::filesystem::exists(layoutPath, ec) && !ec) {
            std::ifstream lf(layoutPath);
            std::string line;
            while (std::getline(lf, line)) {
                if (line.size() < 3 || line[0] != 'W' || line[1] != '\t') continue;
                std::vector<std::string> cols = SplitTsvFields(line);
                if (cols.size() < 8) continue;
                try {
                    float x0 = std::stof(cols[2]);
                    float y0 = std::stof(cols[3]);
                    float x1 = std::stof(cols[4]);
                    float y1 = std::stof(cols[5]);
                    float conf = std::stof(cols[6]);
                    std::wstring wTxt = NormalizeUnicodeNfc(Utf8ToWide(UnescapeTsvText(cols[7])));
                    // Flag low-confidence (< 75%) numeric tokens that also appear verbatim in current transcription
                    if (conf >= 0.0f && conf < 75.0f && std::regex_search(wTxt, s_numEntity) &&
                        pageContent.fullExtractedText.find(wTxt) != std::wstring::npos) {
                        // Pad bounding box slightly for full digit context during zoomed crop
                        float padX = 0.025f;
                        float padY = 0.010f;
                        suspects.push_back({ (std::max)(0.0f, x0 - padX), (std::max)(0.0f, y0 - padY),
                                             (std::min)(1.0f, x1 + padX), (std::min)(1.0f, y1 + padY), conf, wTxt });
                    }
                } catch (...) {}
            }
        }

        // Count total numeric entities for telemetry
        int entityCount = 0;
        for (std::wsregex_iterator it(pageContent.fullExtractedText.begin(), pageContent.fullExtractedText.end(), s_numEntity), end; it != end; ++it) {
            entityCount++;
        }

        // Cap zoom verification to 4 lowest-confidence numeric suspects per page to keep latency bounded
        int patchedCount = 0;
        if (!suspects.empty() && (activeEngine == OcrEngineType::LmStudioVision || activeEngine == OcrEngineType::OllamaVision)) {
            std::sort(suspects.begin(), suspects.end(), [](const SuspectSpan& a, const SuspectSpan& b) { return a.conf < b.conf; });
            if (suspects.size() > 4) suspects.resize(4);

            // Build boxes JSON array and request high-res Lanczos crops via persistent Python worker
            std::ostringstream reqSs;
            std::wstring cropDir = stageDir + L"\\verify_crops";
            reqSs << "{\"cmd\":\"crop-boxes\",\"image\":\"" << WorkerEscapeJson(WorkerWideToUtf8(imagePath))
                  << "\",\"outdir\":\"" << WorkerEscapeJson(WorkerWideToUtf8(cropDir)) << "\",\"boxes\":[";
            for (size_t i = 0; i < suspects.size(); ++i) {
                if (i > 0) reqSs << ",";
                reqSs << "[" << suspects[i].x0 << "," << suspects[i].y0 << "," << suspects[i].x1 << "," << suspects[i].y1 << "]";
            }
            reqSs << "]}";

            std::string respJson;
            if (m_pyWorker.SendRequest(reqSs.str(), respJson, 15000) &&
                (respJson.find("\"ok\": true") != std::string::npos || respJson.find("\"ok\":true") != std::string::npos)) {
                // Verify each generated crop_<i>.jpg and patch confirmed numeric corrections cleanly
                for (size_t i = 0; i < suspects.size(); ++i) {
                    std::wstring cropPath = cropDir + L"\\crop_" + std::to_wstring(i) + L".jpg";
                    if (!std::filesystem::exists(cropPath, ec) || ec) continue;
                    std::wstring verified;
                    if (VerifyZoomedCropWithVision(cropPath, suspects[i].text, activeEngine, activeModel, verified) &&
                        verified != suspects[i].text && std::regex_search(verified, s_numEntity)) {
                        // Patch confirmed numeric fix in fullExtractedText
                        size_t pos = pageContent.fullExtractedText.find(suspects[i].text);
                        if (pos != std::wstring::npos) {
                            pageContent.fullExtractedText.replace(pos, suspects[i].text.size(), verified);
                            patchedCount++;
                        }
                    }
                }
                // Re-parse updated Markdown if any numeric corrections were applied
                if (patchedCount > 0) {
                    ParseFormattedMarkdownToElements(pageContent.fullExtractedText, pageContent);
                    EnrichPageElementsFromLayoutTsv(layoutPath, pageContent);
                }
            }
        }

        // Report honest verification summary
        if (logger && (entityCount > 0 || patchedCount > 0)) {
            std::wstringstream ss;
            ss << L"[Numeric Verification] Audited " << entityCount << L" numeric/date spans";
            if (!suspects.empty()) ss << L" (" << suspects.size() << L" low-conf zoom-checked, " << patchedCount << L" corrected)";
            ss << L".";
            logger(ss.str());
        }
    }

    // Extracts the last 3 non-empty lines or active table headers in FORWARD reading order as sliding context for Page i+1
    void OcrModelManager::ComputeTrailingContext(PageContent& pageContent) {
        // Collect candidate lines from the end, then emit in chronological (forward) order!
        std::vector<std::wstring> tailLines;
        for (int idx = static_cast<int>(pageContent.elements.size()) - 1; idx >= 0 && tailLines.size() < 3; --idx) {
            const auto& elem = pageContent.elements[idx];
            if (elem.isTable && !elem.table.rows.empty()) {
                std::wstringstream tss;
                tss << L"[Table Active Columns]: ";
                for (size_t c = 0; c < elem.table.rows[0].cells.size(); ++c) {
                    if (c > 0) tss << L" | ";
                    tss << elem.table.rows[0].cells[c].text;
                }
                tailLines.push_back(tss.str());
            } else if (!elem.isTable && !elem.text.text.empty()) {
                tailLines.push_back(elem.text.text);
            }
        }
        // Reverse collected tail so Page i+1 receives exact top-to-bottom reading order (fixes reversed context bug!)
        std::wstringstream outSs;
        for (auto it = tailLines.rbegin(); it != tailLines.rend(); ++it) {
            outSs << *it << L"\n";
        }
        pageContent.trailingContext = outSs.str();
    }

    // Overload 2: Performs two-stage Hybrid OCR (Stage-1 Local Analysis + Stage-2 Vision AI / Banding + Numeric Verification)
    bool OcrModelManager::PerformOcr(
        const std::wstring& imagePath,
        SupportedLanguage targetLang,
        OcrEngineType requestedEngine,
        const std::wstring& specificModelName,
        PageContent& outPageContent,
        LogCallback logger
    ) {
        // Detect explicit offline Tesseract selection (either via enum or "Tesseract" model label)
        bool forceOfflineTesseract = (requestedEngine == OcrEngineType::TesseractOffline) ||
                                     (_wcsicmp(specificModelName.c_str(), L"Tesseract") == 0);
        // Resolve effective primary engine
        OcrEngineType engineToUse = forceOfflineTesseract ? OcrEngineType::TesseractOffline : requestedEngine;
        if (engineToUse == OcrEngineType::AutoBest || engineToUse == OcrEngineType::HybridTwoStage) {
            engineToUse = SelectBestModelForLanguage(targetLang);
        }

        if (logger) {
            std::wstringstream ss;
            ss << L"[Model Router] Selected Engine: " << EngineToString(engineToUse);
            if (!specificModelName.empty() && !forceOfflineTesseract) ss << L" | Model: " << specificModelName;
            ss << L" | Target Script: " << LanguageToString(targetLang);
            logger(ss.str());
        }

        // Scope Stage-1 staging directory to this process PID and page number (cleaned inside RunStage1Analysis)
        std::wstring stageDir = Config::Instance().GetTempWorkingDir() + L"\\sess_" + std::to_wstring(GetCurrentProcessId()) +
                                L"\\stage1_p" + std::to_wstring(outPageContent.pageNumber);
        std::map<std::string, std::string> summary;
        std::wstring draftMd;
        std::wstring hintText;

        // Execute Stage 1: Native vector PDF text check + Tesseract OCR + Table line grid + Dense band planner
        bool stage1Ok = RunStage1Analysis(
            outPageContent.sourcePdfPath,
            outPageContent.pageNumber,
            imagePath,
            targetLang,
            stageDir,
            summary,
            draftMd,
            hintText,
            logger
        );

        // Parse Stage-1 mode and native quality (aligned at 0.55 threshold with hybrid_pipeline.py — zero dead zone!)
        std::string mode = summary["mode"];
        float nativeQuality = 0.0f;
        try { if (!summary["nativeQuality"].empty()) nativeQuality = std::stof(summary["nativeQuality"]); } catch (...) {}

        // Born-digital vector PDF fast path: 100% character fidelity & exact tables with 0s Vision latency
        if (mode == "digital" && nativeQuality >= 0.55f && !draftMd.empty()) {
            if (logger) logger(L"[Hybrid Fusion] Born-digital vector text detected (100% fidelity). Adopting native text & tables directly.");
            outPageContent.fullExtractedText = draftMd;
            // Parse draft.md first so native tables AND headings are preserved cleanly, then enrich with exact twip geometry
            ParseFormattedMarkdownToElements(draftMd, outPageContent);
            EnrichPageElementsFromLayoutTsv(stageDir + L"\\layout.tsv", outPageContent);
            ComputeTrailingContext(outPageContent);
            return true;
        }

        // Fast offline Tesseract 5.5.3 standalone route (honors user's explicit offline Tesseract selection!)
        if (engineToUse == OcrEngineType::TesseractOffline) {
            if (stage1Ok && !draftMd.empty()) {
                if (logger) logger(L"[Tesseract 5.5] Adopting offline Stage-1 Tesseract transcription (" + std::to_wstring(draftMd.size()) + L" chars).");
                outPageContent.fullExtractedText = draftMd;
                ParseFormattedMarkdownToElements(draftMd, outPageContent);
                EnrichPageElementsFromLayoutTsv(stageDir + L"\\layout.tsv", outPageContent);
                ComputeTrailingContext(outPageContent);
                return true;
            }
            // Fall through to EasyOCR if Tesseract returned empty
            return RunStandaloneIndicBackend(imagePath, targetLang, outPageContent, logger);
        }

        // Honor explicit Standalone Indic AI (EasyOCR) selection without hijacking into Tesseract draft!
        if (engineToUse == OcrEngineType::StandaloneIndicAI) {
            bool easyOk = RunStandaloneIndicBackend(imagePath, targetLang, outPageContent, logger);
            if (!easyOk && stage1Ok && !draftMd.empty()) {
                if (logger) logger(L"[Fallback] EasyOCR produced no text; adopting Stage-1 Tesseract draft.");
                outPageContent.fullExtractedText = draftMd;
                ParseFormattedMarkdownToElements(draftMd, outPageContent);
                easyOk = true;
            }
            if (easyOk) {
                EnrichPageElementsFromLayoutTsv(stageDir + L"\\layout.tsv", outPageContent);
                ComputeTrailingContext(outPageContent);
            }
            return easyOk;
        }

        // Check whether Stage-1 planned horizontal bands (bands.tsv) for ultra-dense Indic / A3 pages
        struct BandEntry { std::wstring imgPath; std::wstring hintPath; };
        std::vector<BandEntry> bands;
        std::error_code ec;
        std::wstring bandsTsv = stageDir + L"\\bands.tsv";
        if (std::filesystem::exists(bandsTsv, ec) && !ec && std::filesystem::file_size(bandsTsv, ec) > 0) {
            std::ifstream bf(bandsTsv);
            std::string bline;
            while (std::getline(bf, bline)) {
                auto cols = SplitTsvFields(bline);
                if (cols.size() >= 5) {
                    std::wstring bp = Utf8ToWide(cols[3]);
                    std::wstring hp = Utf8ToWide(cols[4]);
                    if (std::filesystem::exists(bp, ec) && !ec) {
                        bands.push_back({ bp, hp });
                    }
                }
            }
        }

        // Helper dispatching a single frame (full page or band) to Vision AI with Base64 reuse across LMS <-> Ollama fallback
        OcrEngineType succeededEngine = engineToUse;
        auto runVisionFrame = [&](const std::wstring& frameImg, const std::wstring& frameCtx, const std::wstring& frameHint, PageContent& frameOut) -> bool {
            // Prepare Base64 image ONCE so fallback from LM Studio to Ollama never re-decodes/re-encodes JPEG!
            std::string sharedB64;
            PrepareOptimizedImageBase64(frameImg, 1344, sharedB64);
            const std::string* pB64 = sharedB64.empty() ? nullptr : &sharedB64;

            if (engineToUse == OcrEngineType::LmStudioVision) {
                if (RunLmStudioVisionBackend(frameImg, targetLang, frameOut, logger, specificModelName, frameCtx, frameHint, pB64)) {
                    succeededEngine = OcrEngineType::LmStudioVision;
                    return true;
                }
                if (logger) logger(L"[Engine Fallback] LM Studio unavailable. Attempting Ollama Vision...");
                if (RunOllamaVisionBackend(frameImg, targetLang, frameOut, logger, L"", frameCtx, frameHint, pB64)) {
                    succeededEngine = OcrEngineType::OllamaVision;
                    return true;
                }
                return false;
            } else if (engineToUse == OcrEngineType::OllamaVision) {
                if (RunOllamaVisionBackend(frameImg, targetLang, frameOut, logger, specificModelName, frameCtx, frameHint, pB64)) {
                    succeededEngine = OcrEngineType::OllamaVision;
                    return true;
                }
                if (logger) logger(L"[Engine Fallback] Ollama unavailable. Attempting LM Studio Vision...");
                if (RunLmStudioVisionBackend(frameImg, targetLang, frameOut, logger, L"", frameCtx, frameHint, pB64)) {
                    succeededEngine = OcrEngineType::LmStudioVision;
                    return true;
                }
                return false;
            }
            return false;
        };

        // Execute Stage-2 Vision AI (either multi-band for dense pages or single high-clarity frame)
        bool success = false;
        if (bands.size() >= 2 && (engineToUse == OcrEngineType::LmStudioVision || engineToUse == OcrEngineType::OllamaVision)) {
            if (logger) logger(L"[Dense Banding] Processing " + std::to_wstring(bands.size()) + L" horizontal high-res bands for 2x-3x glyph clarity...");
            std::wstringstream mergedMd;
            std::wstring runningCtx = outPageContent.previousPageContext;
            bool allBandsOk = true;
            for (size_t bi = 0; bi < bands.size(); ++bi) {
                // Load band-restricted Tesseract hint
                std::wstring bandHint;
                if (std::filesystem::exists(bands[bi].hintPath, ec) && !ec) {
                    std::ifstream bhf(bands[bi].hintPath, std::ios::binary);
                    std::string bhBytes((std::istreambuf_iterator<char>(bhf)), std::istreambuf_iterator<char>());
                    bandHint = NormalizeUnicodeNfc(Utf8ToWide(bhBytes));
                }
                PageContent bandOut;
                if (!runVisionFrame(bands[bi].imgPath, runningCtx, bandHint, bandOut)) {
                    allBandsOk = false;
                    break;
                }
                if (bi > 0) mergedMd << L"\n\n";
                mergedMd << bandOut.fullExtractedText;
                // Forward trailing context from Band bi into Band bi+1
                ComputeTrailingContext(bandOut);
                if (!bandOut.trailingContext.empty()) runningCtx = bandOut.trailingContext;
            }
            if (allBandsOk) {
                outPageContent.fullExtractedText = NormalizeUnicodeNfc(mergedMd.str());
                ParseFormattedMarkdownToElements(outPageContent.fullExtractedText, outPageContent);
                success = true;
            }
        }

        // Standard single-frame Vision AI path when page was not banded (or banding fell back)
        if (!success && (engineToUse == OcrEngineType::LmStudioVision || engineToUse == OcrEngineType::OllamaVision)) {
            success = runVisionFrame(imagePath, outPageContent.previousPageContext, hintText, outPageContent);
        }

        // Fallback to Stage-1 Tesseract Draft if Vision AI was unavailable
        if (!success && stage1Ok && !draftMd.empty()) {
            if (logger) logger(L"[Hybrid Fallback] Vision AI unavailable; adopting Stage-1 Tesseract OCR draft (" + std::to_wstring(draftMd.size()) + L" chars).");
            outPageContent.fullExtractedText = draftMd;
            ParseFormattedMarkdownToElements(draftMd, outPageContent);
            succeededEngine = OcrEngineType::TesseractOffline;
            success = true;
        }

        // Fallback to Standalone EasyOCR if both Vision AI and Tesseract draft failed
        if (!success) {
            if (logger) logger(L"[Engine Fallback] Attempting Standalone Indic AI (EasyOCR)...");
            success = RunStandaloneIndicBackend(imagePath, targetLang, outPageContent, logger);
            if (success) succeededEngine = OcrEngineType::StandaloneIndicAI;
        }

        // Final fallback reports honest failure instead of writing fake placeholder text
        if (!success) {
            success = RunFallbackNativeBackend(imagePath, targetLang, outPageContent, logger);
        }

        // Post-process successful OCR: spatial table widths + numeric zoom verification + sliding context
        if (success) {
            EnrichPageElementsFromLayoutTsv(stageDir + L"\\layout.tsv", outPageContent);
            PerformNumericSelfVerification(imagePath, stageDir, succeededEngine, specificModelName, outPageContent, logger);
            ComputeTrailingContext(outPageContent);
        }

        return success;
    }

    // Builds a script-specific, layout-preserving Markdown OCR prompt tailored to the target language
    static std::string BuildStructuredOcrPrompt(
        SupportedLanguage lang,
        const std::wstring& prevPageContext = L"",
        const std::wstring& stage1Hint = L""
    ) {
        // String describing target script and orthographic diacritic rules
        std::string scriptSpec;
        // Select orthographic guidance matching the user's chosen script
        switch (lang) {
            // English Latin script configuration
            case SupportedLanguage::English:
                // Specify crisp Latin typography, legal citations, and punctuation rules
                scriptSpec = "English (Latin script, preserving exact capitalization, legal section symbols, dates, and punctuation)";
                // Exit switch
                break;
            // Hindi Devanagari script configuration
            case SupportedLanguage::Hindi:
                // Specify Devanagari matras, shirorekha, nukta, halant, chandrabindu, and conjuncts without isolated combining tokens
                scriptSpec = "Hindi (Devanagari script — preserve every vowel matra, anusvara, chandrabindu, visarga, halant, nukta, conjunct ligature, and numeral) and English";
                // Exit switch
                break;
            // Marathi Devanagari script configuration
            case SupportedLanguage::Marathi:
                // Specify Marathi Devanagari including eyelash-ra and retroflex lateral la
                scriptSpec = "Marathi (Devanagari script — preserve retroflex la, eyelash-ra, vowel matras, anusvara, halant, and conjuncts) and English";
                // Exit switch
                break;
            // Punjabi Gurmukhi script configuration
            case SupportedLanguage::Punjabi:
                // Specify Gurmukhi diacritics including tippi, bindi, addak, and pairin characters
                scriptSpec = "Punjabi (Gurmukhi script — preserve exact matras, tippi, bindi, addak, pairin/subjoined characters, and bindi-bearing letters) and English";
                // Exit switch
                break;
            // Gujarati script configuration
            case SupportedLanguage::Gujarati:
                // Specify Gujarati vowel signs, anusvara, and conjunct ligatures
                scriptSpec = "Gujarati (preserve exact Gujarati vowel signs/matras, anusvara, visarga, virama, and conjunct ligatures) and English";
                // Exit switch
                break;
            // Bangla / Bengali script configuration
            case SupportedLanguage::Bangla:
                // Specify Bangla hasanta, chandrabindu, ya-phala, ra-phala, and juktakshar conjuncts
                scriptSpec = "Bangla / Bengali (preserve exact kar/vowel signs, hasanta, chandrabindu, khanda-ta, ya-phala, ra-phala, and juktakshar conjuncts) and English";
                // Exit switch
                break;
            // Tamil script configuration
            case SupportedLanguage::Tamil:
                // Specify Tamil pulli, uyirmei vowel combinations, and Grantha letters
                scriptSpec = "Tamil (preserve exact pulli/virama, uyirmei vowel markers, aytham, and Grantha characters) and English";
                // Exit switch
                break;
            // Telugu script configuration
            case SupportedLanguage::Telugu:
                // Specify Telugu gunintalu vowel signs and ottulu subscript conjuncts
                scriptSpec = "Telugu (preserve exact gunintalu vowel signs, sunna, visarga, pollu, and subscript ottulu conjuncts) and English";
                // Exit switch
                break;
            // Kannada script configuration
            case SupportedLanguage::Kannada:
                // Specify Kannada kagunita vowel markers and ottakshara subscript conjuncts
                scriptSpec = "Kannada (preserve exact kagunita vowel signs, anusvara, visarga, halant, and subscript ottakshara conjuncts) and English";
                // Exit switch
                break;
            // AutoDetect or mixed Indic + English documents
            default:
                // Specify automatic detection across Indian scripts and English
                scriptSpec = "the original script(s) on the page (Devanagari/Hindi/Marathi, Gurmukhi/Punjabi, Gujarati, Bangla, Tamil, Telugu, Kannada, and/or English — preserving every native vowel diacritic/matra, halant, and conjunct)";
                // Exit switch
                break;
        }

        // Return structured, format-accurate OCR system instructions with numeral-script preservation & anti-hallucination rule
        std::string prompt =
            "You are a precision layout-preserving OCR engine. Transcribe ALL visible text from this document page image in " + scriptSpec + " with 100% character and layout fidelity.\n"
            "STRICT FORMATTING RULES:\n"
            "1. READING ORDER & HIERARCHY: Follow exact top-to-bottom reading order. Use `# ` for main document/court banner titles, `## ` for centered section headings (e.g., AFFIDAVIT / ANNEXURE), and `### ` for left-aligned subheadings.\n"
            "2. INLINE EMPHASIS & LEADERS: Wrap bold labels, party names, and emphasized headers in `**bold**`. Shorten long dotted or dashed leader lines to `...` (never repeat dots/dashes dozens of times).\n"
            "3. TABLES (CRITICAL): Render every tabular grid, index, or schedule using standard Markdown pipe tables (`| Col 1 | Col 2 | Col 3 |` followed by `|---|---|---|`). NEVER drop empty/blank cells — represent blank cells explicitly as `|   |` so every row has the exact same column count.\n"
            "4. CLAUSES, NUMERALS & SIGNATURES: Preserve exact numeral scripts (Devanagari ०-९ vs ASCII 0-9), legal abbreviations (`सं०`, `दि०`, `ह०/-`, `मु०`), paragraph numbering (`1.`, `1-`, `(a)`), dates, case numbers, stamps (`[Stamp: ...]`), and signature blocks (`Sd/-`, Advocate/Deponent) on separate lines.\n"
            "5. VERBATIM ONLY: Do NOT translate, summarize, or invent unreadable words — output `[illegible]` if ink is completely unreadable. Enclose your entire transcription inside a single ```markdown ... ``` block.";

        // Append sliding context window from previous page using UTF-8-safe tail truncation
        if (!prevPageContext.empty()) {
            prompt += "\n\nREAD-ONLY PREVIOUS PAGE CONTEXT (Use for continuity of table column count, party terminology, and clause numbering; do NOT re-transcribe):\n";
            std::string prevUtf8 = TruncateUtf8Tail(WideToUtf8(prevPageContext), 750);
            prompt += prevUtf8;
        }

        // Append clean filtered Stage-1 grounding hints using UTF-8-safe head truncation
        if (!stage1Hint.empty()) {
            prompt += "\n\nSTAGE-1 LOCAL OCR AUXILIARY REFERENCE (May contain scan noise; trust the page image whenever they conflict, especially for faded matras/digits):\n";
            std::string hintUtf8 = TruncateUtf8Head(WideToUtf8(stage1Hint), 1800);
            prompt += hintUtf8;
        }

        return prompt;
    }

    // Executes OCR transcription via Ollama Multimodal Vision API
    bool OcrModelManager::RunOllamaVisionBackend(
        const std::wstring& imagePath,
        SupportedLanguage lang,
        PageContent& outContent,
        LogCallback logger,
        const std::wstring& specificModel,
        const std::wstring& previousPageContext,
        const std::wstring& stage1Hint,
        const std::string* preEncodedB64
    ) {
        // Ensure Ollama service is active (VRAM eviction already handled once inside EnsureOllamaRunning!)
        if (!EnsureOllamaRunning(logger)) return false;

        // Reuse pre-encoded Base64 JPEG when supplied by PerformOcr fallback, avoiding double decode/encode!
        std::string localB64;
        const std::string* pB64 = preEncodedB64;
        if (!pB64 || pB64->empty()) {
            if (!PrepareOptimizedImageBase64(imagePath, 1344, localB64)) {
                if (logger) logger(L"[Ollama] Failed to prepare/downscale page image.");
                return false;
            }
            pB64 = &localB64;
        }

        // Resolve and cache verified Ollama vision model tag (avoids per-page GET /api/tags calls!)
        std::string modelName;
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            if (specificModel.empty() && !m_cachedOllamaModelTag.empty()) {
                modelName = m_cachedOllamaModelTag;
            }
        }
        if (modelName.empty()) {
            modelName = ResolveInstalledOllamaModel(specificModel);
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_cachedOllamaModelTag = modelName;
        }

        // Generate language-specific structured OCR prompt with sliding context and Stage-1 grounding
        std::string promptText = BuildStructuredOcrPrompt(lang, previousPageContext, stage1Hint);
        bool isThinkingModel = (modelName.find("gemma4") != std::string::npos || modelName.find("qwen3") != std::string::npos);

        // Construct Ollama API JSON payload with properly escaped modelName and gentle repeat_penalty 1.04
        std::ostringstream jsonSs;
        jsonSs << "{"
               << "\"model\":\"" << EscapeJsonString(modelName) << "\","
               << "\"prompt\":\"" << EscapeJsonString(promptText) << "\","
               << "\"images\":[\"" << *pB64 << "\"],"
               << (isThinkingModel ? "\"think\":false," : "")
               << "\"stream\":false,"
               << "\"options\":{\"temperature\":0.1,\"repeat_penalty\":1.04,\"num_ctx\":4096,\"num_predict\":2048}"
               << "}";

        if (logger) logger(L"[Ollama] Sending page to vision model: " + Utf8ToWide(modelName) + L"...");

        EndpointParts olEp = Config::Instance().GetOllamaEndpointParts();
        std::string responseJson;
        bool ok = HttpPostJson(olEp.host, olEp.port, L"/api/generate", jsonSs.str(), responseJson, 240000);
        DWORD httpErr = GetLastError();
        if (!ok || responseJson.empty()) {
            // Invalidate cached tag on error in case model list changed
            {
                std::lock_guard<std::mutex> lock(m_stateMutex);
                m_cachedOllamaModelTag.clear();
            }
            std::string errMsg = ExtractJsonStringField(responseJson, "error");
            if (!errMsg.empty()) {
                if (logger) logger(L"[Ollama] Error: " + Utf8ToWide(errMsg));
            } else {
                if (logger) logger(L"[Ollama] Request failed or timed out (WinHTTP code " + std::to_wstring(httpErr) + L").");
            }
            return false;
        }

        // Extract 'response' field ONLY (fall back to thinking strictly when response is completely empty)
        std::string content = ExtractJsonStringField(responseJson, "response");
        if (content.empty()) {
            std::string thinking = ExtractJsonStringField(responseJson, "thinking");
            if (!thinking.empty()) content = ExtractMarkdownFromReasoning(thinking);
        }
        if (content.empty()) {
            if (logger) logger(L"[Ollama] Model returned empty response content.");
            return false;
        }

        // Strip only outer ```markdown ... ``` wrapper fences (never truncate prose around inner code snippets!)
        content = StripOuterMarkdownFence(content);

        // Convert UTF-8 Markdown to NFC-canonicalized UTF-16 for crisp Devanagari/Indic shaping
        std::wstring rawText = NormalizeUnicodeNfc(Utf8ToWide(content));
        outContent.fullExtractedText = rawText;
        ParseFormattedMarkdownToElements(rawText, outContent);

        if (logger) logger(L"[Ollama] Page successfully transcribed via Vision AI (" + std::to_wstring(outContent.elements.size()) + L" elements).");
        return true;
    }

    // Executes OCR transcription via LM Studio OpenAI-compatible Vision API
    bool OcrModelManager::RunLmStudioVisionBackend(
        const std::wstring& imagePath,
        SupportedLanguage lang,
        PageContent& outContent,
        LogCallback logger,
        const std::wstring& specificModel,
        const std::wstring& previousPageContext,
        const std::wstring& stage1Hint,
        const std::string* preEncodedB64
    ) {
        // Sanitize and normalize LM Studio vision model identifier
        std::wstring model = SanitizeLmStudioModelName(specificModel);

        // Ensure LM Studio server is running and model is loaded cleanly in 4k GPU VRAM
        if (!EnsureLmStudioRunning(model, logger)) return false;

        // Reuse pre-encoded Base64 JPEG when supplied by PerformOcr
        std::string localB64;
        const std::string* pB64 = preEncodedB64;
        if (!pB64 || pB64->empty()) {
            if (!PrepareOptimizedImageBase64(imagePath, 1344, localB64)) {
                if (logger) logger(L"[LM Studio] Failed to prepare/downscale page image.");
                return false;
            }
            pB64 = &localB64;
        }

        std::string modelName = WideToUtf8(model);
        std::string promptText = BuildStructuredOcrPrompt(lang, previousPageContext, stage1Hint);

        // Helper building OpenAI-compatible chat completions payload with escaped modelName and gentle repeat_penalty 1.04
        auto buildPayload = [&](bool disableReasoning) -> std::string {
            std::ostringstream jsonSs;
            jsonSs << "{"
                   << "\"model\":\"" << EscapeJsonString(modelName) << "\","
                   << "\"messages\":[{"
                   << "\"role\":\"user\","
                   << "\"content\":["
                   << "{\"type\":\"text\",\"text\":\"" << EscapeJsonString(promptText) << "\"},"
                   << "{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:image/jpeg;base64," << *pB64 << "\"}}"
                   << "]"
                   << "}],"
                   << "\"temperature\":0.1,"
                   << "\"repeat_penalty\":1.04,"
                   << (disableReasoning ? "\"reasoning_effort\":\"none\"," : "")
                   << "\"max_tokens\":2048"
                   << "}";
            return jsonSs.str();
        };

        if (logger) logger(L"[LM Studio] Sending page to vision model: " + model + L" (4k GPU Accelerated Context)...");

        EndpointParts lmsEp = Config::Instance().GetLmStudioEndpointParts();
        std::string responseJson;
        bool ok = HttpPostJson(lmsEp.host, lmsEp.port, L"/v1/chat/completions", buildPayload(true), responseJson, 240000);
        DWORD httpErr = GetLastError();

        // Defensive retry without reasoning_effort if a non-reasoning model rejected that parameter
        if (!ok && responseJson.find("reasoning_effort") != std::string::npos) {
            responseJson.clear();
            ok = HttpPostJson(lmsEp.host, lmsEp.port, L"/v1/chat/completions", buildPayload(false), responseJson, 240000);
            httpErr = GetLastError();
        }

        if (!ok || responseJson.empty()) {
            // Invalidate cached VRAM model on error so next attempt re-verifies server state
            {
                std::lock_guard<std::mutex> lock(m_stateMutex);
                m_cachedLmStudioLoadedModel.clear();
            }
            std::string errMsg = ExtractJsonStringField(responseJson, "message");
            if (errMsg.empty()) errMsg = ExtractJsonStringField(responseJson, "error");
            if (!errMsg.empty()) {
                if (logger) logger(L"[LM Studio] Error: " + Utf8ToWide(errMsg));
            } else {
                if (logger) logger(L"[LM Studio] Request failed or timed out (WinHTTP code " + std::to_wstring(httpErr) + L").");
            }
            return false;
        }

        // Extract primary 'content' field; only fall back to reasoning_content if primary content is truly empty!
        std::string content = ExtractJsonStringField(responseJson, "content");
        if (content.empty()) {
            std::string reasoning = ExtractJsonStringField(responseJson, "reasoning_content");
            if (!reasoning.empty()) content = ExtractMarkdownFromReasoning(reasoning);
        }
        if (content.empty()) {
            if (logger) logger(L"[LM Studio] Model returned empty content.");
            return false;
        }

        // Strip only outer wrapper fences (preserving any inner content safely)
        content = StripOuterMarkdownFence(content);

        // Convert UTF-8 Markdown to NFC-canonicalized UTF-16 for crisp Devanagari/Indic shaping
        std::wstring rawText = NormalizeUnicodeNfc(Utf8ToWide(content));
        outContent.fullExtractedText = rawText;
        ParseFormattedMarkdownToElements(rawText, outContent);

        if (logger) logger(L"[LM Studio] Page successfully transcribed via Vision AI (" + std::to_wstring(outContent.elements.size()) + L" elements).");
        return true;
    }

    // Executes offline EasyOCR transcription via persistent Python worker (with --offline-only CLI fallback)
    bool OcrModelManager::RunStandaloneIndicBackend(
        const std::wstring& imagePath,
        SupportedLanguage lang,
        PageContent& outContent,
        LogCallback logger
    ) {
        // Unique per-process/per-page output path (prevents collisions and stale file reuse!)
        std::wstring outTextPath = Config::Instance().GetTempWorkingDir() + L"\\sess_" + std::to_wstring(GetCurrentProcessId()) +
                                   L"\\easyocr_p" + std::to_wstring(outContent.pageNumber) + L".txt";
        // Delete any pre-existing output file before launching OCR
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(outTextPath).parent_path(), ec);
        std::filesystem::remove(outTextPath, ec);
        std::string langCode = LanguageToCode(lang);

        if (logger) logger(L"[Standalone Indic] Running offline EasyOCR + CRAFT deep learning models...");

        // Priority 1: Use persistent Python worker (keeps EasyOCR 300MB weights cached in RAM across pages!)
        bool workerOk = false;
        {
            std::ostringstream reqSs;
            reqSs << "{\"cmd\":\"ocr-offline\","
                  << "\"image\":\"" << WorkerEscapeJson(WorkerWideToUtf8(imagePath)) << "\","
                  << "\"lang\":\"" << WorkerEscapeJson(langCode) << "\","
                  << "\"out\":\"" << WorkerEscapeJson(WorkerWideToUtf8(outTextPath)) << "\"}";
            std::string respJson;
            if (m_pyWorker.SendRequest(reqSs.str(), respJson, 120000)) {
                workerOk = (respJson.find("\"ok\": true") != std::string::npos || respJson.find("\"ok\":true") != std::string::npos);
            }
        }

        // Priority 2: One-shot CLI fallback passing --offline-only so it never wastes 240s retrying Ollama/LM Studio!
        if (!workerOk) {
            std::wstring pythonExe;
            {
                std::lock_guard<std::mutex> lock(Config::Instance().configMutex);
                pythonExe = Config::Instance().pythonExecutablePath;
            }
            std::wstring script = Config::Instance().ResolveStandaloneScriptPath();
            if (!script.empty()) {
                std::wstring cmd;
                if (pythonExe.find(L"py.exe") != std::wstring::npos || pythonExe == L"py") {
                    cmd = QuoteWin32Arg(pythonExe) + L" -3 " + QuoteWin32Arg(script) + L" ocr --offline-only";
                } else {
                    cmd = QuoteWin32Arg(pythonExe) + L" " + QuoteWin32Arg(script) + L" ocr --offline-only";
                }
                cmd += L" --image " + QuoteWin32Arg(imagePath) +
                       L" --lang " + QuoteWin32Arg(Utf8ToWide(langCode)) +
                       L" --out " + QuoteWin32Arg(outTextPath);

                std::vector<wchar_t> cmdBuffer(cmd.begin(), cmd.end());
                cmdBuffer.push_back(L'\0');

                STARTUPINFOW si = { sizeof(si) };
                si.dwFlags = STARTF_USESHOWWINDOW;
                si.wShowWindow = SW_HIDE;
                PROCESS_INFORMATION pi = { 0 };
                if (CreateProcessW(NULL, cmdBuffer.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
                    // Enforce 120-second hard timeout with TerminateProcess cleanup
                    if (WaitForSingleObject(pi.hProcess, 120000) != WAIT_OBJECT_0) {
                        TerminateProcess(pi.hProcess, 1);
                        WaitForSingleObject(pi.hProcess, 1000);
                    }
                    CloseHandle(pi.hProcess);
                    CloseHandle(pi.hThread);
                }
            }
        }

        // Read verified output text file safely
        if (std::filesystem::exists(outTextPath, ec) && !ec && std::filesystem::file_size(outTextPath, ec) > 0 && !ec) {
            std::ifstream f(outTextPath, std::ios::binary);
            std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            f.close();
            std::filesystem::remove(outTextPath, ec);

            std::wstring rawText = NormalizeUnicodeNfc(Utf8ToWide(content));
            if (!rawText.empty()) {
                outContent.fullExtractedText = rawText;
                ParseFormattedMarkdownToElements(rawText, outContent);
                return true;
            }
        }
        return false;
    }

    // Honest fallback handler reporting OCR failure instead of fabricating bogus placeholder content
    bool OcrModelManager::RunFallbackNativeBackend(
        const std::wstring& imagePath,
        SupportedLanguage lang,
        PageContent& outContent,
        LogCallback logger
    ) {
        // Log explicit diagnostic error so caller knows no OCR engine produced valid text
        if (logger) logger(L"[OCR Error] All OCR engines (Vision AI, Tesseract 5.5, EasyOCR) failed to extract text for: " + std::filesystem::path(imagePath).filename().wstring());
        // Return false honestly so failed pages are never masked as successful OCR
        return false;
    }

    // Checks whether a text line begins with a genuine legal clause number (excludes dates like 12-05-2024 and times like 10:30)
    static bool IsLegalParagraphStart(const std::wstring& str) {
        if (str.empty()) return false;
        // Check for common Hindi/English legal clause openings
        if (str.rfind(L"यह कि", 0) == 0 || str.rfind(L"प्रस्तर", 0) == 0 || str.rfind(L"That ", 0) == 0) return true;
        // Check parenthesized sub-clauses like "(a) ", "(i) ", "(1) "
        if (str.size() >= 4 && str[0] == L'(' && (str[2] == L')' || (str.size() >= 5 && str[3] == L')'))) {
            return true;
        }
        // Scan leading ASCII or Devanagari digits (at most 3 digits so years/dates don't match!)
        size_t i = 0;
        while (i < str.size() && i < 4 && (iswdigit(str[i]) || (str[i] >= 0x0966 && str[i] <= 0x096F))) i++;
        if (i > 0 && i <= 3 && i < str.size()) {
            wchar_t sep = str[i];
            if (sep == L'-' || sep == L'.' || sep == L')') {
                // Reject dates like "12-05-2024" or decimal numbers like "2.5" (delimiter must be followed by space or letter!)
                if (i + 1 >= str.size()) return false;
                wchar_t nextCh = str[i + 1];
                if (iswdigit(nextCh) || (nextCh >= 0x0966 && nextCh <= 0x096F)) return false;
                return true;
            }
        }
        return false;
    }

    // Checks whether a SHORT standalone line represents a formal legal signature block (never matches long body prose!)
    static bool IsSignatureLine(const std::wstring& line) {
        // Reject long narrative sentences or paragraphs ending in a full stop / Devanagari danda (U+0964)
        if (line.size() > 75) return false;
        if (!line.empty() && (line.back() == static_cast<wchar_t>(0x0964) || (line.back() == L'.' && line.size() > 35))) return false;
        return (line.find(L"ह०/-") != std::wstring::npos ||
                line.find(L"ह०") != std::wstring::npos ||
                line.find(L"Sd/-") != std::wstring::npos ||
                line.find(L"Sd/") != std::wstring::npos ||
                line.find(L"अधिवक्ता") != std::wstring::npos ||
                line.find(L"Counsel") != std::wstring::npos ||
                line.find(L"Advocate") != std::wstring::npos ||
                line.find(L"शपथकर्ता") != std::wstring::npos ||
                line.find(L"Deponent") != std::wstring::npos ||
                line.find(L"DEPONENT") != std::wstring::npos ||
                line.find(L"लिपिक") != std::wstring::npos ||
                line.find(L"शपथायुक्त") != std::wstring::npos);
    }

    // Checks whether a SHORT standalone line represents a court title or annexure heading (never matches body prose!)
    static bool IsCourtOrAnnexureHeading(const std::wstring& line) {
        // Reject long narrative sentences, numbered clauses, or sentences ending in Devanagari danda (U+0964)
        if (line.size() > 85 || IsLegalParagraphStart(line)) return false;
        if (!line.empty() && line.back() == static_cast<wchar_t>(0x0964)) return false;
        return (line.find(L"माननीय उच्च न्यायालय") != std::wstring::npos ||
                line.find(L"IN THE HON'BLE") != std::wstring::npos ||
                line.find(L"BEFORE THE") != std::wstring::npos ||
                line.find(L"IN THE COURT") != std::wstring::npos ||
                line.find(L"संलग्नक संख्या") != std::wstring::npos ||
                line.find(L"संलग्नकों का विवरण") != std::wstring::npos ||
                line.find(L"ANNEXURE NO") != std::wstring::npos ||
                line.find(L"ANNEXURE-") != std::wstring::npos ||
                line == L"सत्यापन" || line == L"**सत्यापन**" ||
                line == L"VERIFICATION" || line == L"**VERIFICATION**");
    }

    // Parses raw Markdown text into structured DocumentElement records (stateless, handles blank-line breaks, escaped pipes, header alignments)
    void OcrModelManager::ParseFormattedMarkdownToElements(const std::wstring& markdownText, PageContent& outContent) {
        outContent.elements.clear();
        std::wstringstream ss(markdownText);
        std::wstring line;

        bool inTable = false;
        TableBlock currentTable;
        std::vector<TextAlignment> tableColAligns;
        std::vector<bool> tableColExplicit;
        // Track whether a blank line just occurred so consecutive paragraphs NEVER merge across blank lines!
        bool prevLineWasBlank = true;

        auto flushTable = [&]() {
            if (inTable && !currentTable.rows.empty()) {
                DocumentElement de;
                de.isTable = true;
                de.table = std::move(currentTable);
                outContent.elements.push_back(std::move(de));
                currentTable = TableBlock();
                tableColAligns.clear();
                tableColExplicit.clear();
            }
            inTable = false;
        };

        while (std::getline(ss, line)) {
            size_t start = line.find_first_not_of(L" \t\r\n");
            // Blank line cleanly terminates active tables AND marks a paragraph break
            if (start == std::wstring::npos) {
                flushTable();
                prevLineWasBlank = true;
                continue;
            }
            line = line.substr(start);
            size_t end = line.find_last_not_of(L" \t\r\n");
            if (end != std::wstring::npos) line = line.substr(0, end + 1);

            // Skip residual Markdown code block fence lines
            if (line.rfind(L"```", 0) == 0) continue;

            // Detect Markdown pipe table row (allows rows missing a trailing outer pipe when starting with '|')
            bool isPipeRow = (line.size() >= 2 && line.front() == L'|' && (line.back() == L'|' || line.find(L'|', 1) != std::wstring::npos));
            if (isPipeRow) {
                std::wstring inner = (line.back() == L'|') ? line.substr(1, line.size() - 2) : line.substr(1);
                std::vector<std::wstring> rawCells;
                std::wstring curCell;
                // Split on unescaped '|' while honoring '\|' inside cell content
                for (size_t idx = 0; idx < inner.size(); ++idx) {
                    if (inner[idx] == L'\\' && idx + 1 < inner.size() && inner[idx + 1] == L'|') {
                        curCell.push_back(L'|');
                        idx++;
                    } else if (inner[idx] == L'|') {
                        size_t cs = curCell.find_first_not_of(L" \t");
                        size_t ce = curCell.find_last_not_of(L" \t");
                        rawCells.push_back((cs != std::wstring::npos) ? curCell.substr(cs, ce - cs + 1) : L"");
                        curCell.clear();
                    } else {
                        curCell.push_back(inner[idx]);
                    }
                }
                {
                    size_t cs = curCell.find_first_not_of(L" \t");
                    size_t ce = curCell.find_last_not_of(L" \t");
                    rawCells.push_back((cs != std::wstring::npos) ? curCell.substr(cs, ce - cs + 1) : L"");
                }

                // Check whether row is a Markdown separator row (e.g. |:---|:---:|---:|)
                bool isSeparatorRow = !rawCells.empty();
                bool hasDash = false;
                for (const auto& tok : rawCells) {
                    for (wchar_t ch : tok) {
                        if (ch == L'-') hasDash = true;
                        else if (ch != L':' && ch != L' ' && ch != L'\t') { isSeparatorRow = false; break; }
                    }
                    if (!isSeparatorRow) break;
                }

                if (isSeparatorRow && hasDash) {
                    tableColAligns.clear();
                    tableColExplicit.clear();
                    for (const auto& tok : rawCells) {
                        bool leftColon = !tok.empty() && tok.front() == L':';
                        bool rightColon = !tok.empty() && tok.back() == L':';
                        if (leftColon && rightColon) {
                            tableColAligns.push_back(TextAlignment::Center);
                            tableColExplicit.push_back(true);
                        } else if (rightColon) {
                            tableColAligns.push_back(TextAlignment::Right);
                            tableColExplicit.push_back(true);
                        } else if (leftColon) {
                            tableColAligns.push_back(TextAlignment::Left);
                            tableColExplicit.push_back(true);
                        } else {
                            tableColAligns.push_back(TextAlignment::Left);
                            tableColExplicit.push_back(false);
                        }
                    }
                    // Retroactively mark row 0 as header row AND propagate column alignments to header row 0!
                    if (!currentTable.rows.empty()) {
                        currentTable.rows[0].isHeaderRow = true;
                        for (size_t cIdx = 0; cIdx < currentTable.rows[0].cells.size(); ++cIdx) {
                            currentTable.rows[0].cells[cIdx].isHeader = true;
                            if (cIdx < tableColAligns.size()) {
                                currentTable.rows[0].cells[cIdx].alignment = tableColAligns[cIdx];
                                currentTable.rows[0].cells[cIdx].hasExplicitAlign = tableColExplicit[cIdx];
                            }
                        }
                    }
                    continue;
                }

                inTable = true;
                prevLineWasBlank = false;
                TableRow row;
                bool isFirstRow = currentTable.rows.empty();
                row.isHeaderRow = isFirstRow;
                for (size_t cIdx = 0; cIdx < rawCells.size(); ++cIdx) {
                    TableCell cell;
                    cell.text = rawCells[cIdx];
                    cell.isHeader = isFirstRow;
                    if (cIdx < tableColAligns.size()) {
                        cell.alignment = tableColAligns[cIdx];
                        cell.hasExplicitAlign = tableColExplicit[cIdx];
                    }
                    row.cells.push_back(std::move(cell));
                }
                if (!row.cells.empty()) currentTable.rows.push_back(std::move(row));
                continue;
            } else if (inTable) {
                flushTable();
                prevLineWasBlank = true;
            }

            // Detect explicit paragraph boundaries (blank lines, headings, bullets, legal clauses, standalone headers/signatures)
            bool isBullet = (line.size() >= 2 && (line[0] == L'-' || line[0] == L'*' || line[0] == static_cast<wchar_t>(0x2022)) && line[1] == L' ');
            bool isVersus = (line.size() <= 30 && (line.find(L"बनाम") != std::wstring::npos || line.find(L"VERSUS") != std::wstring::npos || line.find(L"Versus") != std::wstring::npos));
            bool isNewPara = prevLineWasBlank ||
                             (line.rfind(L"#", 0) == 0) ||
                             isBullet ||
                             IsLegalParagraphStart(line) ||
                             IsSignatureLine(line) ||
                             IsCourtOrAnnexureHeading(line) ||
                             isVersus;
            prevLineWasBlank = false;

            // Merge wrapped continuation lines ONLY when no blank line or structural boundary preceded them
            if (!isNewPara && !outContent.elements.empty() && !outContent.elements.back().isTable) {
                auto& lastElem = outContent.elements.back();
                if (!lastElem.text.isHeader && lastElem.text.alignment != TextAlignment::Right) {
                    lastElem.text.text += L" " + line;
                    continue;
                }
            }

            TextBlock block;
            block.text = line;
            block.fontSize = 11.5f;
            block.alignment = TextAlignment::Left;

            if (line.rfind(L"# ", 0) == 0) {
                block.text = line.substr(2);
                block.fontSize = 16.0f;
                block.isBold = true;
                block.isHeader = true;
                block.alignment = TextAlignment::Center;
            } else if (line.rfind(L"## ", 0) == 0) {
                block.text = line.substr(3);
                block.fontSize = 14.0f;
                block.isBold = true;
                block.isHeader = true;
                block.alignment = TextAlignment::Center;
            } else if (line.rfind(L"### ", 0) == 0) {
                block.text = line.substr(4);
                block.fontSize = 12.5f;
                block.isBold = true;
                block.isHeader = true;
                block.alignment = TextAlignment::Left;
            } else if (line.rfind(L"#### ", 0) == 0) {
                block.text = line.substr(5);
                block.fontSize = 12.0f;
                block.isBold = true;
                block.isHeader = true;
                block.alignment = TextAlignment::Left;
            } else if (IsCourtOrAnnexureHeading(line)) {
                block.alignment = TextAlignment::Center;
                block.isBold = true;
                block.isHeader = true;
                block.fontSize = 13.0f;
            } else if (IsSignatureLine(line)) {
                block.alignment = TextAlignment::Right;
                block.isBold = true;
            } else if (IsLegalParagraphStart(line)) {
                // Justify legal numbered clauses without forcing the entire body paragraph bold!
                block.alignment = TextAlignment::Justify;
                block.isBold = false;
            } else if (isVersus) {
                block.alignment = TextAlignment::Center;
                block.isBold = true;
            }

            DocumentElement de;
            de.isTable = false;
            de.text = std::move(block);
            outContent.elements.push_back(std::move(de));
        }

        flushTable();
    }

} // namespace PdfOcrStudio
