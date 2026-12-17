"""Automated verification suite covering PRD Section 10 & Section 14 requirements."""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path
from unittest.mock import MagicMock

import pymupdf as fitz
import numpy as np

from pdf_assistant.config import AppSettings
from pdf_assistant.pdf_parser import chunk_parsed_document, parse_pdf
from pdf_assistant.rag_engine import RAGEngine
from pdf_assistant.retriever import HybridRetriever
from pdf_assistant.storage import LocalStorage


def _create_test_pdf(path: Path) -> None:
    """Create a multi-page PDF with headings, a table, and a common-word collision trap."""
    doc = fitz.open()

    # Page 1: Title + Digital Communication overview (generic mention of "communication")
    p1 = doc.new_page()
    p1.insert_text((72, 72), "Chapter 1: Course Overview", fontsize=18)
    p1.insert_text(
        (72, 110),
        "Good communication skills are essential for engineers. "
        "This syllabus covers team communication, project communication, and technical writing.",
        fontsize=11,
    )

    # Page 2: Another common-word collision page
    p2 = doc.new_page()
    p2.insert_text((72, 72), "Chapter 2: Office Hours", fontsize=18)
    p2.insert_text(
        (72, 110),
        "Student communication with instructors happens via email. "
        "Please keep all communication respectful and timely.",
        fontsize=11,
    )

    # Page 3: Actual technical explanation of how digital communication works
    p3 = doc.new_page()
    p3.insert_text((72, 72), "Chapter 3: How Digital Communication Works", fontsize=18)
    p3.insert_text(
        (72, 110),
        "Digital communication converts information into discrete binary symbols (0s and 1s). "
        "A source encoder compresses the message, a channel encoder adds error-correction bits, "
        "and a modulator maps bits onto carrier waveforms for transmission across a noisy channel.",
        fontsize=11,
    )

    # Page 4: Performance comparison table
    p4 = doc.new_page()
    p4.insert_text((72, 72), "Chapter 4: Modulation Comparison", fontsize=18)
    p4.insert_text(
        (72, 110),
        "Method | Bandwidth Efficiency | Noise Immunity\n"
        "BPSK   | 1 bit/s/Hz           | High\n"
        "16-QAM | 4 bits/s/Hz          | Moderate\n",
        fontsize=11,
    )

    doc.save(str(path))
    doc.close()


class TestIntelligentPDFAssistant(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.tmp_path = Path(self.tmp.name)
        self.pdf_path = self.tmp_path / "sample.pdf"
        _create_test_pdf(self.pdf_path)
        self.storage = LocalStorage(base_dir=self.tmp_path / "data")

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def test_parse_and_section_chunking(self) -> None:
        parsed = parse_pdf(self.pdf_path)
        self.assertEqual(parsed.page_count, 4)
        chunks = chunk_parsed_document(parsed)
        self.assertGreaterEqual(len(chunks), 4)
        # Verify section paths and page metadata are preserved
        pages_covered = {c["page_start"] for c in chunks}
        self.assertIn(3, pages_covered)
        self.assertTrue(any("Digital Communication" in c["section_path"] for c in chunks))

    def test_common_word_collision_and_semantic_ranking(self) -> None:
        """Section 14.3: 'communication' appears on pages 1, 2, and 3; page 3 must rank #1."""
        parsed = parse_pdf(self.pdf_path)
        chunks = chunk_parsed_document(parsed)

        # Simulate semantic embeddings where Page 3 aligns strongly with the technical query
        for c in chunks:
            if c["page_start"] == 3:
                c["embedding"] = np.array([1.0, 0.0, 0.0], dtype=np.float32)
            else:
                c["embedding"] = np.array([0.05, 0.99, 0.0], dtype=np.float32)

        mock_llm = MagicMock()
        mock_llm.settings = AppSettings(provider="openai", openai_api_key="")
        mock_llm.embed_texts.return_value = [np.array([1.0, 0.0, 0.0], dtype=np.float32)]

        retriever = HybridRetriever(llm=mock_llm)
        results = retriever.retrieve(
            search_query="Explain how digital communication works",
            original_query="Explain how digital communication works",
            chunks=chunks,
            top_k=4,
            relevance_threshold=0.35,
            use_llm_rerank=False,
        )
        self.assertTrue(len(results) >= 1)
        self.assertEqual(results[0].chunk["page_start"], 3)
        # Weak common-word collision pages (1 & 2) must be filtered out by threshold
        returned_pages = {r.chunk["page_start"] for r in results}
        self.assertNotIn(1, returned_pages)
        self.assertNotIn(2, returned_pages)

    def test_citation_verification_strips_hallucinated_pages(self) -> None:
        parsed = parse_pdf(self.pdf_path)
        chunks = chunk_parsed_document(parsed)
        from pdf_assistant.retriever import RetrievedChunk

        evidence = [
            RetrievedChunk(
                chunk=c,
                semantic_score=0.9,
                bm25_score=0.8,
                rrf_score=0.03,
                rerank_score=0.9,
            )
            for c in chunks
            if c["page_start"] == 3
        ]
        raw_answer = (
            "Digital communication encodes data into binary symbols [Page 3]. "
            "It also uses quantum relays [Page 99]."
        )
        cleaned, citations = RAGEngine.verify_and_extract_citations(raw_answer, evidence)
        self.assertIn("[Page 3]", cleaned)
        self.assertNotIn("[Page 99]", cleaned)
        self.assertEqual([c["page_number"] for c in citations], [3])

    def test_document_deletion_removes_file_and_db_records(self) -> None:
        dest = self.storage.pdfs_dir / "doc1.pdf"
        dest.write_bytes(self.pdf_path.read_bytes())
        self.storage.create_document("doc1", "sample.pdf", dest, "hash123")
        self.assertTrue(dest.exists())
        self.assertTrue(self.storage.delete_document("doc1"))
        self.assertFalse(dest.exists())
        self.assertIsNone(self.storage.get_document("doc1"))


if __name__ == "__main__":
    unittest.main()
