// Include the primary application window header defining the UI and execution lifecycle
#include "../include/AppWindow.h"

// Include core Windows API declarations for Win32 windowing, messages, and process controls
#include <windows.h>

// Include Component Object Model (COM) initialization functions such as CoInitializeEx
#include <objbase.h>

// Include GDI+ graphics library headers for advanced image manipulation and rendering
#include <gdiplus.h>

// Automatically link against the GDI+ import library at build time
#pragma comment(lib, "gdiplus.lib")

// Standard Win32 GUI application entry point receiving instance handles, command line, and display flags
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, PWSTR pCmdLine, int nCmdShow) {
    // Set per-monitor V2 DPI awareness context so the application scales crisply on modern 4K/high-DPI monitors
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // Initialize the COM library on the calling thread with apartment threading and disable DDE to prevent hangs
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    // Token variable required by GDI+ to uniquely identify the initialization session
    ULONG_PTR gdiplusToken = 0;

    // GDI+ startup parameters struct containing versioning and debug hook callbacks
    Gdiplus::GdiplusStartupInput gdiplusStartupInput;

    // Initialize GDI+ graphics runtime before allocating any GDI+ brushes, images, or graphics objects
    Gdiplus::Status gdipStatus = Gdiplus::GdiplusStartup(&gdiplusToken, &gdiplusStartupInput, NULL);

    // Variable to hold the final process exit code returned from the message loop
    int ret = 0;

    // Verify GDI+ started cleanly before constructing the application window and image preview subsystem
    if (gdipStatus != Gdiplus::Ok) {
        // Notify the user that the Windows GDI+ graphics subsystem could not be initialized
        MessageBoxW(NULL, L"Failed to initialize Windows GDI+ Graphics Subsystem.", L"Startup Error", MB_ICONERROR);
        // Set non-zero exit code indicating graphics initialization failure
        ret = 1;
    } else {
        // Scope block to ensure the AppWindow object and its GDI resources are destroyed before GDI+ shuts down
        {
            // Instantiate the main application window controller with the process instance handle
            PdfOcrStudio::AppWindow app(hInstance);

            // Register window classes, apply dark theme, create controls, and display the window
            if (!app.Create(nCmdShow)) {
                // Display a critical modal error message box if the main window failed to construct
                MessageBoxW(NULL, L"Failed to initialize Application Window.", L"Error", MB_ICONERROR);

                // Set return code to 1 indicating an initialization failure
                ret = 1;
            } else {
                // Enter the Win32 message pump and loop until the window receives WM_QUIT
                ret = app.Run();
            }
        }

        // Shut down GDI+ and release internal graphics subsystem buffers only when startup succeeded
        Gdiplus::GdiplusShutdown(gdiplusToken);
    }

    // Uninitialize the COM library and release COM apartment resources if CoInitializeEx succeeded
    if (SUCCEEDED(hr)) CoUninitialize();

    // Return the application exit code back to the Windows operating system
    return ret;
}
