"""Run both implementations of the scrape over one set of saved responses.

    python tools/shadow_remote.py DIR            # compare, never touching the network
    python tools/shadow_remote.py DIR --record   # fetch whatever DIR does not hold yet

`DIR` holds one file a response and an `index.json` naming the URL each answers.
Developer tool for the port; it goes when the port is done.
"""

import hashlib
import io
import json
import sys
import time
import urllib.request
from collections.abc import Callable
from pathlib import Path
from typing import Any

from chunksim import _engine
from chunksim.costing import heuristics, recipe_rates
from chunksim.costing.inputs import recipes_from
from chunksim.model.chunkinfo import ChunkInfo
from chunksim.remote import api, bounty, courier, gathering
from chunksim.remote.scrape import scrape, scrape_recipes
from chunksim.store import cache


class Saved:
    """A directory of responses, by URL."""

    def __init__(self, root: Path, record: bool) -> None:
        self.root, self.record = root, record
        path = root / "index.json"
        self.index: dict[str, str] = json.loads(path.read_text()) if path.exists() else {}
        self.asked: list[str] = []
        self.live = urllib.request.urlopen

    def body(self, url: str, request: Any = None) -> bytes:
        self.asked.append(url)
        if url not in self.index:
            if not self.record:
                raise SystemExit(f"not saved: {url}")
            key = hashlib.sha256(url.encode()).hexdigest()[:24]
            with self.live(request or url, timeout=60) as response:
                (self.root / key).write_bytes(response.read())
            self.index[url] = key
            (self.root / "index.json").write_text(json.dumps(self.index, indent=1))
            time.sleep(0.2)
        return (self.root / self.index[url]).read_bytes()

    def urlopen(self, target: Any, timeout: float | None = None) -> io.BytesIO:
        url = target if isinstance(target, str) else target.full_url
        return io.BytesIO(self.body(url, target))


def differences(left: Any, right: Any, path: str = "") -> list[str]:
    if isinstance(left, dict) and isinstance(right, dict):
        found = [f"{path}.{key}: only in {'python' if key in left else 'c++'}" for key in left.keys() ^ right.keys()]
        for key in left.keys() & right.keys():
            found += differences(left[key], right[key], f"{path}.{key}")
        return found
    if isinstance(left, list) and isinstance(right, list) and len(left) == len(right):
        return [line for at, pair in enumerate(zip(left, right)) for line in differences(*pair, f"{path}[{at}]")]
    same = type(left) is type(right) and left == right
    return [] if same else [f"{path}: {str(left)[:90]!r} / {str(right)[:90]!r}"]


def main() -> int:
    saved = Saved(Path(sys.argv[1]), "--record" in sys.argv)
    urllib.request.urlopen = saved.urlopen  # type: ignore[assignment]
    remote = _engine.remote
    remote.use_transport(lambda url, timeout, wiki: saved.body(url))
    data = cache.read_chunkinfo()
    info, compiled = ChunkInfo(data), _engine.chunk_info(data)
    failed = 0

    def compare(name: str, python: Callable[[], Any], native: Callable[[], Any]) -> tuple[Any, Any]:
        nonlocal failed
        saved.asked.clear()
        started = time.perf_counter()
        left = python()
        middle, asked = time.perf_counter(), list(saved.asked)
        saved.asked.clear()
        right = native()
        ended = time.perf_counter()
        wrong = differences(json.loads(json.dumps(left)), json.loads(json.dumps(right)))
        if asked != saved.asked:
            wrong.append(f"requests differ: {len(asked)} / {len(saved.asked)}")
        # What is written keeps a dict's order, so the order is part of the answer.
        if not wrong and json.dumps(left) != json.dumps(right):
            wrong.append("written differently")
        failed += len(wrong)
        print(f"{name:<16} {len(wrong)} differ   python {middle - started:.2f}s  c++ {ended - middle:.2f}s")
        for line in wrong[:12]:
            print(f"    {line}")
        return left, right

    def by_hand() -> list[Any]:
        steps: list[str] = []
        found = scrape(info, progress=steps.append)
        return [found.config, found.coverage, found.sources, found.counts, found.sheet_error, found.summary, steps]

    def natively() -> list[Any]:
        steps: list[str] = []
        return [*remote.scrape(compiled, steps.append), steps]

    def gathered() -> list[Any]:
        steps: list[str] = []
        found = gathering.build_tables(api.fetch_wiki_transclusions, api.fetch_wiki_pages, progress=steps.append)
        return [found.as_dict(), sum(map(len, found.curves.values())), len(found.curves),
                sum(map(len, found.actions.values())), len(found.actions), steps]

    def gathered_natively() -> list[Any]:
        steps: list[str] = []
        return [*remote.gather_tables(steps.append), steps]

    config, _ = compare("heuristics", by_hand, natively)
    recipes, _ = compare("recipes", scrape_recipes, remote.scrape_recipes)
    compare("unjoined", lambda: list(recipe_rates.unjoined_outputs(info, recipes_from(recipes))),
            lambda: remote.unjoined_outputs(compiled, recipes))
    compare("gather-tables", gathered, gathered_natively)
    compare("courier", lambda: courier.build_tables(api.fetch_wiki_pages).as_dict(), remote.courier_tables)
    compare("bounty", lambda: bounty.build_tables(api.fetch_wiki_pages).as_dict(), remote.bounty_tables)
    compare("overridden", lambda: heuristics.disagreements(config[0], cache.read_overrides()),
            lambda: remote.disagreements(config[0], cache.read_overrides()))
    compare("tile version", api.fetch_map_tile_version, remote.fetch_map_tile_version)
    remote.use_transport(None)
    print(f"{failed} differ")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
