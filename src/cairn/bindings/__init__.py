"""Narrow surface imported by the embedded C++ host."""

from cairn.services.core import CairnCore
from cairn.services.dto import (
    AskRequest,
    GraphQueryRequest,
    IndexRequest,
    NewConversation,
    OpenRepoRequest,
    PinRequest,
    ResumeRequest,
    to_json,
)

__all__ = [
    "AskRequest",
    "CairnCore",
    "GraphQueryRequest",
    "IndexRequest",
    "NewConversation",
    "OpenRepoRequest",
    "PinRequest",
    "ResumeRequest",
    "to_json",
]
