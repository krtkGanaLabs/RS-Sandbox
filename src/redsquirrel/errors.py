"""Transport-neutral error taxonomy for every Cairn adapter."""

from __future__ import annotations

from enum import StrEnum


class CcaError(Exception):
    """Base for every expected failure. Unexpected exceptions are 500s."""


class ConfigError(CcaError): ...


class RepositoryNotFound(CcaError): ...


class FileNotIndexed(CcaError): ...


class PathEscapesRepository(CcaError):
    """A tool was asked for a path outside the repository root.

    This is a security boundary, not a convenience check: the agent chooses the
    path argument, so every filesystem tool resolves and re-verifies containment.
    """


class ModelUnavailable(CcaError): ...


class GraphUnavailable(CcaError): ...


class IndexingInProgress(CcaError): ...


class ProposalStale(CcaError):
    """Disk content diverged from the proposal's base. Never auto-resolve."""


class ApprovalRequired(CcaError):
    """An apply was attempted on a proposal that no human has approved."""


class ProposalNotFound(CcaError): ...


class TraceNotFound(CcaError): ...


class UnknownGraphQuery(CcaError): ...


class ConversationNotFound(CcaError): ...


class ErrorKind(StrEnum):
    NOT_FOUND = "not_found"
    INVALID_REQUEST = "invalid_request"
    CONFLICT = "conflict"
    FORBIDDEN = "forbidden"
    UNAVAILABLE = "unavailable"


ERROR_KIND_BY_TYPE: dict[type[CcaError], ErrorKind] = {
    RepositoryNotFound: ErrorKind.NOT_FOUND,
    FileNotIndexed: ErrorKind.NOT_FOUND,
    ProposalNotFound: ErrorKind.NOT_FOUND,
    TraceNotFound: ErrorKind.NOT_FOUND,
    ConversationNotFound: ErrorKind.NOT_FOUND,
    PathEscapesRepository: ErrorKind.INVALID_REQUEST,
    UnknownGraphQuery: ErrorKind.INVALID_REQUEST,
    IndexingInProgress: ErrorKind.CONFLICT,
    ProposalStale: ErrorKind.CONFLICT,
    ApprovalRequired: ErrorKind.FORBIDDEN,
    ModelUnavailable: ErrorKind.UNAVAILABLE,
    GraphUnavailable: ErrorKind.UNAVAILABLE,
}


def classify_error(exc: CcaError) -> ErrorKind:
    return next(
        (kind for error_type, kind in ERROR_KIND_BY_TYPE.items()
         if isinstance(exc, error_type)),
        ErrorKind.INVALID_REQUEST,
    )
