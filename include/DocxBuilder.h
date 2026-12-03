// Ensure this header file is included only once during compilation
#pragma once

// Include common application types, document models, and callbacks
#include "Common.h"

// Include standard C++ string and output stream libraries
#include <string>
#include <ostream>

// Primary namespace encapsulating document generation and OpenXML packaging
namespace PdfOcrStudio {

    // Forward declaration of TranslationEngine used in in-place Word document translation
    class TranslationEngine;

    // Builds format-accurate OpenXML Word documents (.docx) and exports to PDF using strict ECMA-376 schemas
    class DocxBuilder {
    public:
        // Constructor initializing document template generators
        DocxBuilder();

        // Destructor ensuring any pending staging resources are cleaned up
        ~DocxBuilder();

        // Builds a format-accurate .docx document from a structured DocumentModel hierarchy
        bool BuildDocument(
            const DocumentModel& docModel,
            const std::wstring& outputFilePath,
            bool useTranslatedText = false,
            LogCallback logger = nullptr
        );

        // Exports a format-accurate .docx document directly to PDF using safe temp-file Word COM automation
        bool ExportDocxToPdf(
            const std::wstring& docxPath,
            const std::wstring& pdfPath,
            LogCallback logger = nullptr
        );

        // Directly translates an existing .docx file to English using multi-line XML scanning and batched LLM calls
        bool TranslateDocxFile(
            const std::wstring& inputFilePath,
            const std::wstring& outputFilePath,
            TranslationEngine& translator,
            SupportedLanguage sourceLang,
            ProgressCallback progress = nullptr,
            LogCallback logger = nullptr
        );

        // Packages a staging directory containing OpenXML XML parts into a valid .docx ZIP archive
        bool PackageToDocx(const std::wstring& stageDir, const std::wstring& outputFilePath);

        // Unpacks a .docx archive into its constituent OpenXML parts inside a staging directory
        bool UnpackDocx(const std::wstring& inputDocxPath, const std::wstring& stageDir);

    private:
        // Streams the primary word/document.xml part directly to a UTF-8 output stream (low RAM on large PDFs)
        bool WriteDocumentXml(const DocumentModel& docModel, bool useTranslatedText, std::ostream& outUtf8);

        // Generates the word/styles.xml part with multi-script Nirmala UI complex-script font and matched language tag
        std::wstring GenerateStylesXml(SupportedLanguage lang, bool useTranslatedText);

        // Generates the [Content_Types].xml part registering OpenXML MIME types and extensions
        std::wstring GenerateContentTypesXml();

        // Generates the _rels/.rels part linking the package root to the main document part
        std::wstring GenerateRelsXml();

        // Generates the word/_rels/document.xml.rels part linking document.xml to styles.xml
        std::wstring GenerateDocumentRelsXml();

        // Sanitizes text strings by stripping illegal XML 1.0 control chars and escaping reserved entities
        std::wstring EscapeXml(const std::wstring& text);
    };

} // namespace PdfOcrStudio
