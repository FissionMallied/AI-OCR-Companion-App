// Include application window header declaration
#include "../include/AppWindow.h"

// Include global application configuration header
#include "../include/Config.h"

// Include Windows common dialog library for Open File dialog
#include <commdlg.h>

// Include Shell API for Drag and Drop and ShellExecute operations
#include <shellapi.h>

// Include Shell object library for folder path retrieval
#include <shlobj.h>

// Include Desktop Window Manager API for Windows dark title bar mode
#include <dwmapi.h>

// Include Windows UX Theme library for visual control styling
#include <uxtheme.h>

// Include string stream library for string formatting
#include <sstream>

// Include file stream library for disk file reading and writing
#include <fstream>

// Include future library for asynchronous 1-page CPU/GPU lookahead prefetching
#include <future>

// Include C++17 filesystem library for path manipulation and existence checks
#include <filesystem>

// Include algorithm library for std::transform and min/max operations
#include <algorithm>

// Include wide character classification utilities such as towlower and iswdigit
#include <cwctype>

// Instruct MSVC linker to link against Common Controls library
#pragma comment(lib, "comctl32.lib")

// Instruct MSVC linker to link against Desktop Window Manager library
#pragma comment(lib, "dwmapi.lib")

// Instruct MSVC linker to link against UX Theme library
#pragma comment(lib, "uxtheme.lib")

// Define immersive dark mode attribute constant if not defined in SDK
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
// Windows 10 build 19041+ immersive dark mode window attribute constant
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

// Primary namespace encapsulating PDF OCR and Word processing components
namespace PdfOcrStudio {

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

    // Message payload structure transporting log text to the UI thread
    struct LogMessageData {
        // Log line text string
        std::wstring text;
    };

    // Message payload structure transporting progress updates to the UI thread
    struct ProgressMessageData {
        // Progress statistics structure
        ProcessingProgress progress;
    };

    // Message payload structure transporting asynchronous AI service banner updates to the UI thread
    struct AiStatusMessageData {
        // Pre-formatted status banner line for LM Studio and Ollama health
        std::wstring bannerText;
    };

    // Releases the cached pre-scaled preview HBITMAP and resets cached dimensions
    void AppWindow::InvalidatePreviewBitmapCache() {
        // Delete existing GDI bitmap handle if allocated
        if (m_hCachedPreviewBmp) {
            // Release GDI bitmap resource back to Windows
            DeleteObject(m_hCachedPreviewBmp);
            // Nullify bitmap handle to prevent double-free
            m_hCachedPreviewBmp = NULL;
        }
        // Reset cached width to force rebuild on next paint
        m_cachedPreviewW = 0;
        // Reset cached height to force rebuild on next paint
        m_cachedPreviewH = 0;
    }

    // Enables or disables all workflow, configuration, and service controls consistently during busy states
    void AppWindow::SetControlsForBusyState(bool busy, bool allowCancel) {
        // Determine Win32 BOOL enable state for interactive controls
        BOOL enableControls = busy ? FALSE : TRUE;
        // Toggle primary OCR action button
        if (m_hBtnStartOcr) EnableWindow(m_hBtnStartOcr, enableControls);
        // Toggle document translation button
        if (m_hBtnTranslate) EnableWindow(m_hBtnTranslate, enableControls);
        // Toggle complete pipeline button
        if (m_hBtnOneClick) EnableWindow(m_hBtnOneClick, enableControls);
        // Toggle model preload button
        if (m_hBtnLoadModel) EnableWindow(m_hBtnLoadModel, enableControls);
        // Toggle AI status sync button
        if (m_hBtnCheckAi) EnableWindow(m_hBtnCheckAi, enableControls);
        // Toggle file browse button
        if (m_hBtnBrowse) EnableWindow(m_hBtnBrowse, enableControls);
        // Toggle source PDF path edit control read-only protection via enable state
        if (m_hEditPdfPath) EnableWindow(m_hEditPdfPath, enableControls);
        // Toggle language dropdown so worker thread sees immutable configuration
        if (m_hComboLanguage) EnableWindow(m_hComboLanguage, enableControls);
        // Toggle host dropdown so Config::Instance() is never mutated mid-workflow
        if (m_hComboHostApp) EnableWindow(m_hComboHostApp, enableControls);
        // Toggle model dropdown so model selection stays immutable during inference
        if (m_hComboModelSelect) EnableWindow(m_hComboModelSelect, enableControls);
        // Toggle Cancel button strictly when an active cancellable workflow is running
        if (m_hBtnCancel) EnableWindow(m_hBtnCancel, (busy && allowCancel) ? TRUE : FALSE);
        // Trigger repaint of main window so owner-drawn buttons reflect enabled/disabled colors
        if (m_hWndMain) InvalidateRect(m_hWndMain, NULL, FALSE);
    }

    // Constructor: initializes window instance and creates dark theme GDI brushes
    AppWindow::AppWindow(HINSTANCE hInstance) : m_hInstance(hInstance) {
        // Create solid GDI brush for deep obsidian window background (RGB: 22, 24, 34)
        m_hBrushBg = CreateSolidBrush(RGB(22, 24, 34));
        // Create solid GDI brush for slate surface panel background (RGB: 32, 35, 48)
        m_hBrushPanel = CreateSolidBrush(RGB(32, 35, 48));
        // Create solid GDI brush for rich dark edit and log controls (RGB: 15, 17, 24)
        m_hBrushEdit = CreateSolidBrush(RGB(15, 17, 24));
        // Create solid GDI brush for default button background (RGB: 42, 46, 64)
        m_hBrushBtn = CreateSolidBrush(RGB(42, 46, 64));
        // Create solid GDI brush for royal blue accent buttons (RGB: 37, 99, 235)
        m_hBrushBtnAccent = CreateSolidBrush(RGB(37, 99, 235));
    }

    // Destructor: cancels background processing, joins all threads, shuts down Python workers, and frees GDI handles
    AppWindow::~AppWindow() {
        // Mark window as shutting down so background lambdas drop outgoing UI messages safely
        m_isShuttingDown.store(true);
        // Signal cancellation request to PDF processor so any active loop exits promptly
        m_pdfProcessor.RequestCancel();
        // Wait for document processing worker thread to terminate cleanly
        if (m_workerThread.joinable()) {
            // Join worker thread before destroying member engines
            m_workerThread.join();
        }
        // Wait for service/model-loading thread to terminate cleanly (zero detached thread UAF!)
        if (m_serviceThread.joinable()) {
            // Join service thread before destroying OcrModelManager
            m_serviceThread.join();
        }
        // Gracefully shut down persistent Python OCR worker subprocess
        m_ocrManager.ShutdownWorker();
        // Free cached pre-scaled GDI preview bitmap
        InvalidatePreviewBitmapCache();
        // Release in-memory page preview bitmap before GDI+ shuts down
        m_pPreviewBitmap.reset();
        // Clean up temporary per-page cached JPEG files on application exit
        m_pdfProcessor.CleanupCache();
        // Delete UI font if allocated
        if (m_hFontUI) DeleteObject(m_hFontUI);
        // Delete header font if allocated
        if (m_hFontHeader) DeleteObject(m_hFontHeader);
        // Delete log font if allocated
        if (m_hFontLog) DeleteObject(m_hFontLog);
        // Delete Devanagari font if allocated
        if (m_hFontDevanagari) DeleteObject(m_hFontDevanagari);
        // Delete background brush
        if (m_hBrushBg) DeleteObject(m_hBrushBg);
        // Delete panel brush
        if (m_hBrushPanel) DeleteObject(m_hBrushPanel);
        // Delete edit control brush
        if (m_hBrushEdit) DeleteObject(m_hBrushEdit);
        // Delete button brush
        if (m_hBrushBtn) DeleteObject(m_hBrushBtn);
        // Delete button accent brush
        if (m_hBrushBtnAccent) DeleteObject(m_hBrushBtnAccent);
    }

    // Registers window class, creates main application window, and applies Windows 11 dark mode
    bool AppWindow::Create(int nCmdShow) {
        // Common controls initialization structure
        INITCOMMONCONTROLSEX icex;
        // Set size of structure
        icex.dwSize = sizeof(INITCOMMONCONTROLSEX);
        // Enable standard Win95 controls and Progress Bar control
        icex.dwICC = ICC_WIN95_CLASSES | ICC_PROGRESS_CLASS;
        // Initialize common controls
        InitCommonControlsEx(&icex);

        // Extended window class registration structure
        WNDCLASSEXW wc = { sizeof(WNDCLASSEXW) };
        // Set class style to redraw entire window on horizontal or vertical resize
        wc.style = CS_HREDRAW | CS_VREDRAW;
        // Assign static window procedure router
        wc.lpfnWndProc = AppWindow::WndProc;
        // Zero class extra bytes
        wc.cbClsExtra = 0;
        // Reserve window extra memory to store this instance pointer
        wc.cbWndExtra = sizeof(AppWindow*);
        // Associate application instance handle
        wc.hInstance = m_hInstance;
        // Load default application icon
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        // Load standard arrow cursor
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        // Assign dark theme background brush
        wc.hbrBackground = m_hBrushBg;
        // No window menu
        wc.lpszMenuName = NULL;
        // Class name identifier
        wc.lpszClassName = L"PdfOcrStudioMainWindowClass";
        // Load small application icon
        wc.hIconSm = LoadIcon(NULL, IDI_APPLICATION);

        // Register window class with Windows subsystem
        if (!RegisterClassExW(&wc)) return false;

        // Register custom child window class for double-buffered PDF page image preview canvas
        WNDCLASSEXW previewWc = { sizeof(WNDCLASSEXW) };
        // Redraw preview canvas cleanly on horizontal or vertical resize
        previewWc.style = CS_HREDRAW | CS_VREDRAW;
        // Bind preview canvas static window procedure
        previewWc.lpfnWndProc = AppWindow::PreviewCanvasWndProc;
        // Zero class extra bytes
        previewWc.cbClsExtra = 0;
        // Reserve pointer slot for AppWindow owner reference
        previewWc.cbWndExtra = sizeof(AppWindow*);
        // Bind application instance handle
        previewWc.hInstance = m_hInstance;
        // Use standard arrow cursor over page preview
        previewWc.hCursor = LoadCursor(NULL, IDC_ARROW);
        // Suppress default background brush (handled in double-buffered WM_PAINT)
        previewWc.hbrBackground = NULL;
        // Unique class name for the live PDF page preview control
        previewWc.lpszClassName = L"PdfPagePreviewCanvasClass";
        // Register preview canvas class (ignore if already registered)
        RegisterClassExW(&previewWc);

        // Create the main application window with drag-and-drop file support and 3-pane side-by-side workspace
        m_hWndMain = CreateWindowExW(
            WS_EX_ACCEPTFILES,
            wc.lpszClassName,
            L"PDF OCR & Word Studio — Live Page Preview & Side-by-Side AI OCR / Translation",
            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            CW_USEDEFAULT, CW_USEDEFAULT, 1380, 880,
            NULL, NULL, m_hInstance, this
        );

        // Verify window creation success
        if (!m_hWndMain) return false;

        // Flag enabling immersive dark mode for window frame and title bar
        BOOL dark = TRUE;
        // Apply immersive dark mode attribute to title bar (Windows 10 2004+)
        DwmSetWindowAttribute(m_hWndMain, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        // Apply legacy dark mode attribute for older Windows 10 builds (build 1809/1903)
        DwmSetWindowAttribute(m_hWndMain, 19, &dark, sizeof(dark));

        // Display the window using specified or default show command
        ShowWindow(m_hWndMain, (nCmdShow <= 0) ? SW_SHOWNORMAL : nCmdShow);
        // Send immediate WM_PAINT to paint window contents
        UpdateWindow(m_hWndMain);
        // Return true indicating window was successfully created
        return true;
    }

    // Runs the standard Win32 message dispatch loop until WM_QUIT is received or GetMessage fails
    int AppWindow::Run() {
        // Standard Win32 MSG structure
        MSG msg = { 0 };
        // Tri-state return value from GetMessageW (>0 message, 0 WM_QUIT, -1 error)
        BOOL bRet = 0;
        // Retrieve messages from thread message queue safely checking > 0 to avoid infinite loops on -1
        while ((bRet = GetMessageW(&msg, NULL, 0, 0)) > 0) {
            // Translate virtual-key messages into character messages
            TranslateMessage(&msg);
            // Dispatch message to window procedure
            DispatchMessageW(&msg);
        }
        // Return error code -1 if GetMessageW failed, otherwise return WM_QUIT exit code
        return (bRet == -1) ? -1 : static_cast<int>(msg.wParam);
    }

    // Static window procedure router redirecting messages to member HandleMessage
    LRESULT CALLBACK AppWindow::WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        // Pointer to AppWindow instance
        AppWindow* pThis = nullptr;
        // Check if window is currently being created
        if (msg == WM_NCCREATE) {
            // Cast lParam to create structure
            CREATESTRUCTW* pCreate = reinterpret_cast<CREATESTRUCTW*>(lParam);
            // Retrieve AppWindow instance pointer passed to CreateWindowEx
            pThis = reinterpret_cast<AppWindow*>(pCreate->lpCreateParams);
            // Store instance pointer in window user data
            SetWindowLongPtr(hWnd, GWLP_USERDATA, (LONG_PTR)pThis);
        } else {
            // Retrieve instance pointer previously stored in window user data
            pThis = reinterpret_cast<AppWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
        }

        // If instance pointer is valid
        if (pThis) {
            // Forward message to class member function
            return pThis->HandleMessage(hWnd, msg, wParam, lParam);
        }
        // Default message processing for early messages
        return DefWindowProc(hWnd, msg, wParam, lParam);
    }

    // Window procedure for the custom double-buffered PDF page preview child canvas
    LRESULT CALLBACK AppWindow::PreviewCanvasWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        // Pointer to owning AppWindow controller
        AppWindow* pOwner = nullptr;
        // Capture owner pointer during control creation
        if (msg == WM_NCCREATE) {
            // Extract creation parameters
            CREATESTRUCTW* pCreate = reinterpret_cast<CREATESTRUCTW*>(lParam);
            // Read AppWindow pointer passed via CreateWindowExW lpParam
            pOwner = reinterpret_cast<AppWindow*>(pCreate->lpCreateParams);
            // Store pointer in per-window user data slot
            SetWindowLongPtr(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pOwner));
        } else {
            // Retrieve stored AppWindow owner pointer
            pOwner = reinterpret_cast<AppWindow*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
        }

        // Suppress background erase to prevent flicker during live page updates and resizing
        if (msg == WM_ERASEBKGND) {
            // Indicate background erase is handled by WM_PAINT
            return 1;
        }

        // Render double-buffered page preview on WM_PAINT
        if (msg == WM_PAINT && pOwner) {
            // Win32 paint structure
            PAINTSTRUCT ps;
            // Begin painting preview canvas
            HDC hdc = BeginPaint(hWnd, &ps);
            // Query full client bounds of canvas
            RECT rcClient;
            // Populate client rectangle
            GetClientRect(hWnd, &rcClient);
            // Delegate double-buffered GDI/GDI+ rendering to owner
            pOwner->PaintPagePreviewCanvas(hdc, rcClient);
            // End painting cycle
            EndPaint(hWnd, &ps);
            // Return zero indicating paint handled
            return 0;
        }

        // Forward all other messages to default window procedure
        return DefWindowProc(hWnd, msg, wParam, lParam);
    }

    // Loads a page JPEG from disk into an unlocked, downscaled in-memory GDI+ Bitmap and refreshes the preview pane
    void AppWindow::LoadPreviewImageFromDisk(
        const std::wstring& imagePath,
        int pageNumber,
        int totalPages,
        bool isProcessing,
        const std::wstring& badgeText
    ) {
        // Store active 1-based page number
        m_previewPageNumber = pageNumber;
        // Store total document page count
        m_previewTotalPages = totalPages;
        // Store active processing indicator state
        m_previewIsProcessing = isProcessing;
        // Store status badge caption
        m_previewPhaseBadge = badgeText;

        // Clear active preview bitmap if caller explicitly passed an empty image path
        if (imagePath.empty()) {
            // Release GDI+ source bitmap
            m_pPreviewBitmap.reset();
            // Clear cached path tracking
            m_loadedPreviewPath.clear();
            // Free pre-scaled GDI preview bitmap
            InvalidatePreviewBitmapCache();
        // Decode from disk ONLY when the requested path changed or no decoded bitmap is resident
        } else if (imagePath != m_loadedPreviewPath || !m_pPreviewBitmap) {
            // Non-throwing filesystem error code for safe disk existence check
            std::error_code ec;
            // Verify image file exists on disk without throwing exceptions on permission errors
            if (std::filesystem::exists(imagePath, ec)) {
                // Open temporary file-backed GDI+ bitmap in local scope so file handle closes immediately
                Gdiplus::Bitmap diskBmp(imagePath.c_str());
                // Verify GDI+ decoded the JPEG successfully and dimensions are non-zero
                if (diskBmp.GetLastStatus() == Gdiplus::Ok && diskBmp.GetWidth() > 0 && diskBmp.GetHeight() > 0) {
                    // Original bitmap width
                    UINT srcW = diskBmp.GetWidth();
                    // Original bitmap height
                    UINT srcH = diskBmp.GetHeight();
                    // Cap in-memory preview height at 1200px (~2.5 MB RAM max) to keep host RAM strictly bounded
                    const UINT maxPreviewDim = 1200;
                    // Determine largest side of source bitmap
                    UINT maxSide = (srcW > srcH) ? srcW : srcH;
                    // Compute target clone width
                    UINT dstW = srcW;
                    // Compute target clone height
                    UINT dstH = srcH;
                    // Scale proportionally if source exceeds 1200px
                    if (maxSide > maxPreviewDim) {
                        // Compute aspect-preserving scale factor
                        float scale = static_cast<float>(maxPreviewDim) / static_cast<float>(maxSide);
                        // Compute scaled width (at least 1px)
                        dstW = (std::max)(1u, static_cast<UINT>(srcW * scale));
                        // Compute scaled height (at least 1px)
                        dstH = (std::max)(1u, static_cast<UINT>(srcH * scale));
                    }
                    // Allocate purely in-memory 24-bit RGB bitmap independent of disk file
                    auto memBmp = std::make_unique<Gdiplus::Bitmap>(dstW, dstH, PixelFormat24bppRGB);
                    // Bind GDI+ graphics surface to memory bitmap
                    Gdiplus::Graphics gMem(memBmp.get());
                    // Use high-quality bicubic filtering for sharp text downsampling
                    gMem.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                    // Use pixel offset mode for crisp glyph edges
                    gMem.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
                    // Copy rendered PDF page onto memory bitmap
                    gMem.DrawImage(&diskBmp, 0, 0, dstW, dstH);
                    // Replace active preview bitmap (freeing previous page bitmap automatically)
                    m_pPreviewBitmap = std::move(memBmp);
                    // Record decoded path so repeated status updates on the same page skip disk decoding
                    m_loadedPreviewPath = imagePath;
                    // Invalidate pre-scaled HBITMAP cache so next paint scales the new page once
                    InvalidatePreviewBitmapCache();
                }
            }
        }

        // Update sub-header label above the page image preview control
        if (m_hLblPageImageSub) {
            // String stream formatting sub-header text
            std::wstringstream subSs;
            // Format active page number and processing state
            if (pageNumber > 0 && totalPages > 0) {
                // Show page X of Y and live state
                subSs << L"Page " << pageNumber << L" of " << totalPages
                      << (isProcessing ? L" [Under Process]" : L" [Ready]");
            } else {
                // Default idle label
                subSs << L"Waiting for PDF...";
            }
            // Apply text to sub-header static label
            SetWindowTextW(m_hLblPageImageSub, subSs.str().c_str());
        }

        // Trigger immediate flicker-free repaint of preview canvas
        if (m_hPagePreviewCanvas) {
            // Invalidate canvas client area
            InvalidateRect(m_hPagePreviewCanvas, NULL, FALSE);
            // Force immediate synchronous paint so user sees page before blocking work
            UpdateWindow(m_hPagePreviewCanvas);
        }
    }

    // Renders the offscreen double-buffered PDF page preview, paper drop shadow, and live AI status banner
    void AppWindow::PaintPagePreviewCanvas(HDC hdc, const RECT& rcClient) {
        // Compute canvas width
        int width = rcClient.right - rcClient.left;
        // Compute canvas height
        int height = rcClient.bottom - rcClient.top;
        // Abort if canvas area is collapsed
        if (width <= 2 || height <= 2) return;

        // Create offscreen memory DC for flicker-free double buffering
        HDC memDC = CreateCompatibleDC(hdc);
        // Create compatible offscreen bitmap matching canvas dimensions
        HBITMAP memBmp = CreateCompatibleBitmap(hdc, width, height);
        // Select offscreen bitmap into memory DC
        HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

        // Fill dark studio canvas background (RGB: 15, 17, 24)
        RECT rcFull = { 0, 0, width, height };
        // Create dark slate backdrop brush
        HBRUSH hBg = CreateSolidBrush(RGB(15, 17, 24));
        // Fill entire canvas backdrop
        FillRect(memDC, &rcFull, hBg);
        // Release backdrop brush
        DeleteObject(hBg);

        // Height of top status strip inside preview canvas
        const int bannerH = 28;
        // Rectangle for top status strip
        RECT rcBanner = { 1, 1, width - 1, bannerH };
        // Choose banner tint: deep teal-slate while actively processing, neutral slate when idle/complete
        COLORREF bannerBg = m_previewIsProcessing ? RGB(17, 42, 52) : RGB(24, 28, 40);
        // Create banner background brush
        HBRUSH hBannerBrush = CreateSolidBrush(bannerBg);
        // Fill status banner strip
        FillRect(memDC, &rcBanner, hBannerBrush);
        // Delete banner brush
        DeleteObject(hBannerBrush);

        // Draw status badge text inside top strip
        SetBkMode(memDC, TRANSPARENT);
        // Highlight text in bright cyan-mint when under process, soft slate-white when complete/idle
        SetTextColor(memDC, m_previewIsProcessing ? RGB(94, 234, 212) : RGB(210, 220, 240));
        // Select standard UI font for banner text
        HGDIOBJ oldFont = SelectObject(memDC, m_hFontUI);
        // Determine caption text to display in banner
        std::wstring bannerText = m_previewPhaseBadge.empty()
            ? L"Live Document Page Preview (Page under process appears here)"
            : m_previewPhaseBadge;
        // Padded text rectangle inside banner
        RECT rcBannerText = { 10, 0, width - 10, bannerH };
        // Draw single-line status caption vertically centered
        DrawTextW(memDC, bannerText.c_str(), -1, &rcBannerText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        // Compute viewport area below the banner for rendering the PDF page sheet
        int viewX = 12;
        // Top padding below status strip
        int viewY = bannerH + 10;
        // Available viewport width
        int viewW = width - 24;
        // Available viewport height
        int viewH = height - viewY - 12;

        // Check if an active page bitmap is loaded and viewport has positive space
        if (m_pPreviewBitmap && m_pPreviewBitmap->GetWidth() > 0 && m_pPreviewBitmap->GetHeight() > 0 && viewW > 20 && viewH > 20) {
            // Retrieve bitmap width
            float imgW = static_cast<float>(m_pPreviewBitmap->GetWidth());
            // Retrieve bitmap height
            float imgH = static_cast<float>(m_pPreviewBitmap->GetHeight());
            // Compute horizontal fit ratio
            float scaleX = static_cast<float>(viewW) / imgW;
            // Compute vertical fit ratio
            float scaleY = static_cast<float>(viewH) / imgH;
            // Choose smaller scale factor to preserve exact page aspect ratio without cropping
            float scale = (scaleX < scaleY) ? scaleX : scaleY;

            // Compute fitted page draw width
            int drawW = (std::max)(1, static_cast<int>(imgW * scale));
            // Compute fitted page draw height
            int drawH = (std::max)(1, static_cast<int>(imgH * scale));
            // Center page horizontally within viewport
            int drawX = viewX + (viewW - drawW) / 2;
            // Center page vertically within viewport
            int drawY = viewY + (viewH - drawH) / 2;

            // Draw subtle dark drop shadow behind paper sheet (+5px offset)
            RECT rcShadow = { drawX + 5, drawY + 5, drawX + drawW + 5, drawY + drawH + 5 };
            // Create deep shadow brush
            HBRUSH hShadow = CreateSolidBrush(RGB(6, 7, 11));
            // Paint drop shadow
            FillRect(memDC, &rcShadow, hShadow);
            // Delete shadow brush
            DeleteObject(hShadow);

            // Rebuild pre-scaled GDI HBITMAP cache only when page changes or canvas dimensions change
            if (!m_hCachedPreviewBmp || m_cachedPreviewW != drawW || m_cachedPreviewH != drawH) {
                // Release prior cached bitmap if dimensions changed
                InvalidatePreviewBitmapCache();
                // Create compatible GDI bitmap matching exact fitted draw dimensions
                m_hCachedPreviewBmp = CreateCompatibleBitmap(hdc, drawW, drawH);
                // Verify bitmap allocation succeeded before rendering
                if (m_hCachedPreviewBmp) {
                    // Create temporary memory DC for one-time bicubic GDI+ downscale
                    HDC scaleDC = CreateCompatibleDC(hdc);
                    // Select target cached bitmap into scaling DC
                    HGDIOBJ prevScaleBmp = SelectObject(scaleDC, m_hCachedPreviewBmp);
                    // Fill crisp white paper backdrop inside cached sheet bitmap
                    RECT rcSheet = { 0, 0, drawW, drawH };
                    // Paint white sheet background
                    FillRect(scaleDC, &rcSheet, (HBRUSH)GetStockObject(WHITE_BRUSH));
                    // Scope block ensuring GDI+ Graphics flushes before GDI object deselection
                    {
                        // Attach GDI+ graphics context to scaling memory DC
                        Gdiplus::Graphics g(scaleDC);
                        // Enable high-quality bicubic resampling so small Indic matras stay legible
                        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                        // Enable high-quality pixel offset mode for sharp edges
                        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
                        // Render fitted page bitmap into cached HBITMAP once
                        g.DrawImage(m_pPreviewBitmap.get(), 0, 0, drawW, drawH);
                    }
                    // Restore previous bitmap on scaling DC
                    SelectObject(scaleDC, prevScaleBmp);
                    // Delete temporary scaling DC
                    DeleteDC(scaleDC);
                    // Record cached width
                    m_cachedPreviewW = drawW;
                    // Record cached height
                    m_cachedPreviewH = drawH;
                }
            }

            // Blit pre-scaled page bitmap onto offscreen buffer in <1 ms (eliminating GDI+ scaling on every WM_PAINT)
            if (m_hCachedPreviewBmp) {
                // Create source DC holding cached HBITMAP
                HDC srcDC = CreateCompatibleDC(memDC);
                // Select cached page bitmap into source DC
                HGDIOBJ prevSrcBmp = SelectObject(srcDC, m_hCachedPreviewBmp);
                // Perform fast native GDI BitBlt onto paper sheet rectangle
                BitBlt(memDC, drawX, drawY, drawW, drawH, srcDC, 0, 0, SRCCOPY);
                // Restore original bitmap on source DC
                SelectObject(srcDC, prevSrcBmp);
                // Delete temporary source DC
                DeleteDC(srcDC);
            } else {
                // Fallback direct GDI+ paint if compatible bitmap allocation failed
                Gdiplus::Graphics g(memDC);
                // Enable high-quality bicubic resampling
                g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                // Draw fitted page bitmap directly onto memory DC
                g.DrawImage(m_pPreviewBitmap.get(), drawX, drawY, drawW, drawH);
            }

            // Draw accent border around page sheet (glowing teal while actively processing, crisp slate when done)
            COLORREF pageBorderColor = m_previewIsProcessing ? RGB(45, 212, 191) : RGB(80, 90, 120);
            // Use 2px border while actively scanning, 1px border when idle
            HPEN hPagePen = CreatePen(PS_SOLID, m_previewIsProcessing ? 2 : 1, pageBorderColor);
            // Select border pen
            HGDIOBJ oldPen = SelectObject(memDC, hPagePen);
            // Select hollow brush so page image is not overwritten
            HGDIOBJ oldBr = SelectObject(memDC, GetStockObject(NULL_BRUSH));
            // Frame the rendered page
            Rectangle(memDC, drawX, drawY, drawX + drawW, drawY + drawH);
            // Restore brush
            SelectObject(memDC, oldBr);
            // Restore pen
            SelectObject(memDC, oldPen);
            // Delete page border pen
            DeleteObject(hPagePen);
        } else if (viewW > 40 && viewH > 40) {
            // Draw empty-state placeholder instructions when no PDF page has been extracted yet
            RECT rcPlaceholder = { viewX + 16, viewY + 16, viewX + viewW - 16, viewY + viewH - 16 };
            // Set muted slate text color
            SetTextColor(memDC, RGB(130, 140, 170));
            // Informative empty-state guide message
            const wchar_t* emptyMsg =
                L"No Document Page Loaded Yet\r\n\r\n"
                L"Select a PDF above and click '1. OCR to Word' or 'Complete Pipeline'.\r\n"
                L"Each page being processed will appear visually right here,\r\n"
                L"with its live AI OCR & Translation shown side-by-side on the right.";
            // Compute text height for vertical centering
            RECT rcCalc = rcPlaceholder;
            // Measure wrapped text height
            int textH = DrawTextW(memDC, emptyMsg, -1, &rcCalc, DT_CENTER | DT_WORDBREAK | DT_CALCRECT);
            // Vertically center placeholder block
            RECT rcDraw = rcPlaceholder;
            // Offset top coordinate to center text block vertically
            rcDraw.top = viewY + (std::max)(16, (viewH - textH) / 2);
            // Render centered placeholder instructions
            DrawTextW(memDC, emptyMsg, -1, &rcDraw, DT_CENTER | DT_WORDBREAK);
        }

        // Draw outer 1px frame around entire preview control matching dark edit controls
        HPEN hFramePen = CreatePen(PS_SOLID, 1, RGB(55, 62, 86));
        // Select outer frame pen
        HGDIOBJ prevPen = SelectObject(memDC, hFramePen);
        // Select hollow brush
        HGDIOBJ prevBr = SelectObject(memDC, GetStockObject(NULL_BRUSH));
        // Draw outer border rectangle
        Rectangle(memDC, 0, 0, width, height);
        // Draw horizontal divider line below status banner
        MoveToEx(memDC, 0, bannerH, NULL);
        // Complete divider line across width
        LineTo(memDC, width, bannerH);
        // Restore previous brush
        SelectObject(memDC, prevBr);
        // Restore previous pen
        SelectObject(memDC, prevPen);
        // Delete outer frame pen
        DeleteObject(hFramePen);

        // Restore original font on memory DC
        SelectObject(memDC, oldFont);
        // Blit completed offscreen buffer onto screen DC in a single atomic operation
        BitBlt(hdc, 0, 0, width, height, memDC, 0, 0, SRCCOPY);

        // Restore original bitmap handle
        SelectObject(memDC, oldBmp);
        // Delete offscreen bitmap
        DeleteObject(memBmp);
        // Delete offscreen memory DC
        DeleteDC(memDC);
    }

    // Maps the UI language combo box selection index consistently to the SupportedLanguage enum
    SupportedLanguage AppWindow::GetSelectedLanguage() const {
        // Query selected 0-based index from language dropdown
        int langIdx = static_cast<int>(SendMessage(m_hComboLanguage, CB_GETCURSEL, 0, 0));
        // Map UI dropdown order (0=Auto, 1=Hindi, 2=English, ...) to SupportedLanguage enum
        switch (langIdx) {
            // Index 1 -> Hindi (Devanagari)
            case 1: return SupportedLanguage::Hindi;
            // Index 2 -> English
            case 2: return SupportedLanguage::English;
            // Index 3 -> Marathi (Devanagari)
            case 3: return SupportedLanguage::Marathi;
            // Index 4 -> Punjabi (Gurmukhi)
            case 4: return SupportedLanguage::Punjabi;
            // Index 5 -> Gujarati
            case 5: return SupportedLanguage::Gujarati;
            // Index 6 -> Bangla (Bengali)
            case 6: return SupportedLanguage::Bangla;
            // Index 7 -> Tamil
            case 7: return SupportedLanguage::Tamil;
            // Index 8 -> Telugu
            case 8: return SupportedLanguage::Telugu;
            // Index 9 -> Kannada
            case 9: return SupportedLanguage::Kannada;
            // Index 0 or default -> AutoDetect
            default: return SupportedLanguage::AutoDetect;
        }
    }

    // Creates all child controls, combo boxes, buttons, progress bar, and text views
    void AppWindow::CreateControls(HWND hWnd) {
        // Create standard UI font (Segoe UI 15px)
        m_hFontUI = CreateFontW(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        // Create bold header font (Segoe UI 16px Semibold)
        m_hFontHeader = CreateFontW(16, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        // Create monospace font for execution log (Consolas 13px)
        m_hFontLog = CreateFontW(13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Consolas");
        // Create clear Devanagari font for Hindi OCR preview (Nirmala UI 16px)
        m_hFontDevanagari = CreateFontW(16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Nirmala UI");

        // Top Row: Source PDF File label
        m_hLblFile = CreateWindowW(L"STATIC", L"Source PDF File (Streaming support up to 1GB):", WS_CHILD | WS_VISIBLE, 20, 12, 450, 20, hWnd, NULL, m_hInstance, NULL);
        // Apply header font to file label
        SendMessage(m_hLblFile, WM_SETFONT, (WPARAM)m_hFontHeader, TRUE);

        // Source PDF file path edit box
        m_hEditPdfPath = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 20, 34, 880, 28, hWnd, (HMENU)101, m_hInstance, NULL);
        // Apply UI font to edit box
        SendMessage(m_hEditPdfPath, WM_SETFONT, (WPARAM)m_hFontUI, TRUE);

        // Browse PDF button (Owner-drawn for dark theme styling)
        m_hBtnBrowse = CreateWindowW(L"BUTTON", L"Browse...", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 915, 33, 145, 30, hWnd, (HMENU)102, m_hInstance, NULL);
        // Apply UI font to browse button
        SendMessage(m_hBtnBrowse, WM_SETFONT, (WPARAM)m_hFontUI, TRUE);

        // Row 1: Target Document Language label
        m_hLblLang = CreateWindowW(L"STATIC", L"Target Document Language:", WS_CHILD | WS_VISIBLE, 20, 70, 220, 18, hWnd, NULL, m_hInstance, NULL);
        // Apply UI font to language label
        SendMessage(m_hLblLang, WM_SETFONT, (WPARAM)m_hFontUI, TRUE);

        // Target language dropdown combo box
        m_hComboLanguage = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, 20, 90, 240, 250, hWnd, (HMENU)103, m_hInstance, NULL);
        // Apply UI font to language combo box
        SendMessage(m_hComboLanguage, WM_SETFONT, (WPARAM)m_hFontUI, TRUE);
        // Add Auto Detect language option
        SendMessageW(m_hComboLanguage, CB_ADDSTRING, 0, (LPARAM)L"Auto Detect");
        // Add Hindi (Devanagari) language option
        SendMessageW(m_hComboLanguage, CB_ADDSTRING, 0, (LPARAM)L"Hindi (Devanagari)");
        // Add English language option
        SendMessageW(m_hComboLanguage, CB_ADDSTRING, 0, (LPARAM)L"English");
        // Add Marathi (Devanagari) language option
        SendMessageW(m_hComboLanguage, CB_ADDSTRING, 0, (LPARAM)L"Marathi (Devanagari)");
        // Add Punjabi (Gurmukhi) language option
        SendMessageW(m_hComboLanguage, CB_ADDSTRING, 0, (LPARAM)L"Punjabi (Gurmukhi)");
        // Add Gujarati language option
        SendMessageW(m_hComboLanguage, CB_ADDSTRING, 0, (LPARAM)L"Gujarati");
        // Add Bangla (Bengali) language option
        SendMessageW(m_hComboLanguage, CB_ADDSTRING, 0, (LPARAM)L"Bangla (Bengali)");
        // Add Tamil language option
        SendMessageW(m_hComboLanguage, CB_ADDSTRING, 0, (LPARAM)L"Tamil");
        // Add Telugu language option
        SendMessageW(m_hComboLanguage, CB_ADDSTRING, 0, (LPARAM)L"Telugu");
        // Add Kannada language option
        SendMessageW(m_hComboLanguage, CB_ADDSTRING, 0, (LPARAM)L"Kannada");
        // Set default selected language to Hindi (Index 1)
        SendMessageW(m_hComboLanguage, CB_SETCURSEL, 1, 0);

        // AI Host Application label
        m_hLblHost = CreateWindowW(L"STATIC", L"AI Host Application / Runtime Engine:", WS_CHILD | WS_VISIBLE, 280, 70, 350, 18, hWnd, NULL, m_hInstance, NULL);
        // Apply UI font to host label
        SendMessage(m_hLblHost, WM_SETFONT, (WPARAM)m_hFontUI, TRUE);

        // AI Host engine dropdown combo box
        m_hComboHostApp = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, 280, 90, 540, 250, hWnd, (HMENU)104, m_hInstance, NULL);
        // Apply UI font to host combo box
        SendMessage(m_hComboHostApp, WM_SETFONT, (WPARAM)m_hFontUI, TRUE);
        // Add LM Studio host option
        SendMessageW(m_hComboHostApp, CB_ADDSTRING, 0, (LPARAM)L"LM Studio (Local Server - Port 1234)");
        // Add Ollama host option
        SendMessageW(m_hComboHostApp, CB_ADDSTRING, 0, (LPARAM)L"Ollama (Local Service - Port 11434)");
        // Add Auto Harmonious host option
        SendMessageW(m_hComboHostApp, CB_ADDSTRING, 0, (LPARAM)L"Auto Harmonious (LM Studio / Ollama)");
        // Add Standalone Indic AI option
        SendMessageW(m_hComboHostApp, CB_ADDSTRING, 0, (LPARAM)L"Standalone Indic AI (EasyOCR Devanagari)");
        // Add Hybrid Two-Stage option
        SendMessageW(m_hComboHostApp, CB_ADDSTRING, 0, (LPARAM)L"Hybrid Two-Stage (Tesseract 5.5 + Vision AI)");
        // Set default host selection to LM Studio (Index 0)
        SendMessageW(m_hComboHostApp, CB_SETCURSEL, 0, 0);

        // Sync / Status AI button
        m_hBtnCheckAi = CreateWindowW(L"BUTTON", L"Sync / Status AI", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 840, 89, 220, 30, hWnd, (HMENU)206, m_hInstance, NULL);
        // Apply UI font to sync button
        SendMessage(m_hBtnCheckAi, WM_SETFONT, (WPARAM)m_hFontUI, TRUE);

        // Row 2: Select AI Model label
        m_hLblModel = CreateWindowW(L"STATIC", L"Select AI Model to Load on Host Engine:", WS_CHILD | WS_VISIBLE, 20, 128, 400, 18, hWnd, NULL, m_hInstance, NULL);
        // Apply UI font to model label
        SendMessage(m_hLblModel, WM_SETFONT, (WPARAM)m_hFontUI, TRUE);

        // Model selection dropdown combo box
        m_hComboModelSelect = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, 20, 148, 580, 250, hWnd, (HMENU)105, m_hInstance, NULL);
        // Apply UI font to model combo box
        SendMessage(m_hComboModelSelect, WM_SETFONT, (WPARAM)m_hFontUI, TRUE);

        // Load Model into Engine button
        m_hBtnLoadModel = CreateWindowW(L"BUTTON", L"Load Model into Engine", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 615, 147, 260, 30, hWnd, (HMENU)207, m_hInstance, NULL);
        // Apply UI font to load model button
        SendMessage(m_hBtnLoadModel, WM_SETFONT, (WPARAM)m_hFontUI, TRUE);

        // Open Output Folder button
        m_hBtnOpenOutput = CreateWindowW(L"BUTTON", L"Open Folder", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 890, 147, 170, 30, hWnd, (HMENU)205, m_hInstance, NULL);
        // Apply UI font to open output button
        SendMessage(m_hBtnOpenOutput, WM_SETFONT, (WPARAM)m_hFontUI, TRUE);

        // Populate initial models list for default LM Studio host
        PopulateModelComboForHost(0);

        // Action Buttons Row: 1. OCR to Word (.docx) button
        m_hBtnStartOcr = CreateWindowW(L"BUTTON", L"1. OCR to Word (.docx)", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 20, 188, 250, 36, hWnd, (HMENU)201, m_hInstance, NULL);
        // Action Buttons Row: 2. Translate Word (.docx) to English button
        m_hBtnTranslate = CreateWindowW(L"BUTTON", L"2. Translate Word (.docx) to English", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 285, 188, 300, 36, hWnd, (HMENU)202, m_hInstance, NULL);
        // Action Buttons Row: Complete Pipeline (OCR + Translate) button
        m_hBtnOneClick = CreateWindowW(L"BUTTON", L"Complete Pipeline (OCR + Translate)", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 600, 188, 320, 36, hWnd, (HMENU)203, m_hInstance, NULL);
        // Action Buttons Row: Cancel button (disabled initially)
        m_hBtnCancel = CreateWindowW(L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW | WS_DISABLED, 935, 188, 125, 36, hWnd, (HMENU)204, m_hInstance, NULL);

        // Progress Bar control with smooth animation style
        m_hProgressBar = CreateWindowExW(0, PROGRESS_CLASSW, NULL, WS_CHILD | WS_VISIBLE | PBS_SMOOTH, 20, 234, 1040, 16, hWnd, (HMENU)301, m_hInstance, NULL);
        // Set progress bar range to 0 to 100
        SendMessage(m_hProgressBar, PBM_SETRANGE32, 0, 100);
        // Initialize progress bar position to 0
        SendMessage(m_hProgressBar, PBM_SETPOS, 0, 0);

        // Primary status description label
        m_hLblStatus = CreateWindowW(L"STATIC", L"Ready. Select a PDF file up to 1GB to begin.", WS_CHILD | WS_VISIBLE, 20, 254, 1040, 18, hWnd, NULL, m_hInstance, NULL);
        // Apply UI font to status label
        SendMessage(m_hLblStatus, WM_SETFONT, (WPARAM)m_hFontUI, TRUE);

        // Live AI engines status label
        m_hLblAiStatus = CreateWindowW(L"STATIC", L"[AI Engines] Checking background Ollama (11434) & LM Studio (1234)...", WS_CHILD | WS_VISIBLE, 20, 274, 1040, 18, hWnd, NULL, m_hInstance, NULL);
        // Apply UI font to AI status label
        SendMessage(m_hLblAiStatus, WM_SETFONT, (WPARAM)m_hFontUI, TRUE);

        // Left Column: Execution Log header label
        m_hLblLog = CreateWindowW(L"STATIC", L"Execution Log:", WS_CHILD | WS_VISIBLE, 20, 298, 200, 18, hWnd, NULL, m_hInstance, NULL);
        // Apply header font to log label
        SendMessage(m_hLblLog, WM_SETFONT, (WPARAM)m_hFontHeader, TRUE);

        // Multi-line read-only log edit control
        m_hEditLog = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_READONLY, 20, 320, 400, 210, hWnd, (HMENU)302, m_hInstance, NULL);
        // Apply monospace font to log edit control
        SendMessage(m_hEditLog, WM_SETFONT, (WPARAM)m_hFontLog, TRUE);
        // Raise edit control text capacity from default 30 KB to ~2 GB so multi-hundred-page logs never truncate
        SendMessageW(m_hEditLog, EM_SETLIMITTEXT, static_cast<WPARAM>(0x7FFFFFFE), 0);

        // Left Column: Processed Pages History header label
        m_hLblHistory = CreateWindowW(L"STATIC", L"Pages History (Click for Page + OCR):", WS_CHILD | WS_VISIBLE, 20, 540, 310, 18, hWnd, NULL, m_hInstance, NULL);
        // Apply header font to history label
        SendMessage(m_hLblHistory, WM_SETFONT, (WPARAM)m_hFontHeader, TRUE);

        // Processed pages list box
        m_hListPages = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 20, 562, 310, 235, hWnd, (HMENU)303, m_hInstance, NULL);
        // Apply UI font to pages list box
        SendMessage(m_hListPages, WM_SETFONT, (WPARAM)m_hFontUI, TRUE);

        // Center Column: Document Page Preview header label
        m_hLblPageImage = CreateWindowW(L"STATIC", L"Document Page Being Processed:", WS_CHILD | WS_VISIBLE, 345, 298, 280, 18, hWnd, NULL, m_hInstance, NULL);
        // Apply header font to page preview label
        SendMessage(m_hLblPageImage, WM_SETFONT, (WPARAM)m_hFontHeader, TRUE);

        // Center Column: Page number & live status sub-header label
        m_hLblPageImageSub = CreateWindowW(L"STATIC", L"Waiting for PDF...", WS_CHILD | WS_VISIBLE, 630, 298, 190, 18, hWnd, NULL, m_hInstance, NULL);
        // Apply UI font to page preview sub-header label
        SendMessage(m_hLblPageImageSub, WM_SETFONT, (WPARAM)m_hFontUI, TRUE);

        // Center Column: Double-buffered visual PDF page preview canvas
        m_hPagePreviewCanvas = CreateWindowExW(0, L"PdfPagePreviewCanvasClass", L"", WS_CHILD | WS_VISIBLE, 345, 320, 480, 477, hWnd, (HMENU)305, m_hInstance, this);

        // Right Column: Live OCR Resultant viewer header label
        m_hLblLiveOcr = CreateWindowW(L"STATIC", L"Live OCR / Translation Output:", WS_CHILD | WS_VISIBLE, 840, 298, 280, 18, hWnd, NULL, m_hInstance, NULL);
        // Apply header font to live OCR label
        SendMessage(m_hLblLiveOcr, WM_SETFONT, (WPARAM)m_hFontHeader, TRUE);

        // Right Column: Page Header status label
        m_hLblPageHeader = CreateWindowW(L"STATIC", L"Showing: (No page processed yet)", WS_CHILD | WS_VISIBLE, 1125, 298, 235, 18, hWnd, NULL, m_hInstance, NULL);
        // Apply UI font to page header label
        SendMessage(m_hLblPageHeader, WM_SETFONT, (WPARAM)m_hFontUI, TRUE);

        // Right Column: Multi-line rich Devanagari OCR view edit control
        m_hEditPageOcrView = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_READONLY, 840, 320, 520, 477, hWnd, (HMENU)304, m_hInstance, NULL);
        // Apply clear Devanagari font (Nirmala UI) to page view
        SendMessage(m_hEditPageOcrView, WM_SETFONT, (WPARAM)m_hFontDevanagari, TRUE);
        // Raise OCR preview control capacity so dense multi-column pages never truncate
        SendMessageW(m_hEditPageOcrView, EM_SETLIMITTEXT, static_cast<WPARAM>(0x7FFFFFFE), 0);

        // Query initial live AI service health asynchronously so window startup never blocks on localhost sockets
        RefreshAiStatusAsync();
    }

    // Strips trailing descriptive text from model string to obtain clean model identifier
    static std::wstring CleanModelName(const std::wstring& raw) {
        // Find position of first space character
        size_t pos = raw.find(L' ');
        // If space was found
        if (pos != std::wstring::npos) {
            // Return substring before space
            return raw.substr(0, pos);
        }
        // Return original string if no space exists
        return raw;
    }

    // Populates the model selection combo box based on the active host engine index
    void AppWindow::PopulateModelComboForHost(int hostIndex) {
        // Clear existing items from model combo box
        SendMessage(m_hComboModelSelect, CB_RESETCONTENT, 0, 0);

        // Check if host is LM Studio (Index 0)
        if (hostIndex == 0) {
            // Add Google Gemma-4-12b-qat model as primary / recommended
            SendMessageW(m_hComboModelSelect, CB_ADDSTRING, 0, (LPARAM)L"google/gemma-4-12b-qat (12B QAT - 4k GPU Accelerated Context)");
            // Add Google Gemma-4-e4b model
            SendMessageW(m_hComboModelSelect, CB_ADDSTRING, 0, (LPARAM)L"google/gemma-4-e4b (7.5B VLM - 4k GPU Context)");
            // Add Gemma-3-27b model
            SendMessageW(m_hComboModelSelect, CB_ADDSTRING, 0, (LPARAM)L"gemma-3-27b-it-qat (27B - 4k Context)");
            // Add Qwen 3.6 27B model
            SendMessageW(m_hComboModelSelect, CB_ADDSTRING, 0, (LPARAM)L"qwen/qwen3.6-27b (27B - 4k Context)");
            // Add Devstral Small 24B model
            SendMessageW(m_hComboModelSelect, CB_ADDSTRING, 0, (LPARAM)L"mistralai/devstral-small-2-2512 (24B - 4k Context)");
            // Find configured model in combo box
            int selIdx = 0;
            // Iterate over items to find matching model
            for (int i = 0; i < 5; ++i) {
                // Buffer for item text
                WCHAR itemText[256] = { 0 };
                // Query item text
                SendMessageW(m_hComboModelSelect, CB_GETLBTEXT, i, (LPARAM)itemText);
                // Check if item contains configured model name
                if (wcsstr(itemText, Config::Instance().lmStudioVisionModel.c_str()) != NULL) {
                    // Match found
                    selIdx = i;
                    // Stop searching
                    break;
                }
            }
            // Select matching model index
            SendMessageW(m_hComboModelSelect, CB_SETCURSEL, selIdx, 0);
        // Check if host is Ollama (Index 1)
        } else if (hostIndex == 1) {
            // Add recommended MiniCPM-V Indic multimodal vision model
            SendMessageW(m_hComboModelSelect, CB_ADDSTRING, 0, (LPARAM)L"minicpm-v (Indic Multimodal VLM - Recommended)");
            // Add Gemma-4 12B model
            SendMessageW(m_hComboModelSelect, CB_ADDSTRING, 0, (LPARAM)L"gemma4:12b (Default 12B - 100% GPU)");
            // Add Qwen 2.5-VL model
            SendMessageW(m_hComboModelSelect, CB_ADDSTRING, 0, (LPARAM)L"qwen2.5vl (7B Multimodal VLM)");
            // Match configured Ollama vision model without silently overwriting user configuration
            int selIdx = 0;
            // Snapshot configured Ollama model under thread-safe lock
            std::wstring cfgOllamaModel;
            {
                // Lock global config mutex for safe read
                std::lock_guard<std::mutex> lock(Config::Instance().configMutex);
                // Copy configured Ollama vision model string
                cfgOllamaModel = Config::Instance().ollamaVisionModel;
            }
            // Scan populated items to locate matching configured Ollama model
            for (int i = 0; i < 3; ++i) {
                // Buffer for combo item label
                WCHAR itemText[256] = { 0 };
                // Read item string from dropdown
                SendMessageW(m_hComboModelSelect, CB_GETLBTEXT, i, (LPARAM)itemText);
                // Select entry when configured model matches item prefix
                if (!cfgOllamaModel.empty() && wcsstr(itemText, cfgOllamaModel.c_str()) != NULL) {
                    // Record matching item index
                    selIdx = i;
                    // Stop scanning after first match
                    break;
                }
            }
            // Apply matched Ollama selection index
            SendMessageW(m_hComboModelSelect, CB_SETCURSEL, selIdx, 0);
        // Check if host is Auto Harmonious (Index 2)
        } else if (hostIndex == 2) {
            // Add Harmonious auto-router entry
            SendMessageW(m_hComboModelSelect, CB_ADDSTRING, 0, (LPARAM)L"Harmonious Auto (LM Studio: google/gemma-4-12b-qat / Ollama: minicpm-v)");
            // Add LM Studio Gemma-4-12b option
            SendMessageW(m_hComboModelSelect, CB_ADDSTRING, 0, (LPARAM)L"google/gemma-4-12b-qat (LM Studio)");
            // Add LM Studio Gemma-4-e4b option
            SendMessageW(m_hComboModelSelect, CB_ADDSTRING, 0, (LPARAM)L"google/gemma-4-e4b (LM Studio)");
            // Add Ollama MiniCPM-V option
            SendMessageW(m_hComboModelSelect, CB_ADDSTRING, 0, (LPARAM)L"minicpm-v (Ollama)");
            // Add Ollama Gemma4:12b option
            SendMessageW(m_hComboModelSelect, CB_ADDSTRING, 0, (LPARAM)L"gemma4:12b (Ollama)");
            // Select default harmonious option
            SendMessageW(m_hComboModelSelect, CB_SETCURSEL, 0, 0);
        // Check if host is Standalone Indic AI (Index 3)
        } else if (hostIndex == 3) {
            // Add EasyOCR Devanagari offline deep learning model
            SendMessageW(m_hComboModelSelect, CB_ADDSTRING, 0, (LPARAM)L"EasyOCR Devanagari + CRAFT (In-Process Offline)");
            // Select entry
            SendMessageW(m_hComboModelSelect, CB_SETCURSEL, 0, 0);
        // Check if host is Hybrid Two-Stage (Index 4)
        } else if (hostIndex == 4) {
            // Add Hybrid Two-Stage with Gemma-4
            SendMessageW(m_hComboModelSelect, CB_ADDSTRING, 0, (LPARAM)L"google/gemma-4-12b-qat (Hybrid Tesseract + Gemma Vision)");
            // Add Hybrid Two-Stage with Gemma-4-e4b
            SendMessageW(m_hComboModelSelect, CB_ADDSTRING, 0, (LPARAM)L"google/gemma-4-e4b (Hybrid Tesseract + Gemma-4-e4b)");
            // Add Offline Tesseract 5.5 only
            SendMessageW(m_hComboModelSelect, CB_ADDSTRING, 0, (LPARAM)L"Tesseract 5.5.3 (Fast Offline Standalone)");
            // Select default hybrid option
            SendMessageW(m_hComboModelSelect, CB_SETCURSEL, 0, 0);
        }
    }

    // Formats a ServiceHealth probe result into the unified AI engine status banner string
    static std::wstring FormatAiStatusBanner(const ServiceHealth& h) {
        // String stream formatting status description
        std::wstringstream ss;
        // Format LM Studio server status and active loaded model
        ss << L"[AI Engines] LM Studio: " << (h.isLmStudioRunning ? (L"ONLINE (Active: " + (h.lmStudioModel.empty() ? L"None" : h.lmStudioModel) + L")") : L"STANDBY")
           // Format Ollama service status and active loaded model
           << L" | Ollama: " << (h.isOllamaRunning ? (L"ONLINE (Active: " + (h.ollamaModel.empty() ? L"None" : h.ollamaModel) + L")") : L"STANDBY");
        // Return formatted banner string
        return ss.str();
    }

    // Refreshes the AI engine status bar synchronously (used only when called off-startup)
    void AppWindow::RefreshAiStatus() {
        // Query health of Ollama and LM Studio services
        ServiceHealth h = m_ocrManager.CheckServices();
        // Format status banner string
        std::wstring banner = FormatAiStatusBanner(h);
        // Update AI status label text on UI thread
        if (m_hLblAiStatus) SetWindowTextW(m_hLblAiStatus, banner.c_str());
    }

    // Probes local AI engine health on the joinable service thread so the UI thread never blocks
    void AppWindow::RefreshAiStatusAsync() {
        // Skip spawning if another service task or shutdown is already active
        if (m_isShuttingDown.load() || m_isModelLoading.load() || m_isProcessing.load()) return;
        // Join any previously finished service thread before launching a new probe
        if (m_serviceThread.joinable()) {
            // Reclaim finished service thread handle
            m_serviceThread.join();
        }
        // Launch lightweight asynchronous health probe on joinable service thread
        m_serviceThread = std::thread([this]() {
            // Abort immediately if window started tearing down
            if (m_isShuttingDown.load()) return;
            // Probe LM Studio and Ollama endpoints off the UI thread
            ServiceHealth h = m_ocrManager.CheckServices();
            // Build formatted status banner string
            std::wstring banner = FormatAiStatusBanner(h);
            // Post banner update safely to UI thread (auto-freed if shutdown raced)
            PostAppLParam(WM_APP_AI_STATUS, new AiStatusMessageData{ banner });
        });
    }

    // Switches the UI between active model loading marquee state and normal idle state
    void AppWindow::SetModelLoadingState(
        bool isLoading,
        const std::wstring& modelName,
        const std::wstring& engineName,
        bool resetProgress
    ) {
        // Record active model-loading state atomically
        m_isModelLoading.store(isLoading);
        // Check if model loading is starting
        if (isLoading) {
            // Switch progress bar style to marquee (continuous scrolling animation)
            SetWindowLongPtrW(m_hProgressBar, GWL_STYLE, WS_CHILD | WS_VISIBLE | PBS_MARQUEE);
            // Notify common control that window style changed so marquee renders immediately
            SetWindowPos(m_hProgressBar, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
            // Enable marquee animation with 30ms interval
            SendMessageW(m_hProgressBar, PBM_SETMARQUEE, TRUE, 30);

            // Determine display host name
            std::wstring host = engineName.empty() ? L"AI Engine" : engineName;
            // String stream building status message
            std::wstringstream ss;
            // Format model loading status message
            ss << L"[Loading Model] Loading " << modelName << L" into GPU VRAM on " << host << L" (please wait ~15-25 seconds)...";
            // Update status label
            SetWindowTextW(m_hLblStatus, ss.str().c_str());

            // Disable action buttons and dropdowns during model load (Cancel remains disabled for model load)
            SetControlsForBusyState(true, false);
        // Handle model loading completion
        } else {
            // Disable marquee animation
            SendMessageW(m_hProgressBar, PBM_SETMARQUEE, FALSE, 0);
            // Revert progress bar style to standard smooth progress
            SetWindowLongPtrW(m_hProgressBar, GWL_STYLE, WS_CHILD | WS_VISIBLE | PBS_SMOOTH);
            // Notify common control that window style changed back from marquee
            SetWindowPos(m_hProgressBar, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
            // Reset progress bar range
            SendMessageW(m_hProgressBar, PBM_SETRANGE32, 0, 100);
            // Reset progress bar position to zero only when explicitly requested (preserve 100% after OCR!)
            if (resetProgress) {
                // Zero out progress bar fill
                SendMessageW(m_hProgressBar, PBM_SETPOS, 0, 0);
            }

            // Re-enable controls only if no document workflow is actively running
            if (!m_isProcessing.load()) {
                // Restore interactive state for all buttons and dropdowns
                SetControlsForBusyState(false, false);
            }
        }
    }

    // Spawns joinable service thread to load the selected vision model into GPU memory
    void AppWindow::TriggerLoadModel() {
        // Return if workflow, model load, or shutdown is already active
        if (m_isProcessing.load() || m_isModelLoading.load() || m_isShuttingDown.load()) return;

        // Retrieve selected host engine index
        int hostIdx = static_cast<int>(SendMessageW(m_hComboHostApp, CB_GETCURSEL, 0, 0));
        // Buffer receiving selected model text
        WCHAR szModel[256] = { 0 };
        // Get text from model selection combo box
        GetWindowTextW(m_hComboModelSelect, szModel, 256);
        // Convert to std::wstring
        std::wstring rawModel(szModel);
        // Strip descriptive labels to get clean model ID
        std::wstring model = CleanModelName(rawModel);

        // Guard offline CPU engines (EasyOCR / Tesseract) so we never send "Tesseract" or "EasyOCR" to LM Studio!
        if (hostIdx == 3 || rawModel.find(L"Tesseract") != std::wstring::npos || rawModel.find(L"EasyOCR") != std::wstring::npos) {
            // Inform user in execution log that offline engines load lazily in-process without GPU server preload
            AppendLog(L"[Offline Engine] " + rawModel + L" runs locally in-process and does not require GPU server preloading.");
            // Update status label cleanly
            SetWindowTextW(m_hLblStatus, L"Offline OCR engine selected — ready immediately without server preload.");
            // Return without launching any GPU model load
            return;
        }

        // Detect if an explicit Ollama model entry was picked inside Auto Harmonious dropdown
        bool autoPickedOllama = (hostIdx == 2 && rawModel.find(L"(Ollama)") != std::wstring::npos);
        // Determine host engine display name
        std::wstring engineName = (hostIdx == 0) ? L"LM Studio" : ((hostIdx == 1 || autoPickedOllama) ? L"Ollama" : L"Auto Router");

        // Resolve clean model target for Harmonious Auto placeholder
        std::wstring targetModel = (model.empty() || model == L"Harmonious" || model == L"EasyOCR" || model == L"Tesseract")
            ? L"google/gemma-4-12b-qat"
            : model;

        // Mark model loading active before starting service thread to prevent overlapping clicks
        m_isModelLoading.store(true);
        // Invalidate translation backend cache since active VRAM model is changing
        m_translator.InvalidateBackendCache();

        // Post message to UI thread to activate animated marquee bar safely
        PostAppLParam(WM_APP_MODEL_LOADING_START, new ModelLoadingMessageData{ targetModel, engineName, true });

        // Join any prior completed service thread before starting the new model load thread
        if (m_serviceThread.joinable()) {
            // Reclaim finished service thread
            m_serviceThread.join();
        }

        // Launch joinable service thread to perform model loading without blocking Win32 message loop
        m_serviceThread = std::thread([this, hostIdx, autoPickedOllama, targetModel, engineName]() {
            // Helper lambda posting log messages safely to the UI thread
            auto logger = [this](const std::wstring& msg) {
                // Deliver log entry via safe post helper (auto-deletes if window closed)
                PostAppWParam(WM_APP_LOG, new LogMessageData{ msg });
            };

            // Log header delimiter
            logger(L"==================================================");
            // Flag tracking load success
            bool loadSuccess = true;
            // Attempt model loading
            try {
                // If LM Studio is selected
                if (hostIdx == 0) {
                    // Log loading request
                    logger(L"[LM Studio] Requesting model load: " + targetModel + L" into VRAM...");
                    // Load model into LM Studio VRAM
                    loadSuccess = m_ocrManager.LoadLmStudioModel(targetModel, logger);
                // If Ollama is selected directly or via Auto Harmonious "(Ollama)" item
                } else if (hostIdx == 1 || autoPickedOllama) {
                    // Log preload request
                    logger(L"[Ollama] Requesting model preload: " + targetModel + L" into VRAM...");
                    // Pre-warm model into Ollama VRAM
                    loadSuccess = m_ocrManager.LoadOllamaModel(targetModel, logger);
                // Harmonious router or Hybrid Two-Stage (LM Studio preferred)
                } else {
                    // Log LM Studio loading request
                    logger(L"[LM Studio] Requesting model load: " + targetModel + L" into VRAM (4k GPU Accelerated Context, LM Studio Preferred)...");
                    // Load model into LM Studio
                    loadSuccess = m_ocrManager.LoadLmStudioModel(targetModel, logger);
                }
            } catch (const std::exception& e) {
                // Log standard exception
                logger(L"[Error] Exception while loading model: " + Utf8ToWide(e.what()));
                // Mark failure
                loadSuccess = false;
            } catch (...) {
                // Log unknown exception
                logger(L"[Error] Unknown exception occurred while loading model.");
                // Mark failure
                loadSuccess = false;
            }

            // Refresh AI status banner off the UI thread right after load finishes
            ServiceHealth h = m_ocrManager.CheckServices();
            // Post updated AI banner string safely
            PostAppLParam(WM_APP_AI_STATUS, new AiStatusMessageData{ FormatAiStatusBanner(h) });

            // Post completion message to UI thread safely
            PostAppLParam(WM_APP_MODEL_LOADING_DONE, new ModelLoadingMessageData{ targetModel, engineName, loadSuccess });
        });
    }

    // Displays the standard Windows Open File dialog for selecting a PDF document
    void AppWindow::BrowseForPdf() {
        // Open file dialog structure
        OPENFILENAMEW ofn = { sizeof(OPENFILENAMEW) };
        // Long-path safe buffer (4096 characters) receiving selected file path
        std::vector<WCHAR> szFile(4096, 0);
        // Set dialog owner window
        ofn.hwndOwner = m_hWndMain;
        // Specify PDF and All Files filter pairs
        ofn.lpstrFilter = L"PDF Files (*.pdf)\0*.pdf\0All Files (*.*)\0*.*\0";
        // Assign file buffer pointer
        ofn.lpstrFile = szFile.data();
        // Set maximum file buffer capacity
        ofn.nMaxFile = static_cast<DWORD>(szFile.size());
        // Require file and path to exist
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;

        // Display Open File dialog and check if user selected a file
        if (GetOpenFileNameW(&ofn)) {
            // Update edit control with selected PDF path
            SetWindowTextW(m_hEditPdfPath, szFile.data());
            // Append log entry notifying selection
            AppendLog(L"Selected PDF: " + std::wstring(szFile.data()));
        }
    }

    // Appends a line of text to the execution log edit control and scrolls to bottom
    void AppWindow::AppendLog(const std::wstring& message) {
        // String stream appending carriage return and newline
        std::wstringstream ss;
        // Append message and CRLF
        ss << message << L"\r\n";
        // Formatted log line
        std::wstring line = ss.str();

        // Retrieve current text length in edit control
        int len = GetWindowTextLength(m_hEditLog);
        // Move edit control selection to end of text
        SendMessage(m_hEditLog, EM_SETSEL, (WPARAM)len, (LPARAM)len);
        // Replace selection with new log line
        SendMessageW(m_hEditLog, EM_REPLACESEL, 0, (LPARAM)line.c_str());
    }

    // Updates progress bar position and status text with current page and RAM usage
    void AppWindow::UpdateProgress(const ProcessingProgress& progress) {
        // Update progress bar position
        SendMessage(m_hProgressBar, PBM_SETPOS, static_cast<WPARAM>(progress.percentComplete), 0);

        // String stream formatting status description
        std::wstringstream ss;
        // Append stage description
        ss << progress.stageDescription;
        // If total pages are greater than zero
        if (progress.totalPages > 0) {
            // Append page numbers and current RAM consumption in megabytes
            ss << L" (Page " << progress.currentPage << L" of " << progress.totalPages
               << L" | RAM: " << progress.currentMemoryUsageMb << L" MB)";
        }
        // Update status label text
        SetWindowTextW(m_hLblStatus, ss.str().c_str());
    }

    // Checks whether a string begins with a legal numbered clause or prefix
    static bool IsLegalNumBullet(const std::wstring& str) {
        // Return false if string is empty
        if (str.empty()) return false;
        // Index tracker
        size_t i = 0;
        // Loop through leading digits or Devanagari numerals
        while (i < str.size() && (iswdigit(str[i]) || (str[i] >= 0x0966 && str[i] <= 0x096F))) {
            // Advance character index
            i++;
        }
        // If one or more digits were matched
        if (i > 0 && i < str.size()) {
            // Check for legal punctuation delimiter
            if (str[i] == L'-' || str[i] == L'.' || str[i] == L')' || str[i] == L':') {
                // Return true indicating legal numbered paragraph
                return true;
            }
        }
        // Check for common Hindi legal paragraph prefixes ("यह कि" or "प्रस्तर")
        if (str.rfind(L"यह कि", 0) == 0 || str.rfind(L"प्रस्तर", 0) == 0) return true;
        // Return false
        return false;
    }

    // Formats raw OCR Markdown text with Unicode box-drawing tables and centered headings for review viewer
    std::wstring AppWindow::FormatTextForDisplay(const std::wstring& rawText) {
        // Return empty string if input is empty
        if (rawText.empty()) return L"";

        // Input string stream over raw text
        std::wstringstream inSs(rawText);
        // Variable receiving individual lines
        std::wstring line;
        // Output string stream accumulating formatted text
        std::wstringstream outSs;

        // Flag tracking whether parser is inside a Markdown table
        bool inTable = false;
        // Table rows matrix accumulator
        std::vector<std::vector<std::wstring>> tableRows;

        // Lambda flushing accumulated table rows into a Unicode box-drawing table
        auto flushTable = [&]() {
            // Return if no rows collected
            if (tableRows.empty()) {
                // Reset inTable flag
                inTable = false;
                // Return
                return;
            }
            // Variable tracking maximum column count
            size_t numCols = 0;
            // Find maximum column count across all rows
            for (const auto& r : tableRows) {
                // Update numCols if current row has more cells
                if (r.size() > numCols) numCols = r.size();
            }
            // Return if column count is zero
            if (numCols == 0) {
                // Clear rows
                tableRows.clear();
                // Reset flag
                inTable = false;
                // Return
                return;
            }

            // Initialize column width vector with default minimum width of 4
            std::vector<size_t> colWidths(numCols, 4);
            // Calculate maximum character width for each column
            for (const auto& r : tableRows) {
                // Iterate through cells
                for (size_t c = 0; c < r.size(); ++c) {
                    // Cell text length
                    size_t len = r[c].length();
                    // Expand column width if cell length plus padding exceeds current width
                    if (len + 2 > colWidths[c]) colWidths[c] = len + 2;
                }
            }

            // Write top border starting with top-left corner (0x250C)
            outSs << L"\r\n" << wchar_t(0x250C);
            // Iterate through columns
            for (size_t c = 0; c < numCols; ++c) {
                // Write horizontal border line (0x2500)
                outSs << std::wstring(colWidths[c], wchar_t(0x2500));
                // Write column divider tee (0x252C) between columns
                if (c + 1 < numCols) outSs << wchar_t(0x252C);
            }
            // Write top-right corner (0x2510) and CRLF
            outSs << wchar_t(0x2510) << L"\r\n";

            // Iterate through table rows
            for (size_t rIdx = 0; rIdx < tableRows.size(); ++rIdx) {
                // Reference current row
                const auto& r = tableRows[rIdx];
                // Write vertical border line (0x2502)
                outSs << wchar_t(0x2502);
                // Iterate through columns
                for (size_t c = 0; c < numCols; ++c) {
                    // Extract cell string or empty string if index exceeds row size
                    std::wstring val = (c < r.size()) ? r[c] : L"";
                    // Left padding spaces
                    size_t padLeft = 1;
                    // Right padding spaces to align cell border
                    size_t padRight = (colWidths[c] > val.length() + padLeft) ? (colWidths[c] - val.length() - padLeft) : 0;
                    // Output padded cell content and vertical divider
                    outSs << std::wstring(padLeft, L' ') << val << std::wstring(padRight, L' ') << wchar_t(0x2502);
                }
                // Output newline after row
                outSs << L"\r\n";

                // Draw separator border after header row (row index 0)
                if (rIdx == 0) {
                    // Left tee (0x251C)
                    outSs << wchar_t(0x251C);
                    // Draw horizontal lines and cross tees
                    for (size_t c = 0; c < numCols; ++c) {
                        // Horizontal line
                        outSs << std::wstring(colWidths[c], wchar_t(0x2500));
                        // Cross tee (0x253C)
                        if (c + 1 < numCols) outSs << wchar_t(0x253C);
                    }
                    // Right tee (0x2524) and CRLF
                    outSs << wchar_t(0x2524) << L"\r\n";
                }
            }

            // Draw bottom border starting with bottom-left corner (0x2514)
            outSs << wchar_t(0x2514);
            // Draw horizontal lines and bottom tees
            for (size_t c = 0; c < numCols; ++c) {
                // Horizontal line
                outSs << std::wstring(colWidths[c], wchar_t(0x2500));
                // Bottom tee (0x2534)
                if (c + 1 < numCols) outSs << wchar_t(0x2534);
            }
            // Bottom-right corner (0x2518) and trailing newlines
            outSs << wchar_t(0x2518) << L"\r\n\r\n";

            // Clear table rows accumulator
            tableRows.clear();
            // Reset inTable flag
            inTable = false;
        };

        // Iterate through lines of raw text
        while (std::getline(inSs, line)) {
            // Find start of non-whitespace characters
            size_t start = line.find_first_not_of(L" \t\r\n");
            // If line is empty or whitespace only
            if (start == std::wstring::npos) {
                // Flush table if currently parsing table
                if (inTable) flushTable();
                // Append newline
                outSs << L"\r\n";
                // Continue to next line
                continue;
            }
            // Trim leading whitespace
            line = line.substr(start);
            // Find end of non-whitespace characters
            size_t end = line.find_last_not_of(L" \t\r\n");
            // If trailing whitespace exists
            if (end != std::wstring::npos) {
                // Trim trailing whitespace
                line = line.substr(0, end + 1);
            }

            // Skip residual Markdown code block fence lines in plain-text display
            if (line.rfind(L"```", 0) == 0) {
                // Continue to next line
                continue;
            }

            // Helper lambda stripping inline **bold** markers for clean Win32 EDIT presentation
            auto stripBoldAsterisks = [](const std::wstring& s) -> std::wstring {
                // Copy string for marker cleanup
                std::wstring cleaned = s;
                // Cursor position
                size_t p = 0;
                // Remove all "**" tokens cleanly
                while ((p = cleaned.find(L"**", p)) != std::wstring::npos) {
                    // Erase 2-char "**" token
                    cleaned.erase(p, 2);
                }
                // Return cleaned display text
                return cleaned;
            };

            // Check if line is a Markdown table row enclosed in pipes (preserving empty cells!)
            if (line.size() >= 2 && line.front() == L'|' && line.back() == L'|') {
                // Extract inner string strictly between outer pipes
                std::wstring inner = line.substr(1, line.size() - 2);
                // Vector holding every cell in exact column order
                std::vector<std::wstring> cells;
                // Cursor scanning pipe delimiters
                size_t cellPos = 0;
                // Split across every pipe so blank cells remain aligned
                while (true) {
                    // Locate next pipe separator
                    size_t nextPipe = inner.find(L'|', cellPos);
                    // Slice current cell substring
                    std::wstring seg = (nextPipe == std::wstring::npos) ? inner.substr(cellPos) : inner.substr(cellPos, nextPipe - cellPos);
                    // Locate first non-whitespace character
                    size_t cStart = seg.find_first_not_of(L" \t");
                    // Locate last non-whitespace character
                    size_t cEnd = seg.find_last_not_of(L" \t");
                    // Keep empty string if cell is blank so columns never shift left
                    if (cStart != std::wstring::npos && cEnd != std::wstring::npos) {
                        // Store trimmed cell stripped of inline ** markers
                        cells.push_back(stripBoldAsterisks(seg.substr(cStart, cEnd - cStart + 1)));
                    } else {
                        // Push explicit empty cell placeholder
                        cells.push_back(L"");
                    }
                    // Stop after final cell
                    if (nextPipe == std::wstring::npos) break;
                    // Advance cursor past pipe
                    cellPos = nextPipe + 1;
                }

                // Check whether row is a Markdown separator line (|---|---| or |:---:|---:|)
                bool isSep = !cells.empty();
                // Flag checking at least one dash exists
                bool seenDash = false;
                // Inspect every cell in row
                for (const auto& tok : cells) {
                    // Inspect each character of cell
                    for (wchar_t ch : tok) {
                        // Mark dash found
                        if (ch == L'-') seenDash = true;
                        // Disqualify if non-separator character appears
                        else if (ch != L':' && ch != L' ' && ch != L'\t') { isSep = false; break; }
                    }
                    // Break early if regular data row
                    if (!isSep) break;
                }
                // Skip Markdown separator row
                if (isSep && seenDash) {
                    // Continue to next line
                    continue;
                }

                // Mark inside table
                inTable = true;
                // If cells were parsed
                if (!cells.empty()) {
                    // Add row to table matrix
                    tableRows.push_back(cells);
                }
                // Continue to next line
                continue;
            // If line is not a table row but parser was previously inside table
            } else if (inTable) {
                // Flush accumulated table
                flushTable();
            }

            // Strip inline ** markers for non-table paragraph display
            line = stripBoldAsterisks(line);

            // Check for Markdown headings or short standalone formal Court/Annexure headers (never wrap long body prose)
            if (line.rfind(L"#", 0) == 0 ||
                (line.length() <= 140 && (
                    line.find(L"माननीय उच्च न्यायालय") != std::wstring::npos ||
                    line.find(L"HON'BLE") != std::wstring::npos ||
                    line.find(L"संलग्नकों का विवरण") != std::wstring::npos))) {
                // Heading text copy
                std::wstring hText = line;
                // Strip leading '#' and space characters
                while (!hText.empty() && (hText.front() == L'#' || hText.front() == L' ')) {
                    // Erase character
                    hText.erase(0, 1);
                }
                // Output decorative top border
                outSs << L"\r\n================================================================================\r\n";
                // If text length is less than 70 characters
                if (hText.length() < 70) {
                    // Calculate center padding spaces
                    size_t pad = (70 - hText.length()) / 2;
                    // Output centered heading text
                    outSs << std::wstring(pad, L' ') << hText << L"\r\n";
                } else {
                    // Output heading text
                    outSs << hText << L"\r\n";
                }
                // Output decorative bottom border
                outSs << L"================================================================================\r\n\r\n";
            // Check for short standalone legal signature blocks (guarded to <=90 chars so clauses stay left-aligned)
            } else if (line.length() <= 90 && (
                       line.rfind(L"ह०", 0) == 0 ||
                       line.rfind(L"Sd/", 0) == 0 ||
                       line.find(L"अपर मुख्य स्थायी अधिवक्ता") != std::wstring::npos ||
                       line.find(L"(शपथकर्ता)") != std::wstring::npos ||
                       line.find(L"(लिपिक)") != std::wstring::npos ||
                       line.find(L"(शपथायुक्त)") != std::wstring::npos)) {
                // Indent signature block to the right in the review viewer
                outSs << L"                                                 " << line << L"\r\n";
            // Check for numbered legal clause bullet
            } else if (IsLegalNumBullet(line)) {
                // Output formatted clause with vertical spacing
                outSs << L"\r\n" << line << L"\r\n";
            // Normal paragraph line
            } else {
                // Output text line with newline
                outSs << line << L"\r\n";
            }
        }

        // Flush trailing table if document ends inside a table
        if (inTable) flushTable();

        // Return fully formatted display text
        return outSs.str();
    }

    // Handles window resizing and dynamically calculates positions of all controls
    void AppWindow::OnSize(int newWidth, int newHeight) {
        // Return if window or child controls are not created yet
        if (!m_hWndMain || !m_hEditPdfPath) return;

        // Current width
        int W = newWidth;
        // Current height
        int H = newHeight;
        // Enforce minimum width constraint of 980px for 3-column side-by-side workspace
        if (W < 980) W = 980;
        // Enforce minimum height constraint of 640px
        if (H < 640) H = 640;

        // Allocate Win32 batch defer structure so all 29 child controls reposition atomically without flicker
        HDWP hdwp = BeginDeferWindowPos(30);
        // Helper lambda batching window moves into HDWP with graceful MoveWindow fallback
        auto place = [&](HWND hCtrl, int x, int y, int cx, int cy) {
            // Ignore uninitialized handles safely
            if (!hCtrl) return;
            // Batch into HDWP when handle is valid
            if (hdwp) {
                // Append child control bounds update without changing Z-order
                hdwp = DeferWindowPos(hdwp, hCtrl, NULL, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE);
            } else {
                // Fallback direct move if BeginDeferWindowPos failed
                MoveWindow(hCtrl, x, y, cx, cy, TRUE);
            }
        };

        // Top Row: Source PDF File
        int browseW = 140;
        // Calculate edit box width
        int editPdfW = W - 20 - browseW - 10 - 20;
        // Position source file label
        place(m_hLblFile, 20, 12, 450, 20);
        // Position PDF path edit box
        place(m_hEditPdfPath, 20, 34, editPdfW, 28);
        // Position Browse button
        place(m_hBtnBrowse, 20 + editPdfW + 10, 33, browseW, 30);

        // Row 1: Target Language & AI Host Application & Sync Button
        int syncW = 180;
        // Calculate available row 1 width
        int row1AvailW = W - 20 - syncW - 15 - 20;
        // Calculate language dropdown width (30%)
        int langW = (row1AvailW * 30) / 100;
        // Enforce minimum language dropdown width of 200px
        if (langW < 200) langW = 200;
        // Calculate host dropdown width
        int hostW = row1AvailW - langW - 15;
        // Position language label
        place(m_hLblLang, 20, 70, langW, 18);
        // Position language combo box
        place(m_hComboLanguage, 20, 90, langW, 250);
        // Position host label
        place(m_hLblHost, 20 + langW + 15, 70, hostW, 18);
        // Position host combo box
        place(m_hComboHostApp, 20 + langW + 15, 90, hostW, 250);
        // Position sync button
        place(m_hBtnCheckAi, W - 20 - syncW, 89, syncW, 30);

        // Row 2: Select AI Model & Load Model Button & Open Folder
        int openW = 140;
        // Load model button width
        int loadW = 220;
        // Model combo box width
        int modelComboW = W - 20 - openW - 10 - loadW - 15 - 20;
        // Position model label
        place(m_hLblModel, 20, 128, 400, 18);
        // Position model combo box
        place(m_hComboModelSelect, 20, 148, modelComboW, 250);
        // Position Load Model button
        place(m_hBtnLoadModel, 20 + modelComboW + 15, 147, loadW, 30);
        // Position Open Folder button
        place(m_hBtnOpenOutput, W - 20 - openW, 147, openW, 30);

        // Row 3: Action Buttons Row
        int cancelW = 110;
        // Available width for primary action buttons
        int actionAvailW = W - 40 - cancelW - 30;
        // OCR button width (28%)
        int ocrW = (actionAvailW * 28) / 100;
        // Translate button width (34%)
        int transW = (actionAvailW * 34) / 100;
        // Complete pipeline button takes remainder width
        int pipeW = actionAvailW - ocrW - transW;
        // Position 1. OCR to Word button
        place(m_hBtnStartOcr, 20, 188, ocrW, 36);
        // Position 2. Translate Word button
        place(m_hBtnTranslate, 20 + ocrW + 10, 188, transW, 36);
        // Position Complete Pipeline button
        place(m_hBtnOneClick, 20 + ocrW + 10 + transW + 10, 188, pipeW, 36);
        // Position Cancel button
        place(m_hBtnCancel, W - 20 - cancelW, 188, cancelW, 36);

        // Position Progress Bar and Status labels
        place(m_hProgressBar, 20, 234, W - 40, 16);
        // Position main status label
        place(m_hLblStatus, 20, 254, W - 40, 18);
        // Position AI engine status label
        place(m_hLblAiStatus, 20, 274, W - 40, 18);

        // Bottom 3-Pane Workspace: [Left: Log + History] | [Center: Live Document Page] | [Right: Live OCR/Translation]
        int bottomTopY = 298;
        // Box start Y position
        int bottomBoxY = 320;
        // Calculate available vertical height for 3-pane workspace
        int bottomAvailH = H - bottomBoxY - 24;
        // Enforce minimum height of 220px
        if (bottomAvailH < 220) bottomAvailH = 220;

        // Horizontal gutter spacing between the three columns
        const int colGap = 14;
        // Total usable width across all three columns
        int totalInnerW = W - 40 - (2 * colGap);
        // Left column (Log + History): 23% of usable width (clamped 245px..340px)
        int leftColW = (totalInnerW * 23) / 100;
        // Enforce minimum left column width
        if (leftColW < 245) leftColW = 245;
        // Cap maximum left column width so side-by-side Page + OCR panes get maximum screen real estate
        if (leftColW > 340) leftColW = 340;

        // Remaining width shared equally side-by-side between Document Page Preview (48%) and Live OCR Output (52%)
        int sideBySideW = totalInnerW - leftColW;
        // Center column width (Document Page Being Processed)
        int centerColW = (sideBySideW * 48) / 100;
        // Right column width (Live OCR / Translation Output right beside the page!)
        int rightColW = sideBySideW - centerColW;

        // X coordinate of Center Page Preview column
        int centerColX = 20 + leftColW + colGap;
        // X coordinate of Right Live OCR column
        int rightColX = centerColX + centerColW + colGap;

        // Calculate heights for log and pages list box in Left Column
        int logH = (bottomAvailH - 30) / 2;
        // Enforce minimum log height
        if (logH < 95) logH = 95;
        // Calculate list box height
        int listH = bottomAvailH - logH - 30;
        // Enforce minimum list box height
        if (listH < 95) listH = 95;

        // Position Left Column controls (Execution Log + Processed Pages History)
        place(m_hLblLog, 20, bottomTopY, leftColW, 18);
        // Position execution log edit box
        place(m_hEditLog, 20, bottomBoxY, leftColW, logH);
        // Position history label
        place(m_hLblHistory, 20, bottomBoxY + logH + 8, leftColW, 18);
        // Position pages list box
        place(m_hListPages, 20, bottomBoxY + logH + 28, leftColW, listH);

        // Position Center Column controls (Visual Document Page Being Processed)
        int previewSubW = (std::min)(190, centerColW / 2);
        // Position page preview title label
        place(m_hLblPageImage, centerColX, bottomTopY, centerColW - previewSubW - 6, 18);
        // Position page preview sub-header indicator
        place(m_hLblPageImageSub, centerColX + centerColW - previewSubW, bottomTopY, previewSubW, 18);
        // Position double-buffered page preview canvas
        place(m_hPagePreviewCanvas, centerColX, bottomBoxY, centerColW, bottomAvailH);

        // Position Right Column controls (Live OCR / Translation Output side-by-side next to Page Preview)
        int pageHeaderW = (std::min)(235, rightColW / 2);
        // Position live OCR header label
        place(m_hLblLiveOcr, rightColX, bottomTopY, rightColW - pageHeaderW - 6, 18);
        // Position page header indicator label
        place(m_hLblPageHeader, rightColX + rightColW - pageHeaderW, bottomTopY, pageHeaderW, 18);
        // Position page OCR view edit control
        place(m_hEditPageOcrView, rightColX, bottomBoxY, rightColW, bottomAvailH);

        // Commit all batched child window positions in a single atomic Win32 repaint pass
        if (hdwp) EndDeferWindowPos(hdwp);

        // Repaint non-clipped static labels cleanly without erasing children
        InvalidateRect(m_hWndMain, NULL, TRUE);
    }

    // Displays both the visual PDF page image and its OCR/Translated text side-by-side when a page is selected
    void AppWindow::ShowPageOcr(int pageIndex) {
        // Verify page index is valid
        if (pageIndex >= 0) {
            // String to receive display text
            std::wstring displayText;
            // Flag indicating whether showing translated text
            bool isTrans = false;

            // Check if page translation exists in memory
            if (pageIndex < static_cast<int>(m_pageTransTexts.size()) && !m_pageTransTexts[pageIndex].empty()) {
                // Assign translated text
                displayText = m_pageTransTexts[pageIndex];
                // Set translation flag
                isTrans = true;
            // Check if raw OCR text exists in memory
            } else if (pageIndex < static_cast<int>(m_pageOcrTexts.size())) {
                // Assign raw OCR text
                displayText = m_pageOcrTexts[pageIndex];
            }

            // Compute total known pages across OCR, Translation, and Image caches
            int total = static_cast<int>((std::max)(
                m_pageImagePaths.size(),
                (std::max)(m_pageOcrTexts.size(), m_pageTransTexts.size())
            ));

            // Update visual page preview canvas if cached JPEG exists for this page
            if (pageIndex < static_cast<int>(m_pageImagePaths.size()) && !m_pageImagePaths[pageIndex].empty()) {
                // Build descriptive badge for inspected page
                std::wstring badge = L"Viewing Page " + std::to_wstring(pageIndex + 1) + L" of " + std::to_wstring(total) +
                    (isTrans ? L" — Paired with English Translation" : L" — Paired with Format-Accurate OCR");
                // Render selected page image in Center Preview Canvas
                LoadPreviewImageFromDisk(m_pageImagePaths[pageIndex], pageIndex + 1, total, false, badge);
            }

            // If page text is available, display formatted output in Right OCR Pane
            if (!displayText.empty()) {
                // Format text with table borders and headings
                std::wstring formatted = FormatTextForDisplay(displayText);
                // Display formatted text in viewer edit control
                SetWindowTextW(m_hEditPageOcrView, formatted.c_str());

                // Determine accurate script tag for header
                std::wstring ocrTag = (pageIndex < static_cast<int>(m_pageOcrLabels.size()) && !m_pageOcrLabels[pageIndex].empty())
                    ? m_pageOcrLabels[pageIndex]
                    : L"OCR";
                // String stream formatting header text
                std::wstringstream ss;
                // Format viewing status
                ss << L"Page " << (pageIndex + 1) << L"/" << total
                   << (isTrans ? L" [English]" : (L" [" + ocrTag + L"]"));
                // Update page header label text
                SetWindowTextW(m_hLblPageHeader, ss.str().c_str());
            } else {
                // Explicitly clear stale text from previously viewed pages when current page has no text
                SetWindowTextW(m_hEditPageOcrView, L"(No text extracted for this page)");
                // Update page header label to reflect empty page state
                std::wstringstream ss;
                // Format page header showing page index
                ss << L"Page " << (pageIndex + 1) << L"/" << total << L" [Empty]";
                // Apply updated header text
                SetWindowTextW(m_hLblPageHeader, ss.str().c_str());
            }
        }
    }

    // Launches the background OCR workflow for 1GB+ streaming PDF conversion with 1-page lookahead pipelining
    void AppWindow::StartOcrWorkflow(bool autoTranslate) {
        // Return if another workflow, model load, or shutdown is already active
        if (m_isProcessing.load() || m_isModelLoading.load() || m_isShuttingDown.load()) return;

        // Long-path safe buffer (4096 characters) receiving input PDF path
        std::vector<WCHAR> szPath(4096, 0);
        // Read text from edit control
        GetWindowTextW(m_hEditPdfPath, szPath.data(), static_cast<int>(szPath.size()));
        // Convert to wide string
        std::wstring pdfPath(szPath.data());

        // Non-throwing filesystem error code for safe path validation
        std::error_code ec;
        // Check if PDF file path is empty or does not exist
        if (pdfPath.empty() || !std::filesystem::exists(pdfPath, ec)) {
            // Display warning message box
            MessageBoxW(m_hWndMain, L"Please select a valid PDF file first.", L"File Missing", MB_ICONWARNING);
            // Abort workflow
            return;
        }

        // Resolve selected target language via unified mapping helper
        SupportedLanguage lang = GetSelectedLanguage();

        // Retrieve selected host index
        int hostIdx = static_cast<int>(SendMessageW(m_hComboHostApp, CB_GETCURSEL, 0, 0));
        // Default engine
        OcrEngineType engine = OcrEngineType::LmStudioVision;
        // Map host selection to engine type
        switch (hostIdx) {
            // Case 0: LM Studio Vision Engine
            case 0: engine = OcrEngineType::LmStudioVision; break;
            // Case 1: Ollama Vision Engine
            case 1: engine = OcrEngineType::OllamaVision; break;
            // Case 2: Auto Harmonious Engine
            case 2: engine = OcrEngineType::AutoBest; break;
            // Case 3: Standalone Indic AI
            case 3: engine = OcrEngineType::StandaloneIndicAI; break;
            // Case 4: Hybrid Two-Stage (Tesseract + Vision AI)
            case 4: engine = OcrEngineType::HybridTwoStage; break;
            // Default: LM Studio Vision
            default: engine = OcrEngineType::LmStudioVision; break;
        }

        // Buffer receiving selected model text
        WCHAR szModel[256] = { 0 };
        // Get text from model combo box
        GetWindowTextW(m_hComboModelSelect, szModel, 256);
        // Convert to std::wstring
        std::wstring rawModel(szModel);
        // Clean model name
        std::wstring selectedModel = CleanModelName(rawModel);
        // Route Auto Harmonious explicitly when user picked a host-tagged entry in the model dropdown
        if (engine == OcrEngineType::AutoBest) {
            // Explicit Ollama entry selected inside Auto Harmonious
            if (rawModel.find(L"(Ollama)") != std::wstring::npos) {
                // Override engine to OllamaVision to match selected Ollama model
                engine = OcrEngineType::OllamaVision;
            // Explicit LM Studio entry selected inside Auto Harmonious
            } else if (rawModel.find(L"(LM Studio)") != std::wstring::npos) {
                // Override engine to LmStudioVision so selected LM Studio model is honored directly
                engine = OcrEngineType::LmStudioVision;
            }
        }
        // Route offline Tesseract selection inside Hybrid dropdown cleanly to TesseractOffline
        if (engine == OcrEngineType::HybridTwoStage && rawModel.find(L"Tesseract") != std::wstring::npos) {
            // Use dedicated offline Tesseract 5.5 engine without starting GPU vision servers
            engine = OcrEngineType::TesseractOffline;
        }
        // Clear UI placeholder tokens so backends resolve real model identifiers cleanly
        if (selectedModel == L"Harmonious" || selectedModel == L"EasyOCR" || selectedModel == L"Tesseract") {
            // Reset placeholder model name to empty
            selectedModel.clear();
        }

        // Reset any previous cancellation signal so subsequent runs after Cancel work cleanly!
        m_pdfProcessor.ResetCancel();

        // Snapshot target DPI and output directory safely before launching worker thread
        int targetDpi = 250;
        // Output directory snapshot
        std::wstring outDirSnapshot;
        {
            // Lock global configuration mutex
            std::lock_guard<std::mutex> cfgLock(Config::Instance().configMutex);
            // Copy configured scan DPI
            targetDpi = Config::Instance().targetDpi;
            // Copy configured output folder path
            outDirSnapshot = Config::Instance().outputFolder;
        }

        // Clear previous OCR and translation page caches on UI thread
        m_pageOcrTexts.clear();
        // Clear previous translation cache
        m_pageTransTexts.clear();
        // Clear previous per-page image paths
        m_pageImagePaths.clear();
        // Clear previous per-page script labels
        m_pageOcrLabels.clear();
        // Release previous page preview bitmap and clear cached HBITMAP before cleaning disk cache
        m_pPreviewBitmap.reset();
        // Clear decoded path cache
        m_loadedPreviewPath.clear();
        // Release pre-scaled preview HBITMAP
        InvalidatePreviewBitmapCache();
        // Purge stale page_*.jpg files from previous PDF sessions to prevent cross-document cache collisions
        m_pdfProcessor.CleanupCache();
        // Refresh visual page preview canvas to show active initialization state
        LoadPreviewImageFromDisk(L"", 0, 0, true, L"Preparing PDF Stream & Warming Up Vision AI Model...");
        // Reset list box items
        SendMessageW(m_hListPages, LB_RESETCONTENT, 0, 0);
        // Reset progress bar to 0% at workflow start
        SendMessageW(m_hProgressBar, PBM_SETPOS, 0, 0);
        // Show initializing text in page view
        SetWindowTextW(m_hEditPageOcrView, L"[Initializing workflow... Preparing AI Models & PDF Page Rasterizer...]");
        // Update page header
        SetWindowTextW(m_hLblPageHeader, L"Showing: Initializing...");

        // Set processing flag to true
        m_isProcessing.store(true);
        // Disable action buttons and configuration dropdowns while enabling Cancel
        SetControlsForBusyState(true, true);

        // If previous worker thread is joinable
        if (m_workerThread.joinable()) {
            // Wait for it to finish
            m_workerThread.join();
        }

        // Launch background worker thread for streaming document conversion
        m_workerThread = std::thread([this, pdfPath, lang, engine, selectedModel, autoTranslate, targetDpi, outDirSnapshot]() {
            // Helper lambda posting log messages safely to the UI thread
            auto logger = [this](const std::wstring& msg) {
                // Deliver log entry via safe post helper (auto-deletes if window closed)
                PostAppWParam(WM_APP_LOG, new LogMessageData{ msg });
            };

            // Future holding 1-page lookahead rasterization result (declared outside loop for safe cleanup)
            std::future<std::pair<bool, std::wstring>> nextPageFut;

            // Begin workflow execution block
            try {
                // Log workflow initiation
                logger(L"==================================================");
                logger(L"Starting PDF OCR to Format-Accurate Word Workflow...");
                logger(L"File: " + pdfPath);
                logger(L"Target Script / Language: " + LanguageToString(lang));
                logger(L"Selected AI Host: " + EngineToString(engine));
                // If model name is specified
                if (!selectedModel.empty()) {
                    // Log active model name
                    logger(L"Selected AI Model: " + selectedModel);
                }

                // Verify and ensure AI engines are running (skip server startup for offline Tesseract/EasyOCR!)
                if (engine == OcrEngineType::LmStudioVision ||
                    engine == OcrEngineType::AutoBest ||
                    engine == OcrEngineType::HybridTwoStage) {
                    // Determine valid LM Studio target model (defaulting empty to Gemma-4 12B QAT)
                    std::wstring targetM = selectedModel.empty() ? L"google/gemma-4-12b-qat" : selectedModel;
                    // Ensure LM Studio is active with target model
                    m_ocrManager.EnsureLmStudioRunning(targetM, logger);
                } else if (engine == OcrEngineType::OllamaVision) {
                    // Ensure Ollama service is running
                    m_ocrManager.EnsureOllamaRunning(logger);
                } else if (autoTranslate) {
                    // Offline OCR chosen with Auto-Translate enabled: still warm translation backend
                    m_ocrManager.EnsureLmStudioRunning(L"google/gemma-4-12b-qat", logger);
                }

                // Abort immediately if user clicked Cancel while AI server was starting up
                if (m_pdfProcessor.IsCanceled() || m_isShuttingDown.load()) {
                    // Log early cancellation notice
                    logger(L"[Canceled] Workflow canceled before PDF inspection.");
                    // Notify UI thread to restore controls
                    if (!m_isShuttingDown.load() && m_hWndMain) PostMessageW(m_hWndMain, WM_APP_COMPLETE, 0, 0);
                    // Exit worker thread cleanly
                    return;
                }

                // Document model structure
                DocumentModel docModel;
                // Inspect streaming PDF structure and page count
                if (!m_pdfProcessor.InspectPdf(pdfPath, docModel, logger)) {
                    // Log inspection failure
                    logger(L"[Error] Failed to inspect PDF structure. File may be encrypted or corrupted.");
                    // Post completion message to restore UI state
                    if (!m_isShuttingDown.load() && m_hWndMain) PostMessageW(m_hWndMain, WM_APP_COMPLETE, 0, 0);
                    // Abort worker thread
                    return;
                }

                // Output directory path captured safely before launch
                std::wstring outDir = outDirSnapshot;
                // Non-throwing error code for output directory creation
                std::error_code dirEc;
                // Ensure output directory exists on disk without throwing
                std::filesystem::create_directories(outDir, dirEc);
                // Extract base filename stem
                std::wstring baseName = std::filesystem::path(pdfPath).stem().wstring();
                // Target path for format-accurate OCR Word document
                std::wstring ocrDocxPath = outDir + L"\\" + baseName + L"_FormatAccurate_OCR.docx";
                // Target path for English translated Word document
                std::wstring translatedDocxPath = outDir + L"\\" + baseName + L"_English_Translation.docx";

                // Total pages to convert
                int totalPages = docModel.totalPages;
                // Human-readable label for the selected OCR script
                std::wstring scriptLabel = LanguageToString(lang) + L" OCR";
                // Preserve last non-empty sliding context across any skipped/failed page
                std::wstring lastValidTrailingContext;

                // Helper launching asynchronous 1-page lookahead rasterization on m_pdfProcessor's worker
                auto launchPageExtract = [&](int pageNum) -> std::future<std::pair<bool, std::wstring>> {
                    // Run rasterization + deskew on async worker while GPU processes previous page
                    return std::async(std::launch::async, [this, pdfPath, pageNum, targetDpi, logger]() {
                        // Output image path populated by persistent Python PDF worker
                        std::wstring imgPath;
                        // Extract and deskew target page image at configured DPI
                        bool ok = m_pdfProcessor.ExtractPageImage(pdfPath, pageNum, targetDpi, imgPath, logger);
                        // Return success flag paired with extracted image path
                        return std::make_pair(ok, imgPath);
                    });
                };

                // Kick off extraction of Page 1 immediately if document has at least one page
                if (totalPages >= 1 && !m_pdfProcessor.IsCanceled() && !m_isShuttingDown.load()) {
                    // Start Page 1 rasterization
                    nextPageFut = launchPageExtract(1);
                }

                // Loop through all pages sequentially with 1-page CPU/GPU lookahead overlap
                for (int i = 1; i <= totalPages; ++i) {
                    // Check if user requested cancellation or window is closing
                    if (m_pdfProcessor.IsCanceled() || m_isShuttingDown.load()) {
                        // Log cancellation notice
                        logger(L"[Canceled] Operation canceled by user at page " + std::to_wstring(i));
                        // Break out of page processing loop
                        break;
                    }

                    // Populate progress tracking structure
                    ProcessingProgress prog;
                    // Set current page
                    prog.currentPage = i;
                    // Set total pages
                    prog.totalPages = totalPages;
                    // Calculate percentage complete
                    prog.percentComplete = static_cast<float>(i - 1) * 100.0f / static_cast<float>(totalPages);
                    // Retrieve process RAM usage in megabytes
                    prog.currentMemoryUsageMb = m_pdfProcessor.GetCurrentMemoryUsageBytes() / (1024 * 1024);
                    // Format stage description
                    prog.stageDescription = L"Rasterizing & Performing High-Accuracy OCR on Page " + std::to_wstring(i);
                    // Post progress update safely to UI thread
                    PostAppWParam(WM_APP_PROGRESS, new ProgressMessageData{ prog });

                    // 1. Collect pre-fetched Page i image from lookahead future
                    bool extractOk = false;
                    // Extracted JPEG path for Page i
                    std::wstring pageImg;
                    // Retrieve result from active lookahead future
                    if (nextPageFut.valid()) {
                        // Wait for Page i extraction result
                        auto res = nextPageFut.get();
                        // Unpack extraction status
                        extractOk = res.first;
                        // Unpack extracted JPEG file path
                        pageImg = std::move(res.second);
                    }

                    // Immediately prefetch Page i+1 in parallel while Page i runs Stage-1 + Vision AI + Translation!
                    if (i + 1 <= totalPages && !m_pdfProcessor.IsCanceled() && !m_isShuttingDown.load()) {
                        // Launch asynchronous Page i+1 extraction on PdfStreamProcessor's worker
                        nextPageFut = launchPageExtract(i + 1);
                    }

                    // Skip page cleanly if rasterization failed
                    if (!extractOk) {
                        // Log warning if page extraction failed
                        logger(L"[Warning] Could not extract image for page " + std::to_wstring(i));
                        // Continue to next page (nextPageFut already prefetched Page i+1)
                        continue;
                    }

                    // 2. Notify UI immediately with extracted pageImg so Center Pane shows Page i while Right Pane shows OCR under process
                    PageStartMessageData* pStart = new PageStartMessageData();
                    // Set 1-based page number
                    pStart->pageNumber = i;
                    // Set total pages count
                    pStart->totalPages = totalPages;
                    // Set active engine display string
                    pStart->engineName = EngineToString(engine);
                    // Mark as OCR vision phase
                    pStart->isTranslation = false;
                    // Attach extracted page JPEG path for immediate side-by-side display
                    pStart->imagePath = pageImg;
                    // Post page start message safely to main Win32 thread
                    PostAppLParam(WM_APP_PAGE_START, pStart);

                    // 3. Perform OCR using active AI engine while user sees Page i side-by-side
                    PageContent pageContent;
                    // Set page number
                    pageContent.pageNumber = i;
                    // Propagate source PDF path so Stage-1 hybrid analysis can extract native text and PDF geometry
                    pageContent.sourcePdfPath = pdfPath;
                    // Propagate last valid trailing context across pages (resilient to failed/blank pages)
                    pageContent.previousPageContext = lastValidTrailingContext;

                    // Perform multimodal OCR with two-stage hybrid fusion
                    bool ocrSuccess = m_ocrManager.PerformOcr(pageImg, lang, engine, selectedModel, pageContent, logger);

                    // Check for cancellation after OCR step
                    if (m_pdfProcessor.IsCanceled() || m_isShuttingDown.load()) {
                        // Break out of loop cleanly
                        break;
                    }

                    // If OCR succeeded
                    if (ocrSuccess) {
                        // Update sliding context window whenever this page produced valid trailing context
                        if (!pageContent.trailingContext.empty()) {
                            // Carry forward trailing context and active table header into next page
                            lastValidTrailingContext = pageContent.trailingContext;
                        }

                        // If auto-translate flag is enabled, display extracted OCR text side-by-side while translating to English
                        if (autoTranslate) {
                            // Notify UI that translation is starting while showing freshly recognized OCR text in Right Pane
                            PageStartMessageData* pTrStart = new PageStartMessageData();
                            // Set 1-based page number
                            pTrStart->pageNumber = i;
                            // Set total pages
                            pTrStart->totalPages = totalPages;
                            // Set translation engine label
                            pTrStart->engineName = L"Gemma Legal Translation";
                            // Mark as translation phase
                            pTrStart->isTranslation = true;
                            // Keep displaying Page i image on the left
                            pTrStart->imagePath = pageImg;
                            // Provide intermediate extracted OCR text so user sees OCR right beside the page during translation
                            pTrStart->intermediateOcrText = pageContent.fullExtractedText;
                            // Post translation start message safely
                            PostAppLParam(WM_APP_PAGE_START, pTrStart);

                            // Translate page elements to English preserving spatial indents and table widths
                            m_translator.TranslatePageElements(pageContent, lang, logger);
                        }

                        // Store page content in worker-local document model for .docx compilation
                        docModel.pages[i - 1] = pageContent;

                        // Allocate page done message data so ONLY the UI thread mutates UI text/image vectors (thread-safe!)
                        PageDoneMessageData* pDoneData = new PageDoneMessageData();
                        // Set page number
                        pDoneData->pageNumber = i;
                        // Set total pages
                        pDoneData->totalPages = totalPages;
                        // Set structured element count
                        pDoneData->elementCount = static_cast<int>(
                            (autoTranslate && !pageContent.translatedElements.empty())
                                ? pageContent.translatedElements.size()
                                : pageContent.elements.size()
                        );
                        // Set primary viewer text (translated text if pipeline mode, otherwise OCR text)
                        pDoneData->ocrText = autoTranslate ? pageContent.translatedText : pageContent.fullExtractedText;
                        // Always attach raw source OCR text so UI cache retains both OCR and Translation
                        pDoneData->rawSourceOcrText = pageContent.fullExtractedText;
                        // Set translation flag
                        pDoneData->isTranslation = autoTranslate;
                        // Retain compressed page JPEG path on disk (~350 KB/page, 0 MB RAM) for instant click-to-preview history
                        pDoneData->imagePath = pageImg;
                        // Attach dynamic script label
                        pDoneData->langLabel = scriptLabel;
                        // Post page done message safely to UI thread
                        PostAppLParam(WM_APP_PAGE_DONE, pDoneData);
                    } else {
                        // Log warning if OCR failed
                        logger(L"[Warning] OCR failed for page " + std::to_wstring(i) + L". Continuing to next page...");
                    }
                }

                // Drain any in-flight lookahead future before leaving scope so async lambda never dangles
                if (nextPageFut.valid()) {
                    // Wait for background lookahead extraction to finish cleanly
                    nextPageFut.wait();
                }

                // If workflow completed without cancellation
                if (!m_pdfProcessor.IsCanceled() && !m_isShuttingDown.load()) {
                    // Log OpenXML Word generation
                    logger(L"Compiling format-accurate Word document (.docx) with Unicode typography...");
                    // Build format-accurate OpenXML Word document (.docx)
                    m_docxBuilder.BuildDocument(docModel, ocrDocxPath, false, logger);
                    // Store last OCR docx path under mutex
                    {
                        // Lock path mutex
                        std::lock_guard<std::mutex> pLock(m_pathMutex);
                        // Record generated OCR docx path
                        m_lastOcrDocxPath = ocrDocxPath;
                    }
                    // Log document save
                    logger(L"Saved Format-Accurate OCR Word Document: " + ocrDocxPath);

                    // Export format-accurate PDF version
                    std::wstring ocrPdfPath = outDir + L"\\" + baseName + L"_FormatAccurate_OCR.pdf";
                    // Attempt PDF conversion
                    if (m_docxBuilder.ExportDocxToPdf(ocrDocxPath, ocrPdfPath, logger)) {
                        // Lock path mutex before updating member path
                        std::lock_guard<std::mutex> pLock(m_pathMutex);
                        // Store last OCR PDF path
                        m_lastOcrPdfPath = ocrPdfPath;
                    }

                    // If auto-translation was performed
                    if (autoTranslate) {
                        // Log English Word generation
                        logger(L"Compiling English translated Word document (.docx)...");
                        // Build English translated Word document (.docx)
                        m_docxBuilder.BuildDocument(docModel, translatedDocxPath, true, logger);
                        // Store last translated docx path under mutex
                        {
                            // Lock path mutex
                            std::lock_guard<std::mutex> pLock(m_pathMutex);
                            // Record generated English docx path
                            m_lastTranslatedDocxPath = translatedDocxPath;
                        }
                        // Log document save
                        logger(L"Saved English Word Document: " + translatedDocxPath);

                        // Export English translated PDF version
                        std::wstring transPdfPath = outDir + L"\\" + baseName + L"_English_Translation.pdf";
                        // Attempt PDF conversion
                        if (m_docxBuilder.ExportDocxToPdf(translatedDocxPath, transPdfPath, logger)) {
                            // Lock path mutex before updating member path
                            std::lock_guard<std::mutex> pLock(m_pathMutex);
                            // Store last translated PDF path
                            m_lastTranslatedPdfPath = transPdfPath;
                        }
                    }

                    // Create completion progress record
                    ProcessingProgress doneProg;
                    // Set current page to total
                    doneProg.currentPage = totalPages;
                    // Set total pages
                    doneProg.totalPages = totalPages;
                    // Set 100% complete
                    doneProg.percentComplete = 100.0f;
                    // Record final RAM usage
                    doneProg.currentMemoryUsageMb = m_pdfProcessor.GetCurrentMemoryUsageBytes() / (1024 * 1024);
                    // Stage description
                    doneProg.stageDescription = L"Done! Created DOCX and PDF documents in output folder.";
                    // Post completion progress safely to UI thread
                    PostAppWParam(WM_APP_PROGRESS, new ProgressMessageData{ doneProg });
                }
            } catch (const std::exception& ex) {
                // Ensure lookahead future finishes cleanly before stack unwinds
                if (nextPageFut.valid()) nextPageFut.wait();
                // Log standard exception details
                logger(L"[Exception] OCR workflow error: " + Utf8ToWide(ex.what()));
            } catch (...) {
                // Ensure lookahead future finishes cleanly before stack unwinds
                if (nextPageFut.valid()) nextPageFut.wait();
                // Log unexpected exception
                logger(L"[Exception] Unexpected error in OCR workflow.");
            }

            // Post completion signal safely to re-enable UI buttons
            if (!m_isShuttingDown.load() && m_hWndMain) {
                // Notify UI thread that workflow ended
                PostMessageW(m_hWndMain, WM_APP_COMPLETE, 0, 0);
            }
        });
    }

    // Translates an existing Word document (.docx) in-place or previously OCR'd pages into English
    void AppWindow::StartDocxTranslationWorkflow() {
        // Return if another workflow, model load, or shutdown is already active
        if (m_isProcessing.load() || m_isModelLoading.load() || m_isShuttingDown.load()) return;

        // Container holding in-memory source text pages to translate (when translating current OCR session)
        std::vector<std::wstring> sourcePages;
        // Base document path (either active PDF or chosen .docx file)
        std::wstring baseDocPath;
        // Non-empty when user selected an existing .docx file for direct format-preserving OpenXML translation
        std::wstring directDocxPath;

        // Check if we already have OCR pages in memory from a previous OCR run
        if (!m_pageOcrTexts.empty()) {
            // Use in-memory OCR pages
            sourcePages = m_pageOcrTexts;
            // Long-path safe buffer receiving PDF path
            std::vector<WCHAR> szPdf(4096, 0);
            // Read PDF path from edit control
            GetWindowTextW(m_hEditPdfPath, szPdf.data(), static_cast<int>(szPdf.size()));
            // Assign base path
            baseDocPath = szPdf.data();
        }

        // If no OCR pages in memory, prompt user to pick either a Word document (.docx) or PDF
        if (sourcePages.empty()) {
            // Open file dialog structure
            OPENFILENAMEW ofn = { sizeof(OPENFILENAMEW) };
            // Long-path safe file buffer (4096 characters)
            std::vector<WCHAR> szFile(4096, 0);
            // Owner window
            ofn.hwndOwner = m_hWndMain;
            // Filter allowing DOCX and PDF documents
            ofn.lpstrFilter = L"Word Documents (*.docx)\0*.docx\0PDF Files (*.pdf)\0*.pdf\0All Files (*.*)\0*.*\0";
            // File buffer pointer
            ofn.lpstrFile = szFile.data();
            // Buffer capacity
            ofn.nMaxFile = static_cast<DWORD>(szFile.size());
            // Require file and path existence
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;

            // Prompt user for document selection
            if (!GetOpenFileNameW(&ofn)) return;
            // Store selected document path
            baseDocPath = szFile.data();

            // Extract file extension
            std::wstring ext = std::filesystem::path(baseDocPath).extension().wstring();
            // Convert extension to lowercase
            std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);

            // If user selected a PDF file
            if (ext == L".pdf") {
                // Populate PDF path in edit control
                SetWindowTextW(m_hEditPdfPath, baseDocPath.c_str());
                // Launch OCR + translation workflow directly
                StartOcrWorkflow(true);
                // Return
                return;
            // If user selected a Word document (.docx), defer all unpacking & XML translation to worker thread!
            } else if (ext == L".docx") {
                // Record direct .docx path for high-speed batched format-preserving OOXML translation off UI thread
                directDocxPath = baseDocPath;
            } else {
                // Reject unsupported file extensions cleanly
                MessageBoxW(m_hWndMain, L"Please select a valid Word (.docx) or PDF (.pdf) document.", L"Unsupported File", MB_ICONWARNING);
                // Abort workflow
                return;
            }
        }

        // Resolve selected source language accurately via unified mapping helper
        SupportedLanguage lang = GetSelectedLanguage();

        // Snapshot per-page cached image paths on UI thread so translation displays matching page images side-by-side
        std::vector<std::wstring> pageImagesSnapshot = m_pageImagePaths;

        // Retrieve host engine index
        int hostIdx = static_cast<int>(SendMessageW(m_hComboHostApp, CB_GETCURSEL, 0, 0));
        // Buffer for selected model
        WCHAR szModel[256] = { 0 };
        // Get text from model selection combo box
        GetWindowTextW(m_hComboModelSelect, szModel, 256);
        // Wide string
        std::wstring rawModel(szModel);
        // Clean model identifier
        std::wstring selectedModel = CleanModelName(rawModel);
        // Detect if user picked an "(Ollama)" entry inside Auto Harmonious mode
        bool useOllamaForTrans = (hostIdx == 1) || (hostIdx == 2 && rawModel.find(L"(Ollama)") != std::wstring::npos);
        // Clear UI placeholder and offline-OCR-only tokens so LM Studio/Ollama resolves a real LLM model
        if (selectedModel == L"Harmonious" || selectedModel == L"EasyOCR" || selectedModel == L"Tesseract") {
            // Reset placeholder string
            selectedModel.clear();
        }

        // Reset any prior cancel flag so translation runs cleanly after an earlier Cancel
        m_pdfProcessor.ResetCancel();

        // Snapshot output directory under thread-safe config lock
        std::wstring outDirSnapshot;
        {
            // Lock config mutex
            std::lock_guard<std::mutex> cfgLock(Config::Instance().configMutex);
            // Copy configured output folder path
            outDirSnapshot = Config::Instance().outputFolder;
        }

        // Clear existing translation cache on UI thread
        m_pageTransTexts.clear();
        // Reset list box items
        SendMessageW(m_hListPages, LB_RESETCONTENT, 0, 0);
        // Reset progress bar to 0%
        SendMessageW(m_hProgressBar, PBM_SETPOS, 0, 0);
        // Show initializing text in page view
        SetWindowTextW(m_hEditPageOcrView, directDocxPath.empty()
            ? L"[Initializing Translation Engine... Preparing page-by-page translation...]"
            : L"[Initializing Direct OpenXML Word Translator... Preserving tables, styles, headers & footers...]");
        // Update header label
        SetWindowTextW(m_hLblPageHeader, L"Showing: Initializing translation...");

        // Set processing state to true
        m_isProcessing.store(true);
        // Disable action buttons and configuration dropdowns while enabling Cancel
        SetControlsForBusyState(true, true);

        // If worker thread is joinable
        if (m_workerThread.joinable()) {
            // Join worker thread
            m_workerThread.join();
        }

        // Launch background translation thread
        m_workerThread = std::thread([this, sourcePages, pageImagesSnapshot, baseDocPath, directDocxPath, lang, useOllamaForTrans, selectedModel, outDirSnapshot]() {
            // Helper lambda posting log messages safely to the UI thread
            auto logger = [this](const std::wstring& msg) {
                // Deliver log entry via safe post helper (auto-deletes if window closed)
                PostAppWParam(WM_APP_LOG, new LogMessageData{ msg });
            };

            // Begin translation block
            try {
                // Log translation header
                logger(L"==================================================");
                // Ensure AI engine is active and model is loaded (LM Studio preferred unless Ollama selected)
                if (useOllamaForTrans) {
                    // Ensure Ollama service is active
                    m_ocrManager.EnsureOllamaRunning(logger);
                } else {
                    // Determine LM Studio model to use
                    std::wstring modelToUse = selectedModel.empty() ? L"google/gemma-4-12b-qat" : selectedModel;
                    // Ensure LM Studio is active with target model
                    m_ocrManager.EnsureLmStudioRunning(modelToUse, logger);
                }

                // Check for early cancellation while server was starting up
                if (m_pdfProcessor.IsCanceled() || m_isShuttingDown.load()) {
                    // Log early cancellation
                    logger(L"[Translation] Canceled by user before translation started.");
                    // Notify UI thread to restore controls
                    if (!m_isShuttingDown.load() && m_hWndMain) PostMessageW(m_hWndMain, WM_APP_COMPLETE, 0, 0);
                    // Exit worker cleanly
                    return;
                }

                // Output folder path snapshot
                std::wstring outDir = outDirSnapshot;
                // Non-throwing error code for directory creation
                std::error_code dirEc;
                // Create output folder if missing
                std::filesystem::create_directories(outDir, dirEc);
                // Determine base filename stem
                std::wstring baseStem = baseDocPath.empty() ? L"Document" : std::filesystem::path(baseDocPath).stem().wstring();
                // Target translated Word document path
                std::wstring outDocxPath = outDir + L"\\" + baseStem + L"_English_Translation.docx";

                // Fast Path: Direct in-place batched OOXML translation for an existing .docx file (preserves 100% layout!)
                if (!directDocxPath.empty()) {
                    // Log direct OOXML translation start
                    logger(L"Starting Format-Preserving OpenXML Word Translation (Batched Mode)...");
                    logger(L"Source DOCX: " + directDocxPath);

                    // Report initial progress to UI thread
                    ProcessingProgress startProg;
                    // Set initial 10% indicator while translating XML parts
                    startProg.percentComplete = 10.0f;
                    // Current working set RAM
                    startProg.currentMemoryUsageMb = m_pdfProcessor.GetCurrentMemoryUsageBytes() / (1024 * 1024);
                    // Describe active OOXML translation stage
                    startProg.stageDescription = L"Translating Word (.docx) XML parts in batches (preserving styles & tables)...";
                    // Post progress update safely
                    PostAppWParam(WM_APP_PROGRESS, new ProgressMessageData{ startProg });

                    // Build real-time progress callback forwarding batched XML translation progress to UI bar
                    auto docxProgressCb = [this](const ProcessingProgress& prog) {
                        // Deliver progress structure safely to Win32 UI thread
                        PostAppWParam(WM_APP_PROGRESS, new ProgressMessageData{ prog });
                    };
                    // Execute single-pass multi-line OOXML scanner + batched paragraph translation (body, headers, footers, footnotes)
                    bool ok = m_docxBuilder.TranslateDocxFile(directDocxPath, outDocxPath, m_translator, lang, docxProgressCb, logger);

                    // Finalize outputs when translation succeeded without cancellation
                    if (ok && !m_pdfProcessor.IsCanceled() && !m_isShuttingDown.load()) {
                        // Store last translated docx path under mutex
                        {
                            // Lock path mutex
                            std::lock_guard<std::mutex> pLock(m_pathMutex);
                            // Record generated English docx path
                            m_lastTranslatedDocxPath = outDocxPath;
                        }
                        // Log save confirmation
                        logger(L"Saved Format-Preserving English Word Document: " + outDocxPath);

                        // Export translated PDF version
                        std::wstring outPdfPath = outDir + L"\\" + baseStem + L"_English_Translation.pdf";
                        // Attempt PDF conversion
                        if (m_docxBuilder.ExportDocxToPdf(outDocxPath, outPdfPath, logger)) {
                            // Lock path mutex
                            std::lock_guard<std::mutex> pLock(m_pathMutex);
                            // Store last translated PDF path
                            m_lastTranslatedPdfPath = outPdfPath;
                        }

                        // Build completion progress record
                        ProcessingProgress doneProg;
                        // Set 100% complete
                        doneProg.percentComplete = 100.0f;
                        // Record final RAM usage
                        doneProg.currentMemoryUsageMb = m_pdfProcessor.GetCurrentMemoryUsageBytes() / (1024 * 1024);
                        // Describe completion
                        doneProg.stageDescription = L"Done! Created format-preserving English DOCX and PDF in output folder.";
                        // Post completion progress safely
                        PostAppWParam(WM_APP_PROGRESS, new ProgressMessageData{ doneProg });
                    } else if (!ok) {
                        // Log failure details
                        logger(L"[Error] Direct Word (.docx) translation failed.");
                    }
                } else {
                    // Page-by-page translation workflow over in-memory OCR pages
                    logger(L"Starting Page-by-Page Document Translation Workflow...");
                    logger(L"Total Pages / Sections: " + std::to_wstring(sourcePages.size()));

                    // Translated document model structure
                    DocumentModel transDocModel;
                    // Set total pages
                    transDocModel.totalPages = static_cast<int>(sourcePages.size());
                    // Resize pages array
                    transDocModel.pages.resize(sourcePages.size());

                    // Total pages to translate
                    int totalPages = static_cast<int>(sourcePages.size());
                    // Carry trailing context across pages for consistent party/statute terminology
                    std::wstring rollingContext;
                    // Loop through all pages sequentially
                    for (int i = 1; i <= totalPages; ++i) {
                        // Check if operation was canceled or window is closing
                        if (m_pdfProcessor.IsCanceled() || m_isShuttingDown.load()) {
                            // Log cancellation notice
                            logger(L"[Translation] Processing canceled by user at page " + std::to_wstring(i));
                            // Break out of loop
                            break;
                        }

                        // Progress reporting structure
                        ProcessingProgress prog;
                        // Current page
                        prog.currentPage = i;
                        // Total pages
                        prog.totalPages = totalPages;
                        // Percent complete
                        prog.percentComplete = static_cast<float>(i - 1) * 100.0f / static_cast<float>(totalPages);
                        // Memory usage
                        prog.currentMemoryUsageMb = m_pdfProcessor.GetCurrentMemoryUsageBytes() / (1024 * 1024);
                        // Stage description
                        prog.stageDescription = L"Translating Page " + std::to_wstring(i) + L" of " + std::to_wstring(totalPages) + L" to English...";
                        // Post progress message safely
                        PostAppWParam(WM_APP_PROGRESS, new ProgressMessageData{ prog });

                        // Source page text reference
                        const std::wstring& srcPageText = sourcePages[i - 1];
                        // Matching cached page JPEG path if available from prior OCR session
                        std::wstring pageImg = (i - 1 < static_cast<int>(pageImagesSnapshot.size())) ? pageImagesSnapshot[i - 1] : L"";

                        // Notify UI that page translation has started alongside source OCR text and page image
                        PageStartMessageData* pStart = new PageStartMessageData();
                        // Set current 1-based page number
                        pStart->pageNumber = i;
                        // Set total pages
                        pStart->totalPages = totalPages;
                        // Set translation engine display name
                        pStart->engineName = L"Gemma Legal Translation";
                        // Mark as translation phase
                        pStart->isTranslation = true;
                        // Attach matching page image path if available
                        pStart->imagePath = pageImg;
                        // Display source OCR text in right pane while translation is under process
                        pStart->intermediateOcrText = srcPageText;
                        // Post page start message safely
                        PostAppLParam(WM_APP_PAGE_START, pStart);

                        // String receiving translated text
                        std::wstring transPageText;
                        // Translate page text to legal English passing sliding context from previous page
                        bool ok = m_translator.TranslateToEnglish(srcPageText, lang, transPageText, logger, rollingContext);

                        // Check for cancellation
                        if (m_pdfProcessor.IsCanceled() || m_isShuttingDown.load()) break;

                        // Page content structure
                        PageContent pageContent;
                        // Page number
                        pageContent.pageNumber = i;
                        // Full source text
                        pageContent.fullExtractedText = srcPageText;
                        // Translated text
                        pageContent.translatedText = ok ? transPageText : srcPageText;

                        // Update rolling context with last 300 characters of current translated page
                        if (!pageContent.translatedText.empty()) {
                            // Keep tail slice for next page continuity
                            size_t tailStart = (pageContent.translatedText.size() > 300)
                                ? (pageContent.translatedText.size() - 300)
                                : 0;
                            // Store context tail
                            rollingContext = pageContent.translatedText.substr(tailStart);
                        }

                        // Parse into structured elements for DocxBuilder
                        OcrModelManager::ParseFormattedMarkdownToElements(pageContent.translatedText, pageContent);
                        // Store parsed translated elements in translatedElements as well so DocxBuilder renders consistently
                        pageContent.translatedElements = pageContent.elements;
                        // Store page in translated document model
                        transDocModel.pages[i - 1] = pageContent;

                        // Post real-time page review to UI (UI thread updates m_pageTransTexts safely without data race)
                        PageDoneMessageData* pDone = new PageDoneMessageData();
                        // Page number
                        pDone->pageNumber = i;
                        // Total pages
                        pDone->totalPages = totalPages;
                        // Element count
                        pDone->elementCount = static_cast<int>(pageContent.translatedElements.size());
                        // Translated text
                        pDone->ocrText = pageContent.translatedText;
                        // Preserve source text
                        pDone->rawSourceOcrText = srcPageText;
                        // Mark as translation
                        pDone->isTranslation = true;
                        // Attach matching page image path
                        pDone->imagePath = pageImg;
                        // Attach language label
                        pDone->langLabel = LanguageToString(lang) + L" OCR";
                        // Post page done message safely
                        PostAppLParam(WM_APP_PAGE_DONE, pDone);
                    }

                    // If not canceled, package documents
                    if (!m_pdfProcessor.IsCanceled() && !m_isShuttingDown.load()) {
                        // Log Word generation
                        logger(L"Compiling format-accurate English Word document (.docx)...");
                        // Build format-accurate English Word document (.docx)
                        m_docxBuilder.BuildDocument(transDocModel, outDocxPath, true, logger);
                        // Store last translated docx path under mutex
                        {
                            // Lock path mutex
                            std::lock_guard<std::mutex> pLock(m_pathMutex);
                            // Store translated docx path
                            m_lastTranslatedDocxPath = outDocxPath;
                        }
                        // Log save
                        logger(L"Saved English Word Document: " + outDocxPath);

                        // Export format-accurate translated PDF
                        std::wstring outPdfPath = outDir + L"\\" + baseStem + L"_English_Translation.pdf";
                        // Attempt PDF conversion
                        if (m_docxBuilder.ExportDocxToPdf(outDocxPath, outPdfPath, logger)) {
                            // Lock path mutex
                            std::lock_guard<std::mutex> pLock(m_pathMutex);
                            // Store last translated PDF path
                            m_lastTranslatedPdfPath = outPdfPath;
                        }

                        // Completion progress record
                        ProcessingProgress doneProg;
                        // Current page
                        doneProg.currentPage = totalPages;
                        // Total pages
                        doneProg.totalPages = totalPages;
                        // 100% complete
                        doneProg.percentComplete = 100.0f;
                        // Memory usage
                        doneProg.currentMemoryUsageMb = m_pdfProcessor.GetCurrentMemoryUsageBytes() / (1024 * 1024);
                        // Stage description
                        doneProg.stageDescription = L"Done! Created English DOCX and PDF documents in output folder.";
                        // Post progress message safely
                        PostAppWParam(WM_APP_PROGRESS, new ProgressMessageData{ doneProg });
                    }
                }
            } catch (const std::exception& ex) {
                // Log exception details
                logger(L"[Exception] Translation error: " + Utf8ToWide(ex.what()));
            } catch (...) {
                // Log unknown exception
                logger(L"[Exception] Unexpected error in translation workflow.");
            }

            // Post completion signal safely
            if (!m_isShuttingDown.load() && m_hWndMain) {
                // Notify UI thread that translation ended
                PostMessageW(m_hWndMain, WM_APP_COMPLETE, 0, 0);
            }
        });
    }

    // Signals cancellation flag to terminate active OCR or translation workflow gracefully
    void AppWindow::CancelCurrentWorkflow() {
        // Check if workflow is actively running
        if (m_isProcessing.load()) {
            // Log user cancellation action
            AppendLog(L"[User Action] Canceling current workflow...");
            // Set cancellation flag on PDF processor
            m_pdfProcessor.RequestCancel();
            // Update status label
            SetWindowTextW(m_hLblStatus, L"Canceling operation... please wait for active step to finish.");
        }
    }

    // Primary window message dispatcher handling Win32 system events and custom application messages
    LRESULT AppWindow::HandleMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        // Dispatch based on message identifier
        switch (msg) {
            // Window creation event: initialize controls
            case WM_CREATE:
                // Create all UI controls
                CreateControls(hWnd);
                // Return zero
                return 0;

            // Enforce minimum window dimensions (980x640) for 3-pane side-by-side workspace
            case WM_GETMINMAXINFO: {
                // Cast lParam to MINMAXINFO structure
                LPMINMAXINFO lpMMI = reinterpret_cast<LPMINMAXINFO>(lParam);
                // Minimum tracking width: 980px
                lpMMI->ptMinTrackSize.x = 980;
                // Minimum tracking height: 640px
                lpMMI->ptMinTrackSize.y = 640;
                // Return zero
                return 0;
            }

            // Window resize event: update layout
            case WM_SIZE: {
                // If window is not minimized
                if (wParam != SIZE_MINIMIZED) {
                    // Update child controls layout
                    OnSize(LOWORD(lParam), HIWORD(lParam));
                }
                // Return zero
                return 0;
            }

            // Background erase event: paint with obsidian dark theme brush
            case WM_ERASEBKGND: {
                // Device context handle
                HDC hdc = (HDC)wParam;
                // Client rectangle
                RECT rc;
                // Retrieve client area coordinates
                GetClientRect(hWnd, &rc);
                // Fill background with dark brush
                FillRect(hdc, &rc, m_hBrushBg);
                // Return 1 indicating background was erased
                return 1;
            }

            // Static label and read-only edit color event: distinct dark opaque brush for read-only EDIT controls
            case WM_CTLCOLORSTATIC: {
                // Device context handle
                HDC hdc = (HDC)wParam;
                // Handle of child control requesting paint colors
                HWND hCtrl = (HWND)lParam;
                // Read-only Win32 EDIT controls send WM_CTLCOLORSTATIC; give them opaque dark background so scrolling never smears
                if (hCtrl == m_hEditLog || hCtrl == m_hEditPageOcrView || hCtrl == m_hEditPdfPath) {
                    // Set bright slate white text color matching writable edits
                    SetTextColor(hdc, RGB(235, 240, 255));
                    // Set opaque mode so scrolled text lines cleanly overwrite previous pixels
                    SetBkMode(hdc, OPAQUE);
                    // Set deep black-blue text background matching m_hBrushEdit
                    SetBkColor(hdc, RGB(15, 17, 24));
                    // Return dark edit background brush
                    return (LRESULT)m_hBrushEdit;
                }
                // Set text color to light slate white for standard static labels (RGB: 225, 230, 245)
                SetTextColor(hdc, RGB(225, 230, 245));
                // Set background mode to transparent for labels over main window backdrop
                SetBkMode(hdc, TRANSPARENT);
                // Return background brush handle
                return (LRESULT)m_hBrushBg;
            }

            // Edit control color event: set rich dark background
            case WM_CTLCOLOREDIT: {
                // Device context handle
                HDC hdc = (HDC)wParam;
                // Set text color to bright slate white (RGB: 235, 240, 255)
                SetTextColor(hdc, RGB(235, 240, 255));
                // Set text background color to deep black-blue (RGB: 15, 17, 24)
                SetBkColor(hdc, RGB(15, 17, 24));
                // Return edit control brush handle
                return (LRESULT)m_hBrushEdit;
            }

            // List box color event: set slate surface background
            case WM_CTLCOLORLISTBOX: {
                // Device context handle
                HDC hdc = (HDC)wParam;
                // Set text color to bright slate white (RGB: 235, 240, 255)
                SetTextColor(hdc, RGB(235, 240, 255));
                // Set background color to slate panel (RGB: 32, 35, 48)
                SetBkColor(hdc, RGB(32, 35, 48));
                // Return panel brush handle
                return (LRESULT)m_hBrushPanel;
            }

            // Owner-draw button event: custom dark theme buttons with rounded corners and highlights
            case WM_DRAWITEM: {
                // Cast lParam to DRAWITEMSTRUCT pointer
                LPDRAWITEMSTRUCT pDIS = (LPDRAWITEMSTRUCT)lParam;
                // Verify control type is button
                if (pDIS->CtlType == ODT_BUTTON) {
                    // Button device context
                    HDC hdc = pDIS->hDC;
                    // Button bounding rectangle
                    RECT rc = pDIS->rcItem;
                    // Button control ID
                    int id = pDIS->CtlID;
                    // Check if button is in pressed state
                    bool isPressed = (pDIS->itemState & ODS_SELECTED) != 0;
                    // Check if button is disabled
                    bool isDisabled = (pDIS->itemState & ODS_DISABLED) != 0;

                    // Background color variable
                    COLORREF bgColor;
                    // Text color variable initialized to bright white
                    COLORREF textColor = RGB(245, 248, 255);
                    // Border color variable
                    COLORREF borderColor = RGB(65, 70, 95);

                    // Check if button is disabled
                    if (isDisabled) {
                        // Dark muted disabled background
                        bgColor = RGB(35, 38, 50);
                        // Dimmed disabled text
                        textColor = RGB(110, 115, 135);
                        // Dark border
                        borderColor = RGB(48, 51, 68);
                    // Complete Pipeline button (ID 203) - Vibrant Royal Blue Accent
                    } else if (id == 203) {
                        // Blue pressed / normal background
                        bgColor = isPressed ? RGB(29, 78, 216) : RGB(37, 99, 235);
                        // Light blue border
                        borderColor = RGB(96, 165, 250);
                    // 1. OCR to Word button (ID 201) - Teal Cyan Accent
                    } else if (id == 201) {
                        // Teal pressed / normal background
                        bgColor = isPressed ? RGB(14, 116, 144) : RGB(13, 148, 136);
                        // Bright teal border
                        borderColor = RGB(45, 212, 191);
                    // 2. Translate Word button (ID 202) - Indigo Purple Accent
                    } else if (id == 202) {
                        // Indigo pressed / normal background
                        bgColor = isPressed ? RGB(79, 70, 229) : RGB(99, 102, 241);
                        // Light indigo border
                        borderColor = RGB(165, 180, 252);
                    // Load Model into Engine button (ID 207) - Deep Purple Accent
                    } else if (id == 207) {
                        // Purple pressed / normal background
                        bgColor = isPressed ? RGB(88, 28, 135) : RGB(126, 34, 206);
                        // Light purple border
                        borderColor = RGB(192, 132, 252);
                    // Cancel button (ID 204) - Rose Crimson Accent
                    } else if (id == 204) {
                        // Crimson pressed / normal background
                        bgColor = isPressed ? RGB(159, 18, 57) : RGB(190, 24, 93);
                        // Pink border
                        borderColor = RGB(244, 114, 182);
                    // Sync / Launch AI button (ID 206) - Amber Gold Accent
                    } else if (id == 206) {
                        // Amber pressed / normal background
                        bgColor = isPressed ? RGB(124, 45, 18) : RGB(180, 83, 9);
                        // Light amber border
                        borderColor = RGB(251, 191, 36);
                    // Default buttons (Browse / Open Folder) - Slate Surface
                    } else {
                        // Slate pressed / normal background
                        bgColor = isPressed ? RGB(38, 42, 58) : RGB(48, 53, 74);
                        // Light slate border
                        borderColor = RGB(75, 82, 110);
                    }

                    // Create solid GDI brush for button background
                    HBRUSH hBtnBrush = CreateSolidBrush(bgColor);
                    // Create solid GDI pen for button border
                    HPEN hPen = CreatePen(PS_SOLID, 1, borderColor);
                    // Select brush into device context
                    HGDIOBJ oldBrush = SelectObject(hdc, hBtnBrush);
                    // Select pen into device context
                    HGDIOBJ oldPen = SelectObject(hdc, hPen);

                    // Draw rounded rectangle for button body (6px corner radius)
                    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 6, 6);

                    // Restore original brush
                    SelectObject(hdc, oldBrush);
                    // Restore original pen
                    SelectObject(hdc, oldPen);
                    // Delete button brush
                    DeleteObject(hBtnBrush);
                    // Delete button pen
                    DeleteObject(hPen);

                    // Buffer for button label text
                    WCHAR szText[256];
                    // Retrieve button text
                    GetWindowTextW(pDIS->hwndItem, szText, 256);
                    // Set transparent background mode for text
                    SetBkMode(hdc, TRANSPARENT);
                    // Set text color
                    SetTextColor(hdc, textColor);
                    // Select header font for primary actions, UI font for secondary buttons, saving previous GDI font
                    HGDIOBJ oldFont = SelectObject(hdc, (id >= 201 && id <= 203) ? m_hFontHeader : m_hFontUI);
                    // Draw centered single-line button text
                    DrawTextW(hdc, szText, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    // Restore original font on button device context to avoid leaking GDI state
                    SelectObject(hdc, oldFont);

                    // Return TRUE indicating message was handled
                    return TRUE;
                }
                // Break out of switch
                break;
            }

            // Drag-and-drop file drop event: accepts dropped PDF files only
            case WM_DROPFILES: {
                // Drop handle
                HDROP hDrop = (HDROP)wParam;
                // Long-path safe buffer receiving dropped file path
                std::vector<WCHAR> szFile(4096, 0);
                // Query first dropped file path when window is not busy
                if (!m_isProcessing.load() && DragQueryFileW(hDrop, 0, szFile.data(), static_cast<UINT>(szFile.size()))) {
                    // Convert dropped path to std::wstring
                    std::wstring droppedPath(szFile.data());
                    // Extract file extension for validation
                    std::wstring ext = std::filesystem::path(droppedPath).extension().wstring();
                    // Lowercase extension for case-insensitive comparison
                    std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
                    // Accept only .pdf files in the PDF source path field
                    if (ext == L".pdf") {
                        // Update PDF path edit control with dropped PDF file
                        SetWindowTextW(m_hEditPdfPath, droppedPath.c_str());
                        // Append log notification
                        AppendLog(L"Loaded via Drag-and-Drop: " + droppedPath);
                    } else {
                        // Inform user that only PDF files can be dropped onto the source PDF box
                        AppendLog(L"[Notice] Ignored non-PDF dropped file: " + droppedPath + L" (use '2. Translate Word' for .docx files).");
                    }
                }
                // Release drop resources
                DragFinish(hDrop);
                // Return zero
                return 0;
            }

            // Command event: handles button clicks and combo box selections
            case WM_COMMAND: {
                // Control ID
                int id = LOWORD(wParam);
                // Notification code
                int code = HIWORD(wParam);

                // Check if host application combo box selection changed
                if (id == 104 && code == CBN_SELCHANGE) {
                    // Get selected host index
                    int sel = static_cast<int>(SendMessageW(m_hComboHostApp, CB_GETCURSEL, 0, 0));
                    // Update model dropdown list for selected host
                    PopulateModelComboForHost(sel);
                    // Invalidate translation backend cache whenever user switches AI host
                    m_translator.InvalidateBackendCache();
                // Check if model combo box selection changed
                } else if (id == 105 && code == CBN_SELCHANGE) {
                    // Invalidate translation backend cache since active model changed
                    m_translator.InvalidateBackendCache();
                    // Query current host index
                    int hostSel = static_cast<int>(SendMessageW(m_hComboHostApp, CB_GETCURSEL, 0, 0));
                    // Buffer reading newly chosen model text
                    WCHAR szM[256] = { 0 };
                    // Read active model label
                    GetWindowTextW(m_hComboModelSelect, szM, 256);
                    // Strip trailing descriptive parenthetical text
                    std::wstring cleanM = CleanModelName(szM);
                    // Persist LM Studio preference when host is LM Studio
                    if (hostSel == 0 && !cleanM.empty()) {
                        // Save LM Studio vision model only if changed
                        Config::Instance().SetLmStudioVisionModel(cleanM);
                    // Persist Ollama preference when host is Ollama
                    } else if (hostSel == 1 && !cleanM.empty()) {
                        // Save Ollama vision model only if changed
                        Config::Instance().SetOllamaVisionModel(cleanM);
                    }
                // Check if processed pages list box selection changed
                } else if (id == 303 && code == LBN_SELCHANGE) {
                    // Get selected list box row index
                    int sel = static_cast<int>(SendMessageW(m_hListPages, LB_GETCURSEL, 0, 0));
                    // Validate selection index
                    if (sel != LB_ERR) {
                        // Read stored 0-based page index from item data (immune to gaps from failed pages!)
                        LRESULT itemData = SendMessageW(m_hListPages, LB_GETITEMDATA, static_cast<WPARAM>(sel), 0);
                        // Resolve actual 0-based page index
                        int pageIndex = (itemData != LB_ERR) ? static_cast<int>(itemData) : sel;
                        // Display visual page and OCR text of selected page
                        ShowPageOcr(pageIndex);
                    }
                // Browse button clicked (ID 102)
                } else if (id == 102) {
                    // Open file dialog
                    BrowseForPdf();
                // 1. OCR to Word button clicked (ID 201)
                } else if (id == 201) {
                    // Start OCR workflow without translation
                    StartOcrWorkflow(false);
                // 2. Translate Word button clicked (ID 202)
                } else if (id == 202) {
                    // Start document translation workflow
                    StartDocxTranslationWorkflow();
                // Complete Pipeline button clicked (ID 203)
                } else if (id == 203) {
                    // Start OCR + translation pipeline
                    StartOcrWorkflow(true);
                // Cancel button clicked (ID 204)
                } else if (id == 204) {
                    // Cancel active workflow
                    CancelCurrentWorkflow();
                // Open Folder button clicked (ID 205)
                } else if (id == 205) {
                    // Snapshot output folder path safely under config mutex
                    std::wstring outFolder;
                    {
                        // Lock config mutex
                        std::lock_guard<std::mutex> cfgLock(Config::Instance().configMutex);
                        // Copy output folder path
                        outFolder = Config::Instance().outputFolder;
                    }
                    // Ensure output folder exists before launching Explorer
                    std::error_code dirEc;
                    // Create directory if needed without throwing
                    std::filesystem::create_directories(outFolder, dirEc);
                    // Open output folder in Windows File Explorer
                    ShellExecuteW(NULL, L"open", outFolder.c_str(), NULL, NULL, SW_SHOWNORMAL);
                // Sync / Launch AI Services button clicked (ID 206) — runs on joinable m_serviceThread
                } else if (id == 206) {
                    // Ignore if a workflow, model load, or shutdown is already active
                    if (!m_isProcessing.load() && !m_isModelLoading.load() && !m_isShuttingDown.load()) {
                        // Get active host selection
                        int hostSel = static_cast<int>(SendMessageW(m_hComboHostApp, CB_GETCURSEL, 0, 0));
                        // Read currently selected model from dropdown
                        WCHAR szSelModel[256] = { 0 };
                        // Fetch combo box text
                        GetWindowTextW(m_hComboModelSelect, szSelModel, 256);
                        // Convert to std::wstring
                        std::wstring rawSelModel(szSelModel);
                        // Clean model identifier
                        std::wstring cleanSelModel = CleanModelName(rawSelModel);
                        // Determine whether Ollama is the target backend
                        bool syncOllama = (hostSel == 1) || (hostSel == 2 && rawSelModel.find(L"(Ollama)") != std::wstring::npos);
                        // Resolve target model ID, falling back to configured LM Studio model for placeholders/offline items
                        std::wstring targetModel = cleanSelModel;
                        // Filter UI placeholder and offline-OCR names so LM Studio always receives a valid model ID
                        if (targetModel.empty() || targetModel == L"Harmonious" || targetModel == L"EasyOCR" || targetModel == L"Tesseract") {
                            // Snapshot configured default LM Studio vision model under lock
                            std::lock_guard<std::mutex> cfgLock(Config::Instance().configMutex);
                            // Assign configured LM Studio model
                            targetModel = Config::Instance().lmStudioVisionModel;
                        }
                        // Determine engine display name
                        std::wstring hostName = syncOllama ? L"Ollama" : L"LM Studio";
                        // Log probing notification
                        AppendLog(L"[AI Services] Probing & syncing active engine asynchronously (" + hostName + L")...");
                        // Mark service task busy to prevent duplicate launches
                        m_isModelLoading.store(true);
                        // Invalidate translation backend cache since active server may change
                        m_translator.InvalidateBackendCache();
                        // Notify UI thread to show non-blocking marquee status safely
                        PostAppLParam(WM_APP_MODEL_LOADING_START, new ModelLoadingMessageData{ targetModel, hostName, true });
                        // Join any previously finished service thread before launching new sync thread
                        if (m_serviceThread.joinable()) {
                            // Reclaim finished service thread
                            m_serviceThread.join();
                        }
                        // Launch joinable service thread (replaces detached thread — zero shutdown UAF!)
                        m_serviceThread = std::thread([this, syncOllama, targetModel, hostName]() {
                            // Thread-safe log forwarder via safe post helper
                            auto asyncLogger = [this](const std::wstring& msg) {
                                // Deliver log line safely
                                PostAppWParam(WM_APP_LOG, new LogMessageData{ msg });
                            };
                            // Track service readiness
                            bool ok = false;
                            // Probe or start selected backend
                            if (syncOllama) {
                                // Ensure Ollama daemon is reachable
                                ok = m_ocrManager.EnsureOllamaRunning(asyncLogger);
                            } else {
                                // Ensure LM Studio server and vision model are active
                                ok = m_ocrManager.EnsureLmStudioRunning(targetModel, asyncLogger);
                            }
                            // Probe updated status off the UI thread
                            ServiceHealth h = m_ocrManager.CheckServices();
                            // Post updated AI banner string safely
                            PostAppLParam(WM_APP_AI_STATUS, new AiStatusMessageData{ FormatAiStatusBanner(h) });
                            // Notify UI thread that sync finished safely
                            PostAppLParam(WM_APP_MODEL_LOADING_DONE, new ModelLoadingMessageData{ targetModel, hostName, ok });
                        });
                    }
                // Load Model into Engine button clicked (ID 207)
                } else if (id == 207) {
                    // Trigger background model loading into GPU memory
                    TriggerLoadModel();
                }
                // Return zero
                return 0;
            }

            // Custom application message: update workflow progress
            case WM_APP_PROGRESS: {
                // Cast wParam to progress message pointer
                ProgressMessageData* pData = reinterpret_cast<ProgressMessageData*>(wParam);
                // If pointer is valid
                if (pData) {
                    // Update progress UI elements
                    UpdateProgress(pData->progress);
                    // Free heap allocated message data
                    delete pData;
                }
                // Return zero
                return 0;
            }

            // Custom application message: append line to execution log
            case WM_APP_LOG: {
                // Cast wParam to log message pointer
                LogMessageData* pData = reinterpret_cast<LogMessageData*>(wParam);
                // If pointer is valid
                if (pData) {
                    // Append log line
                    AppendLog(pData->text);
                    // Free heap allocated message data
                    delete pData;
                }
                // Return zero
                return 0;
            }

            // Custom application message: activate animated marquee loading bar
            case WM_APP_MODEL_LOADING_START: {
                // Cast lParam to model loading message pointer
                ModelLoadingMessageData* pData = reinterpret_cast<ModelLoadingMessageData*>(lParam);
                // If pointer is valid
                if (pData) {
                    // Activate loading state UI
                    SetModelLoadingState(true, pData->modelName, pData->engineName);
                    // Free message data
                    delete pData;
                }
                // Return zero
                return 0;
            }

            // Custom application message: update AI status banner from asynchronous health check
            case WM_APP_AI_STATUS: {
                // Cast lParam to AI status message pointer
                AiStatusMessageData* pData = reinterpret_cast<AiStatusMessageData*>(lParam);
                // If pointer is valid
                if (pData) {
                    // Apply formatted AI status string to status label
                    if (m_hLblAiStatus) SetWindowTextW(m_hLblAiStatus, pData->bannerText.c_str());
                    // Free heap-allocated status payload
                    delete pData;
                }
                // Return zero
                return 0;
            }

            // Custom application message: deactivate marquee and report model load outcome
            case WM_APP_MODEL_LOADING_DONE: {
                // Cast lParam to model loading message pointer
                ModelLoadingMessageData* pData = reinterpret_cast<ModelLoadingMessageData*>(lParam);
                // If pointer is valid
                if (pData) {
                    // Deactivate loading state UI and reset marquee bar
                    SetModelLoadingState(false, pData->modelName, pData->engineName, true);
                    // If model loaded successfully
                    if (pData->success) {
                        // String stream formatting success message
                        std::wstringstream ss;
                        // Format success string
                        ss << L"[Model Ready] " << pData->modelName << L" is loaded and active in GPU VRAM!";
                        // Update status label
                        SetWindowTextW(m_hLblStatus, ss.str().c_str());
                    // If load failed
                    } else {
                        // Update status label with fallback standby notice
                        SetWindowTextW(m_hLblStatus, L"[Standby] Model could not be pre-loaded into VRAM. Standby/fallback active.");
                    }
                    // Free message data
                    delete pData;
                }
                // Return zero (AI status banner was already updated asynchronously via WM_APP_AI_STATUS)
                return 0;
            }

            // Custom application message: display the exact PDF page being processed alongside live in-progress status
            case WM_APP_PAGE_START: {
                // Cast lParam to page start message pointer
                PageStartMessageData* pData = reinterpret_cast<PageStartMessageData*>(lParam);
                // If pointer is valid
                if (pData) {
                    // Cache page image path on UI thread when pageNumber >= 1
                    if (pData->pageNumber >= 1 && !pData->imagePath.empty()) {
                        // Expand vector if needed
                        if (static_cast<int>(m_pageImagePaths.size()) < pData->pageNumber) {
                            // Resize image path cache
                            m_pageImagePaths.resize(pData->pageNumber);
                        }
                        // Store page JPEG path for session navigation
                        m_pageImagePaths[pData->pageNumber - 1] = pData->imagePath;
                    }

                    // Build live status badge for the Center Page Preview Canvas
                    std::wstring badge = pData->isTranslation
                        ? (L"● TRANSLATING PAGE " + std::to_wstring(pData->pageNumber) + L" OF " + std::to_wstring(pData->totalPages) + L" — " + pData->engineName)
                        : (L"● OCR UNDER PROCESS: PAGE " + std::to_wstring(pData->pageNumber) + L" OF " + std::to_wstring(pData->totalPages) + L" — " + pData->engineName);
                    // Render the exact page image in the Center Preview Canvas immediately while AI works
                    LoadPreviewImageFromDisk(pData->imagePath, pData->pageNumber, pData->totalPages, true, badge);

                    // String stream formatting live status / intermediate OCR in Right Pane
                    std::wstringstream ss;
                    // Check if translation step
                    if (pData->isTranslation) {
                        // Format live translation banner at top of Right Pane
                        ss << L"▶ [UNDER PROCESS — Legal English Translation: " << pData->engineName << L"]\r\n"
                           << L"Translating Page " << pData->pageNumber << L" of " << pData->totalPages << L" into format-accurate English...\r\n"
                           << L"Preserving headings, Markdown tables, clause numbering, and signatures.\r\n";
                        // If source OCR text is already extracted for this page, display it live below the status header!
                        if (!pData->intermediateOcrText.empty()) {
                            // Append separator and formatted OCR text of this page
                            ss << L"────────────────────────────────────────────────────────────────────────────────\r\n"
                               << L"[Extracted Source OCR for Page " << pData->pageNumber << L" — Translating Now:]\r\n\r\n"
                               << FormatTextForDisplay(pData->intermediateOcrText);
                        } else {
                            // Fallback waiting indicator
                            ss << L"Waiting for AI translation response...";
                        }
                    // OCR vision inference step
                    } else {
                        // Format live OCR under-process status shown right beside the rendered PDF page
                        ss << L"▶ [UNDER PROCESS — Vision AI OCR: " << pData->engineName << L"]\r\n"
                           << L"Scanning Page " << pData->pageNumber << L" of " << pData->totalPages << L" (shown on the left)...\r\n\r\n"
                           << L"  • High-clarity deskewed raster + illumination normalization active\r\n"
                           << L"  • Recognizing exact characters, vowel diacritics (matras), conjuncts & numerals\r\n"
                           << L"  • Reconstructing headings (#, ##), bold spans, and aligned Markdown tables\r\n\r\n"
                           << L"Waiting for Vision AI transcription of Page " << pData->pageNumber << L"...";
                    }
                    // Display live status in Right OCR Pane
                    SetWindowTextW(m_hEditPageOcrView, ss.str().c_str());

                    // String stream formatting Right Pane header text
                    std::wstringstream hss;
                    // Format page header text
                    hss << (pData->isTranslation ? L"Translating " : L"OCR Active: ")
                        << L"Page " << pData->pageNumber << L"/" << pData->totalPages;
                    // Update page header label
                    SetWindowTextW(m_hLblPageHeader, hss.str().c_str());
                    // Free message data
                    delete pData;
                }
                // Return zero
                return 0;
            }

            // Custom application message: update real-time page OCR / translation result alongside page preview
            case WM_APP_PAGE_DONE: {
                // Cast lParam to page done message pointer
                PageDoneMessageData* pData = reinterpret_cast<PageDoneMessageData*>(lParam);
                // If pointer is valid and pageNumber is at least 1
                if (pData) {
                    // Guard against invalid 0 or negative page numbers before vector indexing
                    if (pData->pageNumber < 1) {
                        // Release invalid payload safely
                        delete pData;
                        // Return zero
                        return 0;
                    }
                    // Compute 0-based page index
                    int pageIdx = pData->pageNumber - 1;
                    // Determine script label dynamically (no longer hardcoded to Hindi)
                    std::wstring ocrLabel = pData->langLabel.empty() ? L"OCR" : pData->langLabel;

                    // Store per-page image path safely on UI thread
                    if (!pData->imagePath.empty()) {
                        // Expand image path vector if needed
                        if (static_cast<int>(m_pageImagePaths.size()) < pData->pageNumber) {
                            // Resize vector
                            m_pageImagePaths.resize(pData->pageNumber);
                        }
                        // Record cached page image path
                        m_pageImagePaths[pageIdx] = pData->imagePath;
                    }

                    // Store per-page script label safely on UI thread
                    if (static_cast<int>(m_pageOcrLabels.size()) < pData->pageNumber) {
                        // Resize label vector
                        m_pageOcrLabels.resize(pData->pageNumber);
                    }
                    // Record script label
                    m_pageOcrLabels[pageIdx] = ocrLabel;

                    // Store raw source OCR text if provided (even when autoTranslate is true!)
                    if (!pData->rawSourceOcrText.empty()) {
                        // Resize OCR cache vector if necessary
                        if (static_cast<int>(m_pageOcrTexts.size()) < pData->pageNumber) {
                            // Resize vector
                            m_pageOcrTexts.resize(pData->pageNumber);
                        }
                        // Store source OCR text
                        m_pageOcrTexts[pageIdx] = pData->rawSourceOcrText;
                    }

                    // If translation message
                    if (pData->isTranslation) {
                        // Resize translation cache vector if necessary
                        if (static_cast<int>(m_pageTransTexts.size()) < pData->pageNumber) {
                            // Resize vector
                            m_pageTransTexts.resize(pData->pageNumber);
                        }
                        // Store translated text in cache
                        m_pageTransTexts[pageIdx] = pData->ocrText;

                        // String stream formatting list box item
                        std::wstringstream itemSs;
                        // Format item text
                        itemSs << L"Page " << pData->pageNumber << L" [English Translation] ("
                               << pData->elementCount << L" elements)";
                        // Formatted string
                        std::wstring itemStr = itemSs.str();

                        // Add item to history list box and capture inserted row index
                        LRESULT addedIdx = SendMessageW(m_hListPages, LB_ADDSTRING, 0, (LPARAM)itemStr.c_str());
                        // Bind exact 0-based page index via LB_SETITEMDATA so failed pages never shift clicks!
                        if (addedIdx != LB_ERR && addedIdx != LB_ERRSPACE) {
                            // Store 0-based page index in item data slot
                            SendMessageW(m_hListPages, LB_SETITEMDATA, static_cast<WPARAM>(addedIdx), static_cast<LPARAM>(pageIdx));
                            // Select newly added item
                            SendMessageW(m_hListPages, LB_SETCURSEL, static_cast<WPARAM>(addedIdx), 0);
                        }
                    // If raw OCR message
                    } else {
                        // Resize OCR cache vector if necessary
                        if (static_cast<int>(m_pageOcrTexts.size()) < pData->pageNumber) {
                            // Resize vector
                            m_pageOcrTexts.resize(pData->pageNumber);
                        }
                        // Store raw OCR text in cache
                        m_pageOcrTexts[pageIdx] = pData->ocrText;

                        // String stream formatting list box item
                        std::wstringstream itemSs;
                        // Format item text with dynamic language label
                        itemSs << L"Page " << pData->pageNumber << L" [" << ocrLabel << L"] ("
                               << pData->elementCount << L" elements)";
                        // Formatted string
                        std::wstring itemStr = itemSs.str();

                        // Add item to history list box and capture inserted row index
                        LRESULT addedIdx = SendMessageW(m_hListPages, LB_ADDSTRING, 0, (LPARAM)itemStr.c_str());
                        // Bind exact 0-based page index via LB_SETITEMDATA so failed pages never shift clicks!
                        if (addedIdx != LB_ERR && addedIdx != LB_ERRSPACE) {
                            // Store 0-based page index in item data slot
                            SendMessageW(m_hListPages, LB_SETITEMDATA, static_cast<WPARAM>(addedIdx), static_cast<LPARAM>(pageIdx));
                            // Select newly added item
                            SendMessageW(m_hListPages, LB_SETCURSEL, static_cast<WPARAM>(addedIdx), 0);
                        }
                    }

                    // Update Center Page Preview Canvas badge to show completion for this page
                    std::wstring doneBadge = L"✓ Page " + std::to_wstring(pData->pageNumber) + L" of " + std::to_wstring(pData->totalPages) +
                        (pData->isTranslation ? L" — OCR & English Translation Complete" : (L" — " + ocrLabel + L" Complete"));
                    // Refresh preview canvas state paired with completed text (uses decoded bitmap cache!)
                    LoadPreviewImageFromDisk(pData->imagePath, pData->pageNumber, pData->totalPages, false, doneBadge);

                    // Format text for review viewer display
                    std::wstring formatted = FormatTextForDisplay(pData->ocrText);
                    // Set formatted text in viewer edit control right next to the page preview
                    SetWindowTextW(m_hEditPageOcrView, formatted.c_str());

                    // String stream formatting header text
                    std::wstringstream hss;
                    // Format header text with page count and dynamic script mode
                    hss << L"Page " << pData->pageNumber << L"/" << pData->totalPages
                        << (pData->isTranslation ? L" [English]" : (L" [" + ocrLabel + L"]"));
                    // Update header label text
                    SetWindowTextW(m_hLblPageHeader, hss.str().c_str());

                    // Free message data
                    delete pData;
                }
                // Return zero
                return 0;
            }

            // Custom application message: workflow execution completed
            case WM_APP_COMPLETE: {
                // Reset processing flag to false
                m_isProcessing.store(false);
                // Clear active processing glow on page preview canvas if still highlighted
                if (m_previewIsProcessing) {
                    // Mark preview idle
                    m_previewIsProcessing = false;
                    // Repaint preview canvas border cleanly
                    if (m_hPagePreviewCanvas) InvalidateRect(m_hPagePreviewCanvas, NULL, FALSE);
                }
                // Restore interactive controls while preserving the 100% completion progress bar!
                SetModelLoadingState(false, L"", L"", false);
                // Return zero
                return 0;
            }

            // Window destruction event: cancel workers, drain pending WM_APP_* heap payloads, and post quit
            case WM_DESTROY: {
                // Mark shutting down so background threads drop any subsequent PostApp* calls
                m_isShuttingDown.store(true);
                // Signal cancellation to stop active loops promptly
                m_pdfProcessor.RequestCancel();
                // Drain any already-queued WM_APP_* messages for this HWND to free heap payloads cleanly
                MSG drainMsg = { 0 };
                // Remove all pending custom app messages in the range [WM_APP_PROGRESS, WM_APP_AI_STATUS]
                while (PeekMessageW(&drainMsg, hWnd, WM_APP_PROGRESS, WM_APP_AI_STATUS, PM_REMOVE)) {
                    // Free payload according to custom message type
                    switch (drainMsg.message) {
                        // Free progress payload
                        case WM_APP_PROGRESS: delete reinterpret_cast<ProgressMessageData*>(drainMsg.wParam); break;
                        // Free log payload
                        case WM_APP_LOG: delete reinterpret_cast<LogMessageData*>(drainMsg.wParam); break;
                        // Free page done payload
                        case WM_APP_PAGE_DONE: delete reinterpret_cast<PageDoneMessageData*>(drainMsg.lParam); break;
                        // Free page start payload
                        case WM_APP_PAGE_START: delete reinterpret_cast<PageStartMessageData*>(drainMsg.lParam); break;
                        // Free model loading start payload
                        case WM_APP_MODEL_LOADING_START: delete reinterpret_cast<ModelLoadingMessageData*>(drainMsg.lParam); break;
                        // Free model loading done payload
                        case WM_APP_MODEL_LOADING_DONE: delete reinterpret_cast<ModelLoadingMessageData*>(drainMsg.lParam); break;
                        // Free AI status payload
                        case WM_APP_AI_STATUS: delete reinterpret_cast<AiStatusMessageData*>(drainMsg.lParam); break;
                        // No heap payload for WM_APP_COMPLETE
                        default: break;
                    }
                }
                // Clear main window handle after draining queue
                m_hWndMain = NULL;
                // Post quit message with exit code 0
                PostQuitMessage(0);
                // Return zero
                return 0;
            }
        }
        // Forward unhandled messages to default window procedure
        return DefWindowProc(hWnd, msg, wParam, lParam);
    }

} // namespace PdfOcrStudio
