@echo off
echo =====================================================================
echo  PdfOcrWordStudio - AI Model & Environment Setup Helper
echo =====================================================================
echo.
echo [1/3] Checking Python packages...
py -m pip install pillow pypdf surya-ocr
echo.
echo [2/3] Checking LM Studio Gemma Model Setup...
echo To use Gemma for English OCR and Legal Translation:
echo   1. Open LM Studio on your PC.
echo   2. In the Search tab, download:
echo      - English OCR: 'google/paligemma-3b-pt-896' or 'Qwen2.5-VL-7B-Instruct-GGUF'
echo      - Translation: 'gemma-2-9b-it' or 'gemma-2-27b-it'
echo   3. Go to the '<->' Local Server tab and click 'Start Server' (Port: 1234).
echo.
echo [3/3] Indic Language Support:
echo   Surya OCR handles: Hindi, Marathi, Punjabi, Gujarati, Bangla,
echo   Tamil, Telugu, and Kannada with full layout and ligature support.
echo.
echo Setup check complete. You can now launch PdfOcrWordStudio.exe!
echo =====================================================================
pause
