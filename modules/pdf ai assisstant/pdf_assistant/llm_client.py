"""Unified LLM and embedding client for OpenAI, Google Gemini, and local Ollama."""

from __future__ import annotations

import json
import os
import re
import threading
from typing import Any, Iterator

import httpx
import numpy as np

from .config import AppSettings, get_models_dir

_EMBED_LOCK = threading.Lock()
_CHAT_LOCK = threading.Lock()
_EMBED_MODEL: Any = None
_CHAT_MODEL: Any = None


def _get_embedded_embed_model() -> Any:
    global _EMBED_MODEL
    with _EMBED_LOCK:
        if _EMBED_MODEL is None:
            from llama_cpp import Llama

            model_path = get_models_dir() / "bge-small-en-v1.5-q8_0.gguf"
            if not model_path.exists():
                raise LLMClientError(f"Offline embedding model not found at {model_path}")
            _EMBED_MODEL = Llama(
                model_path=str(model_path),
                embedding=True,
                n_ctx=512,
                n_threads=max(2, (os.cpu_count() or 4) - 1),
                verbose=False,
            )
        return _EMBED_MODEL


def _get_embedded_chat_model() -> Any:
    global _CHAT_MODEL
    with _CHAT_LOCK:
        if _CHAT_MODEL is None:
            from llama_cpp import Llama

            model_path = get_models_dir() / "qwen2.5-0.5b-instruct-q4_k_m.gguf"
            if not model_path.exists():
                raise LLMClientError(f"Offline chat model not found at {model_path}")
            _CHAT_MODEL = Llama(
                model_path=str(model_path),
                n_ctx=2048,
                n_batch=512,
                n_threads=max(2, (os.cpu_count() or 4) - 1),
                verbose=False,
            )
        return _CHAT_MODEL


def prewarm_embedded_models() -> None:
    """Preload embedded chat and embedding models in background for instant first response."""
    try:
        _get_embedded_embed_model()
        _get_embedded_chat_model()
    except Exception:
        pass


class LLMClientError(RuntimeError):
    """Raised when an LLM or embedding call fails."""


class UnifiedLLMClient:
    """Provider-agnostic wrapper over OpenAI, Google Gemini, and Ollama."""

    def __init__(self, settings: AppSettings) -> None:
        self.settings = settings

    # ---- Ollama Offline Discovery ----

    def check_ollama_status(self) -> dict[str, Any]:
        """Check if local Ollama is running and list installed models."""
        base = self.settings.ollama_base_url.rstrip("/")
        try:
            with httpx.Client(timeout=2.5) as http:
                resp = http.get(f"{base}/api/tags")
                resp.raise_for_status()
                data = resp.json()
            models = [m.get("name", "") for m in data.get("models", []) if m.get("name")]
            embed_models = [m for m in models if "embed" in m.lower() or "bge" in m.lower()]
            chat_models = [m for m in models if m not in embed_models]
            return {
                "running": True,
                "models": models,
                "chat_models": chat_models,
                "embed_models": embed_models,
                "configured_chat": self.settings.ollama_model,
                "configured_embed": self.settings.ollama_embed_model,
            }
        except Exception as exc:
            return {
                "running": False,
                "models": [],
                "chat_models": [],
                "embed_models": [],
                "error": str(exc),
            }

    # ---- Embeddings ----

    def embed_texts(self, texts: list[str]) -> list[np.ndarray] | None:
        """Return normalized float32 embeddings, or None if unavailable."""
        if not texts:
            return []
        cleaned = [t[:8000] if t.strip() else " " for t in texts]
        provider = self.settings.provider

        try:
            if provider == "embedded":
                model = _get_embedded_embed_model()
                vectors: list[np.ndarray] = []
                with _EMBED_LOCK:
                    for text in cleaned:
                        res = model.create_embedding(text[:1500])
                        raw = res["data"][0]["embedding"]
                        vec = np.asarray(raw, dtype=np.float32)
                        norm = np.linalg.norm(vec)
                        vectors.append(vec / norm if norm > 0 else vec)
                return vectors

            if provider == "openai" and self.settings.openai_api_key.strip():
                from openai import OpenAI

                client = OpenAI(api_key=self.settings.openai_api_key.strip())
                vectors: list[np.ndarray] = []
                for i in range(0, len(cleaned), 64):
                    batch = cleaned[i : i + 64]
                    resp = client.embeddings.create(
                        model=self.settings.openai_embed_model,
                        input=batch,
                    )
                    for item in resp.data:
                        vec = np.asarray(item.embedding, dtype=np.float32)
                        norm = np.linalg.norm(vec)
                        vectors.append(vec / norm if norm > 0 else vec)
                return vectors

            if provider == "gemini" and self.settings.gemini_api_key.strip():
                from google import genai

                client = genai.Client(api_key=self.settings.gemini_api_key.strip())
                vectors = []
                for i in range(0, len(cleaned), 32):
                    batch = cleaned[i : i + 32]
                    resp = client.models.embed_content(
                        model=self.settings.gemini_embed_model,
                        contents=batch,
                    )
                    for emb in resp.embeddings:
                        vec = np.asarray(emb.values, dtype=np.float32)
                        norm = np.linalg.norm(vec)
                        vectors.append(vec / norm if norm > 0 else vec)
                return vectors

            if provider == "ollama":
                url = f"{self.settings.ollama_base_url.rstrip('/')}/api/embed"
                vectors = []
                with httpx.Client(timeout=60.0) as http:
                    for i in range(0, len(cleaned), 16):
                        batch = cleaned[i : i + 16]
                        r = http.post(
                            url,
                            json={"model": self.settings.ollama_embed_model, "input": batch},
                        )
                        r.raise_for_status()
                        data = r.json()
                        for emb in data.get("embeddings", []):
                            vec = np.asarray(emb, dtype=np.float32)
                            norm = np.linalg.norm(vec)
                            vectors.append(vec / norm if norm > 0 else vec)
                return vectors if len(vectors) == len(cleaned) else None
        except Exception:
            return None

        return None

    # ---- Chat Completions ----

    def complete_json(self, system_prompt: str, user_prompt: str) -> dict[str, Any]:
        """Run a non-streaming completion and parse JSON output safely."""
        raw = "".join(self.stream_chat(system_prompt, [{"role": "user", "content": user_prompt}], temperature=0.0))
        match = re.search(r"\{.*\}", raw, flags=re.DOTALL)
        if not match:
            return {}
        try:
            return json.loads(match.group(0))
        except json.JSONDecodeError:
            return {}

    def stream_chat(
        self,
        system_prompt: str,
        messages: list[dict[str, str]],
        temperature: float = 0.25,
    ) -> Iterator[str]:
        """Stream text tokens from the configured provider."""
        provider = self.settings.provider

        if provider == "embedded":
            model = _get_embedded_chat_model()
            full_messages = [{"role": "system", "content": system_prompt}, *messages]
            with _CHAT_LOCK:
                stream = model.create_chat_completion(
                    messages=full_messages,
                    temperature=temperature,
                    max_tokens=360,
                    stream=True,
                )
                for chunk in stream:
                    choices = chunk.get("choices") or []
                    if choices:
                        delta = choices[0].get("delta", {}).get("content")
                        if delta:
                            yield delta
            return

        if provider == "openai":
            key = self.settings.openai_api_key.strip()
            if not key:
                raise LLMClientError("OpenAI API key is not configured. Open Settings to add your key.")
            from openai import OpenAI

            client = OpenAI(api_key=key)
            full_messages = [{"role": "system", "content": system_prompt}, *messages]
            stream = client.chat.completions.create(
                model=self.settings.openai_model,
                messages=full_messages,  # type: ignore[arg-type]
                temperature=temperature,
                stream=True,
            )
            for chunk in stream:
                delta = chunk.choices[0].delta.content if chunk.choices else None
                if delta:
                    yield delta
            return

        if provider == "gemini":
            key = self.settings.gemini_api_key.strip()
            if not key:
                raise LLMClientError("Gemini API key is not configured. Open Settings to add your key.")
            from google import genai
            from google.genai import types

            client = genai.Client(api_key=key)
            contents = []
            for m in messages:
                role = "model" if m["role"] == "assistant" else "user"
                contents.append(types.Content(role=role, parts=[types.Part.from_text(text=m["content"])]))
            config = types.GenerateContentConfig(
                system_instruction=system_prompt,
                temperature=temperature,
            )
            for chunk in client.models.generate_content_stream(
                model=self.settings.gemini_model,
                contents=contents,
                config=config,
            ):
                if chunk.text:
                    yield chunk.text
            return

        if provider == "ollama":
            url = f"{self.settings.ollama_base_url.rstrip('/')}/api/chat"
            payload = {
                "model": self.settings.ollama_model,
                "messages": [{"role": "system", "content": system_prompt}, *messages],
                "stream": True,
                "options": {"temperature": temperature},
            }
            try:
                with httpx.Client(timeout=120.0) as http:
                    with http.stream("POST", url, json=payload) as resp:
                        resp.raise_for_status()
                        for line in resp.iter_lines():
                            if not line:
                                continue
                            data = json.loads(line)
                            msg = data.get("message", {}).get("content", "")
                            if msg:
                                yield msg
            except Exception as exc:
                raise LLMClientError(f"Ollama request failed ({self.settings.ollama_base_url}): {exc}") from exc
            return

        raise LLMClientError(f"Unsupported provider: {provider}")
