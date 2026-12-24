"""Tests for `cli/io.py`: `fetch`, `show`, `chunkinfo` and `heuristics`.

`project`, `cached_map`, `simulatable` and `derived_entries` come from
`conftest.py`, so the cache under test is a temporary one rather than the
project's own.
"""

from __future__ import annotations

import json
from collections.abc import Callable, Mapping
from email.message import Message
from pathlib import Path
from typing import Any
from urllib.error import HTTPError
from urllib.parse import parse_qs, urlsplit

import pytest

from engine.cli.app import main
from engine.costing.dps_bridge import library_version
from engine.remote.api import CHUNKINFO_URL, TASKS_MAP_URL


def _wiki(
    *,
    quest_pages: dict[str, str] | None = None,
    guides: dict[str, str] | None = None,
    sheet: str | Exception = '"Task","XP/Kill","Raw Kills/Hour"\n"Bats","5","800"\n',
) -> dict[str, Any]:
    """Every address `chunksim heuristics` reaches, as `online` takes them."""
    pages = {**(quest_pages or {}), **(guides or {})}

    def asked(url: str) -> dict[str, list[str]]:
        return parse_qs(urlsplit(url).query)

    def listed(url: str) -> dict[str, Any]:
        (prefix,) = asked(url)["apprefix"]
        return {"query": {"allpages": [{"title": title} for title in sorted(guides or {}) if title.startswith(prefix)]}}

    def contents(url: str) -> dict[str, Any]:
        (titles,) = asked(url)["titles"]
        return {
            "query": {
                "pages": [
                    {"title": title, "revisions": [{"slots": {"main": {"content": pages[title]}}}]}
                    for title in titles.split("|")
                    if title in pages
                ]
            }
        }

    return {
        "docs.google.com": sheet,
        "list=allpages": listed,
        "list=embeddedin": {"query": {"embeddedin": []}},
        "action=bucket": {"bucket": []},
        "titles=": contents,
    }


def test_fetch_writes_the_cache(
    project: Path, online: Callable[[Mapping[str, Any]], None]
) -> None:
    online({"/maps/fray.json": {"chunks": {"unlocked": {"50_50": True}}}})

    assert main(["fetch", "--map", "fray"]) == 0
    assert (project / "cache" / "maps" / "fetched" / "fray.json").is_file()


def test_show_summarises_the_cached_map(
    project: Path, online: Callable[[Mapping[str, Any]], None], capsys: pytest.CaptureFixture[str]
) -> None:
    payload = {
        "chunks": {"unlocked": {"50_50": True, "50_51": True}},
        "rules": {"All Shops": True, "Boosting": False},
    }
    online({"/maps/fray.json": payload})
    main(["fetch", "--map", "fray"])
    capsys.readouterr()

    assert main(["show"]) == 0

    out = capsys.readouterr().out
    assert "unlocked       2 chunks" in out
    assert "rules          1 of 2 enabled" in out
    assert "active tasks   0" in out


def test_show_reports_whether_the_dps_calculator_is_installed(
    project: Path, online: Callable[[Mapping[str, Any]], None], capsys: pytest.CaptureFixture[str]
) -> None:
    """Not a property of the map, but an estimate computed with it differs.

    Nothing else on that screen would say which of the two numbers you are
    about to get, so the line is there whichever way it falls.
    """
    online({"/maps/fray.json": {"chunks": {"unlocked": {"50_50": True}}}})
    main(["fetch", "--map", "fray"])
    capsys.readouterr()

    main(["show"])

    version = library_version()
    line = f"osrs-dps {version}" if version else "not built in"
    assert f"dps calc       {line}" in capsys.readouterr().out


def test_show_without_a_cache_exits_one(
    project: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    assert main(["show"]) == 1
    assert "no maps cached" in capsys.readouterr().err


def test_fetch_failure_exits_one(
    project: Path, online: Callable[[Mapping[str, Any]], None], capsys: pytest.CaptureFixture[str]
) -> None:
    online({"/maps/nope.json": None})  # what Firebase answers for a map it does not have

    assert main(["fetch", "--map", "nope"]) == 1
    # `endswith` rather than `==`: the provenance line shares this stream.
    assert capsys.readouterr().err.endswith("error: no such map: 'nope'\n")


def test_chunkinfo_fetches_and_caches_both_blobs(
    project: Path, online: Callable[[Mapping[str, Any]], None]
) -> None:
    online({CHUNKINFO_URL: {"chunks": {}}, TASKS_MAP_URL: {"Obtain a whip": "t_1"}})

    assert main(["chunkinfo"]) == 0
    assert (project / "cache" / "reference" / "chunkinfo.json").is_file()
    assert (project / "cache" / "reference" / "tasks_map.json").is_file()


def test_a_changed_map_is_not_served_the_old_derivation(
    project: Path, simulatable: Callable[[], None],
    derived_entries: Callable[[Path], list[Path]],
    online: Callable[[Mapping[str, Any]], None], capsys: pytest.CaptureFixture[str]
) -> None:
    """The one failure that would matter: a re-fetch must invalidate."""
    simulatable()
    main(["sections"])
    capsys.readouterr()

    online({"/maps/fray.json": {"chunks": {"unlocked": {"100": "100", "101": "101"}}}})
    main(["fetch", "--map", "fray"])
    capsys.readouterr()

    assert main(["sections"]) == 0
    assert "unlocked chunks    2" in capsys.readouterr().out
    assert len(derived_entries(project)) == 2


def test_heuristics_writes_the_config_and_reports_coverage(
    project: Path, cached_map: Callable[[dict[str, Any], dict[str, Any]], None],
    online: Callable[[Mapping[str, Any]], None], capsys: pytest.CaptureFixture[str]
) -> None:
    chunkinfo_data = {
        "challenges": {
            "Quest": {"~|Cook's Assistant|~ 1": {"BaseQuest": "Cook's Assistant"}},
            "Mining": {"Mine ~|sunstone rocks|~": {"Primary": True, "Level": 50}},
        },
        "drops": {"General Graardor": {"Bandos chestplate": {"1": "1/381"}}},
    }
    cached_map({"chunks": {"unlocked": {}}}, chunkinfo_data)
    online(
        _wiki(
            quest_pages={"Cook's Assistant": "{{Quest details|length = Very Short}}"},
            guides={
                "Money making guide/Killing General Graardor": "{{Mmgtable|Activity = Killing "
                "[[General Graardor]]|kph = 27}}"
            },
        )
    )
    capsys.readouterr()

    assert main(["heuristics"]) == 0

    out = capsys.readouterr().out
    assert "quest pages      1/1" in out
    assert "100% from the wiki" in out
    # **Into the checkout, not the cache.** The wiki blobs are config that
    # ships now - see `cache.SHIPPED_BLOB_NAMES` - so this writes where a
    # build can package it from.
    written = project / "src" / "chunksim" / "heuristics" / "wiki_rates.json"
    config = json.loads(written.read_text())["data"]
    assert config["quests"]["Cook's Assistant"]["hours"] == 0.17
    assert config["monsters"]["General Graardor"]["value"] == 27.0


def test_heuristics_survives_the_slayer_sheet_being_unavailable(
    project: Path, cached_map: Callable[[dict[str, Any], dict[str, Any]], None],
    online: Callable[[Mapping[str, Any]], None], capsys: pytest.CaptureFixture[str]
) -> None:
    # A third-party document; losing it should cost the Slayer bucket, not
    # the command, and must say so rather than pricing it at zero silently.
    cached_map({"chunks": {"unlocked": {}}}, {})
    online(_wiki(sheet=HTTPError("", 404, "Not Found", Message(), None)))
    capsys.readouterr()

    assert main(["heuristics"]) == 0

    assert "slayer sheet     unavailable" in capsys.readouterr().err
