"""Pure domain types. This package must not import anything outside the stdlib.

Layering rule: every other layer may import ``redsquirrel.domain``; ``redsquirrel.domain`` imports
nothing from ``redsquirrel``. Enforced by ``tests/test_layering.py``.
"""
