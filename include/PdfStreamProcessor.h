// Ensure this header file is included only once during compilation
#pragma once

// Include common data types, document models, and progress structures
#include "Common.h"

// Include persistent Python worker IPC client
#include "PythonWorkerClient.h"

// Include standard C++ string library
#include <string>

// Include standard C++ vector container
#include <vector>

// Include atomic types for thread-safe cancellation signaling
#include <atomic>

// Primary namespace encapsulating all PDF OCR & Word Studio classes
namespace PdfOcrStudio {

    // Handles streaming page-by-page rasterization of large PDF documents up to 1GB+ without high RAM usage
    class PdfStreamProcessor {
    public:
        // Constructor initializing unique per-session cache directory and cancellation states
        PdfStreamProcessor();

        // Destructor ensuring persistent worker shutdown and temporary cache cleanup
        ~PdfStreamProcessor();

        // Fast metadata inspection of the PDF file (page count, size) without loading entire file into RAM
        bool InspectPdf(const std::wstring& filePath, DocumentModel& outModel, LogCallback logger = nullptr);

        // Extracts an individual page as a high-resolution JPEG image in streaming mode
        bool ExtractPageImage(const std::wstring& pdfPath, int pageIndex, int targetDpi, std::wstring& outImagePath, LogCallback logger = nullptr);

        // Signals the worker thread to stop processing further pages
        void RequestCancel();

        // Explicitly resets the cancellation flag before launching a new OCR or DOCX translation workflow
        void ResetCancel();

        // Checks whether a cancellation request has been submitted by the user
        bool IsCanceled() const;

        // Recursively deletes cached temporary page image files and Stage-1 subdirectories for this session
        void CleanupCache();

        // Returns the active per-session cache directory path
        std::wstring GetSessionCacheDir() const;

        // Retrieves the active process working set memory usage in bytes via Windows PSAPI
        uint64_t GetCurrentMemoryUsageBytes() const;

    private:
        // Atomic boolean flag checked between page processing loops to permit clean cancellation
        std::atomic<bool> m_cancelRequested{false};

        // Per-process unique session cache directory preventing multi-instance and cross-PDF collisions
        std::wstring m_cacheDirectory;

        // Persistent Python worker keeping PyMuPDF, OpenCV, and open PDF handle alive across pages
        PythonWorkerClient m_pyWorker;

        // Computes a deterministic hex identity tag from PDF path, file size, mtime, and DPI
        std::wstring ComputeCacheSubdirTag(const std::wstring& pdfPath, int targetDpi) const;
    };

} // namespace PdfOcrStudio
