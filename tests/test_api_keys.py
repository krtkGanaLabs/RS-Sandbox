"""API keys reach the process only for variables a configured provider reads."""

from __future__ import annotations

import os

from redsquirrel.config import Settings
from redsquirrel.services.container import Container
from redsquirrel.services.core import CairnCore


def test_keys_are_accepted_only_for_provider_variables(tmp_path) -> None:
    core = CairnCore(Container(Settings(data_dir=tmp_path)))
    assert core.set_api_key("PATH", "x")["ok"] is False
    assert core.set_api_key("ANTHROPIC_API_KEY", "sk-test")["ok"] is True
    assert next(p for p in core.providers() if p["name"] == "anthropic")["has_key"] is True
    core.set_api_key("ANTHROPIC_API_KEY", "")
    assert "ANTHROPIC_API_KEY" not in os.environ
