"""Pure domain types. This package must not import anything outside the stdlib.

Layering rule: every other layer may import ``cairn.domain``; ``cairn.domain`` imports
nothing from ``cairn``. Enforced by ``tests/test_layering.py``.
"""
