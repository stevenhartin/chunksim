"""The C++ fetches and page parsers against the Python ones they port.

Nothing here reaches the network: both sides are given the same stand-in. The
whole scrape is compared over saved pages by `tools/shadow_remote.py`.
"""

import io
import json
import urllib.error
import urllib.request
from collections.abc import Callable, Iterator
from email.message import Message
from typing import Any

import pytest

from chunksim import _engine
from chunksim.remote import api, bounty, courier, wiki

remote = _engine.remote
Answer = bytes | int | str | None


@pytest.fixture
def answer(monkeypatch: pytest.MonkeyPatch) -> Iterator[Callable[[Callable[[str], Answer]], list[tuple[str, bool]]]]:
    """Give both engines one network; the list is what each asked it for."""

    def use(reply: Callable[[str], Answer]) -> list[tuple[str, bool]]:
        asked: list[tuple[str, bool]] = []

        def urlopen(target: Any, timeout: float | None = None) -> io.BytesIO:
            request = target if isinstance(target, urllib.request.Request) else urllib.request.Request(target)
            asked.append((request.full_url, request.get_header("User-agent") is not None))
            said = reply(request.full_url)
            if said is None:
                raise TimeoutError
            if isinstance(said, int):
                raise urllib.error.HTTPError(request.full_url, said, "", Message(), None)
            if isinstance(said, str):
                raise urllib.error.URLError(said)
            return io.BytesIO(said)

        def native(url: str, timeout: float, says_who: bool) -> Answer:
            asked.append((url, says_who))
            return reply(url)

        monkeypatch.setattr(urllib.request, "urlopen", urlopen)
        remote.use_transport(native)
        return asked

    yield use
    remote.use_transport(None)


@pytest.mark.parametrize(
    "said",
    [404, 503, None, "[Errno 111] Connection refused", b"null", b"[1]", b"3", b"true", b'"x"', b"{", b"", b'{"a": }',
     b'{"a": 1} x', b'{"a": 1, "a": {"b": [1.5, null]}}'],
)
@pytest.mark.parametrize("map_id", ["fray", "it's", "a map b"])
def test_a_fetched_map_and_every_way_it_can_fail(answer: Any, said: Answer, map_id: str) -> None:
    asked = answer(lambda url: said)
    outcomes = []
    for fetch, error in ((api.fetch_map, api.FetchError), (remote.fetch_map, remote.FetchError)):
        try:
            outcomes.append(("map", fetch(map_id, timeout=2.5)))
        except error as exc:
            outcomes.append(("error", str(exc)))
    assert outcomes[0] == outcomes[1]
    assert asked == [(api.map_url(map_id), False)] * 2


def test_only_the_wiki_is_told_who_is_asking(answer: Any) -> None:
    asked = answer(lambda url: b'{"query": {}}')
    remote.fetch_chunkinfo()
    remote.fetch_tasks_map()
    remote.courier_tables()
    assert [who for _, who in asked] == [False, False, True]


def test_pages_come_back_under_the_title_asked_for(answer: Any) -> None:
    task = "{{CourierTaskLine|level=3|xp=70|noticeBoard=A|cargoLocation=B|destination=C|qty=2}}"
    module = "p.ledgerTableLocations = {\n ['A'] = { 3200, 3201 },\n [\"B's\"] = {64, 128},\n}\np.noticeBoardLocations = {\n ['A'] = {1,2},\n}"
    pages = [("Courier jobs", task), ("Module:CourierTaskLine", module)]
    body = json.dumps({"query": {
        "normalized": [{"from": "Courier tasks", "to": "Courier Tasks"}],
        "redirects": [{"from": "Courier Tasks", "to": "Courier jobs"}, {"from": "Courier jobs", "to": "Courier Tasks"}][:1],
        "pages": [{"title": title, "revisions": [{"slots": {"main": {"content": text}}}]} for title, text in pages]
        + [{"title": "Gone", "missing": True}],
    }}).encode()
    asked = answer(lambda url: body)
    expected = courier.build_tables(api.fetch_wiki_pages).as_dict()
    assert expected["tasks"] and expected["ports"]["A"]["board"]
    assert remote.courier_tables() == expected
    assert asked[0] == asked[1]
    assert remote.bounty_tables() == bounty.build_tables(api.fetch_wiki_pages).as_dict()


@pytest.mark.parametrize(
    "raw",
    ["", "1,200", "422.8", ".5273*20 + .4727*30", "{{#expr:67*10}}", "{{formatnum:{{#expr:(3050 + 1050) round 0}}}}", "54*9.5",
     "{{#expr:{{GEP|Blood essence}}*2}}", "[[Foo|12]]", "about 40", "1/0", "(2+3)*-4", "2**3", "7//2", "007", "007.5", "00", "1.2.3", "5 5",
     "()", "(1", "1)", "--3", "+-3", "2*(3+4)/7", "3(4)", "-", ".", "1.", "1 round 2", "10 000", "- 3", "1/(2-2)", "1,2,3", "-,5", "~12"],
)
def test_a_guides_arithmetic(raw: str) -> None:
    assert remote.parse_amount(raw) == wiki.parse_amount(raw)
