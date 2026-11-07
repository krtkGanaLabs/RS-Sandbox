"""The layering rule, enforced.

An architecture document nobody can violate is worth more than one everybody
agrees with. This test fails the build if a lower layer imports an upper one.
"""

from __future__ import annotations

import ast
from pathlib import Path

import pytest

SRC = Path(__file__).resolve().parents[1] / "src" / "redsquirrel"

# Each layer may import itself and anything to its left.
LAYERS: list[tuple[str, ...]] = [
    ("domain",),
    ("config", "errors", "logging"),
    ("storage", "graph", "llm"),
    ("ingest", "retrieval", "changes", "observability"),
    ("agent",),
    ("services",),
    ("cli", "mcp_server"),
]

_RANK = {module: i for i, group in enumerate(LAYERS) for module in group}


def _module_layer(path: Path) -> str | None:
    rel = path.relative_to(SRC)
    top = rel.parts[0] if len(rel.parts) > 1 else rel.stem
    return top if top in _RANK else None


def _imports(path: Path) -> list[str]:
    tree = ast.parse(path.read_text(encoding="utf-8"))
    out: list[str] = []
    for node in ast.walk(tree):
        if isinstance(node, ast.ImportFrom) and node.module and node.module.startswith("redsquirrel."):
            out.append(node.module.split(".")[1])
        elif isinstance(node, ast.Import):
            for alias in node.names:
                if alias.name.startswith("redsquirrel."):
                    out.append(alias.name.split(".")[1])
    return out


@pytest.mark.parametrize("path", sorted(SRC.rglob("*.py")), ids=lambda p: str(p.name))
def test_no_upward_imports(path: Path) -> None:
    layer = _module_layer(path)
    if layer is None:
        pytest.skip("module outside the layer map")
    own_rank = _RANK[layer]
    for imported in _imports(path):
        if imported not in _RANK:
            continue
        assert _RANK[imported] <= own_rank, (
            f"{path.relative_to(SRC)} (layer '{layer}') imports 'redsquirrel.{imported}', "
            f"which sits in a higher layer. Dependencies must point downward."
        )


def test_domain_imports_nothing_from_cca() -> None:
    for path in (SRC / "domain").rglob("*.py"):
        for imported in _imports(path):
            assert imported == "domain", (
                f"redsquirrel/domain/{path.name} imports redsquirrel.{imported}; the domain layer must "
                "depend only on the standard library."
            )


def test_bindings_import_only_services() -> None:
    for path in (SRC / "bindings").rglob("*.py"):
        assert set(_imports(path)) <= {"services"}, (
            f"{path.relative_to(SRC)} reaches below the CairnCore facade"
        )


def test_mcp_server_imports_only_services() -> None:
    imports = set(_imports(SRC / "mcp_server.py"))
    assert imports <= {"services"}, f"mcp_server.py reaches around CairnCore: {imports}"


def test_cli_imports_only_services() -> None:
    imports = set(_imports(SRC / "cli.py"))
    # the mcp command starts its sibling entry point, which itself only uses services
    assert imports <= {"services", "mcp_server"}, f"cli.py reaches around CairnCore: {imports}"


def test_only_container_constructs_concrete_llm_backend() -> None:
    importers = []
    for path in SRC.rglob("*.py"):
        if "redsquirrel.llm.llama_backend" in path.read_text(encoding="utf-8"):
            importers.append(path.relative_to(SRC).as_posix())
    assert importers == ["services/container.py"]


def test_network_access_only_in_provider_modules() -> None:
    """Only ``llm/providers/`` may open a connection, and only as a client.

    Everything else - indexing, retrieval, storage, the agent - works on local
    data. A server stack is forbidden everywhere: the package never listens.
    """
    forbidden = {"socket", "ssl", "http.client", "http.server", "httpx", "requests", "urllib.request",
                 "urllib3", "aiohttp", "websockets", "fastapi", "uvicorn"}
    servers = {"http.server", "fastapi", "uvicorn", "websockets"}
    providers = SRC / "llm" / "providers"
    for path in SRC.rglob("*.py"):
        if providers in path.parents:
            forbidden_here = servers
        else:
            forbidden_here = forbidden
        tree = ast.parse(path.read_text(encoding="utf-8"))
        imports = {
            node.module
            for node in ast.walk(tree)
            if isinstance(node, ast.ImportFrom) and node.module
        }
        imports.update(
            alias.name
            for node in ast.walk(tree)
            if isinstance(node, ast.Import)
            for alias in node.names
        )
        assert not imports.intersection(forbidden_here), (
            f"{path.relative_to(SRC)} imports network capability "
            f"{imports.intersection(forbidden_here)}"
        )


def test_token_count_has_no_character_estimate() -> None:
    for path in SRC.rglob("*.py"):
        source = path.read_text(encoding="utf-8")
        assert "CHARS_PER_TOKEN" not in source
        assert "len(text) // 3" not in source
