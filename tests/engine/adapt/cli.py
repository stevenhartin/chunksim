"""`cli/`, as the tests spell it. See `engine/views.py` for what may go here."""

from __future__ import annotations

import ctypes
import os
import sys
import tempfile
from collections.abc import Iterator, Sequence
from contextlib import contextmanager
from typing import Any

import engine._reflected as _reflected
from engine.views import adapts


@contextmanager
def _printed() -> Iterator[None]:
    """What the program writes to its own two streams, handed on to `sys`'s.

    pytest's `capsys` replaces `sys.stdout`; the program has never heard of it.
    """
    libc = ctypes.CDLL(None)
    with tempfile.TemporaryFile() as out, tempfile.TemporaryFile() as err:
        streams = ((1, out, sys.stdout), (2, err, sys.stderr))
        kept = [os.dup(number) for number, _, _ in streams]
        for number, held, stream in streams:
            stream.flush()
            os.dup2(held.fileno(), number)
        try:
            yield
        finally:
            libc.fflush(None)
            for old, (number, held, stream) in zip(kept, streams, strict=True):
                os.dup2(old, number)
                os.close(old)
                held.seek(0)
                stream.write(held.read().decode("utf-8"))


@adapts("cli.app")
def _app(module: Any) -> None:
    run = module.run

    def main(argv: Sequence[str]) -> int:
        with _printed():
            code: int = run(list(argv))
        return code

    module.main = main


@adapts("cli.common")
def _common(module: Any) -> None:
    module.MapAmbiguityError = _reflected.MapAmbiguityError
