"""Give the Python and the C++ `chunksim` the same command lines and compare what each says.

    python tools/shadow_cli.py [--only TEXT] [--jobs 8] [--map fray --other-map ID]

Standard output, standard error and the exit code have to be the same, byte for
byte. Each engine works in a cache of its own that shares the reference data, so
commands that write are compared too, files included. Exits 1 on any difference.
"""

from __future__ import annotations

import argparse
import difflib
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from chunksim.store import cache

ROOT = Path(__file__).resolve().parent.parent
ENGINES = {"python": [sys.executable, "-m", "chunksim.cli"], "c++": [str(ROOT / "build/engine/chunksim")]}

COMMANDS = ("fetch", "show", "chunkinfo", "heuristics", "recipes", "gather-tables", "estimate", "training", "sections",
            "sources", "tasks", "unlock", "diff", "neighbours", "simulate", "maps", "derived", "search")
#: Clocks and ids, which no two runs share.
CLOCKS = (
    (re.compile(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(\.\d+)?(\+00:00|Z)?"), "<time>"),
    (re.compile(r'("batch_id": ")[0-9a-f]{32}'), r"\1<id>"),
    (re.compile(r'"\d{13}": '), '"<ms>": '),
    (re.compile(r"\b\d+[smh] ago"), "<age>"),
)


def help_cases() -> list[tuple[str, dict[str, str]]]:
    lines = ["", "-h", "--help", *(f"{name} -h" for name in COMMANDS),
             *(f"maps {verb} --help" for verb in ("list", "rm", "clean")), *(f"derived {verb} -h" for verb in ("list", "clean"))]
    widths = [{}, {"COLUMNS": "40"}, {"COLUMNS": "60"}, {"COLUMNS": "200"}, {"COLUMNS": "100", "FORCE_COLOR": "1"}, {"COLUMNS": "25"},
              {"COLUMNS": "10"}]
    return [(line, width) for line in lines for width in widths]


def refused_cases() -> list[str]:
    """What the parser will not take, and what it takes by another spelling."""
    return [
        "nonsense", "tasks --nope", "tasks --limit", "tasks --limit x", "tasks --limit 1.5", "tasks --limit=", "tasks a b c",
        "sources rubbish", "search", "search x --type rubbish", "search --type item", "simulate", "simulate --rolls 0 --map fray",
        "simulate --rolls 1 --runs 0 --map fray", "simulate --rolls 1 --runs 2 --map fray", "simulate --rolls 1 --jobs -1 --map fray",
        "simulate --rolls 1 --cache-b some", "simulate --rolls 1 --ca x", "simulate --c x --rolls 1", "unlock", "unlock --chunk", "diff --map1 a",
        "diff", "diff --map1 fray --map2 fray rubbish", "maps rm", "maps rm --include-fetched", "maps nope", "derived nope",
        "derived clean --older-than soon", "derived clean --older-than", "tasks --map=fray --lim=2 -- Cooking", "tasks --rec=1", "tasks -hx",
        "tasks -x", "tasks -xh", "estimate rubbish --map fray", "training rubbish", "training --show-category rubbish",
        "training --map fray --show-category refused", "show --map no-such-map", "tasks --map no-such-map", "tasks Rubbish --map fray",
        "sections 1 --map fray", "maps rm no-such-map", "tasks", "show", "--version", "tasks --map", "tasks -1 --map fray", "sections -5 --map fray",
        "fetch", "fetch --map", "fetch --map x --timeout y", "chunkinfo --timeout z", "heuristics x", "simulate --rolls 1_0x", "tasks 'a b' 'c d'",
        "tasks '-a b' --map fray", "search '' --map fray --limit 1", "tasks --chunkinfo /no/such/file --map fray", "tasks — é --lim",
    ]


def answer_cases(a: str, b: str) -> list[str]:
    json = "--export-json -"
    out = [f"show --map {a}", f"show --map {b}", "maps", "maps list --runs", f"maps list {json}", f"maps list --runs {json}"]
    for name in (a, b):
        out += [f"sections --map {name}", f"sections list --map {name}", f"sections list --limit 3 --map {name}", f"sections {json} --map {name}",
                f"sections list {json} --map {name}", f"sections 12850 --map {name}", f"sections 12850 {json} --map {name}",
                f"sources --map {name}", f"sources {json} --map {name}", f"neighbours --map {name}", f"neighbours --limit 2 --map {name}",
                f"neighbours {json} --map {name}", f"tasks --map {name}", f"tasks --limit 3 --map {name}", f"tasks --limit -3 --map {name}",
                f"tasks {json} --map {name}"]
        out += [f"sources {category} --map {name} --limit {limit}" for limit, category in enumerate(("items", "objects", "monsters", "npcs", "shops"))]
        out += [f"sources items {json} --map {name}", f"sources monsters {json} --map {name}"]
        out += [f"tasks {category} {flag} --map {name}" for flag in ("", "--limit 2", json)
                for category in ("BiS", "Quest", "diary", "Other", "extra", "Cooking", "Slayer", "Magic", "Nonskill", "Sailing", "Combat")]
        out += [f"unlock --chunk {chunk} {flag} --map {name}" for flag in ("", json) for chunk in ("12850", "12342", "11828", "nowhere")]
        out += [f"estimate {bucket} --map {name}" for bucket in
                ("", "quests", "'boss drops'", "'monster drops'", "activities", "skilling", "quests --limit 2", "activities --limit 2", json)]
        out += [f"training {rest} --map {name}" for rest in ("", "Cooking", "slayer --limit 3", "Agility --limit 0", "Magic", f"Mining {json}", json)]
        out += [f"search {query} --map {name}" for query in
                ("abyssal", "'dragon scimitar' --type item", "goblin --type monster --type npc", "bank --limit 3", "cook --type task", f"rune {json}",
                 "'zzz qqq'", "Zulrah --type monster", "Lumbridge --limit 0", "lobster --type shop")]
        out += [f"simulate --rolls 3 --seed {seed} {flag} --map {name}" for seed, flag in ((1, ""), (2, json), (-3, "--no-carry-areas"))]
    out += [f"diff --map1 {a} --map2 {b} {rest}" for rest in
            ("", "chunks", "sections", "tasks", "unsupported", "sources --limit 9", "bis", "skills", "other", json)]
    out += [f"training {rest} --rules-from {a}" for rest in
            ("", "--show-category refused", "--show-category one-off --limit 2", "Herblore", "Smithing --show-category hand-pinned", "--show-category guessed", json)]
    return [*out, "training Cooking --limit 5"]


def writing_cases(a: str) -> list[str]:
    """In order, in a cache of their own: each leaves something the next reads."""
    return [
        f"unlock --chunk 12342 --cache-map Out --map {a}", f"unlock --chunk 12342 --cache-map Out --map {a}", "show --map Out", "tasks Cooking --map Out-2",
        f"simulate --rolls 2 --runs 2 --seed 5 --jobs 1 --cache-map Sim --map {a}", "maps", "maps list --runs", "show --map Sim/run-001",
        f"simulate --rolls 2 --seed 9 --jobs 1 --cache-map Sim --map {a} --export-json -", "neighbours --map Sim-2",
        f"diff --map1 {a} --map2 Sim/run-002", "maps rm Sim/run-001", "maps list --runs", f"maps rm {a}", "maps clean", "maps", "maps clean",
        f"maps rm --include-fetched {a}", "maps clean --include-fetched", "maps",
    ]


def said(engine: str, line: str, home: Path, extra: dict[str, str]) -> tuple[str, str, int, float]:
    import shlex

    env = {**os.environ, "CHUNKSIM_CACHE": str(home), "CHUNKSIM_NO_WATERMARK": "1", **extra}
    for name in ("COLUMNS", "FORCE_COLOR", "NO_COLOR"):
        if name not in extra:
            env.pop(name, None)
    start = time.perf_counter()
    done = subprocess.run([*ENGINES[engine], *shlex.split(line)], env=env, capture_output=True, text=True, cwd=home, timeout=600)
    spent = time.perf_counter() - start
    out, err = done.stdout.replace(str(home), "<home>"), done.stderr.replace(str(home), "<home>")
    for pattern, shown in CLOCKS:
        out, err = pattern.sub(shown, out), pattern.sub(shown, err)
    return out, err, done.returncode, spent


def files_under(home: Path) -> dict[str, str]:
    out = {}
    for path in sorted((home / "cache" / "maps").rglob("*.json")):
        text = path.read_text(encoding="utf-8")
        for pattern, shown in CLOCKS:
            text = pattern.sub(shown, text)
        out[str(path.relative_to(home))] = text
    return out


def home_for(source: Path, scratch: Path, label: str, maps: tuple[str, ...]) -> Path:
    home = scratch / label
    (home / "cache/maps/fetched").mkdir(parents=True)
    (home / "cache/reference").symlink_to(source / "cache/reference")
    for name in maps:
        shutil.copy2(source / "cache/maps/fetched" / f"{name}.json", home / "cache/maps/fetched")
    return home


def differs(line: str, first: str, second: str) -> list[str]:
    return [f"    {text}" for text in difflib.unified_diff(first.splitlines(), second.splitlines(), "python", "c++", n=0, lineterm="")][:14]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--map", default="fray")
    parser.add_argument("--other-map", default=None)
    parser.add_argument("--only", default="", help="command lines holding this")
    parser.add_argument("--jobs", type=int, default=8)
    args = parser.parse_args()
    source = cache.data_root()
    fetched = sorted(path.stem for path in (source / "cache/maps/fetched").glob("*.json"))
    other = args.other_map or next(name for name in fetched if name != args.map)
    scratch = Path(tempfile.mkdtemp(prefix="shadow-cli-"))
    failed = 0
    spent = {name: 0.0 for name in ENGINES}

    def compare(case: tuple[str, dict[str, str]], homes: dict[str, Path]) -> tuple[str, list[str], dict[str, float]]:
        line, extra = case
        answers = {name: said(name, line, homes[name], extra) for name in ENGINES}
        first, second = answers.values()
        wrong = [] if first[2] == second[2] else [f"    exit {first[2]} / {second[2]}"]
        for ours, theirs in ((first[0], second[0]), (first[1], second[1])):
            if ours != theirs:
                wrong += differs(line, ours, theirs) or [f"    line endings {ours[-20:]!r} / {theirs[-20:]!r}"]
        return f"{line}  {extra or ''}".rstrip(), wrong, {name: answer[3] for name, answer in answers.items()}

    try:
        homes = {name: home_for(source, scratch, name, (args.map, other)) for name in ENGINES}
        cases = [*help_cases(), *((line, {}) for line in (*refused_cases(), *answer_cases(args.map, other)))]
        cases = [case for case in cases if args.only in case[0]]
        writers = {name: home_for(source, scratch, name + "-writes", (args.map, other)) for name in ENGINES}
        with ThreadPoolExecutor(args.jobs) as pool:
            beside = pool.submit(lambda: [compare((line, {}), writers) for line in writing_cases(args.map)
                                          if not args.only or args.only == "writes"])
            found = [*pool.map(lambda case: compare(case, homes), cases), *beside.result()]
        for line, wrong, took in found:
            for name, seconds in took.items():
                spent[name] += seconds
            if wrong:
                failed += 1
                print("\n".join([line, *wrong]))
        if not args.only:
            left = {name: files_under(home) for name, home in homes.items()}
            for name in sorted({*left["python"], *left["c++"]}):
                if left["python"].get(name) != left["c++"].get(name):
                    failed += 1
                    print(f"file {name}")
    finally:
        shutil.rmtree(scratch)
    print(f"{len(found)} command lines, {failed} differ; python {spent['python']:.0f}s, c++ {spent['c++']:.0f}s")
    return int(failed > 0)


if __name__ == "__main__":
    sys.exit(main())
