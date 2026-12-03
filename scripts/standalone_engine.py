#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Standalone Engine for PdfOcrWordStudio
Provides:
1. Streaming PDF Inspection & Page Extraction via PyMuPDF (supports 1GB+ PDFs, memory-bounded at 200 DPI)
2. Harmonious Multi-Model AI OCR for Devanagari (Hindi, Marathi), Gurmukhi (Punjabi), Gujarati, Bangla, Tamil, Telugu, Kannada & English
   - Priority 1: Ollama Vision AI (Local gemma4:12b / qwen2.5vl / minicpm-v)
   - Priority 2: LM Studio Vision AI (Local gemma-4-12b-indian-legal / google/gemma-4-e4b)
   - Priority 3: Standalone Deep Learning (EasyOCR Devanagari + CRAFT bounding boxes)
3. Standalone & AI Legal Translation to English
4. Format-accurate OpenXML (.docx) packaging and unpacking
5. High-fidelity DOCX to PDF export
"""

# Import standard system library for CLI arguments and exit codes
import sys

# Import operating system interface for file paths and directory operations
import os

# Import command-line argument parsing library
import argparse

# Import JSON library for structured IPC communication with C++ parent process
import json

# Import Base64 library for image payload encoding
import base64

# Import regular expressions library for string pattern matching and replacements
import re

# Import standard HTTP request library for contacting local AI endpoints
import urllib.request

# Import Unicode character database for NFC normalization of Indic Devanagari text
import unicodedata

# Check if standard output stream supports reconfiguration
if hasattr(sys.stdout, 'reconfigure'):
    # Force UTF-8 character encoding with replacement of invalid bytes and immediate line buffering
    sys.stdout.reconfigure(encoding='utf-8', errors='replace', line_buffering=True)

# Check if standard error stream supports reconfiguration
if hasattr(sys.stderr, 'reconfigure'):
    # Force UTF-8 character encoding with replacement and line buffering on stderr
    sys.stderr.reconfigure(encoding='utf-8', errors='replace', line_buffering=True)

# Resolves the absolute directory path of the root project
def get_project_dir():
    # Retrieve directory containing current script
    script_dir = os.path.dirname(os.path.abspath(__file__))
    # Return parent directory representing project root
    return os.path.dirname(script_dir)

# Resolves and creates the persistent local AI models storage directory
def get_models_dir():
    # Construct path to 'models' folder within project root
    models_dir = os.path.join(get_project_dir(), "models")
    # Ensure directory exists on disk
    os.makedirs(models_dir, exist_ok=True)
    # Return absolute models directory path
    return models_dir

# Command handler: inspects a PDF file's page count and size without loading entire document into RAM
def cmd_inspect(args):
    # Retrieve PDF file path from command line arguments
    pdf_path = args.pdf
    # Verify that specified file exists on disk
    if not os.path.isfile(pdf_path):
        # Print error JSON to stdout
        print(json.dumps({"error": f"File not found: {pdf_path}"}))
        # Exit with error code 1
        sys.exit(1)

    # Query file size in bytes
    file_size = os.path.getsize(pdf_path)
    # Initialize page counter to zero
    page_count = 0

    # Attempt PDF inspection using PyMuPDF (fitz)
    try:
        # Import PyMuPDF library
        import pymupdf
        # Open PDF document in streaming mode
        doc = pymupdf.open(pdf_path)
        # Ensure document handle is always closed cleanly
        try:
            # Query total page count
            page_count = len(doc)
        finally:
            # Close PDF document immediately to release file handle
            doc.close()
    # Handle PyMuPDF exceptions
    except Exception as e1:
        # Fallback: Attempt inspection using pypdf
        try:
            # Import pypdf library
            import pypdf
            # Create PDF reader instance
            reader = pypdf.PdfReader(pdf_path)
            # Query page count from reader
            page_count = len(reader.pages)
        # Handle secondary exception
        except Exception as e2:
            # Log error details to stderr
            print(f"Error inspecting PDF: {e1} / {e2}", file=sys.stderr)
            # Output structured error JSON
            print(json.dumps({"error": f"Unable to open PDF: {e1}"}))
            # Exit with non-zero error code instead of silently faking 1 page
            sys.exit(1)

    # Validate that at least one page exists
    if page_count <= 0:
        # Output error JSON for empty document
        print(json.dumps({"error": "PDF contains 0 pages"}))
        # Exit with error code 1
        sys.exit(1)

    # Construct inspection results dictionary
    result = {
        # Total page count
        "totalPages": page_count,
        # Total file size in bytes
        "fileSizeBytes": file_size,
        # Total file size in megabytes
        "fileSizeMb": round(file_size / (1024 * 1024), 2)
    }
    # Output structured inspection JSON prefixed with INSPECT_JSON identifier for C++ parsing
    print("INSPECT_JSON:" + json.dumps(result))

# Command handler: extracts a single rendered page image at configurable DPI with scan contrast enhancement
def cmd_extract_page(args):
    # Retrieve PDF file path from arguments
    pdf_path = args.pdf
    # Retrieve 1-based page number from arguments
    page_num = int(args.page)
    # Retrieve target output image path from arguments
    out_path = args.out
    # Retrieve requested rasterization DPI (clamped between 150 and 350 DPI for bounded RAM)
    target_dpi = max(150, min(350, int(getattr(args, "dpi", 250) or 250)))
    # Sidecar metadata path paired with out_path
    meta_path = out_path + ".meta.json"

    # Ensure parent directory of output image exists
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)

    # Attempt primary high-fidelity extraction using hybrid_pipeline (adaptive DPI, illumination normalisation, deskew)
    try:
        # Import hybrid pipeline module containing illumination normalization and deskew
        import hybrid_pipeline
        # Prepare enhanced page image and extraction metadata
        pil_img, meta = hybrid_pipeline.prepare_page_image(pdf_path, page_num, target_dpi)
        # Verify that an image object was returned
        if pil_img is not None:
            # Resolve actual rendering DPI for JPEG DPI metadata embedding
            eff_dpi = int(meta.get("dpi", target_dpi) or target_dpi)
            # Save enhanced RGB image with embedded DPI metadata
            pil_img.convert("RGB").save(out_path, "JPEG", quality=92, optimize=True, dpi=(eff_dpi, eff_dpi))
            # Write extraction metadata to sidecar JSON file
            with open(meta_path, "w", encoding="utf-8") as mf:
                # Dump JSON metadata with indentation
                json.dump(meta, mf, indent=2)
            # Check if output file was created and is non-empty
            if os.path.exists(out_path) and os.path.getsize(out_path) > 0:
                # Log success message using exact keys written by hybrid_pipeline ('skew', 'isScan')
                print(f"SUCCESS: Page {page_num} extracted via hybrid pipeline at {eff_dpi} DPI (skew={meta.get('skew', 0.0)} deg, scan={meta.get('isScan', False)}) ({os.path.getsize(out_path)} bytes)")
                # Exit with success code 0
                sys.exit(0)
    # Catch any hybrid pipeline exceptions and fall back to standard extraction
    except Exception as eh:
        # Log diagnostic warning to stderr
        print(f"Hybrid extract notice: {eh}, falling back to standard extraction", file=sys.stderr)

    # Remove any stale sidecar metadata before falling back so analyze_page never reads outdated meta
    if os.path.exists(meta_path):
        # Attempt cleanup of stale sidecar
        try:
            # Remove stale meta.json
            os.remove(meta_path)
        # Ignore removal errors
        except Exception:
            pass

    # Attempt fallback page extraction using PyMuPDF + Pillow
    try:
        # Import PyMuPDF library
        import pymupdf
        # Open PDF document
        doc = pymupdf.open(pdf_path)
        # Guarantee document closure on any error path
        try:
            # Validate that requested page is within 1..N page range
            if page_num < 1 or page_num > len(doc):
                # Print bounds error to stderr
                print(f"Error: Page {page_num} out of bounds (1..{len(doc)})", file=sys.stderr)
                # Exit with error code 1
                sys.exit(1)
            # Access 0-based page index
            page = doc[page_num - 1]
            # Calculate zoom scaling factor from requested DPI (target_dpi / 72 PDF points)
            zoom = float(target_dpi) / 72.0
            # Render page to RGB pixmap without alpha channel
            pix = page.get_pixmap(matrix=pymupdf.Matrix(zoom, zoom), alpha=False)
        finally:
            # Close PDF document handle immediately after rasterizing page
            doc.close()

        # Attempt Pillow contrast normalization while keeping pix valid until save succeeds
        try:
            # Import PIL Image, ImageOps, and ImageFilter modules
            from PIL import Image, ImageOps, ImageFilter
            # Construct PIL RGB image directly from PyMuPDF pixmap sample buffer
            pil_img = Image.frombytes("RGB", (pix.width, pix.height), pix.samples)
            # Normalize histogram contrast gently (0.4% cutoff) to darken faded ink and whiten paper background
            pil_img = ImageOps.autocontrast(pil_img, cutoff=0.4)
            # Apply subtle unsharp mask to sharpen small Devanagari matras, conjuncts, and typewriter strokes
            pil_img = pil_img.filter(ImageFilter.UnsharpMask(radius=1.0, percent=115, threshold=3))
            # Save enhanced high-clarity JPEG at 92% quality with embedded DPI
            pil_img.save(out_path, "JPEG", quality=92, optimize=True, dpi=(target_dpi, target_dpi))
            # Explicitly release PIL image buffer
            del pil_img
        # Safe fallback: pix is still bound here (fixes UnboundLocalError!)
        except Exception:
            # Save rendered PyMuPDF pixmap directly to output file path
            pix.save(out_path)
        finally:
            # Explicitly release unmanaged PyMuPDF pixmap buffer
            del pix

        # Check if output file was created and is non-empty
        if os.path.exists(out_path) and os.path.getsize(out_path) > 0:
            # Print success notification with byte size and active DPI
            print(f"SUCCESS: Page {page_num} extracted at {target_dpi} DPI ({os.path.getsize(out_path)} bytes)")
            # Exit with success code 0
            sys.exit(0)
    # Catch any PyMuPDF extraction errors
    except Exception as e:
        # Log fatal extraction error to stderr (do NOT silently write a blank page with exit code 0!)
        print(f"Error: Extract page {page_num} failed: {e}", file=sys.stderr)
        # Exit with non-zero error code so C++ handles page failure honestly
        sys.exit(1)

    # Exit with error code 1 if output file was not produced
    print(f"Error: Page {page_num} output file missing or empty", file=sys.stderr)
    # Exit with failure status
    sys.exit(1)

# Command handler: runs Stage-1 layout analysis (native text, Tesseract words/confidences, tables, bands)
def cmd_analyze_page(args):
    # Retrieve PDF path from arguments
    pdf_path = getattr(args, "pdf", None) or ""
    # Retrieve 1-based page number from arguments
    page_num = int(getattr(args, "page", 1) or 1)
    # Retrieve page image path from arguments
    image_path = args.image
    # Retrieve target language code
    lang = getattr(args, "lang", "auto") or "auto"
    # Retrieve destination output directory for analysis artifacts
    outdir = args.outdir
    # Retrieve optional custom tessdata directory path
    tessdata = getattr(args, "tessdata", None) or None
    # Retrieve optional custom tesseract executable path
    tesseract_exe = getattr(args, "tesseract", None) or None
    # Ensure destination output directory exists on disk
    os.makedirs(outdir, exist_ok=True)
    # Attempt stage-1 layout analysis via hybrid_pipeline module
    try:
        # Import hybrid pipeline module
        import hybrid_pipeline
        # Execute comprehensive stage-1 page analysis
        summary = hybrid_pipeline.analyze_page(
            pdf_path=pdf_path if (pdf_path and os.path.isfile(pdf_path)) else None,
            page_num=page_num,
            image_path=image_path,
            lang=lang,
            outdir=outdir,
            tessdata_arg=tessdata,
            tesseract_arg=tesseract_exe,
        )
        # Emit structured summary JSON prefixed with ANALYZE_JSON for C++ IPC parsing
        print("ANALYZE_JSON:" + json.dumps(summary))
        # Exit with success code 0
        sys.exit(0)
    # Catch any stage-1 analysis errors
    except Exception as e:
        # Print error details to stderr
        print(f"Error in analyze-page: {e}", file=sys.stderr)
        # Emit error JSON
        print(json.dumps({"error": str(e)}))
        # Exit with error code 1
        sys.exit(1)

# Command handler: crops high-resolution sub-regions for numeric and legal citation self-verification
def cmd_crop_boxes(args):
    # Retrieve image path from arguments
    image_path = args.image
    # Retrieve bounding boxes argument (file path or inline JSON string)
    boxes_arg = args.boxes
    # Retrieve output directory for cropped image slices
    outdir = args.outdir
    # Ensure output directory exists on disk
    os.makedirs(outdir, exist_ok=True)
    # Initialize empty boxes container
    boxes = []
    # Check safely if boxes argument is a file path (avoid Windows OSError on long inline JSON strings)
    is_file_path = False
    # Check path existence only if argument does not start with '[' and is within path length bounds
    if boxes_arg and not boxes_arg.lstrip().startswith("[") and len(boxes_arg) < 260:
        # Test file existence safely
        try:
            # Verify file exists on disk
            is_file_path = os.path.isfile(boxes_arg)
        # Ignore invalid path syntax errors
        except OSError:
            # Treat as inline JSON
            is_file_path = False
    # Load boxes from JSON file or parse inline JSON string safely
    try:
        # Load from disk when file path verified
        if is_file_path:
            # Open boxes JSON file
            with open(boxes_arg, "r", encoding="utf-8") as bf:
                # Parse JSON list of boxes
                boxes = json.load(bf)
        # Otherwise parse inline JSON string
        else:
            # Parse JSON string
            boxes = json.loads(boxes_arg)
    # Catch any file read or JSON parse errors
    except Exception as pe:
        # Log parse failure to stderr
        print(f"Invalid boxes JSON input: {pe}", file=sys.stderr)
        # Exit with error code 1
        sys.exit(1)
    # Attempt cropping sub-regions via hybrid_pipeline module
    try:
        # Import hybrid pipeline module
        import hybrid_pipeline
        # Execute crop_boxes generating zoomed image crops
        crops = hybrid_pipeline.crop_boxes(image_path, boxes, outdir)
        # Emit structured crops JSON prefixed with CROP_JSON for C++ consumption
        print("CROP_JSON:" + json.dumps(crops))
        # Exit with success code 0
        sys.exit(0)
    # Catch any cropping errors
    except Exception as ce:
        # Log error to stderr
        print(f"Error cropping boxes: {ce}", file=sys.stderr)
        # Exit with error code 1
        sys.exit(1)

# Scales and converts an image to a Base64-encoded RGB JPEG string within maximum dimension constraints
def prepare_base64_image(image_path, max_dim=1600):
    # Attempt image downscaling and RGB JPEG normalization via PIL
    try:
        # Import PIL Image module
        from PIL import Image
        # Import BytesIO memory buffer
        import io
        # Open source image file
        with Image.open(image_path) as im:
            # Always normalize to RGB so RGBA/P PNG inputs never fail JPEG serialization
            im_rgb = im.convert("RGB")
            # Check if largest dimension exceeds threshold
            if max(im_rgb.size) > max_dim:
                # Calculate proportional scaling ratio
                scale = float(max_dim) / float(max(im_rgb.size))
                # Calculate scaled width and height clamped to >= 1
                new_size = (max(1, int(im_rgb.width * scale)), max(1, int(im_rgb.height * scale)))
                # Resize image using high-quality Lanczos resampling
                im_rgb = im_rgb.resize(new_size, Image.Resampling.LANCZOS)
            # Create in-memory byte buffer
            buf = io.BytesIO()
            # Save RGB image as JPEG at 92% quality to preserve fine Devanagari diacritics
            im_rgb.save(buf, format="JPEG", quality=92)
            # Return Base64 encoded string from buffer bytes
            return base64.b64encode(buf.getvalue()).decode("utf-8")
    # Handle image resizing errors
    except Exception as e:
        # Log resize bypass notification
        print(f"INFO: Image resize bypass: {e}", file=sys.stderr)
    # Fallback: Read raw image file directly
    with open(image_path, "rb") as f:
        # Encode raw bytes to Base64 string
        return base64.b64encode(f.read()).decode("utf-8")

# Attempts OCR transcription via local Ollama Multimodal Vision API
def try_ollama_ocr(image_path, lang):
    # Wrap in exception handler
    try:
        # Create HTTP request to probe Ollama models list
        req_tags = urllib.request.Request("http://127.0.0.1:11434/api/tags", headers={"Content-Type": "application/json"})
        # Open HTTP connection with 2 second timeout
        with urllib.request.urlopen(req_tags, timeout=2) as resp:
            # Parse response JSON
            data = json.loads(resp.read().decode("utf-8"))
            # Extract list of installed model names
            models = [m.get("name", "") for m in data.get("models", [])]

        # Return None if no models are installed in Ollama
        if not models:
            # Abort Ollama attempt
            return None

        # Variable receiving selected vision-capable model
        chosen_model = None
        # Iterate through preferred vision models (skip text-only/embedding models)
        for cand in ["gemma4", "qwen2.5vl", "minicpm-v", "llava", "llama3.2-vision", "qwen3-vl"]:
            # Check installed models
            for m in models:
                # Check candidate substring match case-insensitively
                if cand in m.lower() and "embed" not in m.lower():
                    # Select candidate vision model
                    chosen_model = m
                    # Break inner loop
                    break
            # If vision model found, break outer loop
            if chosen_model:
                # Break loop
                break
        # Abort if no vision-capable model is installed in Ollama
        if not chosen_model:
            # Do not send images to a text-only model
            return None

        # Prepare Base64 JPEG string scaled to max 1600px
        b64_img = prepare_base64_image(image_path, max_dim=1600)

        # Map ISO language code to human-readable script guidance
        lang_labels = {
            # English script label
            "en": "English (Latin script)",
            # Hindi script label
            "hi": "Hindi (Devanagari script) and English",
            # Marathi script label
            "mr": "Marathi (Devanagari script) and English",
            # Punjabi script label
            "pa": "Punjabi (Gurmukhi script) and English",
            # Gujarati script label
            "gu": "Gujarati and English",
            # Bangla script label
            "bn": "Bangla (Bengali script) and English",
            # Tamil script label
            "ta": "Tamil and English",
            # Telugu script label
            "te": "Telugu and English",
            # Kannada script label
            "kn": "Kannada and English",
        }
        # Resolve target script description respecting the requested lang parameter
        script_desc = lang_labels.get(lang, "the original Indic/English script(s) on the page")

        # System prompt instructing accurate script-specific Markdown transcription
        prompt = (
            f"You are an expert OCR engine for {script_desc} documents. "
            "Transcribe all text from this page image with 100% fidelity in its original language. "
            "1. Accurately preserve all native characters, vowel diacritics (matras), halants, and conjuncts. "
            "2. Preserve document visual hierarchy using Markdown (# for main title, ## for subheadings). "
            "3. Format all tables accurately using Markdown table syntax (| Col 1 | Col 2 |). "
            "4. Do NOT translate or summarize. Output only the transcribed Markdown."
        )

        # Construct Ollama API request payload
        payload = {
            # Selected model identifier
            "model": chosen_model,
            # Transcription prompt
            "prompt": prompt,
            # Base64 image payload
            "images": [b64_img],
            # Disable streaming response
            "stream": False,
            # Generation options with low temperature and gentle repeat penalty for deterministic transcription
            "options": {"temperature": 0.1, "repeat_penalty": 1.04, "num_ctx": 4096, "num_predict": 2048}
        }
        # Disable hidden thinking overhead on Gemma-4 / Qwen-3 models
        if "gemma4" in chosen_model.lower() or "qwen3" in chosen_model.lower():
            # Disable Chain-of-Thought thinking tokens
            payload["think"] = False

        # Create HTTP POST request to Ollama generate endpoint
        req = urllib.request.Request(
            "http://127.0.0.1:11434/api/generate",
            data=json.dumps(payload).encode("utf-8"),
            headers={"Content-Type": "application/json"}
        )

        # Send request with 120-second inference timeout
        with urllib.request.urlopen(req, timeout=120) as resp:
            # Parse response JSON
            res_data = json.loads(resp.read().decode("utf-8"))
            # Extract generated transcription response text safely even when response is None
            content = (res_data.get("response") or "").strip()
            # Strip enclosing markdown code fences when present
            content = strip_outer_markdown_fence(content)
            # If transcription is non-empty
            if content:
                # Log success to stderr
                print(f"INFO: Transcribed via Ollama model '{chosen_model}'", file=sys.stderr)
                # Return NFC normalized Unicode text
                return unicodedata.normalize('NFC', content)
    # Catch any connection or inference exceptions
    except Exception as e:
        # Log bypass notification
        print(f"INFO: Ollama OCR bypass: {e}", file=sys.stderr)
    # Return None indicating Ollama was unable to complete OCR
    return None

# Strips outer ```markdown ... ``` wrapper fences without discarding inner text
def strip_outer_markdown_fence(text):
    # Return empty string if input is empty
    if not text:
        # Return empty string
        return ""
    # Trim surrounding whitespace
    s = text.strip()
    # Strip leading fence line when response starts with ```
    if s.startswith("```"):
        # Find first newline after opening fence tag
        nl = s.find("\n")
        # Slice past opening fence header when newline exists
        if nl != -1:
            # Remove opening fence line
            s = s[nl + 1:]
        # Strip matching trailing ``` fence if present at end
        if s.rstrip().endswith("```"):
            # Remove closing fence marker
            s = s.rstrip()[:-3]
    # Return cleaned string
    return s.strip()

# Attempts OCR transcription via local LM Studio OpenAI-compatible Vision API
def try_lmstudio_ocr(image_path, lang):
    # Wrap in exception handler
    try:
        # Create HTTP request to check LM Studio models endpoint
        req_models = urllib.request.Request("http://127.0.0.1:1234/v1/models", headers={"Content-Type": "application/json"})
        # Open HTTP connection with 2-second timeout
        with urllib.request.urlopen(req_models, timeout=2) as resp:
            # Parse models JSON response
            data = json.loads(resp.read().decode("utf-8"))
            # Extract non-embedding model ID list
            models = [m.get("id", "") for m in data.get("data", []) if "embed" not in m.get("id", "").lower()]

        # Return None if no models are loaded
        if not models:
            # Abort LM Studio attempt
            return None

        # Choose preferred vision model by priority order (breaking on first match)
        chosen_model = None
        # Priority vision keywords
        for kw in ("gemma-4-12b", "gemma-4-e4b", "gemma-3", "qwen2.5-vl", "qwen3-vl", "minicpm-v", "gemma"):
            # Scan available models
            for m in models:
                # Match keyword case-insensitively
                if kw in m.lower():
                    # Select matched model
                    chosen_model = m
                    # Break inner loop
                    break
            # Stop searching once highest-priority model found
            if chosen_model:
                # Break outer loop
                break
        # Fallback to first non-embedding model
        if not chosen_model:
            # Assign first available model
            chosen_model = models[0]

        # Prepare Base64 JPEG string scaled to max 1344px to preserve fine Indic diacritics
        b64_img = prepare_base64_image(image_path, max_dim=1344)

        # Language-aware structured transcription prompt
        prompt = (
            f"Transcribe every character of this document page image ({lang} / English) into format-accurate Markdown. "
            "1. Preserve exact characters, vowel diacritics (matras), halants, conjuncts, numerals, dates, and case numbers. "
            "2. Use # and ## for centered titles/headings, **bold** for emphasized labels, and Markdown pipe tables (| Col 1 | Col 2 |) preserving empty cells (| |). "
            "3. Keep numbered clauses, stamps, seals, and right-aligned signatures (Sd/- / ह०/-) intact. "
            "4. Do NOT translate, summarize, or invent text. Enclose output in ```markdown ... ```."
        )

        # Construct OpenAI-compatible multimodal chat completions payload
        payload = {
            # Selected model ID
            "model": chosen_model,
            # Messages list
            "messages": [
                {
                    # User role
                    "role": "user",
                    # Multimodal content array
                    "content": [
                        # Text prompt
                        {"type": "text", "text": prompt},
                        # Base64 image URL data URI
                        {"type": "image_url", "image_url": {"url": f"data:image/jpeg;base64,{b64_img}"}}
                    ]
                }
            ],
            # Low temperature for deterministic transcription
            "temperature": 0.1,
            # Gentle repeat penalty to preserve repeated dates/cells
            "repeat_penalty": 1.04,
            # Disable hidden CoT reasoning tokens so Gemma-4 returns direct transcription
            "reasoning_effort": "none",
            # Maximum token limit fitting safely in 4k context
            "max_tokens": 2048
        }

        # Create HTTP POST request to /v1/chat/completions
        req = urllib.request.Request(
            "http://127.0.0.1:1234/v1/chat/completions",
            data=json.dumps(payload).encode("utf-8"),
            headers={"Content-Type": "application/json"}
        )

        # Send request with 120-second inference timeout
        with urllib.request.urlopen(req, timeout=120) as resp:
            # Parse response JSON
            res_data = json.loads(resp.read().decode("utf-8"))
            # Extract choice message dictionary
            msg = res_data["choices"][0]["message"]
            # Extract content string safely even when server returns "content": null (never leak CoT reasoning!)
            content = strip_outer_markdown_fence((msg.get("content") or "").strip())
            # If transcribed content is non-empty
            if content:
                # Log success to stderr
                print(f"INFO: Transcribed via LM Studio model '{chosen_model}'", file=sys.stderr)
                # Return NFC normalized Unicode text
                return unicodedata.normalize('NFC', content)
    # Catch any connection or inference exceptions
    except Exception as e:
        # Log bypass notification
        print(f"INFO: LM Studio OCR bypass: {e}", file=sys.stderr)
    # Return None indicating LM Studio was unavailable
    return None

# Runs offline EasyOCR on an image using an optional cached reader instance; returns (text, line_count)
def run_easyocr_offline(image_path, lang, reader_cache=None):
    # Supported EasyOCR language codes per target script (do NOT map Gurmukhi/Gujarati to Hindi!)
    lang_map = {
        # Hindi language mapping
        "hi": ["hi", "en"],
        # Marathi language mapping
        "mr": ["mr", "en"],
        # Bangla language mapping
        "bn": ["bn", "en"],
        # Telugu language mapping
        "te": ["te", "en"],
        # Kannada language mapping
        "kn": ["kn", "en"],
        # Tamil language mapping
        "ta": ["ta", "en"],
        # English language mapping
        "en": ["en"],
        # Punjabi (Gurmukhi) cannot be read by Hindi Devanagari EasyOCR; fall back to English or Tesseract
        "pa": ["en"],
        # Gujarati is not supported by Hindi Devanagari EasyOCR; fall back to English or Tesseract
        "gu": ["en"],
    }
    # Retrieve target languages list from mapping
    target_langs = lang_map.get(lang, ["hi", "en"])
    # Cache key tuple for persistent worker reuse
    cache_key = tuple(target_langs)
    # Construct EasyOCR model storage directory path
    models_dir = os.path.join(get_models_dir(), "easyocr")
    # Ensure EasyOCR models directory exists
    os.makedirs(models_dir, exist_ok=True)
    # Reuse cached reader when available in persistent worker mode
    reader = reader_cache.get(cache_key) if isinstance(reader_cache, dict) else None
    # Initialize EasyOCR reader lazily on first use
    if reader is None:
        # Import EasyOCR package
        import easyocr
        # Detect CUDA GPU availability cleanly
        use_gpu = False
        # Check PyTorch CUDA availability safely
        try:
            # Import torch
            import torch
            # Enable GPU when CUDA device is present
            use_gpu = bool(torch.cuda.is_available())
        # Fall back to CPU if torch check fails
        except Exception:
            # Keep CPU execution
            use_gpu = False
        # Create EasyOCR reader instance
        reader = easyocr.Reader(
            target_langs,
            model_storage_directory=models_dir,
            download_enabled=True,
            verbose=False,
            gpu=use_gpu,
        )
        # Store initialized reader in cache if provided
        if isinstance(reader_cache, dict):
            # Cache reader by language tuple
            reader_cache[cache_key] = reader
    # Perform text detection and recognition with detailed bounding boxes
    results = reader.readtext(image_path, detail=1)
    # Return empty when no detections found
    if not results:
        # No text detected
        return "", 0
    # Compute median box height to derive a DPI-independent line grouping threshold
    heights = [max(1.0, abs(item[0][2][1] - item[0][0][1])) for item in results if item[2] >= 0.15]
    # Sort heights for median lookup
    heights.sort()
    # Median line height in pixels (default 28 px)
    med_h = heights[len(heights) // 2] if heights else 28.0
    # Group words whose vertical centers are within 55% of median box height
    y_threshold = max(12.0, med_h * 0.55)
    # Sort detections top-to-bottom then left-to-right
    sorted_items = sorted(results, key=lambda it: ((it[0][0][1] + it[0][2][1]) / 2.0, it[0][0][0]))
    # Formatted lines accumulator
    lines = []
    # Current line token accumulator storing (x0, x1, text)
    current_line = []
    # Running vertical baseline
    last_y = None
    # Group tokens into horizontal reading lines
    for box, text, conf in sorted_items:
        # Skip low-confidence noise
        if conf < 0.15 or not text.strip():
            continue
        # Calculate vertical center and horizontal bounds
        y_mid = (box[0][1] + box[2][1]) / 2.0
        x0 = min(pt[0] for pt in box)
        x1 = max(pt[0] for pt in box)
        # Check whether token belongs to active baseline
        if last_y is None or abs(y_mid - last_y) <= y_threshold:
            # Append token to current line
            current_line.append((x0, x1, text.strip()))
            # Update running baseline
            last_y = y_mid if last_y is None else (last_y * 0.7 + y_mid * 0.3)
        else:
            # Sort tokens left to right
            current_line.sort(key=lambda t: t[0])
            # Join line tokens with clean single spacing (never hallucinate pipe tables from wide sentences!)
            lines.append(" ".join(t[2] for t in current_line))
            # Start new line
            current_line = [(x0, x1, text.strip())]
            # Reset baseline
            last_y = y_mid
    # Flush final line
    if current_line:
        # Sort tokens left to right
        current_line.sort(key=lambda t: t[0])
        # Append final line
        lines.append(" ".join(t[2] for t in current_line))
    # Return NFC-normalized text and line count
    return unicodedata.normalize('NFC', "\n".join(lines)), len(lines)

# Command handler: performs multi-tiered OCR on an image with fallback to offline EasyOCR
def cmd_ocr(args):
    # Input page image path
    image_path = args.image
    # Target script language code
    lang = args.lang
    # Output text file path
    out_path = args.out
    # Flag to bypass Ollama/LM Studio HTTP retries when invoked as offline fallback from C++
    offline_only = bool(getattr(args, "offline_only", False))

    # Verify input image file exists
    if not os.path.isfile(image_path):
        # Log error to stderr
        print(f"Error: Image not found: {image_path}", file=sys.stderr)
        # Exit with error code 1
        sys.exit(1)

    # Ensure parent directory of output file exists
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)

    # Skip remote/local Vision HTTP retries when --offline-only is set (prevents 240s wasted fallback retries!)
    if not offline_only:
        # 1. First priority: Check Ollama Vision AI
        ollama_res = try_ollama_ocr(image_path, lang)
        # If Ollama succeeded
        if ollama_res:
            # Write transcribed Markdown to output file
            with open(out_path, "w", encoding="utf-8") as f:
                # Write text
                f.write(ollama_res)
            # Log success notification
            print("SUCCESS: OCR completed via Ollama Vision AI")
            # Exit with success code 0
            sys.exit(0)

        # 2. Second priority: Check LM Studio Vision AI
        lms_res = try_lmstudio_ocr(image_path, lang)
        # If LM Studio succeeded
        if lms_res:
            # Write transcribed Markdown to output file
            with open(out_path, "w", encoding="utf-8") as f:
                # Write text
                f.write(lms_res)
            # Log success notification
            print("SUCCESS: OCR completed via LM Studio Vision AI")
            # Exit with success code 0
            sys.exit(0)

    # 3. Third priority: Standalone EasyOCR Deep Learning Model
    try:
        # Run offline EasyOCR helper
        final_text, line_count = run_easyocr_offline(image_path, lang)
        # Check if non-empty text was extracted
        if final_text.strip():
            # Write transcribed text to output file
            with open(out_path, "w", encoding="utf-8") as f:
                # Write text content
                f.write(final_text)
            # Print success notification
            print(f"SUCCESS: OCR completed via Standalone EasyOCR Model ({line_count} lines)")
            # Exit with success code 0
            sys.exit(0)
    # Handle EasyOCR processing exceptions
    except Exception as e:
        # Log warning to stderr
        print(f"Warning: Standalone EasyOCR fallback encountered: {e}", file=sys.stderr)

    # Report real failure with exit code 1 instead of masking failure with dummy placeholder text
    print(f"Error: Offline OCR produced no text for {os.path.basename(image_path)}", file=sys.stderr)
    # Exit with error code 1
    sys.exit(1)

# Command handler: translates document text into formal Indian legal English
def cmd_translate(args):
    # Initialize text string
    text = ""
    # Check if input file was specified and exists
    if hasattr(args, 'file_in') and args.file_in and os.path.exists(args.file_in):
        # Open input file
        with open(args.file_in, "r", encoding="utf-8") as f:
            # Read text content
            text = f.read()
    # Check if raw text argument was provided
    elif hasattr(args, 'text') and args.text:
        # Assign text argument
        text = args.text
    # Output translated file path
    out_path = args.out
    # Guard against empty input text
    if not text or not text.strip():
        # Log empty input warning
        print("Error: No source text supplied for translation", file=sys.stderr)
        # Exit with error code 1
        sys.exit(1)

    # Ensure parent directory of output file exists
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)

    # Candidate AI translation endpoints in order of preference
    endpoints = [
        # 1. LM Studio Google Gemma-4-12b-qat
        ("http://127.0.0.1:1234/v1/chat/completions", "google/gemma-4-12b-qat"),
        # 2. LM Studio Google Gemma-4-e4b
        ("http://127.0.0.1:1234/v1/chat/completions", "google/gemma-4-e4b"),
        # 3. Ollama Gemma-4-12B
        ("http://127.0.0.1:11434/v1/chat/completions", "gemma4:12b"),
        # 4. Ollama MiniCPM-V
        ("http://127.0.0.1:11434/v1/chat/completions", "minicpm-v"),
    ]

    # Try each AI translation endpoint sequentially
    for url, model_name in endpoints:
        # Wrap endpoint attempt in exception handler
        try:
            # Construct legal translation payload with reasoning disabled to prevent CoT leakage
            payload = {
                # Model identifier
                "model": model_name,
                # Low temperature for deterministic legal translation
                "temperature": 0.1,
                # Disable hidden reasoning output
                "reasoning_effort": "none",
                # Maximum output tokens fitting safely inside 4k context
                "max_tokens": 2048,
                # Messages array
                "messages": [
                    {
                        # System instruction establishing Indian High Court legal persona
                        "role": "system",
                        "content": "You are a professional legal translator specializing in Indian High Court pleadings. Translate the provided text into formal, accurate legal English. Preserve paragraph numbers, headings, and table columns. Return ONLY the translated document text in Markdown format without commentary."
                    },
                    # User content containing source text
                    {"role": "user", "content": text}
                ]
            }
            # Create HTTP POST request
            req = urllib.request.Request(
                url,
                data=json.dumps(payload).encode("utf-8"),
                headers={"Content-Type": "application/json"}
            )
            # Post request with 60-second timeout
            with urllib.request.urlopen(req, timeout=60) as resp:
                # Parse response JSON
                data = json.loads(resp.read().decode("utf-8"))
                # Extract message choice
                choice = data["choices"][0]["message"]
                # Extract content ONLY (never leak internal reasoning_content into legal translations)
                content = strip_outer_markdown_fence((choice.get("content") or "").strip())
                # If translation content is non-empty
                if content:
                    # Write translated text to output file
                    with open(out_path, "w", encoding="utf-8") as f:
                        # Write NFC normalized text
                        f.write(unicodedata.normalize('NFC', content))
                    # Print success notification
                    print(f"SUCCESS: Translation completed via {model_name}")
                    # Exit with success code 0
                    sys.exit(0)
        # Log endpoint notice and continue to next endpoint if exception occurs
        except Exception as te:
            # Log failure reason to stderr
            print(f"INFO: Translation endpoint {model_name} skipped: {te}", file=sys.stderr)
            # Continue loop
            continue

    # Standalone Legal Glossary Heuristic Translation Fallback (sorted longest-first to avoid substring collisions)
    legal_glossary = {
        # Allahabad High Court heading
        "माननीय उच्च न्यायालय इलाहाबाद": "Hon'ble High Court of Judicature at Allahabad",
        # Additional Chief Standing Counsel
        "अपर मुख्य स्थायी अधिवक्ता": "Additional Chief Standing Counsel",
        # Miscellaneous Writ Petition No.
        "प्रकीर्ण याचिका संख्या": "Miscellaneous Writ Petition No.",
        # State of Uttar Pradesh
        "उत्तर प्रदेश सरकार": "State of Uttar Pradesh",
        # High Court
        "उच्च न्यायालय": "High Court",
        # Counter Affidavit
        "प्रतिशपथ पत्र": "Counter Affidavit",
        # Affidavit
        "शपथ पत्र": "Affidavit",
        # Defendant / Respondent (must come before वादी!)
        "प्रतिवादी": "Defendant / Respondent",
        # Allahabad
        "इलाहाबाद": "Allahabad",
        # Oath Commissioner
        "शपथायुक्त": "Oath Commissioner",
        # Deponent
        "शपथकर्ता": "Deponent",
        # Advocate / Counsel
        "अधिवक्ता": "Advocate / Counsel",
        # Verification
        "सत्यापन": "Verification",
        # Court
        "न्यायालय": "Court",
        # Petition
        "याचिका": "Petition",
        # Respondent / Opposite Party
        "विपक्षी": "Respondent / Opposite Party",
        # Dated
        "दिनांक": "Dated",
        # District
        "जिला": "District",
        # Place
        "स्थान": "Place",
        # Versus
        "बनाम": "Versus",
        # Petitioner
        "याची": "Petitioner",
        # Plaintiff
        "वादी": "Plaintiff",
        # Signed (Sd/-)
        "ह०": "Sd/-",
    }

    # Initialize translated text with source text
    translated_text = text
    # Substitute Hindi legal terminology longest-first so shorter words never corrupt longer compounds
    for hi_term in sorted(legal_glossary.keys(), key=len, reverse=True):
        # Replace occurrences cleanly
        translated_text = translated_text.replace(hi_term, legal_glossary[hi_term])

    # Write translated text to output file
    with open(out_path, "w", encoding="utf-8") as f:
        # Write NFC normalized text
        f.write(unicodedata.normalize('NFC', translated_text))
    # Print success notification
    print("SUCCESS: Standalone legal translation completed")
    # Exit with success code 0
    sys.exit(0)

# Command handler: packages a staged directory of OpenXML XML parts into a valid .docx ZIP archive
def cmd_pack_docx(args):
    # Staged directory containing document.xml and rels
    stage_dir = args.stage
    # Target output .docx file path
    out_docx = args.out
    # Validate that staging directory actually exists
    if not os.path.isdir(stage_dir):
        # Log missing staging directory error
        print(f"Error: Staging directory not found: {stage_dir}", file=sys.stderr)
        # Exit with error code 1
        sys.exit(1)
    # Import standard python zipfile library
    import zipfile
    # Ensure parent output directory exists
    os.makedirs(os.path.dirname(os.path.abspath(out_docx)), exist_ok=True)
    # Remove existing output file if present
    if os.path.exists(out_docx):
        # Attempt removal
        try: os.remove(out_docx)
        # Ignore removal errors
        except Exception: pass

    # Track number of entries added so empty archives fail cleanly
    files_packed = 0
    # Create standard PK-ZIP compressed archive with ZIP_DEFLATED compression
    with zipfile.ZipFile(out_docx, 'w', zipfile.ZIP_DEFLATED) as z:
        # Walk through all directories and files in stage folder
        for root, dirs, files in os.walk(stage_dir):
            # Iterate through files
            for file in files:
                # Absolute file path
                abs_path = os.path.join(root, file)
                # Compute relative path inside archive with forward slashes
                rel_path = os.path.relpath(abs_path, stage_dir).replace('\\', '/')
                # Write file entry into zip archive
                z.write(abs_path, rel_path)
                # Increment packed file counter
                files_packed += 1

    # Verify that output .docx file exists, is non-empty, and actually contains files
    if files_packed > 0 and os.path.exists(out_docx) and os.path.getsize(out_docx) > 0:
        # Print packaging success notification
        print(f"SUCCESS: Docx packaged successfully ({files_packed} entries, {os.path.getsize(out_docx)} bytes)")
        # Exit with success code 0
        sys.exit(0)
    # Handle packaging failure
    else:
        # Print error to stderr
        print("Error packaging docx (no files found in staging directory)", file=sys.stderr)
        # Exit with error code 1
        sys.exit(1)

# Command handler: extracts all parts of an existing .docx file into a target directory with Zip-Slip protection
def cmd_unpack_docx(args):
    # Input .docx file path
    in_docx = args.docx
    # Target extraction directory
    stage_dir = os.path.abspath(args.stage)
    # Import zipfile library
    import zipfile
    # Validate input archive exists
    if not os.path.isfile(in_docx):
        # Log missing file error
        print(f"Error: Input docx not found: {in_docx}", file=sys.stderr)
        # Exit with error code 1
        sys.exit(1)
    # Ensure staging directory exists
    os.makedirs(stage_dir, exist_ok=True)
    # Extract entries safely preventing Zip-Slip path traversal
    try:
        # Open docx as ZIP archive for reading
        with zipfile.ZipFile(in_docx, 'r') as z:
            # Validate every archive member path before extracting
            for member in z.infolist():
                # Compute resolved destination path
                dest = os.path.abspath(os.path.join(stage_dir, member.filename))
                # Reject entries escaping stage_dir
                if os.path.commonpath([stage_dir, dest]) != stage_dir:
                    # Raise security violation
                    raise ValueError(f"Unsafe archive entry path: {member.filename}")
            # Extract all validated files into stage directory
            z.extractall(stage_dir)
        # Print success notification
        print("SUCCESS: Docx unpacked successfully")
        # Exit with success code 0
        sys.exit(0)
    # Catch archive corruption or extraction errors
    except Exception as ue:
        # Print error to stderr
        print(f"Error unpacking docx: {ue}", file=sys.stderr)
        # Exit with error code 1
        sys.exit(1)

# Command handler: converts a Word document (.docx) to a format-accurate PDF via Word COM Automation
def cmd_docx_to_pdf(args):
    # Resolve absolute path to docx file
    docx_path = os.path.abspath(args.docx)
    # Resolve absolute path to pdf file
    pdf_path = os.path.abspath(args.pdf)
    # Ensure parent output directory exists
    os.makedirs(os.path.dirname(pdf_path), exist_ok=True)

    # 1. Primary: High-fidelity Word COM export via docx2pdf
    try:
        # Import docx2pdf conversion function
        from docx2pdf import convert
        # Convert document using installed Microsoft Word COM engine
        convert(docx_path, pdf_path)
        # Check if output PDF exists and is non-empty
        if os.path.exists(pdf_path) and os.path.getsize(pdf_path) > 0:
            # Print success notification
            print(f"SUCCESS: Exported PDF via Word engine: {pdf_path} ({os.path.getsize(pdf_path)} bytes)")
            # Exit with success code 0
            sys.exit(0)
    # Catch docx2pdf conversion errors
    except Exception as e:
        # Log warning to stderr
        print(f"docx2pdf conversion warning: {e}", file=sys.stderr)

    # 2. Secondary: Direct comtypes Word Application COM call with guaranteed cleanup (no zombie WINWORD.EXE!)
    word = None
    doc = None
    try:
        # Import comtypes client
        import comtypes.client
        # Create Word Application COM instance
        word = comtypes.client.CreateObject('Word.Application')
        # Run Word hidden in background
        word.Visible = False
        # Suppress modal popup dialogs (wdAlertsNone = 0) so Word never hangs headlessly
        word.DisplayAlerts = 0
        # Open source document read-only
        doc = word.Documents.Open(docx_path, ReadOnly=True)
        # Save as PDF format (wdFormatPDF = 17)
        doc.SaveAs(pdf_path, FileFormat=17)
        # Check if output PDF exists and is non-empty
        if os.path.exists(pdf_path) and os.path.getsize(pdf_path) > 0:
            # Print success notification
            print(f"SUCCESS: Exported PDF via comtypes: {pdf_path} ({os.path.getsize(pdf_path)} bytes)")
            # Close resources cleanly before exit
            try:
                doc.Close(SaveChanges=0)
            except Exception:
                pass
            try:
                word.Quit()
            except Exception:
                pass
            # Exit with success code 0
            sys.exit(0)
    # Catch COM automation errors
    except Exception as e2:
        # Log warning to stderr
        print(f"comtypes conversion warning: {e2}", file=sys.stderr)
    finally:
        # Always close Word document if opened
        if doc is not None:
            # Attempt safe close without prompting to save
            try:
                doc.Close(SaveChanges=0)
            except Exception:
                pass
        # Always terminate hidden WINWORD.EXE instance on error or exit
        if word is not None:
            # Attempt clean Word quit
            try:
                word.Quit()
            except Exception:
                pass

    # Print failure notification to stderr
    print(f"Error: Failed to export docx to pdf: {docx_path}", file=sys.stderr)
    # Exit with error code 1
    sys.exit(1)

# Persistent JSON-line worker subcommand keeping PyMuPDF, OpenCV, NumPy, and open PDF handle alive across pages
def cmd_serve(_args):
    # Pre-import core libraries once at worker startup to eliminate per-page cold start overhead
    import pymupdf
    # Import hybrid pipeline module once
    import hybrid_pipeline
    # Track single cached open PDF document (LRU size 1 for bounded RAM on 1GB+ files)
    cached_pdf_path = None
    # Open PyMuPDF document handle
    cached_doc = None
    # Cache EasyOCR reader instances by language tuple
    easyocr_cache = {}

    # Helper retrieving or opening the cached PyMuPDF document handle
    def get_doc(pdf_path):
        # Reference outer cache variables
        nonlocal cached_pdf_path, cached_doc
        # Reuse existing open handle when path matches
        if cached_doc is not None and cached_pdf_path == pdf_path:
            # Return already-open document handle
            return cached_doc
        # Close previously cached PDF before opening a new file
        if cached_doc is not None:
            # Safely close previous document
            try:
                cached_doc.close()
            except Exception:
                pass
            # Clear handle reference
            cached_doc = None
            cached_pdf_path = None
        # Open requested PDF document
        cached_doc = pymupdf.open(pdf_path)
        # Store active path
        cached_pdf_path = pdf_path
        # Return freshly opened handle
        return cached_doc

    # Signal worker readiness on stdout
    print(json.dumps({"ready": True}), flush=True)

    # Read one JSON request per line from stdin until EOF or quit command
    try:
        # Iterate lines from stdin
        for raw_line in sys.stdin:
            # Trim line whitespace
            line = raw_line.strip()
            # Skip blank keepalive lines
            if not line:
                continue
            # Handle request safely so a single bad page never kills the persistent worker
            try:
                # Decode JSON request object
                req = json.loads(line)
                # Extract command name
                op = req.get("cmd", "")
                # Handle shutdown request
                if op == "quit":
                    # Acknowledge shutdown
                    print(json.dumps({"ok": True, "cmd": "quit"}), flush=True)
                    # Break server loop
                    break
                # Handle inspect request
                elif op == "inspect":
                    # Retrieve PDF path
                    pdf_path = req["pdf"]
                    # Validate file exists
                    if not os.path.isfile(pdf_path):
                        # Return structured error
                        print(json.dumps({"ok": False, "error": f"File not found: {pdf_path}"}), flush=True)
                        continue
                    # Open/reuse PDF handle
                    doc = get_doc(pdf_path)
                    # Query file size and page count
                    fsize = os.path.getsize(pdf_path)
                    # Emit response JSON
                    print(json.dumps({"ok": True, "totalPages": len(doc), "fileSizeBytes": fsize, "fileSizeMb": round(fsize / (1024 * 1024), 2)}), flush=True)
                # Handle extract-page request
                elif op == "extract-page":
                    # Retrieve arguments
                    pdf_path = req["pdf"]
                    page_num = int(req["page"])
                    out_path = req["out"]
                    target_dpi = max(150, min(350, int(req.get("dpi", 250) or 250)))
                    # Ensure output folder exists
                    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
                    # Reuse cached PDF document handle
                    doc = get_doc(pdf_path)
                    # Render & normalize page image using cached handle
                    pil_img, meta = hybrid_pipeline.prepare_page_image(pdf_path, page_num, target_dpi, doc=doc)
                    # Resolve actual DPI for JPEG metadata
                    eff_dpi = int(meta.get("dpi", target_dpi) or target_dpi)
                    # Save RGB JPEG with embedded DPI
                    pil_img.convert("RGB").save(out_path, "JPEG", quality=92, optimize=True, dpi=(eff_dpi, eff_dpi))
                    # Write sidecar meta.json
                    with open(out_path + ".meta.json", "w", encoding="utf-8") as mf:
                        # Serialize metadata
                        json.dump(meta, mf, indent=2)
                    # Emit success response
                    print(json.dumps({"ok": True, "bytes": os.path.getsize(out_path), "meta": meta}), flush=True)
                # Handle analyze-page request
                elif op == "analyze-page":
                    # Retrieve arguments
                    pdf_path = req.get("pdf") or ""
                    page_num = int(req.get("page", 1) or 1)
                    image_path = req["image"]
                    lang = req.get("lang", "auto") or "auto"
                    outdir = req["outdir"]
                    tessdata = req.get("tessdata") or None
                    tesseract_exe = req.get("tesseract") or None
                    # Reuse cached PDF handle when valid path provided
                    doc = get_doc(pdf_path) if (pdf_path and os.path.isfile(pdf_path)) else None
                    # Execute Stage-1 layout and Tesseract analysis
                    summary = hybrid_pipeline.analyze_page(
                        pdf_path=pdf_path if doc is not None else None,
                        page_num=page_num,
                        image_path=image_path,
                        lang=lang,
                        outdir=outdir,
                        tessdata_arg=tessdata,
                        tesseract_arg=tesseract_exe,
                        doc=doc,
                    )
                    # Emit summary response
                    print(json.dumps({"ok": True, "summary": summary}), flush=True)
                # Handle crop-boxes request
                elif op == "crop-boxes":
                    # Retrieve arguments
                    image_path = req["image"]
                    boxes = req.get("boxes") or []
                    outdir = req["outdir"]
                    # Generate zoomed verification crops
                    crops = hybrid_pipeline.crop_boxes(image_path, boxes, outdir)
                    # Emit crop paths response
                    print(json.dumps({"ok": True, "crops": crops}), flush=True)
                # Handle offline EasyOCR request reusing cached model weights
                elif op == "ocr-offline":
                    # Retrieve arguments
                    image_path = req["image"]
                    lang = req.get("lang", "hi")
                    out_path = req["out"]
                    # Run EasyOCR with persistent model cache
                    txt, nlines = run_easyocr_offline(image_path, lang, reader_cache=easyocr_cache)
                    # Write output text when non-empty
                    if txt.strip():
                        # Ensure parent directory exists
                        os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
                        # Write UTF-8 text
                        with open(out_path, "w", encoding="utf-8") as of:
                            # Persist recognized text
                            of.write(txt)
                        # Emit success response
                        print(json.dumps({"ok": True, "lines": nlines}), flush=True)
                    else:
                        # Emit failure response
                        print(json.dumps({"ok": False, "error": "No text detected"}), flush=True)
                # Unknown command
                else:
                    # Return unknown command error
                    print(json.dumps({"ok": False, "error": f"Unknown command: {op}"}), flush=True)
            # Catch per-request exceptions cleanly without terminating worker
            except Exception as req_err:
                # Return structured error line
                print(json.dumps({"ok": False, "error": str(req_err)}), flush=True)
    finally:
        # Close cached PDF handle before process exits
        if cached_doc is not None:
            # Release PyMuPDF handle
            try:
                cached_doc.close()
            except Exception:
                pass

# Main entry point parsing command-line arguments and routing to subcommands
def main():
    # Create top-level argument parser
    parser = argparse.ArgumentParser(description="Standalone Engine for PdfOcrWordStudio")
    # Add subparsers collection
    subparsers = parser.add_subparsers(dest="command")

    # Subcommand: inspect
    p_insp = subparsers.add_parser("inspect")
    # Add --pdf argument
    p_insp.add_argument("--pdf", required=True)

    # Subcommand: extract-page
    p_ext = subparsers.add_parser("extract-page")
    # Add --pdf argument
    p_ext.add_argument("--pdf", required=True)
    # Add --page argument
    p_ext.add_argument("--page", required=True)
    # Add --dpi optional rasterization resolution argument (default 250 DPI)
    p_ext.add_argument("--dpi", type=int, default=250)
    # Add --out argument
    p_ext.add_argument("--out", required=True)

    # Subcommand: ocr
    p_ocr = subparsers.add_parser("ocr")
    # Add --image argument
    p_ocr.add_argument("--image", required=True)
    # Add --lang argument
    p_ocr.add_argument("--lang", default="hi")
    # Add --out argument
    p_ocr.add_argument("--out", required=True)
    # Add --offline-only flag to skip Ollama/LM Studio HTTP retries when invoked as offline fallback
    p_ocr.add_argument("--offline-only", action="store_true", default=False)

    # Subcommand: translate
    p_tr = subparsers.add_parser("translate")
    # Add --text argument
    p_tr.add_argument("--text", default="")
    # Add --file-in argument
    p_tr.add_argument("--file-in", default="")
    # Add --out argument
    p_tr.add_argument("--out", required=True)

    # Subcommand: pack-docx
    p_pack = subparsers.add_parser("pack-docx")
    # Add --stage argument
    p_pack.add_argument("--stage", required=True)
    # Add --out argument
    p_pack.add_argument("--out", required=True)

    # Subcommand: unpack-docx
    p_unpack = subparsers.add_parser("unpack-docx")
    # Add --docx argument
    p_unpack.add_argument("--docx", required=True)
    # Add --stage argument
    p_unpack.add_argument("--stage", required=True)

    # Subcommand: docx-to-pdf
    p_pdf = subparsers.add_parser("docx-to-pdf")
    # Add --docx argument
    p_pdf.add_argument("--docx", required=True)
    # Add --pdf argument
    p_pdf.add_argument("--pdf", required=True)

    # Subcommand: analyze-page (Stage-1 hybrid layout, Tesseract words, tables, and band planner)
    p_ana = subparsers.add_parser("analyze-page")
    # Add optional --pdf argument
    p_ana.add_argument("--pdf", default="")
    # Add optional --page argument
    p_ana.add_argument("--page", type=int, default=1)
    # Add required --image argument
    p_ana.add_argument("--image", required=True)
    # Add optional --lang argument
    p_ana.add_argument("--lang", default="auto")
    # Add required --outdir argument
    p_ana.add_argument("--outdir", required=True)
    # Add optional --tessdata argument
    p_ana.add_argument("--tessdata", default="")
    # Add optional --tesseract argument
    p_ana.add_argument("--tesseract", default="")

    # Subcommand: crop-boxes (Extracts zoomed sub-regions for numeric & citation self-verification)
    p_crop = subparsers.add_parser("crop-boxes")
    # Add required --image argument
    p_crop.add_argument("--image", required=True)
    # Add required --boxes argument (file path or JSON string)
    p_crop.add_argument("--boxes", required=True)
    # Add required --outdir argument
    p_crop.add_argument("--outdir", required=True)

    # Subcommand: serve (Persistent JSON-line worker keeping PyMuPDF/OpenCV/EasyOCR loaded across pages)
    subparsers.add_parser("serve")

    # Parse command line arguments
    args = parser.parse_args()
    # Route inspect command
    if args.command == "inspect":
        # Call cmd_inspect
        cmd_inspect(args)
    # Route extract-page command
    elif args.command == "extract-page":
        # Call cmd_extract_page
        cmd_extract_page(args)
    # Route ocr command
    elif args.command == "ocr":
        # Call cmd_ocr
        cmd_ocr(args)
    # Route analyze-page command
    elif args.command == "analyze-page":
        # Call cmd_analyze_page
        cmd_analyze_page(args)
    # Route crop-boxes command
    elif args.command == "crop-boxes":
        # Call cmd_crop_boxes
        cmd_crop_boxes(args)
    # Route translate command
    elif args.command == "translate":
        # Call cmd_translate
        cmd_translate(args)
    # Route pack-docx command
    elif args.command == "pack-docx":
        # Call cmd_pack_docx
        cmd_pack_docx(args)
    # Route unpack-docx command
    elif args.command == "unpack-docx":
        # Call cmd_unpack_docx
        cmd_unpack_docx(args)
    # Route docx-to-pdf command
    elif args.command == "docx-to-pdf":
        # Call cmd_docx_to_pdf
        cmd_docx_to_pdf(args)
    # Route persistent worker serve command
    elif args.command == "serve":
        # Call cmd_serve
        cmd_serve(args)
    # Handle unrecognised command
    else:
        # Display help text
        parser.print_help()
        # Exit with non-zero status on invalid/missing command
        sys.exit(2)

# Execute main function when invoked as standalone script
if __name__ == "__main__":
    # Call main
    main()
