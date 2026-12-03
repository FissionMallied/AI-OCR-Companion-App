# Architecture — AI-OCR Companion App (PDF OCR & Word Studio)

This document describes the system architecture, inter-process communication, hybrid OCR pipeline, concurrency model, OpenXML generation, and hardware resource governance of **PDF OCR & Word Studio**.

---

## 1. High-Level System Architecture

The application uses a **native C++17 Win32 host** for deterministic UI responsiveness, zero-overhead OpenXML assembly, and strict memory bounding, coupled with **two independent persistent Python worker subprocesses** (`standalone_engine.py serve`) for PDF rasterization, OpenCV geometry preprocessing, Tesseract layout analysis, and offline EasyOCR fallback.

```mermaid
flowchart TD
    subgraph UI["Win32 Native Host (C++17 / GDI+ / WinHTTP)"]
        AW["AppWindow (UI Thread)\n3-Pane Dark Studio + Cached HBITMAP Preview"]
        WT["m_workerThread\nWorkflow Coordinator"]
        ST["m_serviceThread\nAsync Health Probe & VRAM Preload"]
        LA["std::async Lookahead\nPage i+1 Prefetch"]
        PSP["PdfStreamProcessor\nScoped Cache & Streaming Raster"]
        OMM["OcrModelManager\nHybrid Stage-1/2 + Banding + Crop Verify"]
        TE["TranslationEngine\nLegal Glossary + Sliding Context + Batching"]
        DB["DocxBuilder\nECMA-376 OpenXML + Multi-Line DOCX Translator"]
        CFG["Config\nThread-Safe %APPDATA% INI + Auto-Discovery"]
    end

    subgraph IPC["Persistent JSON-Line Pipe Workers (PythonWorkerClient)"]
        W1["Python Worker #1\nstandalone_engine.py serve\n(PDF Inspect & Page Raster)"]
        W2["Python Worker #2\nstandalone_engine.py serve\n(Stage-1 Layout, Crops, Offline OCR)"]
    end

    subgraph PY["Python Vision & CV Engine"]
        HP["hybrid_pipeline.py\nPyMuPDF + OpenCV + Tesseract 5.5"]
        SE["standalone_engine.py\nEasyOCR + ZIP + Word COM PDF"]
    end

    subgraph AI["Local GPU Vision / LLM Servers (8 GB VRAM Exclusivity)"]
        LMS["LM Studio\n127.0.0.1:1234/v1\n(gemma-4-12b-qat / gemma-4-e4b)"]
        OL["Ollama\n127.0.0.1:11434\n(minicpm-v / gemma4:12b / qwen2.5vl)"]
    end

    AW -->|"Start Workflow"| WT
    AW -->|"Load / Sync / Startup Check"| ST
    WT --> LA
    LA --> PSP
    PSP -->|"JSON-line stdin/stdout"| W1
    WT --> OMM
    OMM -->|"JSON-line stdin/stdout"| W2
    W1 --> HP
    W2 --> HP
    W2 --> SE
    OMM -->|"WinHTTP NO_PROXY"| LMS
    OMM -->|"WinHTTP NO_PROXY"| OL
    WT --> TE
    TE -->|"WinHTTP NO_PROXY"| LMS
    TE -->|"WinHTTP NO_PROXY"| OL
    WT --> DB
    DB -->|"pack-docx / docx-to-pdf"| SE
    WT -->|"PostAppWParam / PostAppLParam"| AW
    ST -->|"WM_APP_AI_STATUS / MODEL_LOADING_DONE"| AW
```

---

## 2. Module Responsibilities

| Component | Files | Core Responsibility |
| :--- | :--- | :--- |
| **Bootstrap** | [`src/main.cpp`](src/main.cpp) | Per-monitor V2 DPI awareness, STA COM initialization (`COINIT_DISABLE_OLE1DDE`), GDI+ startup/shutdown with status validation. |
| **UI Controller** | [`include/AppWindow.h`](include/AppWindow.h), [`src/AppWindow.cpp`](src/AppWindow.cpp) | 3-pane dark-theme Win32 frame, custom double-buffered page preview canvas (`PdfPagePreviewCanvasClass`), pre-scaled `HBITMAP` cache, `BeginDeferWindowPos` layout, workflow orchestration, 1-page lookahead pipelining. |
| **Configuration** | [`include/Config.h`](include/Config.h), [`src/Config.cpp`](src/Config.cpp) | Mutex-protected global settings persisted to `%APPDATA%\PdfOcrWordStudio\config.ini`, URL endpoint parser (`EndpointParts`), and dynamic runtime discovery for Python, scripts, Tesseract, and `tessdata`. |
| **Persistent IPC** | [`include/PythonWorkerClient.h`](include/PythonWorkerClient.h) | Header-only RAII manager for `standalone_engine.py serve` with `QuoteWin32Arg`, `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` pipe inheritance isolation, `PeekNamedPipe` hard timeouts, and automatic single-retry respawn on crash. |
| **PDF Streamer** | [`include/PdfStreamProcessor.h`](include/PdfStreamProcessor.h), [`src/PdfStreamProcessor.cpp`](src/PdfStreamProcessor.cpp) | Streaming inspection and page extraction with PID + PDF-hash + DPI scoped temp directories, atomic cancellation (`RequestCancel`/`ResetCancel`), and working-set telemetry. |
| **OCR Orchestrator** | [`include/OcrModelManager.h`](include/OcrModelManager.h), [`src/OcrModelManager.cpp`](src/OcrModelManager.cpp) | Stage-1 layout dispatch, digital-vs-scanned routing, dense-page band transcription, Stage-2 VLM prompting (LM Studio / Ollama), crop-zoom numeric verification, sliding context computation, Markdown-to-`PageContent` parser, and single-server VRAM management. |
| **Translation Engine** | [`include/TranslationEngine.h`](include/TranslationEngine.h), [`src/TranslationEngine.cpp`](src/TranslationEngine.cpp) | Persistent WinHTTP legal English translator with 60-second backend/model caching, automatic chunking (>2,200 chars), cross-page sliding context, spatial layout transplantation onto `translatedElements`, longest-first Indic glossary fallback, and 18-paragraph batched plain-text translation. |
| **Document Builder** | [`include/DocxBuilder.h`](include/DocxBuilder.h), [`src/DocxBuilder.cpp`](src/DocxBuilder.cpp) | Streaming UTF-8 ECMA-376 OpenXML builder (`document.xml`, `styles.xml`, `[Content_Types].xml`, `_rels/.rels`), single-pass multi-line `.docx` XML translator (`TranslateDocxFile`), RAII staging cleanup, and atomic Word-to-PDF export. |
| **Python Pipeline** | [`scripts/hybrid_pipeline.py`](scripts/hybrid_pipeline.py), [`scripts/standalone_engine.py`](scripts/standalone_engine.py) | PyMuPDF rendering, paper-border ROI & ±12° deskew, illumination division, Devanagari-safe table detection, Tesseract 5.5 spatial extraction, whitespace-valley band slicing, `crop-boxes`, EasyOCR offline inference, ZIP pack/unpack, and Word COM PDF export. |

---

## 3. End-to-End Streaming & Hybrid OCR Data Flow

Two independent `PythonWorkerClient` instances allow **true CPU/GPU overlap**: while Page `i` runs Stage-1 layout analysis on Worker #2 and Vision AI / Translation on the GPU, Page `i + 1` is simultaneously rasterized, deskewed, and normalized on Worker #1.

```mermaid
sequenceDiagram
    participant WT as m_workerThread
    participant W1 as Worker #1 (PdfStreamProcessor)
    participant W2 as Worker #2 (OcrModelManager)
    participant GPU as LM Studio / Ollama (8 GB VRAM)
    participant UI as Win32 UI Thread

    WT->>W1: inspect(pdfPath) -> totalPages
    WT->>W1: async extract-page(Page 1)

    loop For Page i = 1 .. totalPages
        W1-->>WT: page_i.jpg + .meta.json
        WT->>W1: std::async extract-page(Page i+1) [Lookahead]
        WT->>UI: WM_APP_PAGE_START (page_i.jpg)
        WT->>W2: analyze-page(page_i.jpg, pdfPath, page=i, lang)
        W2-->>WT: summary.json + layout.tsv + hint_tess.txt + bands.tsv

        alt Digital Fast-Path (native quality >= 0.55 & Unicode fonts)
            WT->>WT: LoadLayoutTsvToPageContent (exact PDF fonts & coords)
        else Scanned / Hybrid Two-Stage
            alt Dense Page (bands.tsv non-empty)
                WT->>GPU: Transcribe each overlapping band + band hint
            else Standard Page
                WT->>GPU: Transcribe page_i.jpg + filtered Tesseract hint + prev context
            end
            GPU-->>WT: Structured Markdown transcription
            WT->>WT: ParseFormattedMarkdownToElements + EnrichFromLayoutTsv
            opt Low-confidence numbers / dates / citations detected
                WT->>W2: crop-boxes(page_i.jpg, suspect_boxes[<=4])
                W2-->>WT: zoomed crop JPEGs
                WT->>GPU: Verify zoomed numeric crops & patch confirmed fixes
            end
        end

        opt Auto-Translate Pipeline
            WT->>UI: WM_APP_PAGE_START (translation + intermediate OCR)
            WT->>GPU: TranslatePageElements (with sliding context)
            GPU-->>WT: English Markdown + transplanted spatial geometry
        end

        WT->>UI: WM_APP_PAGE_DONE (page_i result + history entry)
    end

    WT->>WT: DocxBuilder::BuildDocument (.docx) + ExportDocxToPdf (.pdf)
    WT->>UI: WM_APP_PROGRESS (100%) + WM_APP_COMPLETE
```

---

## 4. Persistent Worker IPC Protocol (`standalone_engine.py serve`)

Each worker runs `python standalone_engine.py serve` with UTF-8 newline-delimited JSON over redirected `stdin`/`stdout` pipes:

1. **Startup Handshake:** Worker pre-imports `pymupdf` and `hybrid_pipeline`, then emits `{"ready": true}\n`.
2. **Handle Inheritance Isolation:** On Windows, `PythonWorkerClient` uses `InitializeProcThreadAttributeList` + `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` so child processes inherit *only* their dedicated `stdin`/`stdout` pipes—preventing cross-worker pipe deadlocks during concurrent lookahead execution.
3. **LRU-1 Open PDF Cache:** Each worker caches a single open `pymupdf.Document` handle (closed immediately if a different PDF path is requested), eliminating repeated 100 MB+ cross-reference table parses while keeping RAM strictly bounded.
4. **Supported Commands:**

| Command | Key Request Fields | Key Response Fields |
| :--- | :--- | :--- |
| `inspect` | `pdf` | `ok`, `totalPages`, `fileSizeBytes`, `fileSizeMb` |
| `extract-page` | `pdf`, `page`, `dpi`, `out` | `ok`, `bytes`, `meta` (`skew`, `isScan`, `normalized`, `dpi`) |
| `analyze-page` | `image`, `outdir`, `lang`, `pdf`, `page`, `tessdata`, `tesseract` | `ok`, `summary` (`mode`, `tables`, `rows`, `bands`, `tessConf`, `bodyPt`) |
| `crop-boxes` | `image`, `boxes` (`[[x0,y0,x1,y1], ...]`), `outdir` | `ok`, `crops` (list of cropped JPEG paths) |
| `ocr-offline` | `image`, `lang`, `out` | `ok`, `lines` (reuses cached EasyOCR reader) |
| `quit` | — | `ok`, `cmd` (graceful shutdown) |

---

## 5. Stage-1 Computer Vision & Spatial Interchange Formats

### Preprocessing & Devanagari-Safe Table Detection (`hybrid_pipeline.py`)
1. **Paper-Border ROI (`detect_paper_roi`):** Locates the bright paper interior before angle search or contrast stretching so dark scanner margins never bias deskewing.
2. **Coarse-to-Fine Deskew (`estimate_skew`):** Evaluates horizontal projection variance across ±12° inside the paper ROI (~560 px analysis resolution) with a score cache.
3. **Gated Illumination Normalization (`normalize_illumination`):** Divides by a downsampled Gaussian background (`scale = 0.125`) only when interior illumination standard deviation ≥ 8.0, correcting spine shadows without washing out clean digital pages.
4. **Devanagari-Safe Table Extraction (`detect_tables`):**
   - Uses narrow horizontal morphological close (`3 px`), minimum horizontal rule length (`≥ 12%` page width), and `cv2.HoughLinesP` (normalized via `np.asarray(segs).reshape(-1, 4)` for OpenCV 4 & 5 compatibility).
   - Rejects full-page outer photo frames (`w > 88%` and `h > 85%`).
   - **Critical Indic Safeguard:** Whitens *only* vertical grid lines inside confirmed table rectangles before Tesseract OCR so horizontal Devanagari *shirorekha* headline bars are never erased.

### `layout.tsv` Record Schema
All coordinates are normalized to `[0.0, 1.0]` relative to page width/height and escaped with `\t`, `\n`, `\\`:

- `PAGE \t leftMarginFrac \t rightMarginFrac \t bodyPt \t pageWpt \t pageHpt`
- `T \t tableIdx \t x0 \t y0 \t x1 \t y1 \t colX0,colX1,... \t rowY0,rowY1,...` (8 tab-separated fields)
- `L \t rowIdx \t x0 \t y0 \t x1 \t y1 \t fontPt \t conf \t bold \t align \t splitFrac \t tableIdx \t text`
- `W \t rowIdx \t x0 \t y0 \t x1 \t y1 \t conf \t text` (`rowIdx = -1` for table-cell words, enabling numeric verification inside tables)

### Spatial Anchoring to OpenXML Twips (`DocxBuilder`)
- Normalized margins and page size (`pageWpt`, `pageHpt`) convert directly to `<w:pgSz>` and `<w:pgMar>` twips (`1 pt = 20 twips`).
- Confirmed table column boundaries (`colX0..colXk`) map to exact proportional `<w:gridCol w:w="..."/>` values summing to `usableWidthTwips` with `<w:tblLayout w:type="fixed"/>`.
- Left/right split header lines (`splitFrac > 0`) emit a single paragraph containing a `<w:tabs><w:tab w:val="right" w:pos="..."/></w:tabs>` right tab stop and `<w:tab/>`.

---

## 6. Concurrency, Thread Safety & UI Rendering

| Mechanism | Design Choice |
| :--- | :--- |
| **No Detached Threads** | All background work runs on two joinable `std::thread` members: `m_workerThread` (OCR/translation workflows) and `m_serviceThread` (startup health check, model loading, AI sync). Both are joined cleanly in `~AppWindow()`. |
| **Safe Cross-Thread Messaging** | Heap payloads for `WM_APP_*` messages are posted exclusively through `PostAppWParam` / `PostAppLParam`, which check `m_isShuttingDown` and `m_hWndMain` and auto-delete the payload on post failure. `WM_DESTROY` drains any queued `WM_APP_*` messages via `PeekMessageW` before clearing `m_hWndMain`. |
| **UI State Isolation** | Configuration dropdowns and action buttons are disabled via `SetControlsForBusyState` while processing or loading models; `Config::configMutex` and `AppWindow::m_pathMutex` guard shared strings. |
| **Zero-Flicker Preview Caching** | `LoadPreviewImageFromDisk` caches `m_loadedPreviewPath` so repeated status updates on the same page skip JPEG decoding. `PaintPagePreviewCanvas` caches a pre-scaled `HBITMAP` (`m_hCachedPreviewBmp`) matching the current viewport dimensions so `WM_PAINT` reduces to a sub-millisecond `BitBlt`. |
| **Non-Blocking Startup** | `WM_CREATE` triggers `RefreshAiStatusAsync()` on `m_serviceThread` and posts `WM_APP_AI_STATUS`, keeping window startup instantaneous even when localhost AI ports are offline. |

---

## 7. Memory, VRAM & Reliability Governance

- **RAM Bound (< 512 MB for 1 GB+ PDFs):** Only one full-resolution page image is processed at a time; preview bitmaps are downscaled to ≤1200 px (~2.5 MB RAM), and per-page JPEGs are stored on disk under `cache/sess_<PID>/pdf_<hash>_dpi<D>/` and cleaned up on session exit.
- **8 GB GPU VRAM Exclusivity:** `OcrModelManager` tracks the active VRAM owner (`m_activeVramEngine`), enforces a `4096`-token context limit with `reasoning_effort: "none"` / `think: false`, and unloads the competing local runtime before loading into LM Studio or Ollama.
- **WinHTTP Reuse & Loopback Fast Path:** Persistent `WINHTTP_ACCESS_TYPE_NO_PROXY` sessions avoid Windows WPAD proxy auto-detection stalls on `127.0.0.1`.
- **Security & Hygiene:**
  - `cmd_unpack_docx` validates every ZIP archive member path against directory traversal (**Zip-Slip**).
  - `DocxBuilder` strips XML 1.0 illegal control characters and lone UTF-16 surrogates before serialization.
  - `cmd_docx_to_pdf` suppresses Microsoft Word UI alerts (`DisplayAlerts = 0`) and guarantees `doc.Close()` + `word.Quit()` inside `try/finally`.
  - OpenCV file I/O uses `np.fromfile` + `cv2.imdecode` / `cv2.imencode` so Unicode (Devanagari / non-ASCII) file paths work reliably on Windows.
