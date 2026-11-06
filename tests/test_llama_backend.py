from __future__ import annotations

import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from types import SimpleNamespace

import pytest

from redsquirrel.config import LlmSettings
from redsquirrel.errors import ModelUnavailable
from redsquirrel.llm.base import CancelToken
from redsquirrel.llm.llama_backend import LlamaBackend


class _FakeLlama:
    thread_ids: set[int] = set()
    active = 0
    max_active = 0

    def __init__(self, **options) -> None:
        self.abort_callback = options["abort_callback"]
        self.thread_ids.add(threading.get_ident())

    def tokenize(self, text: bytes, add_bos: bool = False) -> list[int]:
        assert not add_bos
        self.thread_ids.add(threading.get_ident())
        return list(text)

    def create_completion(self, prompt: str, stream: bool, **_options):
        self.thread_ids.add(threading.get_ident())
        if self.abort_callback():
            raise RuntimeError("cancelled")
        type(self).active += 1
        type(self).max_active = max(type(self).max_active, type(self).active)
        time.sleep(0.01)
        type(self).active -= 1
        if stream:
            return iter(
                [
                    {"choices": [{"text": "hello"}]},
                    {"choices": [{"text": " world"}]},
                ]
            )
        return {
            "choices": [{"text": "answer"}],
            "usage": {"prompt_tokens": 3, "completion_tokens": 2},
        }


@pytest.fixture
def backend(tmp_path, monkeypatch):
    model = tmp_path / "approved.gguf"
    model.write_bytes(b"local model")
    monkeypatch.setitem(sys.modules, "llama_cpp", SimpleNamespace(Llama=_FakeLlama))
    _FakeLlama.thread_ids = set()
    _FakeLlama.active = 0
    _FakeLlama.max_active = 0
    instance = LlamaBackend(
        LlmSettings(model_path=model, allowed_models=[model.name])
    )
    yield instance
    instance.close()


def test_all_model_operations_run_on_one_owner_thread(backend) -> None:
    with ThreadPoolExecutor(max_workers=2) as pool:
        results = list(pool.map(lambda prompt: backend.generate(prompt).text, ("a", "b")))
    assert results == ["answer", "answer"]
    assert backend.tokenize("abc") == [97, 98, 99]
    assert list(backend.stream("question")) == ["hello", " world"]
    assert len(_FakeLlama.thread_ids) == 1
    assert _FakeLlama.max_active == 1


def test_cancel_token_reaches_llama_abort_callback(backend) -> None:
    token = CancelToken()
    token.cancel()
    with pytest.raises(RuntimeError, match="cancelled"):
        backend.generate("question", cancel=token)


def test_unchanged_model_digest_is_reused(backend, monkeypatch) -> None:
    expected = backend.ensure_model()
    monkeypatch.setattr(
        "redsquirrel.llm.llama_backend._sha256",
        lambda _path: pytest.fail("unchanged model was hashed again"),
    )
    assert backend.ensure_model() == expected


def test_allowlist_is_checked_before_loading(tmp_path, monkeypatch) -> None:
    model = tmp_path / "unapproved.gguf"
    model.write_bytes(b"local model")
    loaded = False

    class NeverLoad:
        def __init__(self, **_options) -> None:
            nonlocal loaded
            loaded = True

    monkeypatch.setitem(sys.modules, "llama_cpp", SimpleNamespace(Llama=NeverLoad))
    backend = LlamaBackend(
        LlmSettings(model_path=model, allowed_models=["different.gguf"])
    )
    try:
        with pytest.raises(ModelUnavailable, match="not in llm.allowed_models"):
            backend.ensure_model()
        assert not loaded
    finally:
        backend.close()
