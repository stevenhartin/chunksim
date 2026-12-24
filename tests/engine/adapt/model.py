"""`model/`, as the tests spell it. See `engine/views.py` for what may go here."""

from __future__ import annotations

from typing import Any

from engine.views import ChunkInfo, adapts


@adapts("model.chunkinfo")
def _chunkinfo(module: Any) -> None:
    module.ChunkInfo = ChunkInfo


@adapts("model.firebase")
def _firebase(module: Any) -> None:
    keyed, decode = module.decode_challenge_keyed, module.decode_payload

    def decode_challenge_keyed(payload: Any, tasks_map: Any, skip_task_ids: bool = False) -> Any:
        # An absent branch reads as `mapping`'s empty one, and no table is what skips the ids.
        return keyed(payload or {}, None if skip_task_ids else tasks_map)

    module.decode_challenge_keyed = decode_challenge_keyed
    module.decode_payload = lambda payload, tasks_map=None: decode(payload, tasks_map)
