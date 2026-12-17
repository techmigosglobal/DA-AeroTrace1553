"""Layout-aware PDF parsing, OCR fallback, normalization, and section-aware chunking."""

from __future__ import annotations

import re
import statistics
import uuid
from collections import Counter
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable

import pymupdf as fitz  # PyMuPDF

_OCR_ENGINE: Any = None


def _get_ocr_engine() -> Any:
    """Lazily initialize RapidOCR only when a scanned page is encountered."""
    global _OCR_ENGINE
    if _OCR_ENGINE is None:
        from rapidocr_onnxruntime import RapidOCR

        _OCR_ENGINE = RapidOCR()
    return _OCR_ENGINE


@dataclass
class ParsedBlock:
    page_number: int
    text: str
    element_type: str  # 'heading' | 'paragraph' | 'table' | 'ocr'
    section_path: str
    bbox: list[float]  # [x0, y0, x1, y1] in normalized 0..1 page coordinates


@dataclass
class ParsedDocument:
    page_count: int
    pages: list[dict[str, Any]]
    blocks: list[ParsedBlock] = field(default_factory=list)


def _estimate_tokens(text: str) -> int:
    return max(1, len(text) // 4)


def _clean_text(text: str) -> str:
    # Fix soft-hyphen line breaks and collapse excessive whitespace
    text = re.sub(r"(\w)-\s*\n\s*(\w)", r"\1\2", text)
    text = re.sub(r"[ \t]+", " ", text)
    text = re.sub(r"\n{3,}", "\n\n", text)
    return text.strip()


def _extract_tables_markdown(page: fitz.Page) -> list[tuple[str, list[float]]]:
    """Extract tables as Markdown with normalized bounding boxes."""
    tables_out: list[tuple[str, list[float]]] = []
    try:
        finder = page.find_tables()
        rect = page.rect
        w, h = max(rect.width, 1.0), max(rect.height, 1.0)
        for tbl in getattr(finder, "tables", []):
            rows = tbl.extract()
            if not rows or len(rows) < 2:
                continue
            md_lines: list[str] = []
            for idx, row in enumerate(rows):
                cells = [str(c or "").replace("\n", " ").strip() for c in row]
                md_lines.append("| " + " | ".join(cells) + " |")
                if idx == 0:
                    md_lines.append("| " + " | ".join("---" for _ in cells) + " |")
            x0, y0, x1, y1 = tbl.bbox
            norm_bbox = [round(x0 / w, 4), round(y0 / h, 4), round(x1 / w, 4), round(y1 / h, 4)]
            tables_out.append(("\n".join(md_lines), norm_bbox))
    except Exception:
        pass
    return tables_out


def _run_ocr_on_page(page: fitz.Page) -> tuple[str, float, list[list[float]]]:
    """Render page to image and run RapidOCR."""
    try:
        pix = page.get_pixmap(dpi=200)
        img_bytes = pix.tobytes("png")
        ocr = _get_ocr_engine()
        result, _ = ocr(img_bytes)
        if not result:
            return "", 0.0, []
        lines: list[str] = []
        confs: list[float] = []
        boxes: list[list[float]] = []
        w, h = max(float(pix.width), 1.0), max(float(pix.height), 1.0)
        for item in result:
            box, txt, conf = item[0], str(item[1]).strip(), float(item[2])
            if txt:
                lines.append(txt)
                confs.append(conf)
                xs = [p[0] for p in box]
                ys = [p[1] for p in box]
                boxes.append([
                    round(min(xs) / w, 4),
                    round(min(ys) / h, 4),
                    round(max(xs) / w, 4),
                    round(max(ys) / h, 4),
                ])
        avg_conf = sum(confs) / len(confs) if confs else 0.0
        return "\n".join(lines), avg_conf, boxes
    except Exception:
        return "", 0.0, []


def parse_pdf(
    pdf_path: Path,
    progress_cb: Callable[[int, str], None] | None = None,
) -> ParsedDocument:
    """Parse a PDF with layout awareness, table extraction, and OCR fallback."""
    doc = fitz.open(str(pdf_path))
    page_count = len(doc)

    # First pass: collect font sizes to detect headings reliably
    font_sizes: list[float] = []
    for pno in range(min(page_count, 25)):
        page = doc[pno]
        d = page.get_text("dict")
        for b in d.get("blocks", []):
            if b.get("type") != 0:
                continue
            for line in b.get("lines", []):
                for span in line.get("spans", []):
                    if span.get("text", "").strip():
                        font_sizes.append(float(span.get("size", 11.0)))

    body_font_size = statistics.median(font_sizes) if font_sizes else 11.0
    heading_threshold = body_font_size * 1.18

    raw_pages: list[dict[str, Any]] = []
    top_bottom_candidates: list[str] = []

    # Collect per-page blocks
    per_page_blocks: list[list[dict[str, Any]]] = []
    for idx in range(page_count):
        if progress_cb and idx % 3 == 0:
            pct = 10 + int(45 * (idx + 1) / max(page_count, 1))
            progress_cb(pct, f"Parsing page {idx + 1}/{page_count}")

        page = doc[idx]
        rect = page.rect
        pw, ph = max(rect.width, 1.0), max(rect.height, 1.0)
        page_dict = page.get_text("dict")
        page_blocks: list[dict[str, Any]] = []

        for b in page_dict.get("blocks", []):
            if b.get("type") != 0:
                continue
            lines_text: list[str] = []
            block_sizes: list[float] = []
            is_bold = False
            for line in b.get("lines", []):
                span_texts: list[str] = []
                for span in line.get("spans", []):
                    t = span.get("text", "")
                    if t:
                        span_texts.append(t)
                        block_sizes.append(float(span.get("size", body_font_size)))
                        if span.get("flags", 0) & 16:  # bold flag
                            is_bold = True
                joined = "".join(span_texts).strip()
                if joined:
                    lines_text.append(joined)
            text = _clean_text("\n".join(lines_text))
            if not text:
                continue
            x0, y0, x1, y1 = b["bbox"]
            norm_bbox = [round(x0 / pw, 4), round(y0 / ph, 4), round(x1 / pw, 4), round(y1 / ph, 4)]
            avg_sz = sum(block_sizes) / len(block_sizes) if block_sizes else body_font_size
            is_heading = (avg_sz >= heading_threshold or (is_bold and len(text) < 120 and "\n" not in text))
            page_blocks.append(
                {
                    "text": text,
                    "bbox": norm_bbox,
                    "is_heading": is_heading,
                    "element_type": "heading" if is_heading else "paragraph",
                }
            )
            if norm_bbox[1] < 0.09 or norm_bbox[3] > 0.91:
                if len(text) < 120:
                    top_bottom_candidates.append(text)

        # Extract tables
        tables = _extract_tables_markdown(page)
        for tbl_md, tbl_bbox in tables:
            page_blocks.append(
                {
                    "text": tbl_md,
                    "bbox": tbl_bbox,
                    "is_heading": False,
                    "element_type": "table",
                }
            )

        # OCR fallback if page is scanned / almost empty
        total_chars = sum(len(pb["text"]) for pb in page_blocks)
        ocr_used = False
        ocr_conf = 1.0
        if total_chars < 30:
            ocr_text, ocr_conf, ocr_boxes = _run_ocr_on_page(page)
            if ocr_text.strip():
                ocr_used = True
                merged_box = [0.05, 0.05, 0.95, 0.95]
                if ocr_boxes:
                    merged_box = [
                        min(b[0] for b in ocr_boxes),
                        min(b[1] for b in ocr_boxes),
                        max(b[2] for b in ocr_boxes),
                        max(b[3] for b in ocr_boxes),
                    ]
                page_blocks.append(
                    {
                        "text": _clean_text(ocr_text),
                        "bbox": merged_box,
                        "is_heading": False,
                        "element_type": "ocr",
                    }
                )

        per_page_blocks.append(page_blocks)
        raw_pages.append(
            {
                "page_number": idx + 1,
                "text": "\n\n".join(pb["text"] for pb in page_blocks),
                "ocr_used": ocr_used,
                "ocr_confidence": ocr_conf,
            }
        )

    doc.close()

    # Strip repeated headers/footers appearing on >= 40% of pages (when >= 4 pages)
    repeated_hf: set[str] = set()
    if page_count >= 4:
        counts = Counter(top_bottom_candidates)
        threshold = max(3, int(page_count * 0.4))
        repeated_hf = {txt for txt, cnt in counts.items() if cnt >= threshold}

    # Build final ordered ParsedBlocks with section_path tracking
    current_section = "Document Start"
    parsed_blocks: list[ParsedBlock] = []
    for idx, p_blocks in enumerate(per_page_blocks):
        page_num = idx + 1
        # Sort top-to-bottom, left-to-right
        p_blocks.sort(key=lambda b: (round(b["bbox"][1], 2), b["bbox"][0]))
        kept_texts: list[str] = []
        for pb in p_blocks:
            if pb["text"] in repeated_hf:
                continue
            if pb["element_type"] == "heading":
                current_section = pb["text"][:140]
            parsed_blocks.append(
                ParsedBlock(
                    page_number=page_num,
                    text=pb["text"],
                    element_type=pb["element_type"],
                    section_path=current_section,
                    bbox=pb["bbox"],
                )
            )
            kept_texts.append(pb["text"])
        raw_pages[idx]["text"] = "\n\n".join(kept_texts)

    return ParsedDocument(page_count=page_count, pages=raw_pages, blocks=parsed_blocks)


def chunk_parsed_document(
    parsed: ParsedDocument,
    max_tokens: int = 420,
    overlap_tokens: int = 60,
) -> list[dict[str, Any]]:
    """Group parsed blocks into section-aware, coherent chunks with metadata."""
    chunks: list[dict[str, Any]] = []
    buf_blocks: list[ParsedBlock] = []
    buf_tokens = 0

    def _flush() -> None:
        nonlocal buf_blocks, buf_tokens
        if not buf_blocks:
            return
        text = "\n\n".join(b.text for b in buf_blocks).strip()
        if not text:
            buf_blocks = []
            buf_tokens = 0
            return
        chunks.append(
            {
                "id": str(uuid.uuid4()),
                "chunk_index": len(chunks),
                "page_start": buf_blocks[0].page_number,
                "page_end": buf_blocks[-1].page_number,
                "section_path": buf_blocks[0].section_path,
                "element_type": "table"
                if any(b.element_type == "table" for b in buf_blocks)
                else buf_blocks[0].element_type,
                "text": text,
                "token_count": _estimate_tokens(text),
                "bboxes": [{"page": b.page_number, "bbox": b.bbox} for b in buf_blocks],
            }
        )
        # Keep tail overlap (excluding giant tables) for continuity
        overlap: list[ParsedBlock] = []
        ov_tok = 0
        for b in reversed(buf_blocks):
            if b.element_type == "table":
                break
            bt = _estimate_tokens(b.text)
            if ov_tok + bt <= overlap_tokens:
                overlap.insert(0, b)
                ov_tok += bt
            else:
                break
        buf_blocks = overlap
        buf_tokens = ov_tok

    for block in parsed.blocks:
        bt = _estimate_tokens(block.text)
        # Flush on section heading change so distinct sections stay cleanly separated
        if buf_blocks and block.element_type == "heading":
            has_body = any(b.element_type != "heading" for b in buf_blocks)
            if has_body or buf_tokens >= 25:
                _flush()
                buf_blocks = []
                buf_tokens = 0

        # If adding this block exceeds max_tokens, flush first
        if buf_blocks and (buf_tokens + bt > max_tokens):
            _flush()

        # If a single block is oversized (e.g., huge OCR block or long paragraph), split cleanly on sentences
        if bt > max_tokens and block.element_type != "table":
            sentences = re.split(r"(?<=[.!?])\s+", block.text)
            sub_parts: list[str] = []
            sub_tok = 0
            for sent in sentences:
                st = _estimate_tokens(sent)
                if sub_parts and sub_tok + st > max_tokens:
                    chunks.append(
                        {
                            "id": str(uuid.uuid4()),
                            "chunk_index": len(chunks),
                            "page_start": block.page_number,
                            "page_end": block.page_number,
                            "section_path": block.section_path,
                            "element_type": block.element_type,
                            "text": " ".join(sub_parts).strip(),
                            "token_count": sub_tok,
                            "bboxes": [{"page": block.page_number, "bbox": block.bbox}],
                        }
                    )
                    sub_parts = sub_parts[-2:] if len(sub_parts) > 2 else []
                    sub_tok = sum(_estimate_tokens(s) for s in sub_parts)
                sub_parts.append(sent)
                sub_tok += st
            if sub_parts:
                buf_blocks.append(
                    ParsedBlock(
                        page_number=block.page_number,
                        text=" ".join(sub_parts).strip(),
                        element_type=block.element_type,
                        section_path=block.section_path,
                        bbox=block.bbox,
                    )
                )
                buf_tokens += sub_tok
        else:
            buf_blocks.append(block)
            buf_tokens += bt

    _flush()
    return chunks
