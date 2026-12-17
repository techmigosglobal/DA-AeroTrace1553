"""Desktop entry point for Intelligent PDF Assistant (.exe)."""

from __future__ import annotations

import socket
import sys
import threading
import time
import urllib.request
from pathlib import Path

import uvicorn
import webview

from pdf_assistant.server import app


def _find_free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def _start_server(port: int) -> None:
    config = uvicorn.Config(
        app,
        host="127.0.0.1",
        port=port,
        log_level="warning",
        access_log=False,
    )
    server = uvicorn.Server(config)
    server.run()


def _wait_for_server(port: int, timeout: float = 15.0) -> None:
    deadline = time.time() + timeout
    url = f"http://127.0.0.1:{port}/api/health"
    while time.time() < deadline:
        try:
            with urllib.request.urlopen(url, timeout=1.0) as resp:
                if resp.status == 200:
                    return
        except Exception:
            time.sleep(0.15)


def _resolve_icon_path() -> str | None:
    base = Path(getattr(sys, "_MEIPASS", Path(__file__).resolve().parent))
    icon = base / "pdf_assistant" / "ui" / "pdf_assistant.ico"
    if icon.is_file():
        return str(icon)
    return None


def launch() -> None:
    port = _find_free_port()
    server_thread = threading.Thread(target=_start_server, args=(port,), daemon=True)
    server_thread.start()
    _wait_for_server(port)

    webview.create_window(
        title="Intelligent PDF Assistant",
        url=f"http://127.0.0.1:{port}/",
        width=1360,
        height=860,
        min_size=(960, 620),
    )
    icon_path = _resolve_icon_path()
    webview.start(icon=icon_path)


if __name__ == "__main__":
    launch()
