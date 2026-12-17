"""Build script to package Intelligent PDF Assistant as a self-contained offline desktop app."""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path


def build() -> None:
    root = Path(__file__).resolve().parent
    cmd = [
        sys.executable,
        "-m",
        "PyInstaller",
        "--noconfirm",
        "--clean",
        "--onedir",
        "--windowed",
        "--icon",
        str(root / "pdf_assistant" / "ui" / "pdf_assistant.ico"),
        "--name",
        "IntelligentPDFAssistant",
        "--add-data",
        f"{root / 'pdf_assistant' / 'ui'};pdf_assistant/ui",
        "--add-data",
        f"{root / 'models'};models",
        "--collect-all",
        "llama_cpp",
        "--collect-all",
        "rapidocr_onnxruntime",
        "--exclude-module",
        "torch",
        "--exclude-module",
        "torchvision",
        "--exclude-module",
        "torchaudio",
        "--exclude-module",
        "matplotlib",
        "--exclude-module",
        "tkinter",
        "--hidden-import",
        "uvicorn.logging",
        "--hidden-import",
        "uvicorn.loops.auto",
        "--hidden-import",
        "uvicorn.protocols.http.auto",
        "--hidden-import",
        "uvicorn.lifespan.on",
        str(root / "main.py"),
    ]
    print("Running:", " ".join(cmd))
    subprocess.run(cmd, cwd=str(root), check=True)
    exe_path = root / "dist" / "IntelligentPDFAssistant" / "IntelligentPDFAssistant.exe"
    print(f"\nBuild complete: {exe_path}")


if __name__ == "__main__":
    build()
