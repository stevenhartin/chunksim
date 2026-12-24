"""`model/`, as the tests spell it. See `engine/views.py` for what may go here."""

from __future__ import annotations

from typing import Any

from engine.views import ChunkInfo, adapts


@adapts("model.chunkinfo")
def _chunkinfo(module: Any) -> None:
    module.ChunkInfo = ChunkInfo
