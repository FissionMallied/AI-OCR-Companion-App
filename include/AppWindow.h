// Ensure this header file is included only once during compilation
#pragma once

// Include common application structures, models, and callbacks
#include "Common.h"

// Include large PDF streaming engine header
#include "PdfStreamProcessor.h"

// Include OCR model routing and AI backend management header
#include "OcrModelManager.h"

// Include English legal translation engine header
#include "TranslationEngine.h"

// Include format-accurate Word document OpenXML generator header
#include "DocxBuilder.h"

// Include core Win32 headers for windowing and GDI controls
#include <windows.h>

// Include COM base declarations (IStream, PROPID) required by GDI+ under WIN32_LEAN_AND_MEAN
#include <objbase.h>

// Include GDI+ headers for memory-bounded live page image preview rendering
#include <gdiplus.h>

// Include Windows Common Controls library headers (Progress Bar, Combo Box, List View)
#include <commctrl.h>

// Include C++ smart pointers for managing single active page preview bitmap in memory
#include <memory>

// Include C++ threading library for asynchronous background tasks
#include <thread>

// Include atomic variables for lockless thread-safe signaling
#include <atomic>

// Include mutex synchronization primitives protecting shared file paths across threads
#include <mutex>

// Include standard C++ dynamic array container
#include <vector>

// Include standard C++ string library
#include <string>

// Custom Win32 window message posted when page processing progress updates
#define WM_APP_PROGRESS             (WM_APP + 1)

// Custom Win32 window message posted when a diagnostic log line is generated
#define WM_APP_LOG                  (WM_APP + 2)

// Custom Win32 window message posted when the background workflow completes or cancels
#define WM_APP_COMPLETE             (WM_APP + 3)

// Custom Win32 window message posted when a single page finishes OCR or translation
#define WM_APP_PAGE_DONE            (WM_APP + 4)

// Custom Win32 window message posted when a new page extraction and OCR phase begins
#define WM_APP_PAGE_START           (WM_APP + 5)

// Custom Win32 window message posted when a model loading task starts
#define WM_APP_MODEL_LOADING_START  (WM_APP + 6)

// Custom Win32 window message posted when a model loading task finishes
#define WM_APP_MODEL_LOADING_DONE   (WM_APP + 7)

// Custom Win32 window message posted when an asynchronous AI service health check finishes
#define WM_APP_AI_STATUS            (WM_APP + 8)

// Primary namespace encapsulating all UI windowing components
namespace PdfOcrStudio {

    // Message parameter payload transferred when a page completes processing
    struct PageDoneMessageData {
        // Current 1-based page number
        int pageNumber = 1;
        // Total page count of the document
        int totalPages = 1;
        // Number of detected paragraphs or table rows on this page
        int elementCount = 0;
        // Primary display text for the viewer (OCR text or translated text)
        std::wstring ocrText;
        // Raw source OCR text preserved alongside translation when running full pipeline
        std::wstring rawSourceOcrText;
        // True if this message represents translation completion rather than OCR
        bool isTranslation = false;
        // Path to the extracted page JPEG on disk for live and historical visual preview
        std::wstring imagePath;
        // Display label describing the recognized script (e.g., "Hindi (Devanagari) OCR")
        std::wstring langLabel;
    };

    // Message parameter payload transferred when a page starts processing
    struct PageStartMessageData {
        // Current 1-based page number being initiated
        int pageNumber = 1;
        // Total page count of the document
        int totalPages = 1;
        // Name of the AI engine handling this page
        std::wstring engineName;
        // True if this phase is translation; false if OCR
        bool isTranslation = false;
        // Path to the extracted page JPEG on disk so the page is visually displayed while AI runs
        std::wstring imagePath;
        // Optional intermediate OCR text already extracted for this page during translation phase
        std::wstring intermediateOcrText;
    };

    // Message parameter payload transferred when model loading status changes
    struct ModelLoadingMessageData {
        // Name of the model being loaded into memory
        std::wstring modelName;
        // Host platform (Ollama or LM Studio)
        std::wstring engineName;
        // True if loading succeeded; false if an error occurred
        bool success = true;
    };

    // Main Win32 application window controller managing layout, messaging, dark theme, and threads
    class AppWindow {
    public:
        // Constructor taking the Win32 application instance handle
        AppWindow(HINSTANCE hInstance);

        // Destructor releasing GDI brushes, fonts, and joining background worker threads
        ~AppWindow();

        // Registers the window class, applies dark theme attributes, and creates the window
        bool Create(int nCmdShow);

        // Standard Win32 message loop dispatching events until WM_QUIT
        int Run();

    private:
        // Windows application instance handle (HINSTANCE)
        HINSTANCE m_hInstance;

        // Win32 window handle (HWND) for the main application frame
        HWND m_hWndMain = NULL;

        // Edit control displaying the selected PDF file path
        HWND m_hEditPdfPath = NULL;

        // Push button triggering the File Open browse dialog
        HWND m_hBtnBrowse = NULL;

        // Dropdown combo box for choosing the target document language
        HWND m_hComboLanguage = NULL;

        // Dropdown combo box for selecting the AI host environment (Auto, LM Studio, Ollama, Standalone)
        HWND m_hComboHostApp = NULL;

        // Dropdown combo box listing available models on the selected host
        HWND m_hComboModelSelect = NULL;

        // Push button to explicitly warm-load the selected model into GPU VRAM
        HWND m_hBtnLoadModel = NULL;

        // Push button to execute OCR and produce a format-accurate Word document (.docx)
        HWND m_hBtnStartOcr = NULL;

        // Push button to translate an existing Word document (.docx) into English
        HWND m_hBtnTranslate = NULL;

        // Push button to execute the full automated pipeline (OCR + Translation in one step)
        HWND m_hBtnOneClick = NULL;

        // Push button to abort the current background processing workflow
        HWND m_hBtnCancel = NULL;

        // Push button to reveal the output directory in Windows File Explorer
        HWND m_hBtnOpenOutput = NULL;

        // Push button to refresh connectivity status of local AI services
        HWND m_hBtnCheckAi = NULL;

        // Static label showing active AI daemon status and VRAM model information
        HWND m_hLblAiStatus = NULL;

        // Smooth progress bar control visualizing task percentage
        HWND m_hProgressBar = NULL;

        // Status label displaying current page, phase, and working set RAM usage
        HWND m_hLblStatus = NULL;

        // Multiline read-only edit control displaying live execution logs
        HWND m_hEditLog = NULL;

        // List box control displaying individual page numbers for inspection
        HWND m_hListPages = NULL;

        // Multiline edit control showing the live OCR text of the selected page
        HWND m_hEditPageOcrView = NULL;

        // Static label header above the live OCR page view
        HWND m_hLblPageHeader = NULL;

        // Static label for the file input section
        HWND m_hLblFile = NULL;

        // Static label for the language selection section
        HWND m_hLblLang = NULL;

        // Static label for the host application dropdown
        HWND m_hLblHost = NULL;

        // Static label for the model selection dropdown
        HWND m_hLblModel = NULL;

        // Static label for the execution log pane
        HWND m_hLblLog = NULL;

        // Static label for the page navigation history pane
        HWND m_hLblHistory = NULL;

        // Static label for the live OCR preview pane
        HWND m_hLblLiveOcr = NULL;

        // Static label header above the live document page image preview pane
        HWND m_hLblPageImage = NULL;

        // Static sub-header label displaying active page dimensions/number above page preview
        HWND m_hLblPageImageSub = NULL;

        // Custom double-buffered canvas child window rendering the visual PDF page being processed
        HWND m_hPagePreviewCanvas = NULL;

        // Primary UI typography font (Segoe UI, 16px)
        HFONT m_hFontUI = NULL;

        // Header and button typography font (Segoe UI Semibold, 17px)
        HFONT m_hFontHeader = NULL;

        // Monospace typography font for logs (Consolas, 14px)
        HFONT m_hFontLog = NULL;

        // Specialized font for Indic/Devanagari rendering (Nirmala UI, 16px)
        HFONT m_hFontDevanagari = NULL;

        // Solid brush for main window background (Deep Obsidian Slate, RGB 22, 24, 34)
        HBRUSH m_hBrushBg = NULL;

        // Solid brush for card surfaces and panel containers (RGB 32, 35, 48)
        HBRUSH m_hBrushPanel = NULL;

        // Solid brush for edit controls and log view backgrounds (RGB 17, 19, 27)
        HBRUSH m_hBrushEdit = NULL;

        // Solid brush for standard dark push buttons (RGB 45, 49, 68)
        HBRUSH m_hBrushBtn = NULL;

        // Solid brush for primary accent action buttons (Royal Blue, RGB 37, 99, 235)
        HBRUSH m_hBrushBtnAccent = NULL;

        // Array storing extracted OCR text for each page indexed from 0
        std::vector<std::wstring> m_pageOcrTexts;

        // Array storing English translated text for each page indexed from 0
        std::vector<std::wstring> m_pageTransTexts;

        // Array storing on-disk cached page JPEG file paths indexed from 0 (0 MB process RAM)
        std::vector<std::wstring> m_pageImagePaths;

        // Array storing script labels for each processed page indexed from 0
        std::vector<std::wstring> m_pageOcrLabels;

        // Single in-memory cloned GDI+ bitmap for the currently displayed page (no disk file lock)
        std::unique_ptr<Gdiplus::Bitmap> m_pPreviewBitmap;

        // Cached disk path of the image currently decoded in m_pPreviewBitmap to avoid redundant disk reads
        std::wstring m_loadedPreviewPath;

        // Pre-scaled GDI HBITMAP cached at the last drawn viewport dimensions for instant BitBlt repaints
        HBITMAP m_hCachedPreviewBmp = NULL;

        // Pixel width of the cached pre-scaled preview HBITMAP
        int m_cachedPreviewW = 0;

        // Pixel height of the cached pre-scaled preview HBITMAP
        int m_cachedPreviewH = 0;

        // 1-based page number currently displayed in the visual page preview canvas
        int m_previewPageNumber = 0;

        // Total pages count associated with the visual page preview canvas
        int m_previewTotalPages = 0;

        // Flag indicating whether the currently displayed page is actively under AI inference
        bool m_previewIsProcessing = false;

        // Live status badge text rendered in the top bar of the visual page preview canvas
        std::wstring m_previewPhaseBadge;

        // In-memory document model currently being processed
        DocumentModel m_currentDocModel;

        // Worker thread executing asynchronous extraction, OCR, translation, and document generation
        std::thread m_workerThread;

        // Joinable background thread executing model loads, AI sync, and startup status checks (replaces detached threads)
        std::thread m_serviceThread;

        // Atomic flag indicating whether a background workflow is actively executing
        std::atomic<bool> m_isProcessing{false};

        // Atomic flag indicating whether an asynchronous model load or AI service probe is active
        std::atomic<bool> m_isModelLoading{false};

        // Atomic flag signaling window teardown so background threads never post to a destroyed HWND
        std::atomic<bool> m_isShuttingDown{false};

        // Streaming PDF extraction and memory monitoring engine
        PdfStreamProcessor m_pdfProcessor;

        // OCR model router, capability database, and AI service controller
        OcrModelManager m_ocrManager;

        // English legal translation engine connecting to Gemma models
        TranslationEngine m_translator;

        // Format-accurate OpenXML Word document and PDF builder
        DocxBuilder m_docxBuilder;

        // Mutex guarding recent output path strings shared between worker and UI threads
        mutable std::mutex m_pathMutex;

        // Full path of the most recently generated OCR Word document (.docx)
        std::wstring m_lastOcrDocxPath;

        // Full path of the most recently generated Translated Word document (.docx)
        std::wstring m_lastTranslatedDocxPath;

        // Full path of the exported OCR PDF file (.pdf)
        std::wstring m_lastOcrPdfPath;

        // Full path of the exported Translated PDF file (.pdf)
        std::wstring m_lastTranslatedPdfPath;

        // Safely posts a heap-allocated payload via WPARAM to the main window, deleting it if delivery fails
        template <typename T>
        bool PostAppWParam(UINT msg, T* pData) const {
            // Reject delivery if window is tearing down or HWND is invalid
            if (m_isShuttingDown.load() || !m_hWndMain) {
                // Free heap payload immediately to prevent memory leak
                delete pData;
                // Indicate message was not posted
                return false;
            }
            // Attempt asynchronous post to the UI thread message queue
            if (!PostMessageW(m_hWndMain, msg, reinterpret_cast<WPARAM>(pData), 0)) {
                // Free heap payload on Win32 queue failure
                delete pData;
                // Indicate posting failure
                return false;
            }
            // Return true when UI thread took ownership of pData
            return true;
        }

        // Safely posts a heap-allocated payload via LPARAM to the main window, deleting it if delivery fails
        template <typename T>
        bool PostAppLParam(UINT msg, T* pData) const {
            // Reject delivery if window is tearing down or HWND is invalid
            if (m_isShuttingDown.load() || !m_hWndMain) {
                // Free heap payload immediately to prevent memory leak
                delete pData;
                // Indicate message was not posted
                return false;
            }
            // Attempt asynchronous post to the UI thread message queue
            if (!PostMessageW(m_hWndMain, msg, 0, reinterpret_cast<LPARAM>(pData))) {
                // Free heap payload on Win32 queue failure
                delete pData;
                // Indicate posting failure
                return false;
            }
            // Return true when UI thread took ownership of pData
            return true;
        }

        // Releases the cached pre-scaled GDI preview bitmap and resets its stored dimensions
        void InvalidatePreviewBitmapCache();

        // Enables or disables interactive configuration and action controls during active workflows or model loads
        void SetControlsForBusyState(bool busy, bool allowCancel);

        // Checks running health of Ollama and LM Studio asynchronously without blocking the Win32 UI thread
        void RefreshAiStatusAsync();

        // Static Win32 window procedure router redirecting messages to HandleMessage
        static LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

        // Static Win32 window procedure for the double-buffered live PDF page preview canvas
        static LRESULT CALLBACK PreviewCanvasWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

        // Instance message handler processing commands, paint events, and custom messages
        LRESULT HandleMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

        // Renders the current PDF page bitmap, drop shadow, and live processing badge onto the preview canvas
        void PaintPagePreviewCanvas(HDC hdc, const RECT& rcClient);

        // Loads and clones a page image into memory without locking the disk file and triggers canvas repaint
        void LoadPreviewImageFromDisk(
            const std::wstring& imagePath,
            int pageNumber,
            int totalPages,
            bool isProcessing,
            const std::wstring& badgeText
        );

        // Maps the UI language dropdown index accurately to the SupportedLanguage enum
        SupportedLanguage GetSelectedLanguage() const;

        // Instantiates all Win32 child controls and configures fonts
        void CreateControls(HWND hWnd);

        // Opens standard Windows common open file dialog to select a source PDF
        void BrowseForPdf();

        // Refreshes model dropdown when the AI host selection changes
        void PopulateModelComboForHost(int hostIndex);

        // Initiates an asynchronous task to load the selected model into GPU memory
        void TriggerLoadModel();

        // Checks running health of Ollama and LM Studio and updates the UI banner synchronously
        void RefreshAiStatus();

        // Initiates the full OCR workflow in a background worker thread
        void StartOcrWorkflow(bool autoTranslate);

        // Initiates the direct Word document translation workflow
        void StartDocxTranslationWorkflow();

        // Cancels active background processing
        void CancelCurrentWorkflow();

        // Appends a timestamped line of text to the live execution log control
        void AppendLog(const std::wstring& message);

        // Updates progress bar position and status text description
        void UpdateProgress(const ProcessingProgress& progress);

        // Disables/enables UI controls during model loading operations (optionally preserving progress bar)
        void SetModelLoadingState(
            bool isLoading,
            const std::wstring& modelName = L"",
            const std::wstring& engineName = L"",
            bool resetProgress = true
        );

        // Displays the extracted text of the selected page in the preview pane
        void ShowPageOcr(int pageIndex);

        // Dynamically repositions child controls when the window is resized
        void OnSize(int newWidth, int newHeight);

        // Cleans up raw OCR text formatting for clean presentation in the preview box
        static std::wstring FormatTextForDisplay(const std::wstring& rawText);
    };

} // namespace PdfOcrStudio
