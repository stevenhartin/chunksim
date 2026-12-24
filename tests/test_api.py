"""Tests for the HTTP layer.

`urlopen` is replaced throughout, so no test reaches the network.
"""

from __future__ import annotations

import io
import json
import urllib.error
import urllib.request
from collections.abc import Callable
from email.message import Message
from typing import Any, cast

import pytest

from engine.remote.api import (
    CHUNKINFO_URL,
    DEFAULT_TIMEOUT,
    RELEASES_URL,
    TASKS_MAP_URL,
    WIKI_API_URL,
    WIKI_TITLES_PER_REQUEST,
    WIKI_USER_AGENT,
    MAP_TILE_MAP_ID,
    MAP_TILE_URL,
    MAP_TILE_VERSION_URL,
    FetchError,
    fetch_chunkinfo,
    fetch_map,
    fetch_tasks_map,
    fetch_text,
    fetch_wiki_page_titles,
    fetch_wiki_pages,
    fetch_wiki_redirects,
    fetch_latest_release,
    fetch_map_tile_version,
    map_url,
    slayer_sheet_url,
)


def _patch_urlopen(
    monkeypatch: pytest.MonkeyPatch, handler: Callable[[str, float], io.BytesIO]
) -> list[tuple[str, float]]:
    """Route `urlopen` to `handler`, returning the list of calls it receives."""
    calls: list[tuple[str, float]] = []

    def fake_urlopen(url: str, timeout: float = DEFAULT_TIMEOUT) -> io.BytesIO:
        calls.append((url, timeout))
        return handler(url, timeout)

    monkeypatch.setattr(urllib.request, "urlopen", fake_urlopen)
    return calls


def _responds(body: bytes) -> Callable[[str, float], io.BytesIO]:
    return lambda url, timeout: io.BytesIO(body)


def _raises(exc: Exception) -> Callable[[str, float], io.BytesIO]:
    def handler(url: str, timeout: float) -> io.BytesIO:
        raise exc

    return handler


def test_map_url_points_at_the_maps_collection() -> None:
    assert map_url("fray") == "https://chunkpicker.firebaseio.com/maps/fray.json"


def test_fetch_map_returns_the_decoded_payload(monkeypatch: pytest.MonkeyPatch) -> None:
    _patch_urlopen(monkeypatch, _responds(b'{"chunks": {"unlocked": {"50_50": true}}}'))

    payload: dict[str, Any] = fetch_map("fray")

    assert payload == {"chunks": {"unlocked": {"50_50": True}}}


def test_fetch_map_requests_the_mapped_url_and_timeout(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    calls = _patch_urlopen(monkeypatch, _responds(b"{}"))

    fetch_map("other", timeout=1.5)

    assert calls == [("https://chunkpicker.firebaseio.com/maps/other.json", 1.5)]


def test_fetch_map_treats_a_null_body_as_a_missing_map(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    # An unknown path answers 200 with `null`, so this is the only 404 signal.
    _patch_urlopen(monkeypatch, _responds(b"null"))

    with pytest.raises(FetchError, match="no such map: 'nope'"):
        fetch_map("nope")


def test_fetch_map_rejects_a_non_object_body(monkeypatch: pytest.MonkeyPatch) -> None:
    _patch_urlopen(monkeypatch, _responds(b"[1, 2]"))

    with pytest.raises(FetchError, match="expected an object.*got list"):
        fetch_map("fray")


def test_fetch_map_rejects_malformed_json(monkeypatch: pytest.MonkeyPatch) -> None:
    _patch_urlopen(monkeypatch, _responds(b"{not json"))

    with pytest.raises(FetchError, match="malformed JSON"):
        fetch_map("fray")


def test_fetch_map_reports_the_http_status(monkeypatch: pytest.MonkeyPatch) -> None:
    error = urllib.error.HTTPError(map_url("fray"), 503, "Service Unavailable", Message(), None)
    _patch_urlopen(monkeypatch, _raises(error))

    with pytest.raises(FetchError, match="HTTP 503"):
        fetch_map("fray")


def test_fetch_map_reports_a_timeout(monkeypatch: pytest.MonkeyPatch) -> None:
    _patch_urlopen(monkeypatch, _raises(TimeoutError()))

    with pytest.raises(FetchError, match="timed out after 2s"):
        fetch_map("fray", timeout=2.0)


def test_fetch_map_reports_a_network_error(monkeypatch: pytest.MonkeyPatch) -> None:
    _patch_urlopen(monkeypatch, _raises(urllib.error.URLError("name resolution failed")))

    with pytest.raises(FetchError, match="network error.*name resolution failed"):
        fetch_map("fray")


def test_fetch_chunkinfo_requests_the_gh_pages_export(monkeypatch: pytest.MonkeyPatch) -> None:
    calls = _patch_urlopen(monkeypatch, _responds(b'{"chunks": {}}'))

    payload = fetch_chunkinfo(timeout=5.0)

    assert payload == {"chunks": {}}
    assert calls == [(CHUNKINFO_URL, 5.0)]
    assert "gh-pages" in CHUNKINFO_URL


def test_fetch_tasks_map_requests_the_gh_pages_tasks_map(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    calls = _patch_urlopen(monkeypatch, _responds(b'{"Obtain a whip": "t_1"}'))

    payload = fetch_tasks_map(timeout=5.0)

    assert payload == {"Obtain a whip": "t_1"}
    assert calls == [(TASKS_MAP_URL, 5.0)]


def test_fetch_chunkinfo_rejects_a_non_object_body(monkeypatch: pytest.MonkeyPatch) -> None:
    _patch_urlopen(monkeypatch, _responds(b"[1, 2]"))

    with pytest.raises(FetchError, match="expected an object.*got list"):
        fetch_chunkinfo()


def test_fetch_chunkinfo_reports_the_http_status(monkeypatch: pytest.MonkeyPatch) -> None:
    error = urllib.error.HTTPError(CHUNKINFO_URL, 503, "Service Unavailable", Message(), None)
    _patch_urlopen(monkeypatch, _raises(error))

    with pytest.raises(FetchError, match="HTTP 503"):
        fetch_chunkinfo()


# --- the wiki and the slayer sheet ------------------------------------------


def _patch_wiki(
    monkeypatch: pytest.MonkeyPatch, bodies: list[bytes]
) -> list[urllib.request.Request]:
    """Serve `bodies` in order, recording each `Request` the wiki calls make."""
    requests: list[urllib.request.Request] = []
    remaining = list(bodies)

    def fake_urlopen(target: Any, timeout: float = DEFAULT_TIMEOUT) -> io.BytesIO:
        requests.append(target)
        return io.BytesIO(remaining.pop(0))

    monkeypatch.setattr(urllib.request, "urlopen", fake_urlopen)
    return requests


def _page(title: str, content: str) -> dict[str, Any]:
    return {"title": title, "revisions": [{"slots": {"main": {"content": content}}}]}


def test_wiki_requests_identify_the_project(monkeypatch: pytest.MonkeyPatch) -> None:
    # An anonymous request is answered with HTTP 403 - the wiki applies
    # MediaWiki's user-agent policy. See `api.WIKI_USER_AGENT`.
    requests = _patch_wiki(monkeypatch, [json.dumps({"query": {"pages": []}}).encode()])

    fetch_wiki_pages(["Cook's Assistant"])

    assert requests[0].get_header("User-agent") == WIKI_USER_AGENT
    assert requests[0].full_url.startswith(WIKI_API_URL)


def test_fetch_wiki_pages_returns_content_by_title(monkeypatch: pytest.MonkeyPatch) -> None:
    body = {"query": {"pages": [_page("Cook's Assistant", "{{Quest details|length = Very Short}}")]}}
    _patch_wiki(monkeypatch, [json.dumps(body).encode()])

    assert fetch_wiki_pages(["Cook's Assistant"]) == {
        "Cook's Assistant": "{{Quest details|length = Very Short}}"
    }


def test_fetch_wiki_pages_keys_by_what_was_asked_for(monkeypatch: pytest.MonkeyPatch) -> None:
    # The API normalises and redirects; keying on the response would drop
    # every title that needed either.
    body = {
        "query": {
            "normalized": [{"from": "dragon slayer", "to": "Dragon slayer"}],
            "redirects": [{"from": "Dragon slayer", "to": "Dragon Slayer I"}],
            "pages": [_page("Dragon Slayer I", "wikitext")],
        }
    }
    _patch_wiki(monkeypatch, [json.dumps(body).encode()])

    assert fetch_wiki_pages(["dragon slayer"]) == {"dragon slayer": "wikitext"}


def test_a_missing_page_is_absent_rather_than_an_error(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    body = {"query": {"pages": [{"title": "Nowhere", "missing": True}]}}
    _patch_wiki(monkeypatch, [json.dumps(body).encode()])

    assert fetch_wiki_pages(["Nowhere"]) == {}


def test_fetch_wiki_pages_batches_at_the_api_limit(monkeypatch: pytest.MonkeyPatch) -> None:
    titles = [f"Page {index}" for index in range(WIKI_TITLES_PER_REQUEST + 3)]
    bodies = [
        json.dumps({"query": {"pages": [_page(title, title) for title in titles[:50]]}}).encode(),
        json.dumps({"query": {"pages": [_page(title, title) for title in titles[50:]]}}).encode(),
    ]
    requests = _patch_wiki(monkeypatch, bodies)

    fetched = fetch_wiki_pages(titles)

    assert len(requests) == 2
    assert len(fetched) == len(titles)


def test_fetch_wiki_page_titles_follows_the_continue_cursor(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    bodies = [
        json.dumps(
            {
                "query": {"allpages": [{"title": "Money making guide/A"}]},
                "continue": {"apcontinue": "Money making guide/B"},
            }
        ).encode(),
        json.dumps({"query": {"allpages": [{"title": "Money making guide/B"}]}}).encode(),
    ]
    requests = _patch_wiki(monkeypatch, bodies)

    titles = fetch_wiki_page_titles("Money making guide/")

    assert titles == ["Money making guide/A", "Money making guide/B"]
    assert len(requests) == 2


def test_fetch_text_returns_the_decoded_body(monkeypatch: pytest.MonkeyPatch) -> None:
    _patch_urlopen(monkeypatch, _responds(b'"Task","XP/Kill"\n"Gargoyle","105"\n'))

    assert fetch_text(slayer_sheet_url(), DEFAULT_TIMEOUT, what="slayer sheet").startswith('"Task","XP/Kill"')


def test_fetch_text_reports_the_http_status(monkeypatch: pytest.MonkeyPatch) -> None:
    error = urllib.error.HTTPError("https://example.test", 404, "Not Found", Message(), None)
    _patch_urlopen(monkeypatch, _raises(error))

    with pytest.raises(FetchError, match="HTTP 404 fetching slayer sheet"):
        fetch_text("https://example.test", DEFAULT_TIMEOUT, what="slayer sheet")


def test_the_slayer_sheet_url_names_the_tab() -> None:
    assert "Mob%20Data" in slayer_sheet_url()
    assert "out:csv" in slayer_sheet_url()


def test_the_tile_version_is_read_out_of_the_map_page(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """The one request made on the tiles' behalf, and it is a dozen bytes.

    `MediaWiki:Kartographer-map-version` is the message Kartographer itself
    reads, so this is the published answer rather than something inferred off
    a rendered page. The tiles the browser loads directly - see
    `api.MAP_TILE_URL` for why keeping those bytes out of this process is a
    licence decision.
    """
    calls = _patch_urlopen(monkeypatch, _responds(b"2026-07-29_a\n"))

    assert fetch_map_tile_version() == "2026-07-29_a"
    # A `Request`, not a bare URL, because the wiki 403s an anonymous client -
    # which is also why the tiles behind it are the *browser's* problem to
    # fetch and not this process's.
    request = cast(urllib.request.Request, calls[0][0])
    assert request.full_url == MAP_TILE_VERSION_URL
    assert "chunksim" in (request.get_header("User-agent") or "")


def test_a_message_page_that_is_not_a_version_is_an_error(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """`?action=raw` on a missing page answers with a document, not a failure.

    So the check is not defensive: interpolating an error page into a tile URL
    asks the CDN for something enormous and nonsensical, and nothing anywhere
    would say why the map went blank.
    """
    _patch_urlopen(monkeypatch, _responds(b"<!DOCTYPE html><p>No such page</p>"))

    with pytest.raises(FetchError, match="no tile version"):
        fetch_map_tile_version()


def test_the_full_map_is_the_tile_set_asked_for() -> None:
    """`-1`, not `0`. The whole reason this tiling is worth using.

    `0` is the surface alone; `-1` adds every dungeon, instance and boss room,
    and where they overlap the tiles are byte-identical - so there is nothing
    traded away. It is also what the wiki's own `World_map` asks for.
    """
    assert MAP_TILE_MAP_ID == -1


def test_a_tile_version_http_error_is_reported(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    _patch_urlopen(
        monkeypatch,
        _raises(
            urllib.error.HTTPError(MAP_TILE_VERSION_URL, 404, "Not Found", Message(), None)
        ),
    )

    with pytest.raises(FetchError, match="HTTP 404 fetching map tile version"):
        fetch_map_tile_version()


def test_the_tile_template_carries_every_coordinate() -> None:
    """The template is handed to the browser, so it is a contract.

    `app.js` substitutes each of these by name. A renamed placeholder leaves a
    literal `{z}` in a URL, which 404s into a blank map rather than failing.
    """
    for placeholder in ("{version}", "{map_id}", "{z}", "{plane}", "{x}", "{y}"):
        assert placeholder in MAP_TILE_URL
    assert MAP_TILE_URL.startswith("https://maps.runescape.wiki/")


_RELEASE = json.dumps({
    "tag_name": "v0.2.0",
    "html_url": "https://github.com/stevenhartin/chunksim/releases/tag/v0.2.0",
    "assets": [
        {"name": "source.zip", "browser_download_url": "https://example/source.zip",
         "size": 10, "digest": "sha256:aa"},
        {"name": "chunksim-0.2.0-setup.exe",
         "browser_download_url": "https://example/chunksim-0.2.0-setup.exe",
         "size": 4096, "digest": "sha256:bb"},
    ],
}).encode()


def test_a_release_is_read_with_its_installer(monkeypatch: pytest.MonkeyPatch) -> None:
    """The tag names the version and one asset is the Windows installer; the
    rest of a release is not this project's business."""
    _patch_urlopen(monkeypatch, _responds(_RELEASE))

    release = fetch_latest_release()

    assert release is not None
    # `v0.2.0` and `0.2.0` are the same release, so the prefix goes here rather
    # than in every comparison after.
    assert release.version == "0.2.0"
    assert release.installer is not None
    assert release.installer.name == "chunksim-0.2.0-setup.exe"
    assert release.installer.digest == "sha256:bb"


def test_a_release_without_an_installer_is_still_a_release(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """A source-only release still says a newer version exists - there is just
    nothing for the Windows path to offer."""
    body = json.dumps({"tag_name": "0.3.0", "html_url": "u", "assets": []}).encode()
    _patch_urlopen(monkeypatch, _responds(body))

    release = fetch_latest_release()

    assert release is not None and release.installer is None


def test_no_releases_is_an_answer_rather_than_an_error(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """**404 is also what a private repository looks like**, which is why the
    endpoint has to be public - but either way the caller says nothing."""
    _patch_urlopen(monkeypatch, _raises(
        urllib.error.HTTPError(RELEASES_URL, 404, "Not Found", {}, None)  # type: ignore[arg-type]
    ))

    assert fetch_latest_release() is None


def test_a_release_with_no_tag_is_refused(monkeypatch: pytest.MonkeyPatch) -> None:
    """There is nothing to compare against, and guessing one would be worse
    than saying nothing."""
    _patch_urlopen(monkeypatch, _responds(b'{"html_url": "u"}'))

    with pytest.raises(FetchError, match="no tag"):
        fetch_latest_release()


def test_the_update_check_sends_no_custom_headers(monkeypatch: pytest.MonkeyPatch) -> None:
    """GitHub is public and unauthenticated, so a header would only publish
    something nobody asked for - the same rule the Firebase calls follow."""
    calls = _patch_urlopen(monkeypatch, _responds(_RELEASE))

    fetch_latest_release()

    # A bare string, not a Request carrying headers.
    assert calls and isinstance(calls[0][0], str)


def test_fetch_wiki_redirects_reports_only_the_names_that_moved(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """**A rename is the answer; a normalisation is not.** The API reports
    `normalized` and `redirects` separately, and only the second means the wiki
    files an item somewhere else - which is the whole question upstream's stale
    vocabulary is being asked."""
    body = json.dumps(
        {
            "query": {
                "normalized": [{"from": "bronze bar", "to": "Bronze bar"}],
                "redirects": [
                    {"from": "Bronze javelin heads", "to": "Bronze javelin tips"},
                    {"from": "Adamant bolts (unf)", "to": "Adamant bolts(unf)"},
                ],
            }
        }
    ).encode()
    _patch_urlopen(monkeypatch, _responds(body))

    assert fetch_wiki_redirects(["Bronze javelin heads", "Adamant bolts (unf)", "bronze bar"]) == {
        "Bronze javelin heads": "Bronze javelin tips",
        "Adamant bolts (unf)": "Adamant bolts(unf)",
    }


def test_fetch_wiki_redirects_batches_like_the_page_fetch(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """One request per `WIKI_TITLES_PER_REQUEST` titles, so the whole miss list
    is a handful of calls rather than one per name."""
    calls = _patch_urlopen(monkeypatch, _responds(b'{"query": {}}'))
    titles = [f"Item {index}" for index in range(WIKI_TITLES_PER_REQUEST * 2 + 1)]

    assert fetch_wiki_redirects(titles) == {}
    assert len(calls) == 3


def test_fetch_wiki_redirects_asks_nothing_for_no_titles(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """No unjoined names is the healthy state, and it must not cost a request."""
    calls = _patch_urlopen(monkeypatch, _responds(b'{"query": {}}'))

    assert fetch_wiki_redirects([]) == {}
    assert calls == []
