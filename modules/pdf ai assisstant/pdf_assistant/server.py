"""Local FastAPI server powering the desktop PDF assistant UI."""

from __future__ import annotations

import hashlib
import json
import threading
import uuid
from pathlib import Path
from typing import Any

import pymupdf as fitz
from fastapi import FastAPI, File, HTTPException, UploadFile
from fastapi.middleware.cors import CORSMiddleware
from fastapi.responses import FileResponse, Response, StreamingResponse
from fastapi.staticfiles import StaticFiles
from pydantic import BaseModel

from .config import AppSettings, get_resource_path, load_settings, save_settings
from .llm_client import UnifiedLLMClient, prewarm_embedded_models
from .pdf_parser import chunk_parsed_document, parse_pdf
from .rag_engine import RAGEngine
from .storage import LocalStorage

MAX_PDF_BYTES = 100 * 1024 * 1024  # 100 MB safety limit

storage = LocalStorage()
app = FastAPI(title="Intelligent PDF Assistant", version="1.2.0")

app.add_middleware(
    CORSMiddleware,
    allow_origins=["*"],
    allow_methods=["*"],
    allow_headers=["*"],
)

UI_DIR = get_resource_path("pdf_assistant/ui")
if UI_DIR.exists():
    app.mount("/static", StaticFiles(directory=str(UI_DIR)), name="static")

if load_settings().provider == "embedded":
    threading.Thread(target=prewarm_embedded_models, daemon=True).start()


def _ingest_document_worker(doc_id: str, pdf_path: Path) -> None:
    """Background worker: parse PDF, run OCR if needed, chunk, embed, and mark ready."""
    try:
        storage.update_document_status(doc_id, status="processing", progress=10, stage="Parsing PDF layout")
        parsed = parse_pdf(
            pdf_path,
            progress_cb=lambda pct, stage: storage.update_document_status(
                doc_id, progress=pct, stage=stage
            ),
        )
        storage.save_pages(doc_id, parsed.pages)

        storage.update_document_status(
            doc_id, progress=65, stage="Chunking sections", page_count=parsed.page_count
        )
        chunks = chunk_parsed_document(parsed)

        storage.update_document_status(doc_id, progress=80, stage="Creating semantic embeddings")
        settings = load_settings()
        llm = UnifiedLLMClient(settings)
        vectors = llm.embed_texts([c["text"] for c in chunks])
        if vectors and len(vectors) == len(chunks):
            for c, vec in zip(chunks, vectors):
                c["embedding"] = vec

        storage.save_chunks(doc_id, chunks)
        storage.update_document_status(
            doc_id,
            status="ready",
            progress=100,
            stage="Ready",
            page_count=parsed.page_count,
        )
    except Exception as exc:
        storage.update_document_status(
            doc_id,
            status="error",
            progress=0,
            stage="Failed",
            error_message=str(exc),
        )


class ChatRequest(BaseModel):
    document_id: str
    conversation_id: str | None = None
    query: str


class NewConversationRequest(BaseModel):
    document_id: str
    title: str = "New Chat"


@app.get("/")
def serve_index() -> FileResponse:
    index_file = UI_DIR / "index.html"
    if not index_file.exists():
        raise HTTPException(status_code=404, detail="UI assets not found")
    return FileResponse(str(index_file))


@app.get("/api/health")
def health() -> dict[str, str]:
    return {"status": "ok"}


@app.get("/api/ollama/status")
def ollama_status() -> dict[str, Any]:
    """Check local Ollama availability and auto-select an installed model if needed."""
    s = load_settings()
    llm = UnifiedLLMClient(s)
    status = llm.check_ollama_status()
    if status.get("running") and status.get("chat_models"):
        chat_models = status["chat_models"]
        # Auto-select first installed chat model if configured one isn't present
        if s.ollama_model not in chat_models and not any(
            m.startswith(s.ollama_model + ":") for m in chat_models
        ):
            s.ollama_model = chat_models[0]
            save_settings(s)
            status["configured_chat"] = s.ollama_model
    if status.get("running") and status.get("embed_models"):
        embed_models = status["embed_models"]
        if s.ollama_embed_model not in embed_models and not any(
            m.startswith(s.ollama_embed_model + ":") for m in embed_models
        ):
            s.ollama_embed_model = embed_models[0]
            save_settings(s)
            status["configured_embed"] = s.ollama_embed_model
    return status


@app.get("/api/settings")
def get_settings() -> dict[str, Any]:
    s = load_settings()
    data = s.model_dump()
    # Mask keys slightly for UI display while returning presence flag
    data["has_openai_key"] = bool(s.openai_api_key.strip())
    data["has_gemini_key"] = bool(s.gemini_api_key.strip())
    return data


@app.post("/api/settings")
def update_settings(new_settings: AppSettings) -> dict[str, Any]:
    save_settings(new_settings)
    return {"status": "saved", "provider": new_settings.provider}


@app.get("/api/documents")
def list_documents() -> list[dict[str, Any]]:
    return storage.list_documents()


@app.post("/api/documents")
async def upload_document(file: UploadFile = File(...)) -> dict[str, Any]:
    if not file.filename or not file.filename.lower().endswith(".pdf"):
        raise HTTPException(status_code=400, detail="Only PDF files are supported.")
    content = await file.read()
    if len(content) > MAX_PDF_BYTES:
        raise HTTPException(status_code=400, detail="PDF exceeds 100 MB limit.")
    if not content.startswith(b"%PDF"):
        raise HTTPException(status_code=400, detail="Invalid PDF file signature.")

    doc_id = str(uuid.uuid4())
    safe_name = Path(file.filename).name
    dest_path = storage.pdfs_dir / f"{doc_id}.pdf"
    dest_path.write_bytes(content)
    file_hash = hashlib.sha256(content).hexdigest()

    doc = storage.create_document(doc_id, safe_name, dest_path, file_hash)
    thread = threading.Thread(
        target=_ingest_document_worker,
        args=(doc_id, dest_path),
        daemon=True,
    )
    thread.start()
    return doc


@app.post("/api/documents/{doc_id}/reembed")
def reembed_document(doc_id: str) -> dict[str, str]:
    """Recompute dense embeddings for an existing document (e.g., after adding an API key)."""
    doc = storage.get_document(doc_id)
    if not doc:
        raise HTTPException(status_code=404, detail="Document not found")
    chunks = storage.get_chunks(doc_id)
    if not chunks:
        return {"status": "empty"}
    settings = load_settings()
    llm = UnifiedLLMClient(settings)
    vectors = llm.embed_texts([c["text"] for c in chunks])
    if not vectors or len(vectors) != len(chunks):
        raise HTTPException(status_code=400, detail="Could not generate embeddings. Check provider/API key.")
    storage.update_chunk_embeddings(doc_id, {c["id"]: v for c, v in zip(chunks, vectors)})
    return {"status": "ok"}


@app.delete("/api/documents/{doc_id}")
def delete_document(doc_id: str) -> dict[str, bool]:
    deleted = storage.delete_document(doc_id)
    if not deleted:
        raise HTTPException(status_code=404, detail="Document not found")
    return {"deleted": True}


@app.get("/api/documents/{doc_id}/pages/{page_num}/image")
def render_page_image(doc_id: str, page_num: int, zoom: float = 1.8) -> Response:
    doc = storage.get_document(doc_id)
    if not doc:
        raise HTTPException(status_code=404, detail="Document not found")
    pdf_path = Path(doc["file_path"])
    if not pdf_path.exists():
        raise HTTPException(status_code=404, detail="PDF file missing on disk")
    zoom = max(0.8, min(3.0, zoom))
    pdf = fitz.open(str(pdf_path))
    try:
        if page_num < 1 or page_num > len(pdf):
            raise HTTPException(status_code=404, detail="Page out of range")
        page = pdf[page_num - 1]
        pix = page.get_pixmap(matrix=fitz.Matrix(zoom, zoom))
        return Response(content=pix.tobytes("png"), media_type="image/png")
    finally:
        pdf.close()


@app.post("/api/conversations")
def create_conversation(req: NewConversationRequest) -> dict[str, Any]:
    return storage.create_conversation(req.document_id, req.title)


@app.get("/api/documents/{doc_id}/conversations")
def list_document_conversations(doc_id: str) -> list[dict[str, Any]]:
    return storage.list_conversations(doc_id)


@app.get("/api/documents/{doc_id}/messages")
def get_document_messages(doc_id: str, conversation_id: str | None = None) -> dict[str, Any]:
    conv = storage.get_or_create_conversation(doc_id, conversation_id)
    msgs = storage.get_messages(conv["id"])
    return {"conversation": conv, "messages": msgs}


@app.post("/api/chat")
def chat_stream(req: ChatRequest) -> StreamingResponse:
    if not req.query.strip():
        raise HTTPException(status_code=400, detail="Query cannot be empty.")
    conv = storage.get_or_create_conversation(req.document_id, req.conversation_id)
    settings = load_settings()
    engine = RAGEngine(storage, settings)

    def _event_gen():
        yield f"data: {json.dumps({'type': 'meta', 'conversation_id': conv['id']})}\n\n"
        for event in engine.stream_answer(req.document_id, conv["id"], req.query.strip()):
            yield f"data: {json.dumps(event)}\n\n"

    return StreamingResponse(_event_gen(), media_type="text/event-stream")
