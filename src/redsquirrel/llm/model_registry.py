"""Role aliases sharing the process's single serialized LLM backend."""

from __future__ import annotations

from dataclasses import dataclass

from redsquirrel.llm.base import LlmBackend


@dataclass(slots=True)
class AgentModelRegistry:
    supervisor: LlmBackend
    worker: LlmBackend
    synthesizer: LlmBackend

    @classmethod
    def from_backend(cls, backend: LlmBackend) -> AgentModelRegistry:
        return cls(supervisor=backend, worker=backend, synthesizer=backend)

    def ensure_models(self) -> dict[str, str]:
        model = self.worker.ensure_model().name
        return {"supervisor": model, "worker": model, "synthesizer": model}

    def close(self) -> None:
        self.worker.close()
