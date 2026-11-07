"""Narrow surface imported by the embedded C++ host."""

from redsquirrel.llm.base import CancelToken
from redsquirrel.services.core import CairnCore
from redsquirrel.services.dto import (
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
    "CancelToken",
    "CairnCore",
    "GraphQueryRequest",
    "IndexRequest",
    "NewConversation",
    "OpenRepoRequest",
    "PinRequest",
    "ResumeRequest",
    "to_json",
]
