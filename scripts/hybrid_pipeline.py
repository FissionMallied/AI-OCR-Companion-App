#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Hybrid OCR pipeline helpers for PdfOcrWordStudio (Stage 1 of the two-stage Tesseract + Vision-AI engine).

Provides:
 1. prepare_page_image  : adaptive-DPI rasterisation, illumination normalisation (page / GaussianBlur(sigma=35)) and
                          projection-profile deskew for scanned pages (used by `extract-page`).
 2. analyze_page        : native PDF text-layer extraction (get_text("dict") + find_tables), Tesseract word OCR with
                          confidences, ruled-table detection, layout rows (font size / alignment / left-right splits),
                          dense-page horizontal band slicing, and a structured Markdown draft.
 3. crop_boxes          : zoomed line / word crops used by the numeric & citation self-verification pass.
"""

# Import operating-system helpers for paths, environment variables and process control
import os
# Import system module for stderr logging and platform checks
import sys
# Import regular expressions for script detection and numeric normalisation
import re
# Import JSON library for the page-meta sidecar file
import json
# Import math helpers for angle search and rounding
import math
# Import csv reader to parse Tesseract TSV output safely
import csv
# Import io for in-memory text streams
import io
# Import shutil to locate executables on PATH
import shutil
# Import subprocess to launch tesseract.exe without a console window
import subprocess
# Import statistics helpers for medians and percentiles
import statistics
# Import unicodedata for NFC normalisation of Indic text
import unicodedata

# Mapping from ISO language code to the Tesseract traineddata language string (Indic script + English)
TESS_LANG = {
    # Hindi (Devanagari) plus English
    "hi": "hin+eng",
    # Marathi (Devanagari) plus English
    "mr": "mar+eng",
    # Punjabi (Gurmukhi) plus English
    "pa": "pan+eng",
    # Gujarati plus English
    "gu": "guj+eng",
    # Bangla plus English
    "bn": "ben+eng",
    # Tamil plus English
    "ta": "tam+eng",
    # Telugu plus English
    "te": "tel+eng",
    # Kannada plus English
    "kn": "kan+eng",
    # English only
    "en": "eng",
    # Auto-detect starts with Hindi + English and is refined by OSD / native text when possible
    "auto": "hin+eng",
}

# Unicode ranges of the native script expected for each language code
SCRIPT_RANGES = {
    # Devanagari block for Hindi
    "hi": (0x0900, 0x097F),
    # Devanagari block for Marathi
    "mr": (0x0900, 0x097F),
    # Gurmukhi block for Punjabi
    "pa": (0x0A00, 0x0A7F),
    # Gujarati block
    "gu": (0x0A80, 0x0AFF),
    # Bengali block
    "bn": (0x0980, 0x09FF),
    # Tamil block
    "ta": (0x0B80, 0x0BFF),
    # Telugu block
    "te": (0x0C00, 0x0C7F),
    # Kannada block
    "kn": (0x0C80, 0x0CFF),
}

# Tesseract OSD script names mapped back to our language codes (used for AutoDetect pages)
OSD_SCRIPT_TO_LANG = {
    # Devanagari script maps to Hindi
    "Devanagari": "hi",
    # Bengali script maps to Bangla
    "Bengali": "bn",
    # Tamil script
    "Tamil": "ta",
    # Telugu script
    "Telugu": "te",
    # Kannada script
    "Kannada": "kn",
    # Gujarati script
    "Gujarati": "gu",
    # Gurmukhi script maps to Punjabi
    "Gurmukhi": "pa",
    # Latin script maps to English
    "Latin": "en",
}


# Logs a diagnostic line to stderr (stdout is reserved for machine-readable markers)
def log(msg):
    # Write the message to stderr and flush immediately so the parent sees progress
    print(msg, file=sys.stderr, flush=True)


# Walks upward from this script's folder looking for a relative resource path (e.g. models/tessdata)
def find_upwards(rel_parts, start=None, max_up=7):
    # Begin at the supplied folder or at the folder containing this script
    d = start or os.path.dirname(os.path.abspath(__file__))
    # Climb at most max_up parent folders
    for _ in range(max_up):
        # Build the candidate path under the current folder
        cand = os.path.join(d, *rel_parts)
        # Return the candidate when it exists
        if os.path.exists(cand):
            return cand
        # Move one level up
        parent = os.path.dirname(d)
        # Stop when the filesystem root is reached
        if parent == d:
            break
        # Continue the search from the parent folder
        d = parent
    # Report that the resource was not found
    return None


# Locates the folder holding *.traineddata files for Tesseract
def find_tessdata(explicit=None):
    # Candidate folders in priority order: explicit argument, environment variable, project models folder
    for cand in (explicit, os.environ.get("TESSDATA_PREFIX"), find_upwards(["models", "tessdata"])):
        # Accept the first candidate that contains English data
        if cand and os.path.isdir(cand) and os.path.exists(os.path.join(cand, "eng.traineddata")):
            return cand
    # No usable tessdata folder was found
    return None


# Locates tesseract.exe (explicit path, env var, bundled tools folder, PATH, standard install folders)
def find_tesseract_exe(explicit=None):
    # Build candidate list in priority order
    cands = [
        # Path passed by the C++ host from config.ini
        explicit,
        # Path from the TESSERACT_CMD environment variable
        os.environ.get("TESSERACT_CMD"),
        # Portable copy shipped inside the project tools folder
        find_upwards(["tools", "tesseract", "tesseract.exe"]),
        # Any tesseract on PATH
        shutil.which("tesseract"),
        # Default UB-Mannheim / official installer location
        r"C:\Program Files\Tesseract-OCR\tesseract.exe",
    ]
    # Return the first existing executable
    for c in cands:
        # Check that the candidate is non-empty and exists
        if c and os.path.isfile(c):
            return c
    # No Tesseract executable available
    return None


# Legacy non-Unicode Indic font name prefixes that encode Devanagari/Indic glyphs as ASCII
LEGACY_INDIC_FONTS = (
    # Kruti Dev font family
    "kruti",
    # DevLys font family
    "devlys",
    # Chanakya font family
    "chanakya",
    # Shivaji font family
    "shivaji",
    # Shusha font family
    "shusha",
    # Walkman Chanakya font family
    "walkman",
    # APS Devanagari font family
    "aps-dv",
    # Agra legacy Hindi font
    "agra",
    # Kiran legacy Marathi/Hindi font
    "kiran",
    # Shree-Dev legacy font family
    "shree-dev",
)


# Reads an image from a Unicode Windows file path safely without OpenCV ANSI path failures
def cv2_imread_unicode(path, flags, cv2, np):
    # Guard against missing or empty file paths
    if not path or not os.path.isfile(path):
        # Return None when file does not exist
        return None
    # Wrap binary file read and decode in exception handler
    try:
        # Read raw file bytes directly via numpy fromfile (supports full Unicode paths on Windows)
        buf = np.fromfile(path, dtype=np.uint8)
        # Verify buffer is non-empty before decoding
        if buf.size == 0:
            # Return None on zero-byte files
            return None
        # Decode compressed image bytes into an OpenCV ndarray
        return cv2.imdecode(buf, flags)
    # Catch I/O or decode errors
    except Exception as ex:
        # Log warning to stderr
        log("cv2_imread_unicode failed for %s: %s" % (path, ex))
        # Return None on failure
        return None


# Writes an OpenCV image to a Unicode Windows file path safely
def cv2_imwrite_unicode(path, img, cv2, ext=None):
    # Verify image array is valid and non-empty
    if img is None or getattr(img, "size", 0) == 0:
        # Return failure for empty images
        return False
    # Determine image extension from target file path when not explicitly provided
    use_ext = ext or os.path.splitext(path)[1] or ".bmp"
    # Wrap encode and binary write in exception handler
    try:
        # Encode ndarray into memory buffer using target format
        ok, buf = cv2.imencode(use_ext, img)
        # Abort if OpenCV encoding failed
        if not ok:
            # Return failure
            return False
        # Write encoded bytes directly to Unicode destination path
        buf.tofile(path)
        # Return success
        return True
    # Catch encoding or file write exceptions
    except Exception as ex:
        # Log write error to stderr
        log("cv2_imwrite_unicode failed for %s: %s" % (path, ex))
        # Return failure
        return False


# Returns Windows creation flags that hide child console windows (0 on other platforms)
def _no_window():
    # CREATE_NO_WINDOW constant exists only on Windows
    return getattr(subprocess, "CREATE_NO_WINDOW", 0)


# Counts characters of a given Unicode range inside a text string
def count_range(text, lo, hi):
    # Sum characters whose code point lies within the inclusive range
    return sum(1 for ch in text if lo <= ord(ch) <= hi)


# Detects the dominant Indic script (or English) in a text and returns an ISO language code
def detect_script_lang(text):
    # Track the best language and its character count
    best, best_n = "en", 0
    # Evaluate each Indic script range (Hindi/Marathi share Devanagari; Hindi wins ties)
    for code in ("hi", "pa", "gu", "bn", "ta", "te", "kn"):
        # Look up the code point range for this language
        lo, hi = SCRIPT_RANGES[code]
        # Count characters in that script
        n = count_range(text, lo, hi)
        # Keep the largest script population
        if n > best_n:
            best, best_n = code, n
    # Compare against the number of Latin letters
    latin = sum(1 for ch in text if ("a" <= ch.lower() <= "z"))
    # Return English when Latin clearly dominates or no Indic letters exist
    return best if best_n > 0 and best_n >= 0.25 * max(1, latin) else "en"


# Inspects a PyMuPDF page's fonts to detect legacy non-Unicode Indic font encodings (e.g. Kruti Dev)
def has_legacy_indic_fonts(page):
    # Return False when no page object is supplied
    if page is None:
        # No legacy font detected
        return False
    # Inspect embedded font table safely
    try:
        # Enumerate page fonts as (xref, ext, type, basefont, name, encoding) tuples
        for f_info in page.get_fonts():
            # Extract lowercase basefont name
            fname = str(f_info[3] or "").lower()
            # Check against known legacy ASCII-mapped Indic font families
            if any(sig in fname for sig in LEGACY_INDIC_FONTS):
                # Reject native text layer because glyphs are not valid Unicode
                return True
    # Ignore PDFs whose font tables cannot be enumerated
    except Exception:
        # Default to no legacy font
        return False
    # No legacy Indic font signatures found
    return False


# Evaluates whether an embedded text layer is trustworthy for the requested language
def native_text_quality(text, lang, page=None):
    # Reject pages that use legacy non-Unicode Indic fonts (Kruti Dev, DevLys, Chanakya, etc.)
    if has_legacy_indic_fonts(page):
        # Force OCR so ASCII-encoded Hindi is not mistaken for English
        return 0.0
    # Reject text layers containing replacement characters, unresolved CID markers, or Private Use Area glyphs
    if "\ufffd" in text or "(cid:" in text or count_range(text, 0xE000, 0xF8FF) > 0:
        # Untrusted text encoding
        return 0.0
    # Collect Unicode letters AND combining marks (Mc/Mn) so Indic vowel matras are counted accurately
    units = [ch for ch in text if unicodedata.category(ch)[0] in ("L", "M")]
    # Too little text is never trusted
    if len(units) < 20:
        # Insufficient character count
        return 0.0
    # Total script character denominator clamped to >= 1
    denom = float(len(units))
    # Compute the share of ASCII Latin letters
    latin = sum(1 for ch in units if ch.isascii() and ch.isalpha()) / denom
    # Compute best Indic script share across all supported blocks
    best_indic = max(count_range(text, *SCRIPT_RANGES[c]) / denom for c in SCRIPT_RANGES)
    # English pages are good when predominantly Latin
    if lang == "en":
        # Return clamped Latin ratio
        return min(1.0, latin)
    # Auto-detect accepts either a clean Indic script, clean Latin, or clean bilingual Indic+Latin
    if lang == "auto":
        # Return combined clean script coverage
        return min(1.0, max(best_indic, latin, best_indic + latin if best_indic >= 0.15 else 0.0))
    # For a specific Indic language evaluate expected script share
    lo, hi = SCRIPT_RANGES.get(lang, (0x0900, 0x097F))
    # Compute ratio of expected script characters (letters + matras)
    expected = count_range(text, lo, hi) / denom
    # Allow clean bilingual born-digital Indic+English court orders when expected script is meaningfully present
    if expected >= 0.15 and (expected + latin) >= 0.85:
        # Return combined bilingual ratio
        return min(1.0, expected + latin)
    # Return expected-script share clamped to [0, 1]
    return min(1.0, expected)


# Detects interior paper sheet bounds (x0, y0, x1, y1) to exclude dark camera/desk borders from skew & contrast stats
def detect_paper_roi(gray, cv2, np):
    # Image height and width
    h, w = gray.shape[:2]
    # Fallback full-frame interior 8% margin for tiny images
    if h < 64 or w < 64:
        # Return default full image rectangle
        return (0, 0, w, h)
    # Downscale to ~400 px width for fast border analysis
    sc = min(1.0, 400.0 / float(w))
    # Resize grayscale image
    sm = cv2.resize(gray, None, fx=sc, fy=sc, interpolation=cv2.INTER_AREA) if sc < 1.0 else gray
    # Compute Otsu threshold separating dark desk background from bright paper sheet
    otsu_val, bw = cv2.threshold(sm, 0, 255, cv2.THRESH_BINARY | cv2.THRESH_OTSU)
    # If image is already predominantly bright paper (no dark surround), use standard 6% inset
    if float((sm < max(60, otsu_val * 0.65)).mean()) < 0.04:
        # Compute standard 6% border inset
        mx, my = int(w * 0.06), int(h * 0.06)
        # Return inset ROI
        return (mx, my, max(mx + 16, w - mx), max(my + 16, h - my))
    # Close small text holes inside the paper mask so the sheet forms one connected region
    closed = cv2.morphologyEx(bw, cv2.MORPH_CLOSE, np.ones((15, 15), np.uint8))
    # Find external contours of bright regions
    cnts, _ = cv2.findContours(closed, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
    # Pick the largest bright contour as the paper sheet
    if cnts:
        # Select contour with maximum area
        largest = max(cnts, key=cv2.contourArea)
        # Check that sheet covers at least 35% of the frame
        if cv2.contourArea(largest) >= 0.35 * sm.shape[0] * sm.shape[1]:
            # Compute bounding box in downscaled coordinates
            rx, ry, rw, rh = cv2.boundingRect(largest)
            # Map back to full-resolution pixels with an extra 3% inward safety margin
            pad_x = int(rw / sc * 0.03)
            # Vertical inward safety margin
            pad_y = int(rh / sc * 0.03)
            # Compute clamped ROI edges
            x0 = max(0, int(rx / sc) + pad_x)
            y0 = max(0, int(ry / sc) + pad_y)
            x1 = min(w, int((rx + rw) / sc) - pad_x)
            y1 = min(h, int((ry + rh) / sc) - pad_y)
            # Validate non-degenerate ROI
            if x1 - x0 >= int(w * 0.35) and y1 - y0 >= int(h * 0.35):
                # Return interior paper ROI
                return (x0, y0, x1, y1)
    # Fallback to 10% inset when contour detection is inconclusive
    mx, my = int(w * 0.10), int(h * 0.10)
    # Return fallback inset ROI
    return (mx, my, max(mx + 16, w - mx), max(my + 16, h - my))


# Estimates the skew angle (degrees) of a grayscale page using fast coarse-to-fine edge projection variance
def estimate_skew(gray, cv2, np, roi=None):
    # Validate grayscale image dimensions
    if gray is None or gray.shape[0] < 32 or gray.shape[1] < 32:
        # Cannot estimate skew on tiny images
        return 0.0
    # Crop to interior paper ROI first so dark camera borders never hijack skew alignment
    if roi is not None:
        # Unpack ROI bounds
        rx0, ry0, rx1, ry1 = roi
        # Slice grayscale paper region
        crop = gray[ry0:ry1, rx0:rx1]
    else:
        # Use 8% inset crop when no explicit ROI provided
        h0, w0 = gray.shape[:2]
        # Compute inset margins
        mx, my = int(w0 * 0.08), int(h0 * 0.08)
        # Slice inset region
        crop = gray[my:h0 - my, mx:w0 - mx]
    # Validate cropped region size
    if crop.shape[0] < 32 or crop.shape[1] < 32:
        # Skip skew estimation on degenerate crop
        return 0.0
    # Downscale to ~560 px width for 4x faster projection sweeps while preserving text lines
    scale = 560.0 / float(max(1, crop.shape[1]))
    # Resize only when wider than working width
    small = cv2.resize(crop, None, fx=scale, fy=scale, interpolation=cv2.INTER_AREA) if scale < 1.0 else crop
    # Use local adaptive threshold so uneven shadows do not bias text line detection
    bw = cv2.adaptiveThreshold(small, 255, cv2.ADAPTIVE_THRESH_MEAN_C, cv2.THRESH_BINARY_INV, 15, 8)
    # Working image dimensions
    hh, ww = bw.shape[:2]
    # Cache already-evaluated angles to eliminate duplicate warpAffine calls
    cache = {}
    # Helper scoring a candidate angle by row-projection sharpness
    def score(angle):
        # Round key to 2 decimal places
        key = round(float(angle), 2)
        # Return cached score if already computed
        if key in cache:
            # Reuse cached projection score
            return cache[key]
        # Build rotation matrix centered on working crop
        m = cv2.getRotationMatrix2D((ww / 2.0, hh / 2.0), key, 1.0)
        # Rotate binary image with nearest-neighbor for speed
        rot = cv2.warpAffine(bw, m, (ww, hh), flags=cv2.INTER_NEAREST, borderValue=0)
        # Sum ink pixels across each horizontal scanline
        prof = rot.sum(axis=1).astype("float64")
        # Compute squared first-difference energy (peaks sharply when text lines are horizontal)
        val = float(((prof[1:] - prof[:-1]) ** 2).sum())
        # Cache computed score
        cache[key] = val
        # Return score
        return val
    # Coarse search across -12 to +12 degrees in 1.0-degree steps (handles heavier smartphone tilt)
    coarse = [(score(float(a)), float(a)) for a in range(-12, 13)]
    # Select best coarse angle
    best_coarse = max(coarse)[1]
    # Medium refinement around coarse peak in 0.25-degree steps
    med_cands = [(score(best_coarse + d * 0.25), best_coarse + d * 0.25) for d in range(-4, 5)]
    # Select best medium angle
    best_med = max(med_cands)[1]
    # Fine refinement in 0.1-degree steps
    fine = [(score(best_med + d * 0.1), best_med + d * 0.1) for d in (-2, -1, 0, 1, 2)]
    # Pick best refined angle and score
    best_score, best_angle = max(fine)
    # Retrieve cached 0.0 degree baseline score
    base = score(0.0)
    # Require a meaningful >2.5% sharpness improvement before rotating
    if base <= 0.0 or best_score < base * 1.025:
        # Keep page unrotated
        return 0.0
    # Return refined correction angle
    return round(best_angle, 2)


# Divides a page by a smooth Gaussian-blurred background estimate to remove shadows and uneven illumination
def normalize_illumination(img_rgb, dpi, cv2, np, roi=None):
    # Guard against tiny images or invalid DPI
    if img_rgb is None or img_rgb.shape[0] < 32 or img_rgb.shape[1] < 32 or dpi <= 0:
        # Return unchanged image
        return img_rgb, False
    # Convert RGB to grayscale for illumination estimation
    gray = cv2.cvtColor(img_rgb, cv2.COLOR_RGB2GRAY)
    # Work at 1/8th scale (~8x faster Gaussian blur with identical low-frequency background model)
    f = 0.125
    # Compute resized dimensions with safe minimum of 8 pixels
    sm_w = max(8, int(gray.shape[1] * f))
    # Compute resized height with safe minimum of 8 pixels
    sm_h = max(8, int(gray.shape[0] * f))
    # Downscale grayscale image
    sm = cv2.resize(gray, (sm_w, sm_h), interpolation=cv2.INTER_AREA)
    # Dilate to suppress dark text strokes leaving paper background brightness
    sm = cv2.dilate(sm, np.ones((3, 3), np.uint8))
    # Scale Gaussian sigma (35 px at 250 DPI) proportionally to DPI and working scale
    sigma = max(1.5, 35.0 * (float(dpi) / 250.0) * f)
    # Smooth background brightness field
    bg_sm = cv2.GaussianBlur(sm, (0, 0), sigma)
    # Measure illumination non-uniformity strictly inside the paper ROI
    if roi is not None:
        # Map ROI into downscaled background coordinates
        rx0 = max(0, int(roi[0] * f))
        ry0 = max(0, int(roi[1] * f))
        rx1 = min(sm_w, max(rx0 + 2, int(roi[2] * f)))
        ry1 = min(sm_h, max(ry0 + 2, int(roi[3] * f)))
        # Compute standard deviation of paper background brightness
        bg_std = float(bg_sm[ry0:ry1, rx0:rx1].std())
    else:
        # Compute standard deviation across full background
        bg_std = float(bg_sm.std())
    # Skip division on already-uniform scans to prevent ink bleaching and border haloing
    if bg_std < 8.0:
        # Return original image unmodified
        return img_rgb, False
    # Upscale smooth background to full image dimensions
    bg = cv2.resize(bg_sm, (gray.shape[1], gray.shape[0]), interpolation=cv2.INTER_LINEAR)
    # Clamp floor brightness to 32 to avoid amplifying noise in dark photo borders
    bg = np.maximum(bg, 32).astype(np.float32)
    # Compute single-channel multiplicative gain (avoids 3x memory cost of cv2.merge([bg, bg, bg]))
    gain = 255.0 / bg
    # Apply gain across RGB channels in-place into uint8 output
    out = np.clip(img_rgb.astype(np.float32) * gain[:, :, None], 0.0, 255.0).astype(np.uint8)
    # Return normalized image and True flag
    return out, True


# Inspects a PyMuPDF page: native text size, image coverage and the native DPI of the dominant image
def inspect_page_source(page, pymupdf_mod=None):
    # Resolve PyMuPDF module once outside the image loop
    pm = pymupdf_mod or __import__("pymupdf")
    # Compute total page area in square points
    area = max(1.0, page.rect.width * page.rect.height)
    # Accumulate area covered by embedded images
    covered = 0.0
    # Track the highest native image resolution on the page
    native_dpi = 0.0
    # Track maximum embedded image pixel long-side
    native_long_px = 0
    # Try to read image placement info (not available on every page)
    try:
        # Iterate over placed images
        for info in page.get_image_info():
            # Build unclipped image rectangle for accurate native DPI estimation
            raw_rect = pm.Rect(info["bbox"])
            # Clip the image rectangle to visible page bounds for coverage ratio
            r = page.rect & raw_rect
            # Add the visible area
            covered += max(0.0, r.width * r.height)
            # Compare the long side in pixels to the unclipped long side in points
            long_px = max(info.get("width", 0), info.get("height", 0))
            # Track largest embedded pixel dimension
            native_long_px = max(native_long_px, int(long_px))
            # Compute unclipped placement long side in points
            long_pt = max(raw_rect.width, raw_rect.height)
            # Convert to dots per inch
            if long_pt > 1.0:
                native_dpi = max(native_dpi, long_px / long_pt * 72.0)
    except Exception:
        # Ignore pages whose image info cannot be read
        pass
    # Count native text characters
    chars = len(page.get_text("text").strip())
    # Return the summary dictionary
    return {"chars": chars, "coverage": min(1.0, covered / area), "native_dpi": native_dpi, "native_long_px": native_long_px}


# Applies fast OpenCV interior-aware contrast stretch and unsharp sharpening (5-10x faster than PIL copies)
def enhance_scan_clarity(img_rgb, roi, cv2, np):
    # Guard against empty or tiny images
    if img_rgb is None or img_rgb.shape[0] < 16 or img_rgb.shape[1] < 16:
        # Return unchanged image
        return img_rgb
    # Extract interior paper slice for percentile black/white estimation so dark borders don't wash out ink
    if roi is not None:
        # Unpack paper ROI
        rx0, ry0, rx1, ry1 = roi
        # Convert paper interior to grayscale for percentile sampling
        sample = cv2.cvtColor(img_rgb[ry0:ry1:2, rx0:rx1:2], cv2.COLOR_RGB2GRAY)
    else:
        # Subsample full image grayscale
        sample = cv2.cvtColor(img_rgb[::2, ::2], cv2.COLOR_RGB2GRAY)
    # Compute 0.5th percentile (dark ink) and 99.0th percentile (clean paper white)
    lo_val, hi_val = np.percentile(sample, (0.5, 99.0))
    # Apply linear contrast stretch only when dynamic range is meaningfully compressed
    if hi_val - lo_val >= 20.0 and (lo_val > 4.0 or hi_val < 250.0):
        # Compute scale and offset for OpenCV convertScaleAbs / float rescale
        alpha = 255.0 / float(hi_val - lo_val)
        # Compute shift so lo_val maps to 0
        beta = -float(lo_val) * alpha
        # Stretch contrast cleanly across RGB channels
        img_rgb = cv2.convertScaleAbs(img_rgb, alpha=alpha, beta=beta)
    # Apply subtle Gaussian unsharp mask to crisp up small Devanagari matras and numerals
    blurred = cv2.GaussianBlur(img_rgb, (0, 0), 1.0)
    # Blend original (1.20) minus blurred (0.20) for sharp strokes without ringing
    return cv2.addWeighted(img_rgb, 1.20, blurred, -0.20, 0)


# Rasterises a page with adaptive pixel-capped DPI, illumination normalisation and deskew; returns (PIL image, meta dict)
def prepare_page_image(pdf_path, page_num, requested_dpi, doc=None):
    # Import heavy dependencies lazily
    import pymupdf
    # Import numpy for array maths
    import numpy as np
    # Import OpenCV for image operations
    import cv2
    # Import PIL for final JPEG export wrapper
    from PIL import Image
    # Track whether we opened the PDF locally so we always close it in finally
    owns_doc = doc is None
    # Open the PDF when no pre-opened document handle was provided
    if owns_doc:
        # Open PDF document from path
        doc = pymupdf.open(pdf_path)
    # Wrap page access in try/finally so document handle is never leaked
    try:
        # Validate 1-based page number against actual page count
        if page_num < 1 or page_num > len(doc):
            # Raise descriptive bounds error
            raise IndexError("Page %d out of bounds (1..%d)" % (page_num, len(doc)))
        # Select the 0-based page
        page = doc[page_num - 1]
        # Inspect native text, image coverage and native image DPI
        info = inspect_page_source(page, pymupdf)
        # Capture page size in points for adaptive pixel budgeting and meta file
        page_w, page_h = max(1.0, float(page.rect.width)), max(1.0, float(page.rect.height))
        # Compute page long side in points
        long_pt = max(page_w, page_h)
        # Treat pages mostly covered by images or with minimal native text as scans
        is_scan = info["coverage"] >= 0.5 or info["chars"] < 40
        # Start from the requested DPI (clamped safely)
        dpi = max(150, int(requested_dpi or 250))
        # For scans, target ~2800-3400 px on the long side (bounded by native image pixels and max 3600 px)
        if is_scan:
            # Desired long-side pixel target so small 4x6" camera PDFs keep crisp matras & digits
            target_long_px = 3000.0
            # Never upscale past native embedded image pixels when known
            if info["native_long_px"] > 0:
                # Cap target pixels to actual embedded scan pixels
                target_long_px = min(target_long_px, float(info["native_long_px"]))
            # Convert target pixels to page DPI
            ideal_dpi = int(round(target_long_px * 72.0 / long_pt))
            # Climb toward ideal DPI while staying within bounded pixel memory (max 3600 px long side)
            max_mem_dpi = max(150, int(3600.0 * 72.0 / long_pt))
            # Select final bounded scan DPI
            dpi = max(dpi, min(ideal_dpi, max_mem_dpi))
        else:
            # Cap born-digital renders to max 3400 px long side for strict RAM safety on A3 sheets
            max_mem_dpi = max(150, int(3400.0 * 72.0 / long_pt))
            # Clamp digital DPI
            dpi = min(dpi, max_mem_dpi)
        # Render the page without alpha
        pix = page.get_pixmap(matrix=pymupdf.Matrix(dpi / 72.0, dpi / 72.0), alpha=False)
        # Convert the pixmap buffer to an RGB numpy array
        img = np.frombuffer(pix.samples, dtype=np.uint8).reshape(pix.height, pix.width, pix.n)[:, :, :3].copy()
        # Release unmanaged PyMuPDF pixmap immediately
        del pix
    finally:
        # Close document handle when opened locally
        if owns_doc and doc is not None:
            # Release PDF handle
            doc.close()
    # Default skew, normalisation and paper ROI tracking
    skew, normalized, roi = 0.0, False, None
    # Only scans benefit from paper ROI detection, shadow removal, and deskew
    if is_scan:
        # Convert once to grayscale for paper ROI and skew estimation
        gray_init = cv2.cvtColor(img, cv2.COLOR_RGB2GRAY)
        # Detect interior paper bounds excluding dark desk/folder borders
        roi = detect_paper_roi(gray_init, cv2, np)
        # Remove gutter shadows and uneven lighting when background is non-uniform
        img, normalized = normalize_illumination(img, dpi, cv2, np, roi=roi)
        # Recompute grayscale only if illumination normalization modified pixels
        gray_for_skew = cv2.cvtColor(img, cv2.COLOR_RGB2GRAY) if normalized else gray_init
        # Release initial grayscale buffer
        del gray_init
        # Estimate skew inside the interior paper ROI
        skew = estimate_skew(gray_for_skew, cv2, np, roi=roi)
        # Release skew grayscale buffer
        del gray_for_skew
        # Apply bicubic deskew when correction angle is meaningful (>= 0.15 degrees)
        if abs(skew) >= 0.15:
            # Build rotation matrix about the page centre
            m = cv2.getRotationMatrix2D((img.shape[1] / 2.0, img.shape[0] / 2.0), skew, 1.0)
            # Rotate with cubic interpolation, replicating edge pixels so no black wedges appear
            img = cv2.warpAffine(img, m, (img.shape[1], img.shape[0]), flags=cv2.INTER_CUBIC, borderMode=cv2.BORDER_REPLICATE)
        # Enhance contrast strictly using interior paper stats and sharpen Devanagari strokes
        img = enhance_scan_clarity(img, roi, cv2, np)
    # Wrap final RGB array in PIL Image for saving
    pil = Image.fromarray(img)
    # Build the meta dictionary written beside the JPEG
    meta = {
        # Page width in points
        "pageWpt": round(page_w, 2),
        # Page height in points
        "pageHpt": round(page_h, 2),
        # Image width in pixels
        "imgW": pil.width,
        # Image height in pixels
        "imgH": pil.height,
        # Rendering DPI actually used
        "dpi": dpi,
        # Skew correction applied in degrees
        "skew": skew,
        # Whether illumination normalisation ran
        "normalized": normalized,
        # Fraction of the page covered by images
        "coverage": round(info["coverage"], 3),
        # Number of native text characters
        "nativeChars": info["chars"],
        # Native DPI of the dominant image
        "nativeDpi": round(info["native_dpi"], 1),
        # Scan classification flag
        "isScan": bool(is_scan),
    }
    # Return the prepared image and its meta
    return pil, meta


# Runs tesseract.exe in TSV mode and returns word dictionaries (with confidences)
def tesseract_words_exe(exe, img_path, lang_str, tessdata, psm=3, dpi=300):
    # Build command line with LSTM engine (--oem 1), explicit DPI, and preserved interword spaces
    cmd = [
        exe, img_path, "stdout",
        "-l", lang_str,
        "--tessdata-dir", tessdata,
        "--oem", "1",
        "--psm", str(psm),
        "-c", "user_defined_dpi=%d" % max(72, int(dpi or 300)),
        "-c", "preserve_interword_spaces=1",
        "tsv",
    ]
    # Limit OpenMP threads to 1 to avoid Tesseract 5 multi-thread contention slowdowns
    env = dict(os.environ, TESSDATA_PREFIX=tessdata, OMP_THREAD_LIMIT="1")
    # Run Tesseract with 40s timeout aligned with C++ Stage-1 timeout
    res = subprocess.run(cmd, capture_output=True, env=env, timeout=40, creationflags=_no_window())
    # Check exit code and log stderr diagnostics if Tesseract failed
    if res.returncode != 0:
        # Decode stderr diagnostic text
        err_txt = res.stderr.decode("utf-8", "replace").strip()
        # Log Tesseract non-zero exit
        log("tesseract.exe exited %d: %s" % (res.returncode, err_txt[:300]))
        # Return empty word list on failure
        return []
    # Decode the TSV as UTF-8
    text = res.stdout.decode("utf-8", "replace")
    # Parse rows without any quote processing (OCR text may contain quotes)
    rows = list(csv.reader(io.StringIO(text), delimiter="\t", quoting=csv.QUOTE_NONE))
    # Accumulate word dictionaries
    words = []
    # Skip the header row
    for r in rows[1:]:
        # Keep only complete word-level rows (level 5) with non-blank text
        if len(r) < 12 or r[0] != "5" or not r[11].strip():
            continue
        # Convert all integer geometry, key, and confidence fields inside try/except
        try:
            # Block, paragraph, and line identifiers
            blk, par, lno = int(r[2]), int(r[3]), int(r[4])
            # Left, top, width, height in pixels
            x, y, w, h = int(r[6]), int(r[7]), int(r[8]), int(r[9])
            # Word confidence 0..100 (-1 when unknown)
            conf = float(r[10])
        except ValueError:
            # Skip malformed rows safely
            continue
        # Append the normalised word record
        words.append({"x0": x, "y0": y, "x1": x + w, "y1": y + h, "text": unicodedata.normalize("NFC", r[11].strip()),
                      "conf": conf, "key": (blk, par, lno)})
    # Return all words
    return words


# Uses the Tesseract engine built into PyMuPDF (no confidences) when tesseract.exe is not available
def tesseract_words_bundled(img_path, lang_str, tessdata):
    # Import PyMuPDF
    import pymupdf
    # Load the page image as a pixmap
    pix = pymupdf.Pixmap(img_path)
    # Run OCR and obtain a one-page searchable PDF in memory
    pdf_bytes = pix.pdfocr_tobytes(language=lang_str, tessdata=tessdata)
    # Open the OCR PDF
    doc = pymupdf.open("pdf", pdf_bytes)
    # Ensure document handle is closed cleanly
    try:
        # Read the single page
        pg = doc[0]
        # Compute separate X and Y scales from PDF points back to image pixels
        sc_x = pix.width / max(1.0, pg.rect.width)
        # Vertical scale factor
        sc_y = pix.height / max(1.0, pg.rect.height)
        # Collect words with block/line identifiers
        words = []
        # Iterate over (x0, y0, x1, y1, word, block, line, word_no) tuples
        for x0, y0, x1, y1, txt, b, ln, _wn in pg.get_text("words"):
            # Skip blank tokens
            if not txt.strip():
                continue
            # Append the word with unknown confidence (-1)
            words.append({"x0": x0 * sc_x, "y0": y0 * sc_y, "x1": x1 * sc_x, "y1": y1 * sc_y,
                          "text": unicodedata.normalize("NFC", txt.strip()), "conf": -1.0, "key": (b, 0, ln)})
        # Return the word list
        return words
    finally:
        # Close in-memory PDF handle
        doc.close()


# Runs Tesseract OSD to find the dominant script and 90/180/270 page rotation (returns (lang_or_None, rotate_deg))
def osd_info(exe, img_path, tessdata):
    # OSD needs the osd.traineddata model
    if not os.path.exists(os.path.join(tessdata, "osd.traineddata")):
        # Return empty OSD info
        return None, 0
    # Try the OSD run
    try:
        # Execute `tesseract img stdout --psm 0 -l osd` with single OpenMP thread
        res = subprocess.run([exe, img_path, "stdout", "--psm", "0", "-l", "osd", "--tessdata-dir", tessdata],
                             capture_output=True, env=dict(os.environ, TESSDATA_PREFIX=tessdata, OMP_THREAD_LIMIT="1"),
                             timeout=20, creationflags=_no_window())
        # Decode the report
        out = res.stdout.decode("utf-8", "replace")
        # Extract the script name
        ms = re.search(r"Script:\s*(\w+)", out)
        # Extract coarse clockwise rotation degrees (0, 90, 180, 270)
        mr = re.search(r"Rotate:\s*(\d+)", out)
        # Extract orientation confidence to avoid rotating on noisy evidence
        mc = re.search(r"Orientation confidence:\s*([0-9.]+)", out)
        # Map script name to language code
        lang_det = OSD_SCRIPT_TO_LANG.get(ms.group(1)) if ms else None
        # Accept 90/180/270 rotation only when orientation confidence >= 3.0
        rot_deg = int(mr.group(1)) if (mr and mc and float(mc.group(1)) >= 3.0) else 0
        # Return detected language and rotation angle
        return lang_det, rot_deg
    except Exception:
        # OSD is best-effort only
        return None, 0


# Backward-compatible wrapper returning only the detected language code
def osd_language(exe, img_path, tessdata):
    # Delegate to osd_info
    lang_det, _ = osd_info(exe, img_path, tessdata)
    # Return language code
    return lang_det


# Finds the centres of consecutive runs where a 1-D profile exceeds a threshold
def profile_peaks(prof, thresh, merge_gap):
    # Collect run centres
    centres = []
    # Track the start index of the current run
    start = None
    # Walk through the profile
    for i, v in enumerate(prof):
        # Inside a run
        if v >= thresh:
            # Remember where the run began
            if start is None:
                start = i
        # Run just ended
        elif start is not None:
            # Record the run's centre
            centres.append((start + i - 1) / 2.0)
            # Reset the run tracker
            start = None
    # Close a run that reaches the end of the profile
    if start is not None:
        centres.append((start + len(prof) - 1) / 2.0)
    # Merge centres closer than merge_gap
    merged = []
    # Iterate over sorted centres
    for c in centres:
        # Start a new group or extend the last one
        if merged and c - merged[-1][-1] <= merge_gap:
            merged[-1].append(c)
        else:
            merged.append([c])
    # Return the mean of each group
    return [sum(g) / len(g) for g in merged]


# Detects ruled tables via skew-tolerant morphological line extraction + Hough augmentation; returns tables and rule mask
def detect_tables(gray, dpi, cv2, np):
    # Guard against unreadable or tiny grayscale images
    if gray is None or gray.shape[0] < 64 or gray.shape[1] < 64:
        # Return empty table list and blank mask
        return [], None
    # Image dimensions
    h, w = gray.shape[:2]
    # Scale adaptive threshold block size with DPI (must be odd and >= 15)
    blk = max(15, int(max(72.0, float(dpi or 250)) / 12.0) | 1)
    # Adaptive inverse threshold with gentle C=7 so faint photocopied inner grid lines survive
    bw = cv2.adaptiveThreshold(gray, 255, cv2.ADAPTIVE_THRESH_MEAN_C, cv2.THRESH_BINARY_INV, blk, 7)
    # Mask out outer 4% photo border so dark desk edges cannot fuse with table borders
    bx, by = int(w * 0.04), int(h * 0.04)
    # Zero top border strip
    bw[:by, :] = 0
    # Zero bottom border strip
    bw[h - by:, :] = 0
    # Zero left border strip
    bw[:, :bx] = 0
    # Zero right border strip
    bw[:, w - bx:] = 0
    # Use a gentle 3-px horizontal close (never wider, so Devanagari shirorekha top-bars never bridge across words!)
    h_bridged = cv2.morphologyEx(bw, cv2.MORPH_CLOSE, cv2.getStructuringElement(cv2.MORPH_RECT, (3, 1)))
    # Bridge small vertical scanner gaps (vertical strokes never bridge Indic words horizontally)
    v_bridged = cv2.morphologyEx(bw, cv2.MORPH_CLOSE, cv2.getStructuringElement(cv2.MORPH_RECT, (3, 9)))
    # Horizontal-line structuring element must exceed single Devanagari word width (12% of page width)
    hk = cv2.getStructuringElement(cv2.MORPH_RECT, (max(80, int(w * 0.12)), 1))
    # Vertical-line structuring element (3.5% of page height to ignore tall characters)
    vk = cv2.getStructuringElement(cv2.MORPH_RECT, (1, max(45, int(h * 0.035))))
    # Extract horizontal rules via morphological opening
    hor = cv2.morphologyEx(h_bridged, cv2.MORPH_OPEN, hk)
    # Extract vertical rules via morphological opening
    ver = cv2.morphologyEx(v_bridged, cv2.MORPH_OPEN, vk)
    # Augment with Probabilistic Hough lines ONLY for long continuous rules (prevents shirorekha false positives)
    min_h_len = max(140, int(w * 0.22))
    # Minimum vertical line segment length
    min_v_len = max(60, int(h * 0.05))
    # Run HoughLinesP on binary ink image with tight gap tolerance
    segs = cv2.HoughLinesP(bw, 1, math.pi / 180.0, threshold=max(60, int(min(w, h) * 0.06)),
                           minLineLength=min(min_h_len, min_v_len), maxLineGap=6)
    # Draw verified near-horizontal and near-vertical segments onto rule masks
    if segs is not None:
        # Normalize segment shape across OpenCV 4 (N, 1, 4) and OpenCV 5 (N, 4)
        for seg in np.asarray(segs).reshape(-1, 4):
            # Unpack segment endpoints
            x1, y1, x2, y2 = int(seg[0]), int(seg[1]), int(seg[2]), int(seg[3])
            # Compute horizontal and vertical deltas
            dx, dy = abs(x2 - x1), abs(y2 - y1)
            # Segment Euclidean length
            seg_len = math.hypot(dx, dy)
            # Check for long near-horizontal rule (within +/- 3 degrees)
            if dx > 0 and dy <= dx * 0.055 and seg_len >= min_h_len:
                # Draw horizontal segment onto hor mask
                cv2.line(hor, (x1, y1), (x2, y2), 255, 2)
            # Check for long near-vertical rule (within +/- 3 degrees)
            elif dy > 0 and dx <= dy * 0.055 and seg_len >= min_v_len:
                # Draw vertical segment onto ver mask
                cv2.line(ver, (x1, y1), (x2, y2), 255, 2)
    # Union of all horizontal and vertical rules
    rules = cv2.bitwise_or(hor, ver)
    # Thicken rules moderately so broken corners connect into table components
    grid = cv2.dilate(rules, np.ones((5, 5), np.uint8), iterations=2)
    # Find outer contours of connected rule groups
    cnts, _ = cv2.findContours(grid, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
    # Result table list
    tables = []
    # Merge distance for neighbouring rule pixels (about 1.5 mm)
    gap = max(8, int(max(72.0, float(dpi or 250)) / 16.0))
    # Sliding-window smoothing width to accumulate slightly tilted (~1-2 deg) rules cleanly
    win = max(7, int(max(72.0, float(dpi or 250)) / 26.0) | 1)
    # Helper computing 1-D moving sum over a window so tilted rules register peaks cleanly
    def smooth_profile(prof):
        # Compute cumulative moving sum across window size
        if len(prof) < win:
            # Return raw profile when shorter than window
            return prof
        # Convolve with box kernel of width win
        return np.convolve(prof, np.ones(win, dtype="float64"), mode="same")
    # Examine each candidate contour
    for c in cnts:
        # Bounding rectangle of the candidate
        x, y, tw, th = cv2.boundingRect(c)
        # Ignore small shapes (stamps, underlines) and full-frame paper/photo borders
        if tw < 0.25 * w or th < 0.05 * h or (tw > 0.88 * w and th > 0.85 * h):
            continue
        # Count vertical-rule pixels per column inside the rectangle
        colprof = smooth_profile(ver[y:y + th, x:x + tw].sum(axis=0) / 255.0)
        # Count horizontal-rule pixels per row inside the rectangle
        rowprof = smooth_profile(hor[y:y + th, x:x + tw].sum(axis=1) / 255.0)
        # Column boundaries require vertical rules spanning at least 35% of table height
        xs = [x + v for v in profile_peaks(colprof, 0.35 * th, gap)]
        # Row boundaries require horizontal rules spanning at least 35% of table width
        ys = [y + v for v in profile_peaks(rowprof, 0.35 * tw, gap)]
        # A genuine ruled table needs at least 2 vertical and 2 horizontal rule boundaries
        if len(xs) >= 2 and len(ys) >= 2:
            # Store the table geometry in pixels
            tables.append({"x0": x, "y0": y, "x1": x + tw, "y1": y + th, "xs": xs, "ys": ys})
    # Sort tables top to bottom
    tables.sort(key=lambda t: t["y0"])
    # Return ONLY vertical rules inside confirmed tables as the whitening mask (preserves Devanagari shirorekha!)
    safe_mask = np.zeros_like(ver)
    # Copy vertical rules only inside confirmed table bounding boxes
    for t in tables:
        # Mask vertical rules within table rectangle
        safe_mask[t["y0"]:t["y1"], t["x0"]:t["x1"]] = ver[t["y0"]:t["y1"], t["x0"]:t["x1"]]
    # Return tables and the Devanagari-safe vertical rule whitening mask
    return tables, cv2.dilate(safe_mask, np.ones((3, 1), np.uint8), iterations=1)


# Escapes a text field for the tab-separated layout file
def tsv_escape(s):
    # Escape backslashes first, then tabs and newlines
    return s.replace("\\", "\\\\").replace("\t", "\\t").replace("\r", "").replace("\n", "\\n")


# Returns a median of a list or a default when the list is empty
def med(vals, default=0.0):
    # Use the statistics module only when data exists
    return statistics.median(vals) if vals else default


# Groups Tesseract words into text lines and computes confidences and word lists
def group_lines(words):
    # Ordered mapping from Tesseract (block, paragraph, line) key to its words
    groups = {}
    # Preserve Tesseract's reading order using first-seen order
    for w in words:
        # Append the word to its group
        groups.setdefault(w["key"], []).append(w)
    # Build line dictionaries
    lines = []
    # Iterate over groups in reading order
    for key, ws in groups.items():
        # Sort words left to right inside the line
        ws = sorted(ws, key=lambda a: a["x0"])
        # Union bounding box
        x0, y0 = min(a["x0"] for a in ws), min(a["y0"] for a in ws)
        # Union bounding box (right/bottom)
        x1, y1 = max(a["x1"] for a in ws), max(a["y1"] for a in ws)
        # Confidence values that are known (>= 0)
        confs = [a["conf"] for a in ws if a["conf"] >= 0]
        # Append the line record
        lines.append({"key": key, "x0": x0, "y0": y0, "x1": x1, "y1": y1, "words": ws,
                      "text": " ".join(a["text"] for a in ws), "conf": (sum(confs) / len(confs)) if confs else -1.0})
    # Return all lines
    return lines


# Converts Tesseract lines into layout rows with font size, alignment, split detection and table membership
def build_rows(lines, tables, img_w, img_h, dpi, page_w_pt, lang_hint):
    # Mark each line with the table it falls into (-1 when outside all tables)
    for ln in lines:
        # Default: not in a table
        ln["table"] = -1
        # Line centre
        cx, cy = (ln["x0"] + ln["x1"]) / 2.0, (ln["y0"] + ln["y1"]) / 2.0
        # Test each table rectangle
        for ti, t in enumerate(tables):
            # Centre inside the table bounds
            if t["x0"] <= cx <= t["x1"] and t["y0"] <= cy <= t["y1"]:
                # Record membership
                ln["table"] = ti
                # Stop searching
                break
    # Body lines are lines outside tables
    body = [ln for ln in lines if ln["table"] < 0 and ln["text"].strip()]
    # Reference text height: median bbox height of body lines with at least 3 words
    ref_lines = [ln for ln in body if len(ln["words"]) >= 3] or body
    # Median line height in pixels
    ref_h = med([ln["y1"] - ln["y0"] for ln in ref_lines], 40.0)
    # Script factor: Indic lines have tall matras, so the box is ~1.2 em; Latin boxes are ~0.95 em
    all_text = " ".join(ln["text"] for ln in body)
    # Share of non-ASCII letters decides the factor
    indic = sum(1 for ch in all_text if ord(ch) > 0x0900) / max(1, len(all_text.replace(" ", "")))
    # Choose the em factor
    factor = 1.2 if indic > 0.25 else 0.95
    # Scale from PDF points to A4 width so DOCX font sizes are comparable
    a4 = 595.0 / max(1.0, page_w_pt)
    # Guard against invalid zero DPI
    safe_dpi = max(72.0, float(dpi or 250.0))
    # Estimated body font size in points (clamped to a realistic reading range)
    body_pt = max(9.5, min(15.0, ref_h * 72.0 / safe_dpi * a4 / factor))
    # Left / right margins from percentile positions of body lines
    xs0 = sorted(ln["x0"] for ln in ref_lines) or [0]
    # Right edges of body lines
    xs1 = sorted(ln["x1"] for ln in ref_lines) or [img_w]
    # 10th percentile of left edges
    left = xs0[int(0.10 * (len(xs0) - 1))]
    # 90th percentile of right edges
    right = xs1[int(0.90 * (len(xs1) - 1))]
    # Guard against degenerate margins
    if right - left < 0.3 * img_w:
        left, right = int(0.08 * img_w), int(0.92 * img_w)
    # Page centre between margins
    centre = (left + right) / 2.0
    # Build rows sorted by vertical position of the first word line
    rows = []
    # Sort body lines top to bottom (stable for equal y)
    ordered = sorted(lines, key=lambda a: (a["y0"] + a["y1"]) / 2.0)
    # Merge candidates: lines on the same baseline form left/right split rows
    used = set()
    # Iterate over ordered lines
    for i, ln in enumerate(ordered):
        # Skip lines already merged
        if i in used or ln["table"] >= 0 or not ln["text"].strip():
            continue
        # Look at the next line for a same-baseline partner
        partner = None
        # Only consider the immediate neighbour in vertical order
        if i + 1 < len(ordered):
            # Candidate neighbour
            nb = ordered[i + 1]
            # Vertical centres
            c1, c2 = (ln["y0"] + ln["y1"]) / 2.0, (nb["y0"] + nb["y1"]) / 2.0
            # Same baseline when centres differ by less than half the smaller height and boxes are horizontally disjoint
            if (nb["table"] < 0 and abs(c1 - c2) < 0.5 * min(ln["y1"] - ln["y0"], nb["y1"] - nb["y0"])
                    and (nb["x0"] > ln["x1"] or ln["x0"] > nb["x1"])):
                # Remember the partner and its index
                partner = (i + 1, nb)
        # Prepare the row record
        row = {"x0": ln["x0"], "y0": ln["y0"], "x1": ln["x1"], "y1": ln["y1"], "text": ln["text"], "conf": ln["conf"],
               "words": list(ln["words"]), "table": ln["table"], "split": -1.0, "nwords": len(ln["words"])}
        # Evaluate a left/right split header
        if partner:
            # Left and right line objects
            a, b = (ln, partner[1]) if ln["x0"] < partner[1]["x0"] else (partner[1], ln)
            # Widths of both parts
            wa, wb = a["x1"] - a["x0"], b["x1"] - b["x0"]
            # Conditions: both short, left starts at margin, right ends at margin
            if (wa < 0.45 * img_w and wb < 0.45 * img_w and a["x0"] - left < 0.05 * img_w
                    and right - b["x1"] < 0.06 * img_w):
                # Merge into one tab-separated row
                row.update({"x0": a["x0"], "x1": b["x1"], "y0": min(a["y0"], b["y0"]), "y1": max(a["y1"], b["y1"]),
                            "text": a["text"] + "\t" + b["text"], "words": a["words"] + b["words"],
                            "split": b["x0"], "nwords": len(a["words"]) + len(b["words"]),
                            "conf": (a["conf"] + b["conf"]) / 2.0})
                # Mark the partner as consumed
                used.add(partner[0])
        # Append the row
        rows.append(row)
    # Detect two-column page layouts: >=4 consecutive split rows means columns, not split headers
    run, flagged = 0, []
    # Count consecutive split rows
    for r in rows:
        # Extend or reset the run
        run = run + 1 if r["split"] >= 0 else 0
        # Remember rows belonging to long runs
        flagged.append(run)
    # Clear split flags where the run reached 4 (and the rows before it in that run)
    for idx in range(len(rows) - 1, -1, -1):
        # A run of length >= 4 invalidates its members
        if flagged[idx] >= 4:
            # Walk back through the run
            j = idx
            # Clear every member of the run
            while j >= 0 and flagged[j] >= 1:
                # Reset the split marker and replace the tab with a space
                rows[j]["split"] = -1.0
                # Join the text normally
                rows[j]["text"] = rows[j]["text"].replace("\t", " ")
                # Move to the previous row
                j -= 1
    # Finalise geometry-derived attributes for each row
    for r in rows:
        # Row width and height
        rw, rh = r["x1"] - r["x0"], r["y1"] - r["y0"]
        # Lines with fewer than three words may lack descenders, so use at least 90% of the reference height
        eff = rh if r["nwords"] >= 3 else max(rh, 0.9 * ref_h)
        # Scale font size relative to body size, quantised to half points
        size = body_pt * (eff / max(1.0, ref_h))
        # Clamp to a sane range
        r["font"] = max(7.0, min(30.0, round(size * 2.0) / 2.0))
        # Row centre
        cx = (r["x0"] + r["x1"]) / 2.0
        # Default left alignment
        align = "L"
        # Centred: symmetrical around the page centre with clear margins on both sides
        if abs(cx - centre) < 0.03 * img_w and (r["x0"] - left) > 0.05 * img_w and (right - r["x1"]) > 0.05 * img_w:
            align = "C"
        # Right aligned: hugs the right margin but starts well inside the page
        elif (right - r["x1"]) < 0.03 * img_w and (r["x0"] - left) > 0.25 * img_w:
            align = "R"
        # Justified-looking: wide row touching the right margin
        elif r["x1"] >= right - 0.04 * img_w and r["nwords"] >= 3 and rw > 0.6 * img_w:
            align = "J"
        # Store alignment
        r["align"] = align
        # Bold is not estimated for scans
        r["bold"] = 0
    # Return rows plus page-level statistics
    return rows, {"left": left, "right": right, "body_pt": body_pt, "ref_h": ref_h}


# Builds Markdown pipe-table text for a detected ruled table from OCR words
def table_markdown_from_words(table, words):
    # Column and row boundaries in pixels
    xs, ys = table["xs"], table["ys"]
    # Number of columns and rows between boundaries
    ncols, nrows = len(xs) - 1, len(ys) - 1
    # Cell text buckets
    cells = [[[] for _ in range(ncols)] for _ in range(nrows)]
    # Assign each word to the cell containing its centre
    for w in words:
        # Word centre
        cx, cy = (w["x0"] + w["x1"]) / 2.0, (w["y0"] + w["y1"]) / 2.0
        # Skip words outside the table body
        if not (xs[0] <= cx <= xs[-1] and ys[0] <= cy <= ys[-1]):
            continue
        # Find the column index
        ci = max(0, min(ncols - 1, sum(1 for x in xs[1:-1] if cx > x)))
        # Find the row index
        ri = max(0, min(nrows - 1, sum(1 for y in ys[1:-1] if cy > y)))
        # Append the word to its cell
        cells[ri][ci].append(w)
    # Render rows
    out = []
    # Iterate over rows
    for ri, row in enumerate(cells):
        # Join words in reading order within each cell
        texts = [" ".join(w["text"] for w in sorted(c, key=lambda a: (round(a["y0"] / 20), a["x0"]))) for c in row]
        # Append the pipe row
        out.append("| " + " | ".join(t if t else " " for t in texts) + " |")
        # Add the Markdown separator after the header row
        if ri == 0:
            out.append("|" + "|".join("---" for _ in range(ncols)) + "|")
    # Return table lines
    return out


# Builds a structured Markdown draft (Tesseract-only) from rows and tables
def draft_markdown_from_rows(rows, tables, words, stats):
    # Output items as (y, markdown) tuples
    items = []
    # Add each body row
    for r in rows:
        # Skip rows inside tables
        if r["table"] >= 0:
            continue
        # Text with a visible space for split rows
        txt = r["text"].replace("\t", "   ").strip()
        # Skip empty text
        if not txt:
            continue
        # Headings are noticeably larger than body text
        if r["font"] >= stats["body_pt"] * 1.35 and r["align"] == "C":
            # Level-1 heading
            txt = "# " + txt
        # Smaller emphasised headings
        elif r["font"] >= stats["body_pt"] * 1.15 and r["align"] == "C":
            # Level-2 heading
            txt = "## " + txt
        # Record the item
        items.append((r["y0"], txt))
    # Add each table at its vertical position
    for t in tables:
        # Words located inside this table
        tw = [w for w in words if t["x0"] <= (w["x0"] + w["x1"]) / 2.0 <= t["x1"] and t["y0"] <= (w["y0"] + w["y1"]) / 2.0 <= t["y1"]]
        # Add the Markdown table block
        items.append((t["y0"], "\n".join(table_markdown_from_words(t, tw))))
    # Sort by vertical position
    items.sort(key=lambda a: a[0])
    # Join blocks with blank lines
    return "\n\n".join(md for _, md in items)


# Extracts native text layout (rows, tables and Markdown) from a born-digital PDF page
def native_layout(page, lang):
    # Import PyMuPDF lazily
    import pymupdf
    # Page dimensions in points
    pw, ph = float(page.rect.width), float(page.rect.height)
    # Read text blocks sorted in reading order with fonts and bounding boxes
    d = page.get_text("dict", sort=True)
    # Try to detect ruled/aligned tables
    tables = []
    # find_tables exists in recent PyMuPDF versions only
    try:
        # Collect table finder results
        for t in page.find_tables().tables:
            # Extract cell text rows
            data = t.extract()
            # Ignore degenerate one-cell tables
            if data and len(data) >= 2 and max(len(r) for r in data) >= 2:
                # Filter out None entries emitted by PyMuPDF for merged cells
                valid_cells = [c for c in t.cells if c is not None and len(c) >= 4]
                # Skip table if no valid cell bounding boxes were returned
                if not valid_cells:
                    # Continue to next table
                    continue
                # Column boundaries from valid cell rectangles
                xs = sorted({round(c[0], 1) for c in valid_cells} | {round(c[2], 1) for c in valid_cells})
                # Row boundaries from valid cell rectangles
                ys = sorted({round(c[1], 1) for c in valid_cells} | {round(c[3], 1) for c in valid_cells})
                # Store the table
                tables.append({"x0": t.bbox[0], "y0": t.bbox[1], "x1": t.bbox[2], "y1": t.bbox[3],
                               "xs": xs, "ys": ys, "data": data})
    except Exception:
        # Table finding is best-effort
        tables = []
    # Collect text lines with font information
    lines = []
    # Walk through text blocks
    for b in d.get("blocks", []):
        # Skip image blocks
        if b.get("type") != 0:
            continue
        # Walk through lines of the block
        for ln in b.get("lines", []):
            # Concatenate span texts
            spans = [s for s in ln.get("spans", []) if s.get("text", "").strip()]
            # Skip empty lines
            if not spans:
                continue
            # Line text
            text = "".join(s["text"] for s in ln["spans"]).strip()
            # Character-weighted average font size
            tot = sum(len(s["text"]) for s in spans)
            # Weighted size in points
            size = sum(s["size"] * len(s["text"]) for s in spans) / max(1, tot)
            # Bold when most characters use a bold face (flag bit 16 or "Bold" in font name)
            bold_chars = sum(len(s["text"]) for s in spans if (s.get("flags", 0) & 16) or "bold" in s.get("font", "").lower())
            # Store the line
            lines.append({"block": id(b), "x0": ln["bbox"][0], "y0": ln["bbox"][1], "x1": ln["bbox"][2], "y1": ln["bbox"][3],
                          "text": unicodedata.normalize("NFC", text), "size": size, "bold": bold_chars > 0.6 * tot, "table": -1})
    # Assign lines to tables by centre point
    for ln in lines:
        # Line centre
        cx, cy = (ln["x0"] + ln["x1"]) / 2.0, (ln["y0"] + ln["y1"]) / 2.0
        # Compare against table rectangles
        for ti, t in enumerate(tables):
            # Inside this table
            if t["x0"] - 1 <= cx <= t["x1"] + 1 and t["y0"] - 1 <= cy <= t["y1"] + 1:
                # Record membership
                ln["table"] = ti
                # Stop at first match
                break
    # Body lines outside tables
    body = [ln for ln in lines if ln["table"] < 0]
    # Body font size = most common size weighted by characters
    size_votes = {}
    # Accumulate votes
    for ln in body:
        # Round to 0.5 pt buckets
        k = round(ln["size"] * 2) / 2.0
        # Add the character count
        size_votes[k] = size_votes.get(k, 0) + len(ln["text"])
    # Pick the dominant size
    body_pt = max(size_votes, key=size_votes.get) if size_votes else 11.0
    # Page margins from body lines
    left = min((ln["x0"] for ln in body), default=0.0)
    # Right margin from body lines
    right = max((ln["x1"] for ln in body), default=pw)
    # Page centre between margins
    centre = (left + right) / 2.0
    # Scale factor to A4 width for font sizes
    a4 = 595.0 / max(1.0, pw)
    # Items for Markdown output as (y, text)
    items = []
    # Group lines of the same PyMuPDF block into paragraphs
    para = {}
    # Preserve order of first appearance
    order = []
    # Fill paragraph buckets
    for ln in body:
        # Create a bucket for new blocks
        if ln["block"] not in para:
            para[ln["block"]] = []
            order.append(ln["block"])
        # Append the line
        para[ln["block"]].append(ln)
    # Build Markdown for each paragraph block
    for key in order:
        # Lines of the paragraph
        pls = para[key]
        # Join with spaces (Indic and Latin scripts are space separated)
        txt = " ".join(l["text"] for l in pls)
        # Mean font size
        sz = sum(l["size"] for l in pls) / len(pls)
        # All-bold paragraph flag
        allbold = all(l["bold"] for l in pls)
        # Block bounding box
        bx0, bx1 = min(l["x0"] for l in pls), max(l["x1"] for l in pls)
        # Block centre
        bcx = (bx0 + bx1) / 2.0
        # Centred test
        centred = abs(bcx - centre) < 0.03 * pw and (bx0 - left) > 0.05 * pw
        # Heading decisions from size and emphasis
        if sz >= body_pt * 1.4 and len(pls) <= 3:
            # Level-1 heading
            txt = "# " + txt
        elif (sz >= body_pt * 1.15 or (allbold and centred)) and len(pls) <= 3:
            # Level-2 heading
            txt = "## " + txt
        elif allbold:
            # Preserve bold emphasis inline
            txt = "**" + txt + "**"
        # Record by top y
        items.append((min(l["y0"] for l in pls), txt))
    # Add each table as a Markdown block
    for t in tables:
        # Normalise cells (None -> empty, collapse whitespace)
        data = [[" ".join((c or "").split()) for c in r] for r in t["data"]]
        # Number of columns
        n = max(len(r) for r in data)
        # Pad short rows
        data = [r + [""] * (n - len(r)) for r in data]
        # Build Markdown rows
        md = ["| " + " | ".join(c if c else " " for c in data[0]) + " |", "|" + "|".join("---" for _ in range(n)) + "|"]
        # Append body rows
        md += ["| " + " | ".join(c if c else " " for c in r) + " |" for r in data[1:]]
        # Record by table top
        items.append((t["y0"], "\n".join(md)))
    # Sort blocks by vertical position
    items.sort(key=lambda a: a[0])
    # Final draft Markdown
    draft = "\n\n".join(txt for _, txt in items)
    # Convert lines to layout rows normalised later
    rows = []
    # Sort lines in reading order
    for ln in sorted(body, key=lambda a: (round(a["y0"]), a["x0"])):
        # Width of the row
        rw = ln["x1"] - ln["x0"]
        # Center
        cx = (ln["x0"] + ln["x1"]) / 2.0
        # Alignment inference identical to the scan path
        align = "L"
        # Centred rows
        if abs(cx - centre) < 0.03 * pw and (ln["x0"] - left) > 0.05 * pw and (right - ln["x1"]) > 0.05 * pw:
            align = "C"
        # Right-aligned rows
        elif (right - ln["x1"]) < 0.03 * pw and (ln["x0"] - left) > 0.25 * pw:
            align = "R"
        # Wide rows reaching the right margin look justified
        elif ln["x1"] >= right - 0.03 * pw and rw > 0.6 * pw and len(ln["text"].split()) >= 3:
            align = "J"
        # Store the row (pixel-like units are points here)
        rows.append({"x0": ln["x0"], "y0": ln["y0"], "x1": ln["x1"], "y1": ln["y1"], "text": ln["text"], "conf": 100.0,
                     "words": [], "table": -1, "split": -1.0, "nwords": len(ln["text"].split()),
                     "font": max(7.0, min(30.0, round(ln["size"] * a4 * 2.0) / 2.0)), "align": align,
                     "bold": 1 if ln["bold"] else 0})
    # Table row records are converted to normalised space by the caller
    return rows, tables, draft, {"left": left, "right": right, "body_pt": body_pt * a4}, pw, ph


# Splits a dense page into horizontal bands cut inside whitespace gaps outside tables
def plan_bands(rows, tables, img_w, img_h, ref_h, max_dim, n_lines, is_indic=True):
    # Effective glyph height after the whole page is downscaled to a single model frame (handles portrait and landscape)
    full_scale = float(max_dim) / float(max(1, img_w, img_h))
    # Scaled reference line height in pixels
    scaled = ref_h * full_scale
    # Indic vowel matras/nuktas require >=22 px line height; Latin requires >=17 px
    min_scaled_h = 22.0 if is_indic else 17.0
    # Pages with comfortably large glyphs and moderate line count need no slicing
    if scaled >= min_scaled_h and n_lines <= 55:
        return [], "none"
    # Choose two bands for moderate density and three for very dense pages
    n = 2 if (scaled >= (min_scaled_h - 6.0) and n_lines <= 90) else 3
    # Collect vertical extents of body rows and tables sorted by top
    spans = sorted([(r["y0"], r["y1"]) for r in rows if r["table"] < 0] + [(t["y0"], t["y1"]) for t in tables])
    # Compute whitespace gaps between consecutive extents
    gaps = []
    # Track the lowest bottom edge seen so far
    reach = None
    # Walk through the extents
    for y0, y1 in spans:
        # A positive gap exists when the next top is below everything seen so far
        if reach is not None and y0 - reach > max(4.0, 0.25 * ref_h):
            # Record the gap centre
            gaps.append((reach + y0) / 2.0)
        # Update the reach
        reach = y1 if reach is None else max(reach, y1)
    # Choose cuts nearest the equal-split targets, never inside a table
    cuts = []
    # Evaluate each target
    for k in range(1, n):
        # Ideal cut position
        target = k * img_h / float(n)
        # Candidate gaps outside tables, nearest first
        cands = sorted((g for g in gaps if not any(t["y0"] <= g <= t["y1"] for t in tables)), key=lambda g: abs(g - target))
        # Accept the nearest candidate within 18% of page height
        if cands and abs(cands[0] - target) < 0.18 * img_h and (not cuts or cands[0] - cuts[-1] > 0.15 * img_h):
            # Store the cut
            cuts.append(cands[0])
    # No viable cuts means no slicing
    if not cuts:
        return [], "dense-nocut"
    # Build band intervals from cuts with slight overlap (24 px) so edge glyphs are never clipped
    edges = [0.0] + cuts + [float(img_h)]
    # Return intervals and the density reason
    return [(max(0.0, edges[i] - (24.0 if i > 0 else 0.0)), min(float(img_h), edges[i + 1] + (24.0 if i + 1 < len(edges) - 1 else 0.0))) for i in range(len(edges) - 1)], "dense(%d bands)" % (len(edges) - 1)


# Returns True if a Tesseract line contains usable signal rather than low-confidence border noise
def is_clean_hint_line(row):
    # Accept native/bundled rows whose confidence is unknown (-1)
    conf = float(row.get("conf", -1.0))
    # Reject ultra-low-confidence garbage lines that would mislead the Vision AI
    if 0.0 <= conf < 30.0:
        # Low-confidence noise
        return False
    # Strip whitespace for character composition inspection
    txt = row.get("text", "").strip()
    # Skip empty strings
    if not txt:
        # Empty line
        return False
    # Count meaningful letters, combining marks, or digits
    alnum = sum(1 for ch in txt if ch.isdigit() or unicodedata.category(ch)[0] in ("L", "M"))
    # Require at least 2 meaningful characters and >=45% non-punctuation ratio
    return alnum >= 2 and (alnum / float(max(1, len(txt.replace(" ", ""))))) >= 0.45


# Formats rows and tables as clean plain-text grounding hint lines (filtering low-confidence noise)
def hint_text(rows, tables, words, y_lo, y_hi, table_md_cache=None):
    # Collect (y, text) items inside the vertical window
    items = []
    # Body rows
    for r in rows:
        # Skip table rows, noise rows, and rows outside the window
        if r["table"] >= 0 or not (y_lo <= (r["y0"] + r["y1"]) / 2.0 < y_hi) or not is_clean_hint_line(r):
            continue
        # Keep only higher-confidence tokens within partially noisy lines
        ws = r.get("words") or []
        # Filter words when per-word confidences are present
        if ws and any(w.get("conf", -1.0) >= 0 for w in ws):
            # Keep words with confidence >= 35 or unknown (-1)
            kept = [w["text"] for w in ws if w.get("conf", -1.0) < 0 or w["conf"] >= 35.0]
            # Build filtered text string
            line_txt = " ".join(kept).strip()
        else:
            # Use full row text
            line_txt = r["text"].replace("\t", "   ").strip()
        # Add clean line text when non-empty
        if line_txt:
            # Record line at its vertical position
            items.append((r["y0"], line_txt))
    # Tables inside the window
    for ti, t in enumerate(tables):
        # Skip tables outside the window
        if not (y_lo <= (t["y0"] + t["y1"]) / 2.0 < y_hi):
            continue
        # Reuse precomputed table markdown when cached
        if table_md_cache is not None and ti in table_md_cache:
            # Read cached markdown rows
            t_lines = table_md_cache[ti]
        else:
            # Words in this table with reasonable confidence
            tw = [w for w in words if (w.get("conf", -1.0) < 0 or w["conf"] >= 30.0)
                  and t["x0"] <= (w["x0"] + w["x1"]) / 2.0 <= t["x1"] and t["y0"] <= (w["y0"] + w["y1"]) / 2.0 <= t["y1"]]
            # Build table markdown rows
            t_lines = table_markdown_from_words(t, tw)
        # Add table block without separator row
        items.append((t["y0"], "\n".join(l for l in t_lines if not l.startswith("|---"))))
    # Sort and join
    items.sort(key=lambda a: a[0])
    # Return the hint text
    return "\n".join(txt for _, txt in items)


# Main Stage-1 analysis: writes summary.tsv, layout.tsv, hint files, draft.md and band images into outdir
def analyze_page(pdf_path, page_num, image_path, lang, outdir, tessdata_arg=None, tesseract_arg=None, max_dim=1280, doc=None):
    # Import heavy libraries lazily
    import numpy as np
    # Import OpenCV
    import cv2
    # Import PyMuPDF
    import pymupdf
    # Import PIL for band cropping
    from PIL import Image
    # Create the output folder
    os.makedirs(outdir, exist_ok=True)
    # Summary key/value store
    summary = {}
    # Load the page meta written by extract-page (DPI, page size, scan flag) safely
    meta = {}
    # Meta file path next to the image
    mp = image_path + ".meta.json"
    # Read it safely when present
    if os.path.exists(mp):
        # Guard against truncated or malformed sidecar JSON
        try:
            # Open sidecar metadata file
            with open(mp, "r", encoding="utf-8") as f:
                # Parse JSON metadata
                parsed_meta = json.load(f)
                # Ensure parsed payload is a dictionary
                if isinstance(parsed_meta, dict):
                    # Store parsed metadata
                    meta = parsed_meta
        # Ignore corrupted sidecar metadata safely
        except Exception as me:
            # Log sidecar notice
            log("Ignoring corrupt meta.json (%s): %s" % (mp, me))
    # Resolve the effective language for quality checks and Tesseract
    eff_lang = lang if lang in TESS_LANG else "auto"
    # Default native-text extraction outputs when PDF path is unavailable or page is a pure scan
    n_rows, n_tables, n_draft, n_stats, n_pw, n_ph = [], [], "", {}, 595.0, 842.0
    # Default raw native text and quality score
    raw_native, quality = "", 0.0
    # Inspect native PDF text only when a valid PDF path or open document handle is supplied
    has_pdf_source = (doc is not None) or (bool(pdf_path) and os.path.isfile(pdf_path))
    # Perform native PDF inspection safely without crashing in image-only mode
    if has_pdf_source:
        # Track whether we opened the document locally
        owns_doc = doc is None
        # Open PDF when not provided by persistent worker
        if owns_doc:
            # Open PDF document
            doc = pymupdf.open(pdf_path)
        # Ensure PDF document is closed in finally when owned locally
        try:
            # Validate 1-based page number bounds
            if 1 <= page_num <= len(doc):
                # Access 0-based page
                page = doc[page_num - 1]
                # Capture exact page point dimensions
                n_pw, n_ph = max(1.0, float(page.rect.width)), max(1.0, float(page.rect.height))
                # Extract raw native text cheaply first
                raw_native = page.get_text("text") or ""
                # Evaluate native text quality including legacy Indic font detection
                quality = native_text_quality(raw_native, eff_lang, page=page)
                # Run expensive native_layout + find_tables ONLY when trustworthy native text exists
                if len(raw_native.strip()) >= 40 and quality >= 0.55:
                    # Extract exact native layout, tables, and Markdown
                    n_rows, n_tables, n_draft, n_stats, n_pw, n_ph = native_layout(page, lang)
        finally:
            # Close locally opened PDF handle
            if owns_doc and doc is not None:
                # Release PDF handle
                doc.close()
    # Image coverage and character counts from meta or live extraction
    coverage = float(meta.get("coverage", 0.0))
    # Number of native characters
    nchars = int(meta.get("nativeChars", len(raw_native.strip())))
    # Classify the page source
    if nchars >= 120 and quality >= 0.55 and coverage < 0.5 and (n_rows or n_tables):
        # Born-digital page with a trustworthy text layer
        mode = "digital"
    elif nchars >= 40 and quality >= 0.55:
        # Scan with an embedded (possibly earlier OCR) text layer
        mode = "scan_text_layer"
    else:
        # Pure scan or unusable/garbled text layer
        mode = "scan"
    # Record mode and native diagnostics
    summary.update({"mode": mode, "nativeChars": nchars, "nativeQuality": round(quality, 3), "coverage": coverage})
    # Native text hint file for scans with a text layer
    if mode == "scan_text_layer":
        # Write the noisy native text hint
        with open(os.path.join(outdir, "hint_native.txt"), "w", encoding="utf-8") as f:
            # Store normalised native text
            f.write(unicodedata.normalize("NFC", raw_native.strip()))
    # Image dimensions come from meta (when both imgW and imgH exist) or the image file itself
    if "imgW" in meta and "imgH" in meta and int(meta["imgW"]) > 0 and int(meta["imgH"]) > 0:
        # Read dimensions from metadata
        img_w, img_h = int(meta["imgW"]), int(meta["imgH"])
    else:
        # Open the image to read dimensions safely
        with Image.open(image_path) as im0:
            # Extract pixel width and height
            img_w, img_h = im0.size
    # Rendering DPI and page size in points (guarded against zero)
    dpi = max(72.0, float(meta.get("dpi", 250) or 250))
    # Page width in points (fall back to native layout page width)
    page_w = max(1.0, float(meta.get("pageWpt", n_pw) or n_pw))
    # Page height in points
    page_h = max(1.0, float(meta.get("pageHpt", n_ph) or n_ph))
    # Prepare containers shared by both modes
    rows, tables, words, stats, draft = [], [], [], {}, ""
    # Cache per-table markdown rows so table_markdown_from_words is computed only once per table
    table_md_cache = {}
    # Tesseract bookkeeping
    tess_mode, tess_conf = "none", -1.0
    # Track whether script is Indic for band height threshold
    is_indic_script = (eff_lang != "en")
    # Digital pages use exact native geometry and text
    if mode == "digital":
        # Native rows and tables
        rows, tables, draft, stats = n_rows, n_tables, n_draft, n_stats
        # Denominators convert points to fractions
        dw, dh = max(1.0, float(n_pw)), max(1.0, float(n_ph))
        # Digital pages do not need Tesseract
        tess_mode = "skipped(native)"
    else:
        # Resolve Tesseract resources
        tessdata = find_tessdata(tessdata_arg)
        # Locate the executable
        exe = find_tesseract_exe(tesseract_arg)
        # Load the page image as grayscale using Unicode-safe reader (handles non-ASCII Windows paths)
        gray = cv2_imread_unicode(image_path, cv2.IMREAD_GRAYSCALE, cv2, np)
        # Detect ruled tables and obtain the rule mask when image loaded cleanly
        tables, rule_mask = detect_tables(gray, dpi, cv2, np) if gray is not None else ([], None)
        # Image handed to Tesseract (rules whitened so cell text is read cleanly)
        ocr_path = image_path
        # Whiten rules when tables exist and save uncompressed BMP for fast zero-zlib I/O
        if tables and gray is not None and rule_mask is not None:
            # Copy the grayscale page
            clean = gray.copy()
            # Erase the thin rule pixels
            clean[rule_mask > 0] = 255
            # Save cleaned image as uncompressed BMP (5x faster than zlib PNG)
            bmp_path = os.path.join(outdir, "ocr_input.bmp")
            # Write cleanly via Unicode-safe writer
            if cv2_imwrite_unicode(bmp_path, clean, cv2, ext=".bmp"):
                # Point Tesseract at cleaned BMP
                ocr_path = bmp_path
        # Pick the Tesseract language string
        use_lang = lang if lang in TESS_LANG else "auto"
        # Refine auto-detection with Tesseract OSD or the native text layer
        if use_lang == "auto":
            # Prefer the native text layer when present
            if mode == "scan_text_layer":
                use_lang = detect_script_lang(raw_native)
            # Otherwise run OSD (needs tesseract.exe)
            elif exe and tessdata:
                # Query script and coarse 90/180/270 orientation
                det_lang, _rot = osd_info(exe, image_path, tessdata)
                # Fall back to Hindi when script detection is inconclusive
                use_lang = det_lang or "hi"
            # Default to Hindi
            else:
                use_lang = "hi"
        # Update Indic script flag for band slicing
        is_indic_script = (use_lang != "en")
        # Final Tesseract language string
        tess_langs = TESS_LANG.get(use_lang, "hin+eng")
        # Run Tesseract if models exist
        if tessdata:
            # Prefer the executable (confidences available)
            if exe:
                # Run TSV OCR with PSM 3 (auto page segmentation) and explicit DPI
                words = tesseract_words_exe(exe, ocr_path, tess_langs, tessdata, psm=3, dpi=dpi)
                # Record the mode
                tess_mode = "exe"
            else:
                # Fall back to the Tesseract bundled in PyMuPDF
                words = tesseract_words_bundled(ocr_path, tess_langs, tessdata)
                # Record the mode
                tess_mode = "bundled"
        # Record the language actually used
        summary["tessLang"] = tess_langs
        # Group words into lines
        lines = group_lines(words)
        # Build layout rows
        rows, stats = build_rows(lines, tables, img_w, img_h, dpi, page_w, use_lang)
        # Mean confidence of known word confidences
        confs = [w["conf"] for w in words if w["conf"] >= 0]
        # Store the mean confidence
        tess_conf = (sum(confs) / len(confs)) if confs else -1.0
        # Precompute markdown rows for each table once to avoid redundant O(tables*words) scans
        for ti, t in enumerate(tables):
            # Filter words inside table bounds
            tw = [w for w in words if t["x0"] <= (w["x0"] + w["x1"]) / 2.0 <= t["x1"] and t["y0"] <= (w["y0"] + w["y1"]) / 2.0 <= t["y1"]]
            # Cache markdown rows
            table_md_cache[ti] = table_markdown_from_words(t, tw)
        # Draft Markdown from Tesseract and the table grid
        draft = draft_markdown_from_rows(rows, tables, words, stats)
        # Normalisation denominators are image pixels
        dw, dh = max(1.0, float(img_w)), max(1.0, float(img_h))
    # Count total lines including table rows so dense table-only pages also trigger banding
    table_row_count = sum(max(0, len(t.get("ys", [])) - 1) for t in tables)
    # Total visual lines on the page
    n_lines = len([r for r in rows if r["table"] < 0]) + table_row_count
    # Plan bands for dense scans only
    bands, why = ([], "digital") if mode == "digital" else plan_bands(rows, tables, img_w, img_h, stats.get("ref_h", 40.0), max_dim, n_lines, is_indic=is_indic_script)
    # Persist summary fields
    summary.update({"tesseract": tess_mode, "tessConf": round(tess_conf, 1), "imgW": img_w, "imgH": img_h, "dpi": int(dpi),
                    "skew": meta.get("skew", 0.0), "rows": len(rows), "tables": len(tables), "bands": len(bands),
                    "density": why, "bodyPt": round(stats.get("body_pt", 11.0), 1), "pageWpt": round(page_w, 1),
                    "pageHpt": round(page_h, 1), "normalized": int(bool(meta.get("normalized", False)))})
    # Fractions helper with safe non-zero denominator
    fx = lambda v: "%.5f" % (v / max(1.0, float(dw)))
    # Vertical fractions helper with safe non-zero denominator
    fy = lambda v: "%.5f" % (v / max(1.0, float(dh)))
    # Write the layout file
    with open(os.path.join(outdir, "layout.tsv"), "w", encoding="utf-8", newline="\n") as f:
        # PAGE header record with normalised margins and body size
        f.write("PAGE\t%s\t%s\t%s\t%s\t%s\n" % (fx(stats.get("left", 0)), fx(stats.get("right", dw)), "%.2f" % stats.get("body_pt", 11.0),
                                                 "%.1f" % page_w, "%.1f" % page_h))
        # Table records
        for ti, t in enumerate(tables):
            # Column boundary fractions
            cols = ",".join(fx(x) for x in t["xs"])
            # Row boundary fractions
            rws = ",".join(fy(y) for y in t["ys"])
            # Emit the table record (8 tab fields: T, ti, x0, y0, x1, y1, cols, rws)
            f.write("T\t%d\t%s\t%s\t%s\t%s\t%s\t%s\n" % (ti, fx(t["x0"]), fy(t["y0"]), fx(t["x1"]), fy(t["y1"]), cols, rws))
        # Track words already emitted via body rows so table words can also be emitted for numeric self-verification
        emitted_word_ids = set()
        # Row records and their words
        for ri, r in enumerate(rows):
            # Split position fraction (-1 when none)
            split = fx(r["split"]) if r["split"] >= 0 else "-1"
            # Emit the row record
            f.write("L\t%d\t%s\t%s\t%s\t%s\t%.1f\t%.1f\t%d\t%s\t%s\t%d\t%s\n" % (
                ri, fx(r["x0"]), fy(r["y0"]), fx(r["x1"]), fy(r["y1"]), r["font"], r["conf"], r["bold"], r["align"], split,
                r["table"], tsv_escape(r["text"])))
            # Emit word records for scan rows (used for numeric verification crops)
            for w in r["words"]:
                # Mark word object emitted
                emitted_word_ids.add(id(w))
                # Word record: row index, geometry, confidence and text
                f.write("W\t%d\t%s\t%s\t%s\t%s\t%.1f\t%s\n" % (ri, fx(w["x0"]), fy(w["y0"]), fx(w["x1"]), fy(w["y1"]), w["conf"], tsv_escape(w["text"])))
        # Also emit word records for table cells (row index -1) so numeric verification catches table dates & amounts
        for w in words:
            # Emit any remaining words inside tables
            if id(w) not in emitted_word_ids:
                # Word record for table cell word
                f.write("W\t-1\t%s\t%s\t%s\t%s\t%.1f\t%s\n" % (fx(w["x0"]), fy(w["y0"]), fx(w["x1"]), fy(w["y1"]), w["conf"], tsv_escape(w["text"])))
    # Write the Markdown draft
    with open(os.path.join(outdir, "draft.md"), "w", encoding="utf-8", newline="\n") as f:
        # Store draft text
        f.write(draft)
    # Write the full-page filtered Tesseract hint
    with open(os.path.join(outdir, "hint_tess.txt"), "w", encoding="utf-8", newline="\n") as f:
        # Store filtered plain text hint
        f.write(hint_text(rows, tables, words, 0, dh + 1, table_md_cache) if mode != "digital" else "")
    # Write bands and their hints
    with open(os.path.join(outdir, "bands.tsv"), "w", encoding="utf-8", newline="\n") as f:
        # Only slice when bands were planned
        if bands:
            # Open the page image once
            with Image.open(image_path) as im:
                # Convert to RGB once so RGBA/P inputs never crash JPEG export
                im_rgb = im.convert("RGB")
                # Create each band
                for bi, (y0, y1) in enumerate(bands):
                    # Crop the band (full width)
                    crop = im_rgb.crop((0, int(y0), im_rgb.width, int(y1)))
                    # Band image path
                    bp = os.path.join(outdir, "band_%d.jpg" % bi)
                    # Save as high-quality JPEG
                    crop.save(bp, "JPEG", quality=92)
                    # Band hint path
                    hp = os.path.join(outdir, "band_%d_hint.txt" % bi)
                    # Write the hint restricted to this band
                    with open(hp, "w", encoding="utf-8", newline="\n") as hf:
                        # Store band hint text
                        hf.write(hint_text(rows, tables, words, y0, y1, table_md_cache))
                    # Emit band record with fractional extents
                    f.write("%d\t%s\t%s\t%s\t%s\n" % (bi, fy(y0), fy(y1), bp, hp))
    # Write summary key/value lines
    with open(os.path.join(outdir, "summary.tsv"), "w", encoding="utf-8", newline="\n") as f:
        # One key/value per line
        for k, v in summary.items():
            # Emit the pair
            f.write("%s\t%s\n" % (k, v))
    # Return the summary for CLI printing
    return summary


# Crops zoomed regions (fractional boxes) from the page image for numeric verification
def crop_boxes(image_path, boxes, outdir, max_w=1344, min_h=96):
    # Import PIL
    from PIL import Image
    # Create the output folder
    os.makedirs(outdir, exist_ok=True)
    # Collected output paths
    out = []
    # Open the page image
    with Image.open(image_path) as im:
        # Image size
        w, h = im.size
        # Crop each box
        for i, (x0, y0, x1, y1) in enumerate(boxes):
            # Convert fractions to clamped pixel coordinates
            px0, py0 = max(0, int(x0 * w)), max(0, int(y0 * h))
            # Right and bottom edges
            px1, py1 = min(w, int(x1 * w) + 1), min(h, int(y1 * h) + 1)
            # Skip degenerate boxes
            if px1 - px0 < 4 or py1 - py0 < 4:
                out.append("")
                continue
            # Crop the region
            c = im.crop((px0, py0, px1, py1))
            # Upscale so small text becomes at least min_h tall, capped by max_w
            s = max(1.0, min(4.0, min_h / float(c.height)))
            # Respect the maximum width
            s = min(s, max_w / float(c.width)) if c.width * s > max_w else s
            # Resize with Lanczos
            if abs(s - 1.0) > 0.01:
                c = c.resize((max(1, int(c.width * s)), max(1, int(c.height * s))), Image.Resampling.LANCZOS)
            # Output path
            p = os.path.join(outdir, "crop_%d.jpg" % i)
            # Save the crop
            c.convert("RGB").save(p, "JPEG", quality=94)
            # Record the path
            out.append(p)
    # Return crop paths
    return out
