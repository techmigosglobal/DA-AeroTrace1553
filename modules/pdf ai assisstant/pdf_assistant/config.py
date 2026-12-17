"""Application configuration and persistent user settings."""

from __future__ import annotations

import json
import os
import sys
from pathlib import Path
from typing import Literal

from pydantic import BaseModel, Field


def get_app_data_dir() -> Path:
    """Return a writable per-user application data directory."""
    if sys.platform == "win32":
        base = os.environ.get("APPDATA") or str(Path.home() / "AppData" / "Roaming")
        app_dir = Path(base) / "IntelligentPDFAssistant"
    else:
        app_dir = Path.home() / ".intelligent_pdf_assistant"
    app_dir.mkdir(parents=True, exist_ok=True)
    return app_dir


def get_resource_path(relative_path: str) -> Path:
    """Resolve a bundled resource path in both dev and PyInstaller frozen modes."""
    base_path = Path(getattr(sys, "_MEIPASS", Path(__file__).resolve().parent.parent))
    return base_path / relative_path


def get_models_dir() -> Path:
    """Resolve the bundled offline GGUF models directory."""
    bundled = get_resource_path("models")
    if bundled.exists():
        return bundled
    app_models = get_app_data_dir() / "models"
    app_models.mkdir(parents=True, exist_ok=True)
    return app_models


class AppSettings(BaseModel):
    """User-configurable AI provider and retrieval settings."""

    provider: Literal["embedded", "openai", "gemini", "ollama"] = "embedded"
    openai_api_key: str = ""
    openai_model: str = "gpt-4o-mini"
    openai_embed_model: str = "text-embedding-3-small"

    gemini_api_key: str = ""
    gemini_model: str = "gemini-2.5-flash"
    gemini_embed_model: str = "gemini-embedding-001"

    ollama_base_url: str = "http://localhost:11434"
    ollama_model: str = "llama3.2"
    ollama_embed_model: str = "nomic-embed-text"

    relevance_threshold: float = Field(default=0.15, ge=0.0, le=1.0)
    max_evidence_chunks: int = Field(default=8, ge=2, le=20)

    def active_api_key_configured(self) -> bool:
        """Return True if the selected provider has required credentials."""
        if self.provider in ("embedded", "ollama"):
            return True  # Runs locally without an API key
        if self.provider == "openai":
            return bool(self.openai_api_key.strip() or os.environ.get("OPENAI_API_KEY"))
        if self.provider == "gemini":
            return bool(self.gemini_api_key.strip() or os.environ.get("GEMINI_API_KEY") or os.environ.get("GOOGLE_API_KEY"))
        return False


SETTINGS_FILE = get_app_data_dir() / "settings.json"


def load_settings() -> AppSettings:
    """Load settings from disk, falling back to environment variables and defaults."""
    data: dict = {}
    if SETTINGS_FILE.exists():
        try:
            data = json.loads(SETTINGS_FILE.read_text(encoding="utf-8"))
        except Exception:
            data = {}
    settings = AppSettings(**data)
    if not settings.openai_api_key and os.environ.get("OPENAI_API_KEY"):
        settings.openai_api_key = os.environ["OPENAI_API_KEY"]
    if not settings.gemini_api_key and (os.environ.get("GEMINI_API_KEY") or os.environ.get("GOOGLE_API_KEY")):
        settings.gemini_api_key = os.environ.get("GEMINI_API_KEY") or os.environ.get("GOOGLE_API_KEY", "")
    return settings


def save_settings(settings: AppSettings) -> None:
    """Persist settings to disk."""
    SETTINGS_FILE.write_text(settings.model_dump_json(indent=2), encoding="utf-8")
