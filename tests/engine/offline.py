"""What answers the engine's requests in a test: `urllib.request.urlopen`, once patched.

**Never the network.** A test that patches `urlopen` is answered by its patch, as
it was when the code asking was Python; one that does not is told so loudly.
The unpatched function is remembered at import, so there is no way to forget.
"""

from __future__ import annotations

import socket
import urllib.error
import urllib.request
from typing import Any

_REAL = urllib.request.urlopen


def answer(url: str, timeout: float, wiki: bool) -> tuple[str, int, bytes, str]:
    """`(failure, status, body, reason)` for one request."""
    call: Any = urllib.request.urlopen
    if call is _REAL:
        raise RuntimeError(f"a test asked the network for {url}")
    from engine.remote import api

    asked: Any = urllib.request.Request(url, headers={"User-Agent": api.WIKI_USER_AGENT}) if wiki else url
    try:
        with call(asked, timeout=timeout) as reply:
            return "", 200, reply.read(), ""
    except urllib.error.HTTPError as problem:
        return "http", problem.code, b"", ""
    except TimeoutError:
        return "timeout", 0, b"", ""
    except urllib.error.URLError as problem:
        if isinstance(problem.reason, socket.timeout):
            return "timeout", 0, b"", ""
        return "network", 0, b"", str(problem.reason)
