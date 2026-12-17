const state = {
  documents: [],
  conversations: [],
  activeDocId: null,
  activeConversationId: null,
  previewOpen: false,
  currentPage: 1,
  totalPages: 0,
  zoom: 1.6,
  pollTimer: null,
  activeHighlightBoxes: [],
  isStreaming: false,
};

const el = (id) => document.getElementById(id);

// Simple safe markdown + clickable [Page X] renderer
function renderMarkdown(text, citations = []) {
  const esc = text
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;");

  // Bold, inline code, headings, bullet & numbered lists
  let html = esc
    .replace(/\*\*(.+?)\*\*/g, "<strong>$1</strong>")
    .replace(/`([^`]+)`/g, "<code>$1</code>")
    .replace(/^### (.+)$/gm, "<h4>$1</h4>")
    .replace(/^## (.+)$/gm, "<h3>$1</h3>")
    .replace(/^- (.+)$/gm, "<ul><li>$1</li></ul>")
    .replace(/^\d+\.\s+(.+)$/gm, "<ol><li>$1</li></ol>");

  html = html.replace(/<\/ul>\n?<ul>/g, "").replace(/<\/ol>\n?<ol>/g, "");

  // Replace [Page X] with clickable citation pill
  html = html.replace(/\[Pages?\s*(\d+)(?:\s*[-–]\s*\d+)?\]/g, (full, pNum) => {
    return `<button type="button" class="cite-pill" data-page="${pNum}">${full}</button>`;
  });

  // Paragraphs
  html = html
    .split(/\n{2,}/)
    .map((block) => {
      const trimmed = block.trim();
      if (!trimmed) return "";
      if (trimmed.startsWith("<h") || trimmed.startsWith("<ul") || trimmed.startsWith("<ol")) return trimmed;
      return `<p>${trimmed.replace(/\n/g, "<br>")}</p>`;
    })
    .join("");

  return html;
}

async function fetchDocuments() {
  const res = await fetch("/api/documents");
  state.documents = await res.json();
  renderDocList();

  const anyProcessing = state.documents.some((d) => d.status === "processing");
  if (anyProcessing && !state.pollTimer) {
    state.pollTimer = setInterval(fetchDocuments, 1500);
  } else if (!anyProcessing && state.pollTimer) {
    clearInterval(state.pollTimer);
    state.pollTimer = null;
  }

  // Refresh active document readiness
  if (state.activeDocId) {
    const active = state.documents.find((d) => d.id === state.activeDocId);
    if (active) {
      updateChatAvailability(active);
      if (active.page_count && state.totalPages !== active.page_count) {
        state.totalPages = active.page_count;
        renderPdfPage();
      }
    }
  }
}

function renderDocList() {
  const list = el("docList");
  if (!state.documents.length) {
    list.innerHTML = `<div class="empty-hint">No PDFs uploaded yet.</div>`;
    return;
  }

  list.innerHTML = state.documents
    .map((d) => {
      const activeClass = d.id === state.activeDocId ? "active" : "";
      const statusText =
        d.status === "ready"
          ? `${d.page_count} pages`
          : d.status === "error"
          ? `Error`
          : `${d.stage} (${d.progress}%)`;
      const progBar =
        d.status === "processing"
          ? `<div class="progress-bar"><div class="progress-fill" style="width:${d.progress}%"></div></div>`
          : "";
      return `
        <div class="doc-item ${activeClass}" data-id="${d.id}">
          <div class="doc-item-top">
            <span class="doc-name" title="${d.filename}">${d.filename}</span>
            <button type="button" class="doc-more" data-more="${d.id}" title="Options" aria-label="PDF options">⋯</button>
          </div>
          <div class="doc-meta"><span>${statusText}</span></div>
          ${progBar}
        </div>
      `;
    })
    .join("");

  list.querySelectorAll(".doc-item").forEach((node) => {
    node.addEventListener("click", (e) => {
      if (e.target.closest(".doc-more") || e.target.closest(".doc-menu")) return;
      selectDocument(node.dataset.id);
    });
  });

  list.querySelectorAll(".doc-more").forEach((btn) => {
    btn.addEventListener("click", (e) => {
      e.stopPropagation();
      const id = btn.dataset.more;
      const existing = document.querySelector(".doc-menu");
      if (existing) {
        const same = existing.dataset.forId === id;
        existing.remove();
        if (same) return;
      }
      const menu = document.createElement("div");
      menu.className = "doc-menu";
      menu.dataset.forId = id;
      const delItem = document.createElement("button");
      delItem.type = "button";
      delItem.className = "doc-menu-item danger";
      delItem.textContent = "Delete";
      delItem.addEventListener("click", async (ev) => {
        ev.stopPropagation();
        menu.remove();
        await fetch(`/api/documents/${id}`, { method: "DELETE" });
        if (state.activeDocId === id) {
          state.activeDocId = null;
          state.activeConversationId = null;
          state.conversations = [];
          state.totalPages = 0;
          renderPdfEmpty();
          renderWelcomeChat();
          renderPastChats();
        }
        await fetchDocuments();
      });
      menu.appendChild(delItem);
      const rect = btn.getBoundingClientRect();
      menu.style.top = `${rect.bottom + 4}px`;
      menu.style.left = `${Math.max(8, rect.right - 108)}px`;
      document.body.appendChild(menu);
    });
  });
}

async function selectDocument(docId) {
  state.activeDocId = docId;
  state.currentPage = 1;
  state.activeHighlightBoxes = [];
  const doc = state.documents.find((d) => d.id === docId);
  state.totalPages = doc ? doc.page_count : 0;

  renderDocList();
  el("activeDocTitle").textContent = doc ? doc.filename : "PDF Preview";
  el("chatHeaderTitle").textContent = doc ? `Chat · ${doc.filename}` : "AI Explanation Chat";
  updateChatAvailability(doc);
  renderPdfPage();

  const res = await fetch(`/api/documents/${docId}/messages`);
  const data = await res.json();
  state.activeConversationId = data.conversation.id;
  renderMessages(data.messages);
  await fetchPastChats(docId);
}

function setRightPreviewOpen(open) {
  state.previewOpen = open;
  el("rightPane").classList.toggle("hidden", !open);
  el("rightResizer").classList.toggle("hidden", !open);
  const btn = el("togglePreviewBtn");
  if (btn) {
    btn.classList.toggle("active", open);
    btn.innerHTML = open ? "<span>✕ Close Preview</span>" : "<span>👁 Open Preview</span>";
  }
  if (open) renderPdfPage();
}

async function fetchPastChats(docId = state.activeDocId) {
  if (!docId) {
    state.conversations = [];
    renderPastChats();
    return;
  }
  const res = await fetch(`/api/documents/${docId}/conversations`);
  state.conversations = await res.json();
  renderPastChats();
}

function renderPastChats() {
  const list = el("pastChatsList");
  if (!list) return;
  if (!state.activeDocId) {
    list.innerHTML = `<div class="empty-hint">Select a PDF to view past chats.</div>`;
    return;
  }
  if (!state.conversations.length) {
    list.innerHTML = `<div class="empty-hint">No past chats yet. Ask a question to start one.</div>`;
    return;
  }
  list.innerHTML = state.conversations
    .map((c) => {
      const activeClass = c.id === state.activeConversationId ? "active" : "";
      const when = c.updated_at ? new Date(c.updated_at).toLocaleString([], { month: "short", day: "numeric", hour: "2-digit", minute: "2-digit" }) : "";
      const count = c.message_count ?? 0;
      const safeTitle = (c.title || "New Chat").replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
      return `
        <button type="button" class="past-chat-item ${activeClass}" data-conv="${c.id}">
          <span class="past-chat-title" title="${safeTitle}">${safeTitle}</span>
          <span class="past-chat-meta"><span>${count} msg${count === 1 ? "" : "s"}</span><span>${when}</span></span>
        </button>
      `;
    })
    .join("");

  list.querySelectorAll(".past-chat-item").forEach((item) => {
    item.addEventListener("click", () => selectConversation(item.dataset.conv));
  });
}

async function selectConversation(conversationId) {
  if (!state.activeDocId || !conversationId) return;
  const res = await fetch(`/api/documents/${state.activeDocId}/messages?conversation_id=${encodeURIComponent(conversationId)}`);
  const data = await res.json();
  state.activeConversationId = data.conversation.id;
  renderMessages(data.messages);
  renderPastChats();
}

function updateChatAvailability(doc) {
  const ready = Boolean(doc && doc.status === "ready" && !state.isStreaming);
  el("chatInput").disabled = !ready;
  el("sendBtn").disabled = !ready;
  document.querySelectorAll(".quick-chip").forEach((chip) => {
    chip.disabled = !ready;
  });
  el("chatInput").placeholder =
    doc && doc.status === "processing"
      ? `Processing PDF (${doc.stage})...`
      : "Ask a question about the uploaded PDF...";
}

function renderPdfEmpty() {
  el("pdfEmpty").classList.remove("hidden");
  el("pdfCanvasWrap").classList.add("hidden");
  el("activeDocTitle").textContent = "Select or upload a PDF";
  el("prevPageBtn").disabled = true;
  el("nextPageBtn").disabled = true;
  el("pageInput").disabled = true;
  el("zoomOutBtn").disabled = true;
  el("zoomInBtn").disabled = true;
  el("totalPages").textContent = "0";
}

function renderPdfPage() {
  if (!state.activeDocId || !state.totalPages) {
    if (!state.activeDocId) renderPdfEmpty();
    return;
  }
  el("pdfEmpty").classList.add("hidden");
  el("pdfCanvasWrap").classList.remove("hidden");
  el("prevPageBtn").disabled = state.currentPage <= 1;
  el("nextPageBtn").disabled = state.currentPage >= state.totalPages;
  el("pageInput").disabled = false;
  el("pageInput").value = state.currentPage;
  el("pageInput").max = state.totalPages;
  el("totalPages").textContent = state.totalPages;
  el("zoomOutBtn").disabled = false;
  el("zoomInBtn").disabled = false;
  el("zoomLabel").textContent = `${Math.round((state.zoom / 1.6) * 100)}%`;

  const img = el("pdfPageImg");
  img.src = `/api/documents/${state.activeDocId}/pages/${state.currentPage}/image?zoom=${state.zoom}&t=${Date.now()}`;

  const layer = el("highlightLayer");
  layer.innerHTML = "";
  for (const box of state.activeHighlightBoxes) {
    const [x0, y0, x1, y1] = box;
    const div = document.createElement("div");
    div.className = "highlight-box";
    div.style.left = `${x0 * 100}%`;
    div.style.top = `${y0 * 100}%`;
    div.style.width = `${Math.max(2, (x1 - x0) * 100)}%`;
    div.style.height = `${Math.max(1.5, (y1 - y0) * 100)}%`;
    layer.appendChild(div);
  }
}

function jumpToPage(pageNum, citations = []) {
  if (!state.activeDocId) return;
  const target = Math.max(1, Math.min(state.totalPages || 1, Number(pageNum)));
  state.currentPage = target;
  const cite = citations.find((c) => c.page_number === target);
  state.activeHighlightBoxes = cite && cite.bboxes ? cite.bboxes : [];
  renderPdfPage();
}

function renderWelcomeChat() {
  el("chatMessages").innerHTML = `
    <div class="chat-welcome">
      <h3>Ask anything about your PDF</h3>
      <p>Type any question, follow-up, or request like <em>"Explain this topic in simple English"</em> or <em>"Compare both methods"</em>.</p>
    </div>
  `;
}

function renderMessages(messages) {
  const container = el("chatMessages");
  if (!messages.length) {
    renderWelcomeChat();
    return;
  }
  container.innerHTML = "";
  for (const m of messages) {
    appendMessageElement(m.role, m.content, m.citations || []);
  }
  container.scrollTop = container.scrollHeight;
}

function appendMessageElement(role, content, citations = []) {
  const welcome = el("chatMessages").querySelector(".chat-welcome");
  if (welcome) welcome.remove();

  const wrapper = document.createElement("div");
  wrapper.className = `msg ${role}`;

  const bubble = document.createElement("div");
  bubble.className = "msg-bubble";
  if (role === "user") {
    bubble.textContent = content;
  } else {
    bubble.innerHTML = renderMarkdown(content, citations);
    attachCitationHandlers(bubble, citations);
  }
  wrapper.appendChild(bubble);

  if (role === "assistant" && content) {
    const actions = document.createElement("div");
    actions.className = "msg-actions";
    const copyBtn = document.createElement("button");
    copyBtn.className = "copy-btn";
    copyBtn.textContent = "Copy";
    copyBtn.onclick = () => {
      navigator.clipboard.writeText(content);
      copyBtn.textContent = "Copied!";
      setTimeout(() => (copyBtn.textContent = "Copy"), 1500);
    };
    actions.appendChild(copyBtn);
    wrapper.appendChild(actions);
  }

  el("chatMessages").appendChild(wrapper);
  el("chatMessages").scrollTop = el("chatMessages").scrollHeight;
  return wrapper;
}

function attachCitationHandlers(container, citations) {
  container.querySelectorAll(".cite-pill").forEach((pill) => {
    pill.addEventListener("click", () => {
      setRightPreviewOpen(true);
      jumpToPage(Number(pill.dataset.page), citations);
    });
  });
}

async function uploadFile(file) {
  if (!file) return;
  const form = new FormData();
  form.append("file", file);
  const res = await fetch("/api/documents", { method: "POST", body: form });
  if (!res.ok) {
    const err = await res.json();
    alert(err.detail || "Upload failed");
    return;
  }
  const doc = await res.json();
  await fetchDocuments();
  selectDocument(doc.id);
}

// Chat submission with SSE streaming
el("chatForm").addEventListener("submit", async (e) => {
  e.preventDefault();
  const query = el("chatInput").value.trim();
  if (!query || !state.activeDocId || state.isStreaming) return;

  el("chatInput").value = "";
  state.isStreaming = true;
  el("sendBtn").disabled = true;
  el("chatInput").disabled = true;

  appendMessageElement("user", query);

  const assistantWrapper = appendMessageElement("assistant", "");
  const bubble = assistantWrapper.querySelector(".msg-bubble");
  bubble.innerHTML = `<span class="status-line">Thinking...</span>`;

  let streamedText = "";
  try {
    const response = await fetch("/api/chat", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        document_id: state.activeDocId,
        conversation_id: state.activeConversationId,
        query,
      }),
    });

    const reader = response.body.getReader();
    const decoder = new TextDecoder();
    let buffer = "";

    while (true) {
      const { value, done } = await reader.read();
      if (done) break;
      buffer += decoder.decode(value, { stream: true });
      const lines = buffer.split("\n\n");
      buffer = lines.pop() || "";

      for (const line of lines) {
        if (!line.startsWith("data: ")) continue;
        const payload = JSON.parse(line.slice(6));
        if (payload.type === "meta") {
          state.activeConversationId = payload.conversation_id;
        } else if (payload.type === "status") {
          if (!streamedText) {
            bubble.innerHTML = `<span class="status-line">${payload.message}</span>`;
          }
        } else if (payload.type === "token") {
          streamedText += payload.text;
          bubble.innerHTML = renderMarkdown(streamedText);
          el("chatMessages").scrollTop = el("chatMessages").scrollHeight;
        } else if (payload.type === "done") {
          bubble.innerHTML = renderMarkdown(payload.content, payload.citations || []);
          attachCitationHandlers(bubble, payload.citations || []);
          const actions = document.createElement("div");
          actions.className = "msg-actions";
          const copyBtn = document.createElement("button");
          copyBtn.className = "copy-btn";
          copyBtn.textContent = "Copy";
          copyBtn.onclick = () => {
            navigator.clipboard.writeText(payload.content);
            copyBtn.textContent = "Copied!";
            setTimeout(() => (copyBtn.textContent = "Copy"), 1500);
          };
          actions.appendChild(copyBtn);
          assistantWrapper.appendChild(actions);
        } else if (payload.type === "error") {
          bubble.innerHTML = `<span style="color:#ef4444">${payload.message}</span>`;
        }
      }
    }
  } catch (err) {
    bubble.innerHTML = `<span style="color:#ef4444">Connection error: ${err.message}</span>`;
  } finally {
    state.isStreaming = false;
    const active = state.documents.find((d) => d.id === state.activeDocId);
    updateChatAvailability(active);
    fetchPastChats(state.activeDocId);
    el("chatInput").focus();
  }
});

// Enter to send, Shift+Enter for newline
el("chatInput").addEventListener("keydown", (e) => {
  if (e.key === "Enter" && !e.shiftKey) {
    e.preventDefault();
    el("chatForm").dispatchEvent(new Event("submit"));
  }
});

document.querySelectorAll(".quick-chip").forEach((chip) => {
  chip.addEventListener("click", () => {
    if (chip.disabled) return;
    el("chatInput").value = chip.dataset.prompt || "";
    el("chatForm").dispatchEvent(new Event("submit"));
  });
});

// Upload events
el("fileInput").addEventListener("change", (e) => {
  if (e.target.files[0]) uploadFile(e.target.files[0]);
  e.target.value = "";
});

const dropzone = el("dropzone");
dropzone.addEventListener("dragover", (e) => {
  e.preventDefault();
  dropzone.classList.add("dragover");
});
dropzone.addEventListener("dragleave", () => dropzone.classList.remove("dragover"));
dropzone.addEventListener("drop", (e) => {
  e.preventDefault();
  dropzone.classList.remove("dragover");
  if (e.dataTransfer.files[0]) uploadFile(e.dataTransfer.files[0]);
});

// Page navigation & zoom
el("prevPageBtn").addEventListener("click", () => jumpToPage(state.currentPage - 1));
el("nextPageBtn").addEventListener("click", () => jumpToPage(state.currentPage + 1));
el("pageInput").addEventListener("change", (e) => jumpToPage(e.target.value));
el("zoomOutBtn").addEventListener("click", () => {
  state.zoom = Math.max(0.8, +(state.zoom - 0.2).toFixed(1));
  renderPdfPage();
});
el("zoomInBtn").addEventListener("click", () => {
  state.zoom = Math.min(2.8, +(state.zoom + 0.2).toFixed(1));
  renderPdfPage();
});

// New Chat & Preview Toggle
async function startNewChat() {
  if (!state.activeDocId) return;
  const res = await fetch("/api/conversations", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify({ document_id: state.activeDocId, title: "New Chat" }),
  });
  const conv = await res.json();
  state.activeConversationId = conv.id;
  renderWelcomeChat();
  await fetchPastChats(state.activeDocId);
}

el("newChatBtn").addEventListener("click", startNewChat);
el("pastChatsNewBtn").addEventListener("click", startNewChat);
el("togglePreviewBtn").addEventListener("click", () => setRightPreviewOpen(!state.previewOpen));
el("closePreviewBtn").addEventListener("click", () => setRightPreviewOpen(false));

// Resizable 3-pane layout
function initPaneResizers() {
  const sidebar = el("sidebar");
  const rightPane = el("rightPane");
  const leftResizer = el("leftResizer");
  const rightResizer = el("rightResizer");
  if (!sidebar || !rightPane || !leftResizer || !rightResizer) return;

  const minCenter = 300;
  const savedLeft = parseInt(localStorage.getItem("pdfAssistant.leftWidth") || "", 10);
  const savedRight = parseInt(localStorage.getItem("pdfAssistant.rightWidth") || "", 10);
  if (!Number.isNaN(savedLeft)) sidebar.style.width = `${Math.max(190, Math.min(480, savedLeft))}px`;
  if (!Number.isNaN(savedRight)) rightPane.style.width = `${Math.max(240, Math.min(760, savedRight))}px`;

  const bindResizer = (handle, side) => {
    handle.addEventListener("mousedown", (e) => {
      e.preventDefault();
      handle.classList.add("dragging");
      document.body.classList.add("resizing");

      const onMove = (ev) => {
        const total = window.innerWidth;
        if (side === "left") {
          const maxLeft = Math.min(480, total - rightPane.offsetWidth - minCenter - 12);
          const next = Math.max(190, Math.min(maxLeft, ev.clientX));
          sidebar.style.width = `${next}px`;
        } else {
          const maxRight = Math.min(760, total - sidebar.offsetWidth - minCenter - 12);
          const next = Math.max(240, Math.min(maxRight, total - ev.clientX));
          rightPane.style.width = `${next}px`;
        }
      };

      const onUp = () => {
        handle.classList.remove("dragging");
        document.body.classList.remove("resizing");
        localStorage.setItem("pdfAssistant.leftWidth", String(sidebar.offsetWidth));
        localStorage.setItem("pdfAssistant.rightWidth", String(rightPane.offsetWidth));
        window.removeEventListener("mousemove", onMove);
        window.removeEventListener("mouseup", onUp);
      };

      window.addEventListener("mousemove", onMove);
      window.addEventListener("mouseup", onUp);
    });
  };

  bindResizer(leftResizer, "left");
  bindResizer(rightResizer, "right");
}

document.addEventListener("click", () => {
  const menu = document.querySelector(".doc-menu");
  if (menu) menu.remove();
});

// Initialize
initPaneResizers();
const pill = el("providerPill");
if (pill) {
  pill.textContent = "Built-in Offline AI (Ready)";
  pill.className = "provider-pill ok";
}
fetchDocuments();
