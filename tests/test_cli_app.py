"""Tests for `cli/app.py`: the parser, `main`'s exit codes and the provenance line.

`project`, `cached_map`, `simulatable` and `derived_entries` come from
`conftest.py`, so the cache under test is a temporary one rather than the
project's own.
"""

from __future__ import annotations

import io
import json
from collections.abc import Callable, Mapping
from datetime import UTC, datetime, timedelta
from pathlib import Path
from typing import Any

import pytest

from engine.remote.api import DEFAULT_TIMEOUT, map_url
from engine.cli.app import main
from engine.cli.common import MapAmbiguityError, resolve_map
from engine.model.summary import format_age
from engine.store.cache import write_cache


def test_fetch_requires_a_map_because_nothing_local_can_imply_one(
    project: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """The one `--map` with no default. Every other subcommand reads a map
    that is already cached; `fetch` names one that by definition is not."""
    with pytest.raises(SystemExit):
        main(["fetch"])

    asked: list[tuple[str, float]] = []

    def urlopen(url: str, timeout: float) -> io.BytesIO:
        asked.append((url, timeout))
        return io.BytesIO(b'{"chunks": {}}')

    monkeypatch.setattr("urllib.request.urlopen", urlopen)
    assert main(["fetch", "--map", "fray"]) == 0

    assert asked == [(map_url("fray"), DEFAULT_TIMEOUT)]


def test_an_omitted_map_resolves_to_the_sole_cached_one(
    project: Path,
    cached_map: Callable[[dict[str, Any], dict[str, Any]], None],
    capsys: pytest.CaptureFixture[str],
) -> None:
    """**There is no house map id.** What a command can honestly infer is the
    cache: one map cached is unambiguously the one you meant."""
    cached_map({"chunks": {"unlocked": {"50_50": True}}}, {})

    assert resolve_map() == "fray"
    assert main(["show"]) == 0
    assert "map            fray" in capsys.readouterr().out


def test_an_empty_cache_and_an_ambiguous_one_fail_differently(project: Path) -> None:
    """An empty cache needs a fetch; an ambiguous one needs a choice. Saying
    so precisely is the whole value of refusing to guess."""
    with pytest.raises(MapAmbiguityError, match="no maps cached"):
        resolve_map()

    for name in ("one", "two"):
        write_cache(name, {"chunks": {"unlocked": {}}})

    with pytest.raises(MapAmbiguityError, match="one, two"):
        resolve_map()


def test_parser_requires_a_subcommand() -> None:
    with pytest.raises(SystemExit):
        main([])


def test_every_command_stamps_which_install_answered(
    project: Path, online: Callable[[Mapping[str, Any]], None],
    monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    """**`pipx install` without `--force` is a silent no-op**, so `fray` on
    `PATH` can be an older build than the checkout and nothing says so. The
    line goes to **stderr**, because nine subcommands can write their whole
    answer to stdout with `--export-json -`.
    """
    monkeypatch.delenv("CHUNKSIM_NO_WATERMARK", raising=False)
    online({"/maps/": {"chunks": {"unlocked": {"50_50": True}}}})

    assert main(["fetch", "--map", "fray"]) == 0

    captured = capsys.readouterr()
    assert captured.err.startswith("chunksim ")
    assert "chunksim " not in captured.out.split("\n")[0]


def test_the_stamp_stays_off_the_stream_the_answer_goes_to(
    project: Path, online: Callable[[Mapping[str, Any]], None],
    monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    """`chunksim maps list --export-json -` has to stay pipeable into `jq`."""
    monkeypatch.delenv("CHUNKSIM_NO_WATERMARK", raising=False)
    online({"/maps/": {"chunks": {"unlocked": {"50_50": True}}}})
    main(["fetch", "--map", "fray"])
    capsys.readouterr()

    assert main(["maps", "list", "--export-json", "-"]) == 0

    assert json.loads(capsys.readouterr().out)  # not "fray 0.1.0 ...{"


@pytest.mark.parametrize(
    ("delta", "expected"),
    [
        (timedelta(seconds=5), "5s ago"),
        (timedelta(minutes=3), "3m ago"),
        (timedelta(hours=5), "5h ago"),
        (timedelta(days=2), "2d ago"),
        (timedelta(seconds=-30), "0s ago"),
    ],
)
def test_format_age_buckets(delta: timedelta, expected: str) -> None:
    assert format_age((datetime.now(UTC) - delta).isoformat()) == expected


def test_format_age_assumes_utc_for_a_naive_timestamp() -> None:
    naive = datetime.now(UTC).replace(tzinfo=None).isoformat()

    assert format_age(naive) == "0s ago"


@pytest.mark.parametrize("value", ["not a timestamp", None, 1709907279995])
def test_format_age_reports_unusable_input_as_unknown(
    value: object, project: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """A map's own stamp, which a hand-edited file may have lost."""
    path = write_cache("fray", {})
    path.write_text(json.dumps({**json.loads(path.read_text("utf-8")), "fetched_at": value}), "utf-8")

    assert main(["show"]) == 0
    assert "unknown" in capsys.readouterr().out
