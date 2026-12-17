"""Local SQLite + filesystem storage for documents, chunks, embeddings, and chat history."""

from __future__ import annotations

import json
import sqlite3
import uuid
from contextlib import contextmanager
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Iterator

import numpy as np

from .config import get_app_data_dir


def _utc_now() -> str:
    return datetime.now(timezone.utc).isoformat()


class LocalStorage:
    """Manages SQLite metadata, chunks, embeddings, and uploaded PDF files."""

    def __init__(self, base_dir: Path | None = None) -> None:
        self.base_dir = base_dir or get_app_data_dir()
        self.pdfs_dir = self.base_dir / "pdfs"
        self.pdfs_dir.mkdir(parents=True, exist_ok=True)
        self.db_path = self.base_dir / "assistant.db"
        self._init_db()

    @contextmanager
    def _conn(self) -> Iterator[sqlite3.Connection]:
        conn = sqlite3.connect(self.db_path, check_same_thread=False)
        conn.row_factory = sqlite3.Row
        conn.execute("PRAGMA foreign_keys = ON;")
        try:
            yield conn
            conn.commit()
        finally:
            conn.close()

    def _init_db(self) -> None:
        with self._conn() as conn:
            conn.executescript(
                """
                CREATE TABLE IF NOT EXISTS documents (
                    id TEXT PRIMARY KEY,
                    filename TEXT NOT NULL,
                    file_path TEXT NOT NULL,
                    file_hash TEXT NOT NULL,
                    page_count INTEGER DEFAULT 0,
                    status TEXT NOT NULL DEFAULT 'processing',
                    progress INTEGER NOT NULL DEFAULT 0,
                    stage TEXT NOT NULL DEFAULT 'queued',
                    error_message TEXT DEFAULT '',
                    created_at TEXT NOT NULL
                );

                CREATE TABLE IF NOT EXISTS pages (
                    id TEXT PRIMARY KEY,
                    document_id TEXT NOT NULL REFERENCES documents(id) ON DELETE CASCADE,
                    page_number INTEGER NOT NULL,
                    extracted_text TEXT NOT NULL,
                    ocr_used INTEGER NOT NULL DEFAULT 0,
                    ocr_confidence REAL DEFAULT 1.0
                );

                CREATE TABLE IF NOT EXISTS chunks (
                    id TEXT PRIMARY KEY,
                    document_id TEXT NOT NULL REFERENCES documents(id) ON DELETE CASCADE,
                    chunk_index INTEGER NOT NULL,
                    page_start INTEGER NOT NULL,
                    page_end INTEGER NOT NULL,
                    section_path TEXT NOT NULL DEFAULT '',
                    element_type TEXT NOT NULL DEFAULT 'paragraph',
                    text TEXT NOT NULL,
                    token_count INTEGER NOT NULL DEFAULT 0,
                    bbox_json TEXT DEFAULT '[]',
                    embedding BLOB DEFAULT NULL
                );

                CREATE TABLE IF NOT EXISTS conversations (
                    id TEXT PRIMARY KEY,
                    document_id TEXT NOT NULL REFERENCES documents(id) ON DELETE CASCADE,
                    title TEXT NOT NULL,
                    created_at TEXT NOT NULL,
                    updated_at TEXT NOT NULL
                );

                CREATE TABLE IF NOT EXISTS messages (
                    id TEXT PRIMARY KEY,
                    conversation_id TEXT NOT NULL REFERENCES conversations(id) ON DELETE CASCADE,
                    role TEXT NOT NULL,
                    content TEXT NOT NULL,
                    citations_json TEXT NOT NULL DEFAULT '[]',
                    created_at TEXT NOT NULL
                );
                """
            )

    # ---- Documents ----

    def create_document(self, doc_id: str, filename: str, file_path: Path, file_hash: str) -> dict[str, Any]:
        now = _utc_now()
        with self._conn() as conn:
            conn.execute(
                """
                INSERT INTO documents (id, filename, file_path, file_hash, status, progress, stage, created_at)
                VALUES (?, ?, ?, ?, 'processing', 5, 'uploaded', ?)
                """,
                (doc_id, filename, str(file_path), file_hash, now),
            )
        return self.get_document(doc_id)  # type: ignore[return-value]

    def update_document_status(
        self,
        doc_id: str,
        *,
        status: str | None = None,
        progress: int | None = None,
        stage: str | None = None,
        page_count: int | None = None,
        error_message: str | None = None,
    ) -> None:
        fields: list[str] = []
        values: list[Any] = []
        if status is not None:
            fields.append("status = ?")
            values.append(status)
        if progress is not None:
            fields.append("progress = ?")
            values.append(progress)
        if stage is not None:
            fields.append("stage = ?")
            values.append(stage)
        if page_count is not None:
            fields.append("page_count = ?")
            values.append(page_count)
        if error_message is not None:
            fields.append("error_message = ?")
            values.append(error_message)
        if not fields:
            return
        values.append(doc_id)
        with self._conn() as conn:
            conn.execute(f"UPDATE documents SET {', '.join(fields)} WHERE id = ?", values)

    def list_documents(self) -> list[dict[str, Any]]:
        with self._conn() as conn:
            rows = conn.execute("SELECT * FROM documents ORDER BY created_at DESC").fetchall()
            return [dict(r) for r in rows]

    def get_document(self, doc_id: str) -> dict[str, Any] | None:
        with self._conn() as conn:
            row = conn.execute("SELECT * FROM documents WHERE id = ?", (doc_id,)).fetchone()
            return dict(row) if row else None

    def delete_document(self, doc_id: str) -> bool:
        doc = self.get_document(doc_id)
        if not doc:
            return False
        file_path = Path(doc["file_path"])
        if file_path.exists():
            try:
                file_path.unlink()
            except OSError:
                pass
        with self._conn() as conn:
            conn.execute("DELETE FROM documents WHERE id = ?", (doc_id,))
        return True

    # ---- Pages & Chunks ----

    def save_pages(self, doc_id: str, pages: list[dict[str, Any]]) -> None:
        with self._conn() as conn:
            conn.execute("DELETE FROM pages WHERE document_id = ?", (doc_id,))
            conn.executemany(
                """
                INSERT INTO pages (id, document_id, page_number, extracted_text, ocr_used, ocr_confidence)
                VALUES (?, ?, ?, ?, ?, ?)
                """,
                [
                    (
                        str(uuid.uuid4()),
                        doc_id,
                        p["page_number"],
                        p["text"],
                        1 if p.get("ocr_used") else 0,
                        float(p.get("ocr_confidence", 1.0)),
                    )
                    for p in pages
                ],
            )

    def save_chunks(self, doc_id: str, chunks: list[dict[str, Any]]) -> None:
        with self._conn() as conn:
            conn.execute("DELETE FROM chunks WHERE document_id = ?", (doc_id,))
            conn.executemany(
                """
                INSERT INTO chunks (
                    id, document_id, chunk_index, page_start, page_end,
                    section_path, element_type, text, token_count, bbox_json, embedding
                )
                VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                """,
                [
                    (
                        c["id"],
                        doc_id,
                        c["chunk_index"],
                        c["page_start"],
                        c["page_end"],
                        c.get("section_path", ""),
                        c.get("element_type", "paragraph"),
                        c["text"],
                        int(c.get("token_count", 0)),
                        json.dumps(c.get("bboxes", [])),
                        np.asarray(c["embedding"], dtype=np.float32).tobytes()
                        if c.get("embedding") is not None
                        else None,
                    )
                    for c in chunks
                ],
            )

    def get_chunks(self, doc_id: str) -> list[dict[str, Any]]:
        with self._conn() as conn:
            rows = conn.execute(
                "SELECT * FROM chunks WHERE document_id = ? ORDER BY chunk_index ASC",
                (doc_id,),
            ).fetchall()
        result: list[dict[str, Any]] = []
        for r in rows:
            item = dict(r)
            item["bboxes"] = json.loads(item.pop("bbox_json") or "[]")
            emb_blob = item.pop("embedding")
            item["embedding"] = (
                np.frombuffer(emb_blob, dtype=np.float32) if emb_blob is not None else None
            )
            result.append(item)
        return result

    def update_chunk_embeddings(self, doc_id: str, embeddings: dict[str, np.ndarray]) -> None:
        with self._conn() as conn:
            conn.executemany(
                "UPDATE chunks SET embedding = ? WHERE id = ? AND document_id = ?",
                [
                    (np.asarray(vec, dtype=np.float32).tobytes(), chunk_id, doc_id)
                    for chunk_id, vec in embeddings.items()
                ],
            )

    # ---- Conversations & Messages ----

    def list_conversations(self, doc_id: str) -> list[dict[str, Any]]:
        with self._conn() as conn:
            rows = conn.execute(
                """
                SELECT c.*,
                       (SELECT COUNT(*) FROM messages m WHERE m.conversation_id = c.id) AS message_count
                FROM conversations c
                WHERE c.document_id = ?
                ORDER BY c.updated_at DESC
                """,
                (doc_id,),
            ).fetchall()
        return [dict(r) for r in rows]

    def get_or_create_conversation(self, doc_id: str, conversation_id: str | None = None) -> dict[str, Any]:
        with self._conn() as conn:
            if conversation_id:
                row = conn.execute(
                    "SELECT * FROM conversations WHERE id = ? AND document_id = ?",
                    (conversation_id, doc_id),
                ).fetchone()
                if row:
                    return dict(row)
            row = conn.execute(
                "SELECT * FROM conversations WHERE document_id = ? ORDER BY updated_at DESC LIMIT 1",
                (doc_id,),
            ).fetchone()
            if row:
                return dict(row)
            new_id = str(uuid.uuid4())
            now = _utc_now()
            conn.execute(
                "INSERT INTO conversations (id, document_id, title, created_at, updated_at) VALUES (?, ?, ?, ?, ?)",
                (new_id, doc_id, "PDF Discussion", now, now),
            )
            row = conn.execute("SELECT * FROM conversations WHERE id = ?", (new_id,)).fetchone()
            return dict(row)

    def create_conversation(self, doc_id: str, title: str = "New Chat") -> dict[str, Any]:
        new_id = str(uuid.uuid4())
        now = _utc_now()
        with self._conn() as conn:
            conn.execute(
                "INSERT INTO conversations (id, document_id, title, created_at, updated_at) VALUES (?, ?, ?, ?, ?)",
                (new_id, doc_id, title, now, now),
            )
            row = conn.execute("SELECT * FROM conversations WHERE id = ?", (new_id,)).fetchone()
            return dict(row)

    def add_message(
        self,
        conversation_id: str,
        role: str,
        content: str,
        citations: list[dict[str, Any]] | None = None,
    ) -> dict[str, Any]:
        msg_id = str(uuid.uuid4())
        now = _utc_now()
        with self._conn() as conn:
            conn.execute(
                """
                INSERT INTO messages (id, conversation_id, role, content, citations_json, created_at)
                VALUES (?, ?, ?, ?, ?, ?)
                """,
                (msg_id, conversation_id, role, content, json.dumps(citations or []), now),
            )
            conn.execute(
                "UPDATE conversations SET updated_at = ? WHERE id = ?",
                (now, conversation_id),
            )
            if role == "user":
                conv_row = conn.execute(
                    "SELECT title FROM conversations WHERE id = ?",
                    (conversation_id,),
                ).fetchone()
                if conv_row and conv_row["title"] in ("New Chat", "PDF Discussion"):
                    snippet = " ".join(content.strip().split())[:48]
                    if snippet:
                        conn.execute(
                            "UPDATE conversations SET title = ? WHERE id = ?",
                            (snippet, conversation_id),
                        )
        return {
            "id": msg_id,
            "conversation_id": conversation_id,
            "role": role,
            "content": content,
            "citations": citations or [],
            "created_at": now,
        }

    def get_messages(self, conversation_id: str) -> list[dict[str, Any]]:
        with self._conn() as conn:
            rows = conn.execute(
                "SELECT * FROM messages WHERE conversation_id = ? ORDER BY created_at ASC",
                (conversation_id,),
            ).fetchall()
        msgs: list[dict[str, Any]] = []
        for r in rows:
            item = dict(r)
            item["citations"] = json.loads(item.pop("citations_json") or "[]")
            msgs.append(item)
        return msgs
