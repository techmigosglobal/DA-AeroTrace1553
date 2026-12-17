"""Hybrid semantic + BM25 retrieval, RRF fusion, reranking, and evidence expansion."""

from __future__ import annotations

import re
from dataclasses import dataclass
from typing import Any

import numpy as np
from rank_bm25 import BM25Okapi

from .llm_client import UnifiedLLMClient

_STOPWORDS = {
    "a", "an", "the", "is", "are", "was", "were", "be", "been", "being",
    "in", "on", "at", "to", "for", "of", "with", "by", "from", "as",
    "and", "or", "but", "if", "then", "that", "this", "these", "those",
    "it", "its", "how", "what", "why", "when", "where", "which", "who",
    "explain", "tell", "me", "about", "does", "do", "did", "can", "could",
}


def _tokenize_for_bm25(text: str) -> list[str]:
    tokens = re.findall(r"[a-zA-Z0-9_]+", text.lower())
    return [t for t in tokens if len(t) > 1 and t not in _STOPWORDS]


@dataclass
class RetrievedChunk:
    chunk: dict[str, Any]
    semantic_score: float
    bm25_score: float
    rrf_score: float
    rerank_score: float


class HybridRetriever:
    """Combines dense semantic search, BM25, RRF fusion, reranking, and context expansion."""

    def __init__(self, llm: UnifiedLLMClient | None = None) -> None:
        self.llm = llm

    def retrieve(
        self,
        *,
        search_query: str,
        original_query: str,
        chunks: list[dict[str, Any]],
        top_k: int = 8,
        relevance_threshold: float = 0.22,
        use_llm_rerank: bool = True,
    ) -> list[RetrievedChunk]:
        if not chunks:
            return []

        # 1. BM25 lexical scores (include section headings for accurate section/topic hits)
        tokenized_corpus = [
            _tokenize_for_bm25(f"{c.get('section_path', '')} {c['text']}")
            for c in chunks
        ]
        query_tokens = _tokenize_for_bm25(search_query)
        bm25_scores = np.zeros(len(chunks), dtype=np.float32)
        if query_tokens and any(tokenized_corpus):
            bm25 = BM25Okapi(tokenized_corpus)
            raw_bm25 = np.asarray(bm25.get_scores(query_tokens), dtype=np.float32)
            max_b = float(np.max(raw_bm25)) if len(raw_bm25) else 0.0
            if max_b > 0:
                bm25_scores = raw_bm25 / max_b

        # 2. Dense semantic scores
        sem_scores = np.zeros(len(chunks), dtype=np.float32)
        has_embeddings = all(c.get("embedding") is not None for c in chunks)
        if has_embeddings and self.llm is not None:
            q_vecs = self.llm.embed_texts([search_query])
            if q_vecs:
                q_vec = q_vecs[0]
                mat = np.vstack([c["embedding"] for c in chunks])
                if mat.shape[1] == q_vec.shape[0]:
                    sem_scores = mat @ q_vec

        # 2b. Explicit page-number targeting (e.g., "page 5", "p. 12")
        requested_pages = {
            int(p)
            for p in re.findall(r"(?:\bpages?\b|\bp\.)\s*(\d+)", original_query, flags=re.IGNORECASE)
        }
        page_boost = np.zeros(len(chunks), dtype=np.float32)
        if requested_pages:
            for idx, c in enumerate(chunks):
                if any(c["page_start"] <= p <= c["page_end"] for p in requested_pages):
                    page_boost[idx] = 0.55

        # 3. Reciprocal Rank Fusion (semantic weighted higher than lexical to prevent common-word traps)
        sem_order = np.argsort(-sem_scores)
        bm25_order = np.argsort(-bm25_scores)
        sem_rank = np.empty(len(chunks), dtype=np.int32)
        bm25_rank = np.empty(len(chunks), dtype=np.int32)
        sem_rank[sem_order] = np.arange(1, len(chunks) + 1)
        bm25_rank[bm25_order] = np.arange(1, len(chunks) + 1)

        k = 60.0
        w_sem = 1.5 if np.any(sem_scores > 0) else 0.0
        w_lex = 0.8 if np.any(bm25_scores > 0) else 0.0
        rrf_scores = (w_sem / (k + sem_rank)) + (w_lex / (k + bm25_rank)) + page_boost

        # Combine into initial candidate pool
        pool_size = min(24 if not use_llm_rerank else 12, len(chunks))
        candidate_indices = np.argsort(-rrf_scores)[:pool_size]
        candidates = [
            RetrievedChunk(
                chunk=chunks[int(idx)],
                semantic_score=float(sem_scores[int(idx)]),
                bm25_score=float(bm25_scores[int(idx)]),
                rrf_score=float(rrf_scores[int(idx)]),
                rerank_score=float(
                    min(
                        1.0,
                        (0.75 * max(0.0, sem_scores[int(idx)]) + 0.25 * bm25_scores[int(idx)])
                        + page_boost[int(idx)],
                    )
                    if np.any(sem_scores > 0)
                    else min(1.0, float(bm25_scores[int(idx)]) + float(page_boost[int(idx)]))
                ),
            )
            for idx in candidate_indices
        ]

        # 4. Intent-aware LLM reranking (rejects pages that merely share a keyword)
        if use_llm_rerank and self.llm is not None and self.llm.settings.active_api_key_configured():
            candidates = self._llm_rerank(original_query, search_query, candidates)

        # 5. Calibrated relevance threshold filtering (with semantic/lexical safety net)
        filtered = [c for c in candidates if c.rerank_score >= relevance_threshold]
        filtered.sort(key=lambda c: c.rerank_score, reverse=True)
        if not filtered and candidates:
            best = max(candidates, key=lambda c: max(c.semantic_score, c.bm25_score))
            if best.semantic_score >= 0.20 or best.bm25_score >= 0.35 or requested_pages:
                filtered = sorted(candidates, key=lambda c: c.rerank_score, reverse=True)[:3]
        selected = filtered[:top_k]

        # 6. Expand adjacent context only for top surviving hits (same section)
        if not selected:
            return []
        if not use_llm_rerank:
            selected.sort(key=lambda c: (c.chunk["page_start"], c.chunk["chunk_index"]))
            return selected
        by_index = {c["chunk_index"]: c for c in chunks}
        seen_ids = {rc.chunk["id"] for rc in selected}
        expanded: list[RetrievedChunk] = list(selected)

        for rc in selected[:3]:
            idx = rc.chunk["chunk_index"]
            sec = rc.chunk.get("section_path", "")
            for neighbor_idx in (idx - 1, idx + 1):
                nb = by_index.get(neighbor_idx)
                if nb and nb["id"] not in seen_ids and nb.get("section_path", "") == sec:
                    seen_ids.add(nb["id"])
                    expanded.append(
                        RetrievedChunk(
                            chunk=nb,
                            semantic_score=rc.semantic_score * 0.85,
                            bm25_score=rc.bm25_score * 0.85,
                            rrf_score=rc.rrf_score * 0.85,
                            rerank_score=rc.rerank_score * 0.85,
                        )
                    )

        expanded.sort(key=lambda c: (c.chunk["page_start"], c.chunk["chunk_index"]))
        return expanded

    def _llm_rerank(
        self,
        original_query: str,
        search_query: str,
        candidates: list[RetrievedChunk],
    ) -> list[RetrievedChunk]:
        """Ask the LLM to score each candidate 0-10 on true conceptual relevance to the query."""
        if not candidates or self.llm is None:
            return candidates

        passages_text = []
        for i, rc in enumerate(candidates):
            c = rc.chunk
            snippet = c["text"][:450].replace("\n", " ")
            passages_text.append(
                f"[{i}] (Pages {c['page_start']}-{c['page_end']}, Section: {c.get('section_path', '')}): {snippet}"
            )

        system_prompt = (
            "You are a strict relevance judge for a PDF RAG system. "
            "Score each candidate passage from 0 to 10 on how directly its MEANING helps answer the user's complete query. "
            "CRITICAL RULE: Do NOT give high scores merely because a passage contains a matching keyword or topic word. "
            "If a passage only mentions a word in passing without explaining or answering the query, score it 0-2. "
            "Return ONLY valid JSON: {\"scores\": {\"0\": 8, \"1\": 1, ...}}"
        )
        user_prompt = (
            f"Original query: {original_query}\n"
            f"Interpreted search intent: {search_query}\n\n"
            "Candidate passages:\n" + "\n".join(passages_text)
        )
        try:
            data = self.llm.complete_json(system_prompt, user_prompt)
            scores_map = data.get("scores", {})
            if isinstance(scores_map, dict) and scores_map:
                for i, rc in enumerate(candidates):
                    raw_val = scores_map.get(str(i))
                    if raw_val is not None:
                        norm = max(0.0, min(1.0, float(raw_val) / 10.0))
                        # Blend LLM semantic judgement (80%) with retrieval score (20%)
                        rc.rerank_score = 0.80 * norm + 0.20 * rc.rerank_score
        except Exception:
            pass
        return candidates
