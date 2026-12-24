"""The C++ engine as the tests see it: `from engine.costing import wintertodt`.

Every module of `src/chunksim/engine/` under its own path, private names
included. `reflect.hpp` says how a name and a type cross; this only makes the
result importable. Nothing here answers anything itself - **a test that needs
arithmetic done for it is not testing the engine.**
"""

from __future__ import annotations

import importlib.abc
import importlib.machinery
import re
import sys
from pathlib import Path
from types import ModuleType
from typing import Any

try:
    import engine._reflected as _reflected
except ImportError as missing:  # pragma: no cover - an unsuitable compiler
    raise ImportError(
        "the tests' view of the engine is not built: `make engine` builds it, and needs GCC 16"
    ) from missing

NotPorted = _reflected.NotPorted
SOURCES = Path(__file__).resolve().parents[2] / "src" / "chunksim" / "engine"
_FILLERS: dict[str, Any] = _reflected.FILLERS
# What a file of its own held before two or three of them shared one.
_SHARED = {
    "remote.bounty": "remote.courier",
    "remote.farming": "remote.skillcalc",
    "remote.hiscores": "remote.courier",
    "runs.grind": "runs.batch",
    "runs.timeline": "runs.batch",
}
_SHARED |= {name.replace("cli2.", "cli.", 1): name for name in _FILLERS if name.startswith("cli2.")}
_PACKAGES = {name.rpartition(".")[0] for name in _FILLERS} | {"cli"}
_COMMENT = re.compile(r"^[ \t]*// ?(.*)$", re.M)


def _prose(stem: Path) -> str:
    """What a module says about itself, which its comments hold."""
    held = [path.read_text("utf-8") for path in (stem.with_suffix(".hpp"), stem.with_suffix(".cpp")) if path.exists()]
    return "\n".join(line for text in held for line in _COMMENT.findall(text))


class _Finder(importlib.abc.MetaPathFinder, importlib.abc.Loader):
    """`engine.<package>.<module>`, filled when it is first imported."""

    def find_spec(self, name: str, path: Any = None, target: Any = None) -> importlib.machinery.ModuleSpec | None:
        inner = name.removeprefix("engine.")
        if inner == name or not (inner in _FILLERS or inner in _PACKAGES or inner in _SHARED or inner in views.ADAPT):
            return None
        return importlib.machinery.ModuleSpec(name, self, is_package=inner in _PACKAGES)

    def exec_module(self, module: ModuleType) -> None:
        inner = module.__name__.removeprefix("engine.")
        held = _SHARED.get(inner, inner)
        if held in _FILLERS:
            _FILLERS[held](module)
            for name, call in list(vars(module).items()):
                if spelt := SPELT.get(f"{inner}.{name}"):
                    setattr(module, name, views.respell(call, spelt, views.GATHERED.get(f"{inner}.{name}")))
            stem = (SOURCES.parent if held.startswith("cli2.") else SOURCES) / held.replace(".", "/")
            source = stem.with_suffix(".cpp")
            module.__file__ = str(source if source.exists() else stem.with_suffix(".hpp"))
            module.__doc__ = _prose(stem)
        if inner not in _PACKAGES:
            module.__getattr__ = views.resolver(module, inner)  # type: ignore[method-assign]
        if inner in views.ADAPT:
            views.ADAPT[inner](module)


from engine import adapt, offline, views  # noqa: E402,F401
from engine.spelling import SPELT  # noqa: E402

sys.meta_path.append(_Finder())

__all__ = ["NotPorted"]
