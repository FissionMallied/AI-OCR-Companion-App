// Ensure this header file is included only once during compilation
#pragma once

// Strip rarely-used Windows header declarations to speed up compilation times
#define WIN32_LEAN_AND_MEAN

// Include core Windows API definitions and types
#include <windows.h>

// Include standard C++ string library for std::string and std::wstring
#include <string>

// Include standard C++ dynamic array container
#include <vector>

// Include smart pointers (std::shared_ptr, std::unique_ptr)
#include <memory>

// Include callable wrappers (std::function) for callbacks
#include <functional>

// Include high-resolution timers and timestamp utilities
#include <chrono>

// Primary namespace encapsulating all PDF OCR & Word Studio classes and data structures
namespace PdfOcrStudio {

    // Enumeration defining all Indic scripts and target languages supported by the OCR pipeline
    enum class SupportedLanguage {
        // Automatically determine language using AI OCR heuristics
        AutoDetect = 0,
        // Standard Latin English alphabet
        English,
        // Hindi language written in the Devanagari script
        Hindi,
        // Marathi language written in the Devanagari script
        Marathi,
        // Punjabi language written in the Gurmukhi script
        Punjabi,
        // Gujarati language written in the Gujarati script
        Gujarati,
        // Bengali (Bangla) language and script
        Bangla,
        // Tamil language and script
        Tamil,
        // Telugu language and script
        Telugu,
        // Kannada language and script
        Kannada
    };

    // Enumeration defining the available local and standalone OCR engine backends
    enum class OcrEngineType {
        // Dynamically routes to the best model based on detected language and layout complexity
        AutoBest = 0,
        // Local Ollama Vision Language Model endpoint (e.g. gemma4:12b, qwen2.5vl)
        OllamaVision,
        // Local LM Studio Vision Language Model endpoint (e.g. gemma-4-12b-indian-legal)
        LmStudioVision,
        // Fully standalone Python-backed EasyOCR Devanagari & CRAFT text detector
        StandaloneIndicAI,
        // Windows 10/11 built-in WinRT offline OCR engine fallback
        WindowsNative,
        // Hybrid two-stage model fusing local Tesseract OCR pre-analysis with Vision AI
        HybridTwoStage,
        // Fast offline Tesseract 5.5.3 standalone OCR engine without Vision LLM latency
        TesseractOffline
    };

    // Enumeration specifying paragraph and table cell horizontal text alignment
    enum class TextAlignment {
        // Align text against the left margin
        Left = 0,
        // Center text horizontally across the page or column
        Center,
        // Align text against the right margin (used for signatures, dates, counsel names)
        Right,
        // Justify text evenly between left and right margins
        Justify
    };

    // Represents a single detected block or run of text with layout attributes
    struct TextBlock {
        // The Unicode text content of this block
        std::wstring text;
        // Top-left horizontal coordinate on the page in points (72 DPI)
        float x0 = 0.0f;
        // Top-left vertical coordinate on the page in points
        float y0 = 0.0f;
        // Bottom-right horizontal coordinate on the page in points
        float x1 = 0.0f;
        // Bottom-right vertical coordinate on the page in points
        float y1 = 0.0f;
        // Estimated font size in points for OpenXML typography rendering
        float fontSize = 11.0f;
        // Flag indicating if this text run is rendered with bold emphasis
        bool isBold = false;
        // Flag indicating if this text run is rendered with italic emphasis
        bool isItalic = false;
        // Flag indicating if this block acts as a major section or court header
        bool isHeader = false;
        // Horizontal text alignment within the container paragraph
        TextAlignment alignment = TextAlignment::Left;
        // Confidence score of the OCR prediction (0.0 to 1.0)
        float confidence = 1.0f;
        // Split position in points for left-right tab stop (e.g. Case No. left and Date right)
        float splitPosPt = -1.0f;
        // Left paragraph indentation in points relative to page margin
        float leftIndentPt = 0.0f;
        // Proportional column widths in twips if this block is aligned to a grid
        std::vector<int> gridColsTwips;
    };

    // Represents an individual cell within a detected table grid
    struct TableCell {
        // Text content contained within this cell
        std::wstring text;
        // Number of table columns spanned by this cell
        int colSpan = 1;
        // Number of table rows spanned by this cell
        int rowSpan = 1;
        // Flag indicating whether this cell belongs to a table header row
        bool isHeader = false;
        // Text alignment within this individual cell
        TextAlignment alignment = TextAlignment::Left;
        // True when Markdown or layout explicitly specified cell horizontal alignment
        bool hasExplicitAlign = false;
    };

    // Represents a row of cells inside a structured table
    struct TableRow {
        // Sequential collection of table cells constituting this row
        std::vector<TableCell> cells;
        // True when this row is a genuine table header row (false for continuation tables)
        bool isHeaderRow = false;
    };

    // Represents a structured multi-column table detected on a document page
    struct TableBlock {
        // Collection of rows composing the table
        std::vector<TableRow> rows;
        // Width of each column expressed in points or twips
        std::vector<float> columnWidths;
        // Bounding box top-left horizontal coordinate
        float x0 = 0.0f;
        // Bounding box top-left vertical coordinate
        float y0 = 0.0f;
        // Bounding box bottom-right horizontal coordinate
        float x1 = 0.0f;
        // Bounding box bottom-right vertical coordinate
        float y1 = 0.0f;
        // Exact table column widths in OpenXML twips from detected line coordinates
        std::vector<int> gridColsTwips;
    };

    // Polymorphic container holding either a standard paragraph text block or a structured table
    struct DocumentElement {
        // True if this element represents a table; false if it is a text paragraph
        bool isTable = false;
        // Text block data if isTable is false
        TextBlock text;
        // Table block data if isTable is true
        TableBlock table;
    };

    // Holds all layout elements and extracted text for an individual PDF page
    struct PageContent {
        // 1-based page number within the source document
        int pageNumber = 1;
        // Page width in points (standard A4 width is 595.0 points)
        float width = 595.0f;
        // Page height in points (standard A4 height is 842.0 points)
        float height = 842.0f;
        // List of all structured layout elements (paragraphs, tables) detected on this page
        std::vector<DocumentElement> elements;
        // Full raw extracted OCR text concatenated for the page
        std::wstring fullExtractedText;
        // English translated text equivalent for this page
        std::wstring translatedText;
        // Left margin in points calculated from layout analysis (default 54.0 pt = 0.75 in)
        float leftMarginPt = 54.0f;
        // Right margin in points calculated from layout analysis (default 54.0 pt = 0.75 in)
        float rightMarginPt = 54.0f;
        // Trailing context lines from this page passed forward to the next page
        std::wstring trailingContext;
        // Preceding context lines passed into this page from the previous page
        std::wstring previousPageContext;
        // Source PDF file path for Stage-1 native vector text inspection
        std::wstring sourcePdfPath;
        // Translated structured elements preserving original layout geometry (tables, indents, tab stops)
        std::vector<DocumentElement> translatedElements;
    };

    // Complete hierarchical model of a document spanning multiple pages
    struct DocumentModel {
        // Full file system path to the input PDF file
        std::wstring sourcePdfPath;
        // Extracted or derived document title
        std::wstring title;
        // Total number of pages cataloged in the document
        int totalPages = 0;
        // Total size of the source PDF in bytes
        uint64_t fileSizeInBytes = 0;
        // Primary detected language across the document
        SupportedLanguage detectedLanguage = SupportedLanguage::AutoDetect;
        // Array of all page contents indexed sequentially
        std::vector<PageContent> pages;
    };

    // Progress reporting structure communicated between background worker threads and the UI
    struct ProcessingProgress {
        // Index of the page currently being processed
        int currentPage = 0;
        // Total number of pages to process
        int totalPages = 0;
        // Percentage of completion from 0.0 to 100.0
        float percentComplete = 0.0f;
        // Number of bytes processed so far
        uint64_t bytesProcessed = 0;
        // Total file size in bytes
        uint64_t totalBytes = 0;
        // Current working set RAM usage in megabytes (enforcing the 512MB memory guard)
        uint64_t currentMemoryUsageMb = 0;
        // Textual description of the current processing phase (e.g. "Extracting Page 1")
        std::wstring stageDescription;
        // True if the user has requested cancellation of the active operation
        bool isCanceled = false;
    };

    // Callback type definition for updating progress bars and status labels
    using ProgressCallback = std::function<void(const ProcessingProgress&)>;

    // Callback type definition for streaming diagnostic log messages into the log window
    using LogCallback = std::function<void(const std::wstring&)>;

    // Converts a SupportedLanguage enum value to its human-readable Unicode display name
    inline std::wstring LanguageToString(SupportedLanguage lang) {
        // Switch on the language enum to return the corresponding display string
        switch (lang) {
            // Return English display name
            case SupportedLanguage::English: return L"English";
            // Return Hindi display name
            case SupportedLanguage::Hindi: return L"Hindi (Devanagari)";
            // Return Marathi display name
            case SupportedLanguage::Marathi: return L"Marathi (Devanagari)";
            // Return Punjabi display name
            case SupportedLanguage::Punjabi: return L"Punjabi (Gurmukhi)";
            // Return Gujarati display name
            case SupportedLanguage::Gujarati: return L"Gujarati";
            // Return Bangla display name
            case SupportedLanguage::Bangla: return L"Bangla (Bengali)";
            // Return Tamil display name
            case SupportedLanguage::Tamil: return L"Tamil";
            // Return Telugu display name
            case SupportedLanguage::Telugu: return L"Telugu";
            // Return Kannada display name
            case SupportedLanguage::Kannada: return L"Kannada";
            // Default to Auto Detect for unknown or uninitialized language values
            default: return L"Auto Detect";
        }
    }

    // Converts a SupportedLanguage enum value to its standard ISO language code string
    inline std::string LanguageToCode(SupportedLanguage lang) {
        // Switch on the language enum to return the ISO 639-1 code
        switch (lang) {
            // English language code
            case SupportedLanguage::English: return "en";
            // Hindi language code
            case SupportedLanguage::Hindi: return "hi";
            // Marathi language code
            case SupportedLanguage::Marathi: return "mr";
            // Punjabi language code
            case SupportedLanguage::Punjabi: return "pa";
            // Gujarati language code
            case SupportedLanguage::Gujarati: return "gu";
            // Bengali language code
            case SupportedLanguage::Bangla: return "bn";
            // Tamil language code
            case SupportedLanguage::Tamil: return "ta";
            // Telugu language code
            case SupportedLanguage::Telugu: return "te";
            // Kannada language code
            case SupportedLanguage::Kannada: return "kn";
            // Default to auto code
            default: return "auto";
        }
    }

    // Converts an OcrEngineType enum value to a descriptive Unicode display name
    inline std::wstring EngineToString(OcrEngineType engine) {
        // Switch on the engine enum to return its display representation
        switch (engine) {
            // Ollama Vision display label
            case OcrEngineType::OllamaVision: return L"Ollama Vision AI (Local)";
            // LM Studio Vision display label
            case OcrEngineType::LmStudioVision: return L"LM Studio Vision AI (Local)";
            // Standalone Indic AI display label
            case OcrEngineType::StandaloneIndicAI: return L"Standalone Indic AI (EasyOCR Devanagari)";
            // Windows Native OCR display label
            case OcrEngineType::WindowsNative: return L"Windows Native OCR";
            // Hybrid Two-Stage display label
            case OcrEngineType::HybridTwoStage: return L"Hybrid Two-Stage (Tesseract + Vision AI)";
            // Fast offline Tesseract 5.5 display label
            case OcrEngineType::TesseractOffline: return L"Tesseract 5.5.3 (Fast Offline Standalone)";
            // Default auto router label
            default: return L"Auto (Best Available Engine)";
        }
    }

    // Health and runtime connectivity status of local background AI daemon services
    struct ServiceHealth {
        // True if the local Ollama HTTP daemon is reachable on port 11434
        bool isOllamaRunning = false;
        // True if the local LM Studio HTTP daemon is reachable on port 1234
        bool isLmStudioRunning = false;
        // Name of the currently loaded model on Ollama
        std::wstring ollamaModel;
        // Name of the currently loaded model on LM Studio
        std::wstring lmStudioModel;
    };

} // namespace PdfOcrStudio
