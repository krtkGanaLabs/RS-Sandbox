"""In-process llama.cpp backend with one context-owning worker thread."""

from __future__ import annotations

import hashlib
import os
import queue
import threading
import time
from collections.abc import Callable, Iterator
from concurrent.futures import Future
from dataclasses import dataclass
from pathlib import Path
from typing import Any, TypeVar

from redsquirrel.config import LlmSettings
from redsquirrel.errors import ModelUnavailable
from redsquirrel.llm.base import CancelToken, Completion, ModelInfo

T = TypeVar("T")
_STREAM_END = object()


@dataclass(slots=True)
class _Request:
    run: Callable[[], Any]
    future: Future[Any]


class _ContextOwner:
    """Serial request queue; only this thread may touch the llama context."""

    def __init__(self) -> None:
        self._requests: queue.Queue[_Request | None] = queue.Queue()
        self._thread = threading.Thread(
            target=self._run, name="redsquirrel-llama-context", daemon=True
        )
        self._thread.start()

    def submit(self, run: Callable[[], T]) -> Future[T]:
        future: Future[T] = Future()
        self._requests.put(_Request(run, future))
        return future

    def call(self, run: Callable[[], T]) -> T:
        return self.submit(run).result()

    def close(self) -> None:
        self._requests.put(None)
        self._thread.join()

    def _run(self) -> None:
        while True:
            request = self._requests.get()
            if request is None:
                return
            if not request.future.set_running_or_notify_cancel():
                continue
            try:
                request.future.set_result(request.run())
            except BaseException as exc:
                request.future.set_exception(exc)


class LlamaBackend:
    def __init__(self, settings: LlmSettings) -> None:
        self.settings = settings
        self._owner = _ContextOwner()
        self._model: Any = None
        self._model_info: ModelInfo | None = None
        self._model_signature: tuple[str, int, int] | None = None
        self._active_cancel: CancelToken | None = None
        self._closed = False

    def health(self) -> bool:
        self.ensure_model()
        return True

    def ensure_model(self) -> ModelInfo:
        path = self.settings.model_path.expanduser().resolve()
        if not path.is_file():
            raise ModelUnavailable(f"GGUF model not found: {path}")
        stat = path.stat()
        signature = (str(path), stat.st_size, stat.st_mtime_ns)
        cached = self._model_info if self._model_signature == signature else None
        sha256 = cached.sha256 if cached else _sha256(path)
        allowed = {entry.casefold() for entry in self.settings.allowed_models}
        if allowed and path.name.casefold() not in allowed and sha256.casefold() not in allowed:
            raise ModelUnavailable(
                f"GGUF {path.name!r} ({sha256}) is not in llm.allowed_models"
            )
        if cached:
            return cached

        def load() -> ModelInfo:
            if self._model is None:
                try:
                    from llama_cpp import Llama
                except ImportError as exc:
                    raise ModelUnavailable(
                        "llama-cpp-python is not installed; install the approved prebuilt wheel"
                    ) from exc
                self._model = Llama(
                    model_path=str(path),
                    n_ctx=self.settings.n_ctx,
                    n_threads=self.settings.n_threads or max(1, os.cpu_count() or 1),
                    n_batch=self.settings.n_batch,
                    n_gpu_layers=self.settings.n_gpu_layers,
                    seed=self.settings.seed,
                    abort_callback=self._should_abort,
                    verbose=False,
                )
            info = ModelInfo(
                name=path.name,
                path=str(path),
                sha256=sha256,
                size_bytes=stat.st_size,
            )
            self._model_info = info
            self._model_signature = signature
            return info

        return self._owner.call(load)

    def generate(
        self,
        prompt: str,
        system: str | None = None,
        cancel: CancelToken | None = None,
        **options: object,
    ) -> Completion:
        def run() -> Completion:
            model = self._require_model()
            self._active_cancel = cancel
            started = time.perf_counter_ns()
            try:
                full_prompt = _prompt(prompt, system)
                result = model.create_completion(
                    prompt=full_prompt, stream=False, **self._options(options)
                )
                text = str(result["choices"][0]["text"])
                usage = result.get("usage") or {}
                return Completion(
                    text=text,
                    prompt_eval_count=int(
                        usage.get("prompt_tokens") or len(self._tokenize(full_prompt))
                    ),
                    eval_count=int(
                        usage.get("completion_tokens") or len(self._tokenize(text))
                    ),
                    total_duration_ns=time.perf_counter_ns() - started,
                )
            finally:
                self._active_cancel = None

        self.ensure_model()
        return self._owner.call(run)

    def stream(
        self,
        prompt: str,
        system: str | None = None,
        stats: dict[str, int] | None = None,
        cancel: CancelToken | None = None,
        **options: object,
    ) -> Iterator[str]:
        self.ensure_model()
        output: queue.Queue[str | object] = queue.Queue()
        full_prompt = _prompt(prompt, system)

        def run() -> None:
            model = self._require_model()
            self._active_cancel = cancel
            started = time.perf_counter_ns()
            parts: list[str] = []
            try:
                for chunk in model.create_completion(
                    prompt=full_prompt, stream=True, **self._options(options)
                ):
                    token = str(chunk["choices"][0].get("text") or "")
                    if token:
                        parts.append(token)
                        output.put(token)
                if stats is not None:
                    stats.update(
                        prompt_eval_count=len(self._tokenize(full_prompt)),
                        eval_count=len(self._tokenize("".join(parts))),
                        total_duration_ns=time.perf_counter_ns() - started,
                    )
            finally:
                self._active_cancel = None
                output.put(_STREAM_END)

        future = self._owner.submit(run)
        while True:
            item = output.get()
            if item is _STREAM_END:
                break
            yield str(item)
        future.result()

    def tokenize(self, text: str) -> list[int]:
        self.ensure_model()
        return self._owner.call(lambda: self._tokenize(text))

    def close(self) -> None:
        if self._closed:
            return
        self._owner.close()
        self._closed = True

    def provenance(self) -> dict[str, Any]:
        info = self.ensure_model()
        return {
            "model_path": info.path,
            "model_sha256": info.sha256,
            "n_ctx": self.settings.n_ctx,
            "seed": self.settings.seed,
            "sampler": {
                "temperature": self.settings.temperature,
                "top_p": self.settings.top_p,
                "top_k": self.settings.top_k,
                "min_p": self.settings.min_p,
                "repeat_penalty": self.settings.repeat_penalty,
            },
        }

    def _require_model(self) -> Any:
        if self._model is None:
            raise ModelUnavailable("GGUF model has not been loaded")
        return self._model

    def _tokenize(self, text: str) -> list[int]:
        return list(self._require_model().tokenize(text.encode("utf-8"), add_bos=False))

    def _should_abort(self) -> bool:
        return bool(self._active_cancel and self._active_cancel.cancelled)

    def _options(self, overrides: dict[str, object]) -> dict[str, object]:
        options = {
            "max_tokens": int(overrides.get("num_predict", -1)),
            "temperature": float(overrides.get("temperature", self.settings.temperature)),
            "top_p": float(overrides.get("top_p", self.settings.top_p)),
            "top_k": int(overrides.get("top_k", self.settings.top_k)),
            "min_p": float(overrides.get("min_p", self.settings.min_p)),
            "repeat_penalty": float(
                overrides.get("repeat_penalty", self.settings.repeat_penalty)
            ),
            "seed": int(overrides.get("seed", self.settings.seed)),
        }
        if "stop" in overrides:
            options["stop"] = overrides["stop"]
        return options


def _prompt(prompt: str, system: str | None) -> str:
    return f"{system}\n\n{prompt}" if system else prompt


def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as model:
        for chunk in iter(lambda: model.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()
