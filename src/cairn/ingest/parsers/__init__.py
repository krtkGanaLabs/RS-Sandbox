"""Parser backends. Swap the backend, keep the IR."""

from cairn.ingest.parsers.base import ParserBackend, get_parser, register_parser

# Importing the backend modules is what executes their register_parser() calls.
# Nothing else imports them by name - the whole point of the registry is that
# callers ask for a backend by string - so without these two lines the registry
# is empty and get_parser() raises "none registered".
#
# Safe to import unconditionally: both modules defer their heavy third-party
# imports (tree_sitter, libclang) to construction time, so importing them costs
# nothing and works even when those packages are absent.
from cairn.ingest.parsers import libclang_cpp, treesitter_cpp  # noqa: F401,E402

__all__ = ["ParserBackend", "get_parser", "register_parser"]
