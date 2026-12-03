# AI-OCR Companion App (PDF OCR & Word Studio)

A native Windows C++ (Win32 / C++17) desktop application paired with a persistent Python vision & layout pipeline for **high-accuracy OCR, legal/document English translation, and format-accurate Microsoft Word (`.docx`) & PDF reconstruction**—engineered for **1 GB+ scanned or born-digital PDFs** and **8 GB VRAM consumer GPUs**.

> For a deep dive into internal modules, IPC protocol, threading, memory/VRAM governance, and OOXML generation, see **[`ARCHITECTURE.md`](ARCHITECTURE.md)**.

---

## Key Features

- **Hybrid Two-Stage OCR Pipeline (Tesseract 5.5 + Vision AI Fusion)**
  - **Stage 1 (Layout & Spatial Analysis):** Automatically classifies each page as **born-digital** (high-quality Unicode PDF text layer, rejecting legacy non-Unicode Indic encodings such as Kruti Dev / DevLys / Chanakya) or **scanned**. For scans, performs paper-border ROI detection, coarse-to-fine projection deskewing (±12°), illumination normalization, Devanagari-safe morphological + Hough table detection, and Tesseract 5.5.3 word/line spatial extraction.
  - **Stage 2 (Multimodal Vision AI Transcription):** Feeds the deskewed page image, filtered Tesseract anchor hints, detected table grid boundaries, and cross-page sliding context to a local Vision-Language Model (**LM Studio** or **Ollama**).
  - **Dense-Page Horizontal Banding:** Automatically slices dense multi-column or small-font scans at whitespace valleys (`bands.tsv`) to preserve 2×–3× glyph clarity without increasing VRAM usage.
  - **Numeric & Citation Self-Verification:** Flags low-confidence numbers, dates, monetary values, and legal citations (ASCII & Indic numerals), crops zoomed regions via `crop-boxes`, and cross-verifies them with Vision AI.
- **Multi-Script & Indian Legal Document Fidelity**
  - Supports **Auto Detect**, **Hindi (Devanagari)**, **English**, **Marathi (Devanagari)**, **Punjabi (Gurmukhi)**, **Gujarati**, **Bangla (Bengali)**, **Tamil**, **Telugu**, and **Kannada**.
  - Preserves Devanagari *shirorekha* (top headline bar), upper/lower *matras*, and complex conjuncts (*samyuktakshars*) by restricting table rule whitening strictly to vertical rules inside confirmed tables.
- **Format-Accurate OpenXML (`.docx`) & PDF Export**
  - Native C++ ECMA-376 OpenXML generator writing strict schema-ordered `<w:pPr>` and `<w:tcPr>` tags, proportional `<w:tblGrid>` widths anchored to detected column coordinates, fixed table layouts, right-aligned tab stops for split headers, and `Nirmala UI` + dynamic `<w:lang>` complex-script typography.
  - **Batched In-Place `.docx` Translation:** Translates existing Word documents directly at the OpenXML layer (body, headers, footers, and footnotes) in batches of 18 paragraphs per LLM call while preserving original formatting and tables.
- **High-Throughput Streaming & 1-Page Lookahead Pipelining**
  - Handles **1 GB+ PDFs (1,000+ pages)** under a **< 512 MB** working-set footprint via single-page streaming rasterization and PID/hash-scoped disk caching.
  - Persistent JSON-line Python worker (`standalone_engine.py serve`) eliminates per-page interpreter cold starts and keeps the open `PyMuPDF` handle warm.
  - **1-Page Lookahead Overlap:** Prefetches and deskews Page `i + 1` on the CPU worker while Page `i` executes Vision AI / Translation on the GPU.
- **Modern 3-Pane Dark Theme Studio UI**
  - Windows 10/11 immersive dark title bar (`DWMWA_USE_IMMERSIVE_DARK_MODE`), owner-drawn accent controls, flicker-free `BeginDeferWindowPos` resizing, and a **side-by-side live workspace**:
    1. **Left Pane:** Live Execution Log + Clickable Page History
    2. **Center Pane:** Double-buffered Live Visual Page Preview (with cached pre-scaled `HBITMAP` rendering)
    3. **Right Pane:** Real-time OCR / English Translation Viewer paired directly beside the active page

---

## Supported AI Runtimes & OCR Modes

| Host Mode | Default / Supported Models | Endpoint / Execution |
| :--- | :--- | :--- |
| **LM Studio Vision AI** *(Primary)* | `google/gemma-4-12b-qat` *(8 GB GPU default)*, `google/gemma-4-e4b`, `gemma-3-27b-it-qat`, `qwen/qwen3.6-27b`, `mistralai/devstral-small-2-2512` | `http://127.0.0.1:1234/v1` (auto-managed via `lms.exe`, 4096 context, single-server VRAM exclusivity) |
| **Ollama Local Vision AI** | `minicpm-v`, `gemma4:12b`, `qwen2.5vl` | `http://127.0.0.1:11434` (auto-started via `ollama serve`) |
| **Auto Harmonious Router** | Dynamically coordinates LM Studio & Ollama without VRAM contention | Automatic fallback with Base64 payload reuse |
| **Hybrid Two-Stage** | Tesseract 5.5.3 + Vision AI (`gemma-4-12b-qat` / `gemma-4-e4b`) | Stage-1 spatial layout + Stage-2 VLM fusion |
| **Offline Standalone Modes** | **Tesseract 5.5.3 (Fast Offline)** & **EasyOCR Devanagari + CRAFT** | 100% local in-process CPU/CUDA execution (no external AI server required) |

---

## Repository Structure

```text
PdfOcrWordStudio/
├── PdfOcrWordStudio.sln              # Visual Studio 2022 Solution
├── PdfOcrWordStudio.vcxproj          # MSBuild C++17 project (x64/Win32, /utf-8)
├── PdfOcrWordStudio.vcxproj.filters  # Visual Studio Solution Explorer filters
├── README.md                         # Project guide (this file)
├── ARCHITECTURE.md                   # System architecture & protocol reference
├── .gitignore                        # Excludes build outputs, models, tools & cache
├── include/
│   ├── Common.h                      # Shared enums, document/table/element models
│   ├── Config.h                      # Thread-safe INI config & dynamic path discovery
│   ├── PythonWorkerClient.h          # Header-only persistent JSON-line IPC worker client
│   ├── PdfStreamProcessor.h          # 1 GB+ streaming PDF inspector & page rasterizer
│   ├── OcrModelManager.h             # Hybrid Stage-1/2 orchestrator & VRAM manager
│   ├── TranslationEngine.h           # Legal English translator & batched API client
│   ├── DocxBuilder.h                 # ECMA-376 OpenXML (.docx) & PDF exporter
│   └── AppWindow.h                   # 3-pane dark-theme Win32 UI controller
├── src/
│   ├── main.cpp                      # Per-monitor V2 DPI, COM & GDI+ bootstrap
│   ├── Config.cpp                    # %APPDATA% settings & runtime binary discovery
│   ├── PdfStreamProcessor.cpp        # Scoped disk cache & persistent worker calls
│   ├── OcrModelManager.cpp           # WinHTTP client, banding, numeric verification, MD parser
│   ├── TranslationEngine.cpp         # Sliding context, glossary & batched translation
│   ├── DocxBuilder.cpp               # Streaming OpenXML writer & multi-line DOCX translator
│   └── AppWindow.cpp                 # Lookahead pipelining, cached preview & UI events
├── resources/
│   ├── PdfOcrWordStudio.rc           # Win32 resource script
│   ├── PdfOcrWordStudio.manifest     # Common Controls v6 / DPI manifest
│   └── resource.h                    # Resource IDs
└── scripts/
    ├── standalone_engine.py          # CLI & persistent `serve` worker (PyMuPDF, EasyOCR, ZIP, Word COM)
    ├── hybrid_pipeline.py            # Deskew, illumination norm, table detection, Tesseract, banding, crops
    ├── surya_worker.py               # Optional Surya OCR helper script
    └── setup_models.bat              # Environment check helper
```

> **Note on Ignored Local Assets:** Large model weights (`models/`), portable Tesseract binaries (`tools/`), compiled outputs (`bin/`, `obj/`), and runtime page caches (`cache/`) are excluded via `.gitignore` and installed locally as described below.

---

## Prerequisites & Setup

### 1. Build Tools
- **Windows 10 / 11 (x64)**
- **Visual Studio 2022** with the **Desktop development with C++** workload (MSVC v143 toolset, Windows 10/11 SDK)

### 2. Python Runtime (3.10 – 3.14)
Install the required Python packages used by [`scripts/standalone_engine.py`](scripts/standalone_engine.py) and [`scripts/hybrid_pipeline.py`](scripts/hybrid_pipeline.py):

```powershell
python -m pip install --upgrade pymupdf opencv-python pillow numpy
# Optional: offline EasyOCR Devanagari + CRAFT & Windows Word COM PDF export
python -m pip install easyocr pywin32
```

### 3. Tesseract 5.5+ (Stage-1 Layout & Offline Fast OCR)
Install [Tesseract OCR for Windows](https://github.com/UB-Mannheim/tesseract/wiki) (including language `.traineddata` packs such as `hin`, `eng`, `mar`, `pan`, `guj`, `ben`, `tam`, `tel`, `kan`, `osd`) either:
- System-wide (`C:\Program Files\Tesseract-OCR\tesseract.exe`), **or**
- Portable inside `<project-root>\tools\tesseract\tesseract.exe` with `tessdata\` alongside it.

`Config` auto-discovers both locations dynamically.

### 4. Local Vision AI Backend (Choose LM Studio, Ollama, or Both)
- **LM Studio (Recommended for 8 GB GPU):**
  1. Install [LM Studio](https://lmstudio.ai/) and ensure `lms` CLI is available.
  2. Download **`google/gemma-4-12b-qat`** (or `google/gemma-4-e4b` for lower VRAM).
  3. The app automatically starts the local server on port `1234` and loads the selected model with a 4096-token GPU context.
- **Ollama:**
  1. Install [Ollama](https://ollama.com/).
  2. Pull a vision model:
     ```powershell
     ollama pull minicpm-v
     # and/or
     ollama pull gemma4:12b
     ```

---

## Building & Running

### Option A: PowerShell (MSBuild)
```powershell
& "C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe" `
    ".\PdfOcrWordStudio.vcxproj" -p:Configuration=Release -p:Platform=x64 -m -t:Rebuild

# Ensure Python scripts sit beside the built executable
New-Item -ItemType Directory -Force -Path ".\bin\x64\Release\scripts" | Out-Null
Copy-Item ".\scripts\*.py" ".\bin\x64\Release\scripts\" -Force

# Launch
Start-Process ".\bin\x64\Release\PdfOcrWordStudio.exe"
```

### Option B: Visual Studio 2022 IDE
1. Open `PdfOcrWordStudio.sln`.
2. Select **Release | x64**.
3. Build (`Ctrl + Shift + B`) and run (`F5`).

---

## Typical Workflows

1. **1. OCR to Word (`.docx`):** Select or drag-and-drop a PDF, choose target language and engine (e.g., *Hybrid Two-Stage* or *LM Studio*), and click **1. OCR to Word (.docx)**. Outputs `<Name>_FormatAccurate_OCR.docx` and `.pdf` in `Documents\PdfOcrStudio\`.
2. **2. Translate Word (`.docx`) to English:** Click **2. Translate Word (.docx) to English** to translate either the current OCR session or any existing `.docx` file in-place via the batched OpenXML translator while preserving tables, borders, headers, footers, and styles.
3. **Complete Pipeline (OCR + Translate):** Runs streaming OCR + legal English translation page-by-page with live side-by-side preview and produces both source-script and English `.docx`/`.pdf` files.
