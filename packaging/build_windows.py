"""Assemble the Windows payload: an embeddable CPython with chunksim beside it.

**The command line is a native program and needs none of this; the interpreter
is here for the GUI.** `chunksim` has no required runtime dependencies, so there
is no dependency graph to resolve and no import hooks to install. That makes the
embeddable distribution the honest choice over PyInstaller:

- `gui.RESOURCE_DIR` is `__file__`-relative. Under a one-file freeze that
  resolves into a temporary extraction directory that is re-made on every
  launch; here `__file__` keeps meaning what it means in a checkout.
- `gui/build_info.py` reads `importlib.metadata.distribution("chunksim")` and the
  native program reads the same directory, so the watermark and the update check
  need real `.dist-info` next to the code. This copies it; a freeze has to be
  told to.
- A single opaque executable is what antivirus heuristics and SmartScreen are
  most suspicious of. A directory of ordinary files is not.

Run it from anywhere; it writes `packaging/build/payload/`, which is what the
Inno Setup script in `chunksim.iss` packages:

    python packaging/build_windows.py [--python-version 3.14.6]

**The interpreter is downloaded, not built**, from python.org over HTTPS, and
its published SHA-256 is checked before anything is unpacked. There is no
`pip` in an embeddable distribution and nothing here needs one.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import urllib.request
import zipfile
from pathlib import Path

#: The interpreter the payload carries, for the GUI. `pyproject.toml` requires
#: >= 3.14, and the engine's extension is built for that version and no other.
DEFAULT_PYTHON = "3.14.6"

EMBED_URL = "https://www.python.org/ftp/python/{version}/python-{version}-embed-amd64.zip"

PROJECT = Path(__file__).resolve().parent.parent
BUILD = PROJECT / "packaging" / "build"
PAYLOAD = BUILD / "payload"

#: Everything the payload needs that is not the interpreter or the package.
#: `LICENSE` is not decoration: this is GPL-3.0-or-later, and a binary handed
#: to someone has to carry its terms.
EXTRAS = ("LICENSE", "README.md")

#: The optional DPS calculator, bundled because both projects are now
#: GPL-3.0-or-later - which is the whole reason chunksim relicensed. Its
#: checkout is a sibling of this one; it is not on PyPI.
DEFAULT_DPS_CHECKOUT = PROJECT.parent / "osrs-dps"

#: Where the source for everything in the payload goes. **GPL-3.0 section 6
#: wants the object code accompanied by the corresponding source**, and
#: `osrs-dps` is not a public repository someone could be pointed at instead -
#: so its source ships here, beside the program built from it. chunksim's own
#: goes in too: it costs a few hundred kilobytes and makes the answer to "where
#: is the source" one directory rather than one directory and a caveat.
SOURCE_DIR_NAME = "source"


#: **No DLL ships beside the program**, so there is none to lose: libcurl, PCRE2,
#: The libraries and the C++ runtime are linked in. The triplet is vcpkg's name for that.
STATIC = {
    "VCPKG_TARGET_TRIPLET": "x64-windows-static",
    "CMAKE_MSVC_RUNTIME_LIBRARY": "MultiThreaded",
}


def engine_defines(vcpkg: Path | None, dps_checkout: Path | None) -> dict[str, str]:
    """What the C++ build is told: where its libraries are, and the calculator.

    **The calculator is named or refused, never found.** CMake would pick up a
    neighbouring checkout by itself, which is right for a developer and would
    here ship a program linking code whose source nobody bundled.
    """
    defines: dict[str, str] = {}
    if vcpkg is not None:
        toolchain = vcpkg / "scripts" / "buildsystems" / "vcpkg.cmake"
        if not toolchain.is_file():
            raise SystemExit(f"no vcpkg at {vcpkg}: {toolchain} is missing")
        defines |= {"CMAKE_TOOLCHAIN_FILE": toolchain.as_posix(), **STATIC}
    if dps_checkout is None:
        defines["CHUNKSIM_WITH_DPS"] = "OFF"
    else:
        defines["OSRS_DPS_DIR"] = dps_checkout.resolve().as_posix()
    return defines


def run_build(checkout: Path, *arguments: str) -> Path:
    """`python -m build` over `checkout`, returning the directory it wrote to.

    `build` is a module in some environments and only a `pyproject-build`
    script in others - it is commonly installed with pipx, which puts the
    command on PATH and the module in a venv this interpreter cannot see.
    """
    out = BUILD / "dists" / checkout.name
    if out.exists():
        shutil.rmtree(out)
    attempts = [[sys.executable, "-m", "build"]]
    script = shutil.which("pyproject-build")
    if script:
        attempts.append([script])
    failure = ""
    for command in attempts:
        result = subprocess.run(
            [*command, *arguments, "--outdir", str(out), str(checkout)], capture_output=True, text=True
        )
        if result.returncode == 0:
            return out
        failure = (result.stderr or result.stdout or "").strip()[-2000:]
    raise SystemExit(
        f"could not build {checkout.name}. It needs the `build` package "
        f"({sys.executable} -m pip install build), a C++23 compiler, and vcpkg for its libraries "
        f"(--vcpkg, or VCPKG_ROOT).\n\n{failure}"
    )


def only(directory: Path, pattern: str) -> Path:
    """The one file a build left under `pattern`."""
    found = list(directory.glob(pattern))
    if len(found) != 1:
        raise SystemExit(f"expected one {pattern} in {directory}, found {len(found)}")
    return found[0]


def build_dists(checkout: Path, defines: dict[str, str]) -> tuple[Path, Path]:
    """Build a wheel and an sdist from `checkout`, returning both.

    **One invocation, so the two correspond**: `build` makes the sdist first and
    the wheel out of that. A source archive that does not match the binary
    beside it is worse than none: it is an offer of source that does not build
    what was shipped.
    """
    out = run_build(checkout, *(f"-Ccmake.define.{name}={value}" for name, value in defines.items()))
    return only(out, "*.whl"), only(out, "*.tar.gz")


def unpack_into(wheel: Path, app: Path) -> None:
    """Copy a wheel's package and metadata beside the interpreter.

    Its programs go to the payload's root instead, which is what the installer
    puts on `PATH`; the native one finds `app/` from there.
    """
    staged = BUILD / "unpacked" / wheel.stem
    if staged.exists():
        shutil.rmtree(staged)
    with zipfile.ZipFile(wheel) as bundle:
        bundle.extractall(staged)
    for entry in staged.iterdir():
        if entry.name.endswith(".data"):
            for program in (entry / "scripts").iterdir():
                shutil.copy2(program, PAYLOAD / program.name)
            continue
        destination = app / entry.name
        if destination.exists():
            shutil.rmtree(destination)
        shutil.copytree(entry, destination)


def download(url: str, into: Path) -> Path:
    """Fetch `url` into `into`, reusing an existing copy."""
    target = into / url.rsplit("/", 1)[-1]
    if target.is_file():
        print(f"  have {target.name}")
        return target
    into.mkdir(parents=True, exist_ok=True)
    print(f"  fetching {url}")
    with urllib.request.urlopen(url, timeout=120) as response:
        target.write_bytes(response.read())
    return target


def published_digest(version: str, name: str) -> str | None:
    """python.org's own SHA-256 for `name`, read out of the release's SBOM.

    **The SBOM is where the digest is**, not a `SHA256SUMS` file - python.org
    publishes `<artifact>.spdx.json` alongside a sigstore bundle and nothing
    else machine-readable. The SPDX document describes the artifact as a
    package with a `SHA256` checksum, which is exactly the one field wanted.

    What this proves is that the bytes are the ones python.org says it
    published; it is served from the same host over the same TLS, so it
    catches a truncated or substituted *download* rather than a compromised
    python.org. Verifying the sigstore bundle would answer the second
    question and needs a dependency this build does not have.

    `None` when the document cannot be read or does not name the file, so a
    changed shape shows up as a loud warning rather than verification quietly
    switching itself off.
    """
    url = f"https://www.python.org/ftp/python/{version}/{name}.spdx.json"
    try:
        with urllib.request.urlopen(url, timeout=60) as response:
            document = json.load(response)
    except (OSError, json.JSONDecodeError):
        return None
    for package in document.get("packages", []):
        if package.get("packageFileName") != name:
            continue
        for checksum in package.get("checksums", []):
            if checksum.get("algorithm") == "SHA256":
                value = checksum.get("checksumValue")
                return value if isinstance(value, str) else None
    return None


def interpreter(version: str) -> Path:
    """The extracted embeddable interpreter, verified before it is unpacked."""
    archive = download(EMBED_URL.format(version=version), BUILD / "downloads")
    expected = published_digest(version, archive.name)
    if expected is not None:
        got = hashlib.sha256(archive.read_bytes()).hexdigest()
        if got != expected:
            archive.unlink()
            raise SystemExit(f"{archive.name} does not match python.org's SHA-256")
        print(f"  checksum ok ({expected[:12]}…)")
    else:
        print("  WARNING: python.org published no checksum this build could read")

    target = PAYLOAD / "python"
    if target.exists():
        shutil.rmtree(target)
    target.mkdir(parents=True)
    with zipfile.ZipFile(archive) as bundle:
        bundle.extractall(target)
    return target


def point_path_file(python_dir: Path) -> Path:
    """Teach the interpreter where the application is.

    An embeddable distribution reads `pythonXY._pth` **instead of** computing
    `sys.path`, and it deliberately leaves out the current directory and any
    user site - which is most of what makes it self-contained. Adding one line
    is the whole configuration: the app lives beside the interpreter, so the
    entry is relative and the tree can be installed anywhere.
    """
    paths = list(python_dir.glob("python*._pth"))
    if len(paths) != 1:
        raise SystemExit(f"expected exactly one ._pth in {python_dir}, found {len(paths)}")
    path_file = paths[0]
    lines = path_file.read_text(encoding="utf-8").splitlines()
    if "../app" not in lines:
        lines.insert(0, "../app")
    path_file.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return path_file


def application(wheel: Path) -> Path:
    """Unpack chunksim's own wheel beside the interpreter.

    The wheel rather than `src/`, so what ships is what `package-data` says
    ships - `gui/resources` and `heuristics/overrides.json` are both in the
    payload because the wheel carries them, not because this file remembered
    to. It also brings the `.dist-info` that `importlib.metadata` needs.
    """
    app = PAYLOAD / "app"
    if app.exists():
        shutil.rmtree(app)
    app.mkdir(parents=True)
    unpack_into(wheel, app)
    return app


def bundle_source(sources: dict[str, Path]) -> Path:
    """Put the corresponding source in the payload, with a note saying so.

    This is the GPL-3.0 section 6 obligation discharged the direct way -
    accompanying the object code with the source - rather than by a written
    offer or a public repository, because one of the two projects here is
    neither.
    """
    directory = PAYLOAD / SOURCE_DIR_NAME
    if directory.exists():
        shutil.rmtree(directory)
    directory.mkdir(parents=True)
    for archive in sources.values():
        shutil.copy2(archive, directory / archive.name)
    listing = "\n".join(f"  {name}: {path.name}" for name, path in sorted(sources.items()))
    (directory / "README.txt").write_text(
        "Source code for this program\n"
        "============================\n\n"
        "chunksim is free software under the GNU General Public License,\n"
        "version 3 or later. A copy of the licence is in LICENSE, one\n"
        "directory up.\n\n"
        "The licence entitles you to the complete corresponding source for\n"
        "everything installed here. It is in this directory, as the source\n"
        "archives the shipped code was built from:\n\n"
        f"{listing}\n\n"
        "Each unpacks with any tar or zip tool and builds with\n"
        "`python -m build`.\n\n"
        "chunksim is also developed in the open at\n"
        "https://github.com/stevenhartin/chunksim\n",
        encoding="utf-8",
    )
    return directory


def launchers() -> None:
    """The GUI's entry point; `chunksim.exe` is its own.

    It starts through `pythonw.exe`, which has no console at all - a window
    opening behind a black rectangle is the tell of a Python program pretending
    to be an app.
    """
    (PAYLOAD / "chunksim-gui.cmd").write_text(
        '@echo off\r\nstart "" "%~dp0python\\pythonw.exe" -m chunksim.gui %*\r\n', encoding="utf-8"
    )


def verify_payload(*, with_dps: bool) -> list[str]:
    """What must be true of the tree, checked rather than assumed."""
    problems: list[str] = []
    package = PAYLOAD / "app" / "chunksim"
    required = [
        PAYLOAD / "python" / "python.exe",
        PAYLOAD / "python" / "pythonw.exe",
        PAYLOAD / "chunksim.exe",
        package / "__init__.py",
        # The data either program reads. A wheel that lost some still starts,
        # so only a check like this notices.
        package / "gui" / "resources" / "app.js",
        package / "heuristics" / "overrides.json",
        package / "heuristics" / "wiki_rates.json",
        PAYLOAD / "chunksim-gui.cmd",
        PAYLOAD / "LICENSE",
        PAYLOAD / "chunksim.ico",
    ]
    problems += [f"missing {path.relative_to(PAYLOAD)}" for path in required if not path.exists()]
    if not list(package.glob("_engine*.pyd")):
        problems.append("no _engine in app/chunksim: the GUI would not start")
    if not sorted((PAYLOAD / "app").glob("chunksim-*.dist-info")):
        problems.append("no .dist-info: the watermark and the update check go quiet")
    # **The licence half of the build, checked like the code half.** The source
    # is not documentation here; it is the thing that makes shipping this binary
    # allowed at all.
    archives = list((PAYLOAD / SOURCE_DIR_NAME).glob("*.tar.gz"))
    if len(archives) < 1 + with_dps:
        problems.append(
            f"{len(archives)} source archive(s) in {SOURCE_DIR_NAME}/: GPL-3.0 wants the "
            "corresponding source for everything shipped, and osrs-dps has no public repo"
        )
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--python-version", default=DEFAULT_PYTHON)
    parser.add_argument(
        "--dps-checkout", type=Path, default=DEFAULT_DPS_CHECKOUT,
        help="the osrs-dps source tree to bundle (default: a sibling of this one)",
    )
    parser.add_argument(
        "--without-dps", action="store_true",
        help="build without DPS pricing; estimates fall back to the scraped wiki rates",
    )
    parser.add_argument(
        "--vcpkg", type=Path, default=Path(os.environ["VCPKG_ROOT"]) if os.environ.get("VCPKG_ROOT") else None,
        help="the vcpkg to take libcurl and PCRE2 from (default: VCPKG_ROOT)",
    )
    args = parser.parse_args(argv)

    print(f"payload -> {PAYLOAD}")
    # Emptied first: the installer takes whatever is in here, so a file an older
    # version wrote and this one does not would ship.
    if PAYLOAD.exists():
        shutil.rmtree(PAYLOAD)
    PAYLOAD.mkdir(parents=True, exist_ok=True)
    python_dir = interpreter(args.python_version)
    print(f"  path file: {point_path_file(python_dir).name}")

    with_dps = not args.without_dps
    if with_dps and not (args.dps_checkout / "cpp" / "CMakeLists.txt").is_file():
        # A missing sibling checkout is a build without DPS pricing, not a
        # failed build - but silently is exactly how that would ship wrong, so
        # it is said twice and the summary repeats it.
        print(f"  WARNING: no osrs-dps checkout at {args.dps_checkout} - building without it")
        with_dps = False
    wheel, sdist = build_dists(PROJECT, engine_defines(args.vcpkg, args.dps_checkout if with_dps else None))
    sources = {"chunksim": sdist}
    application(wheel)
    print(f"  app: {wheel.name}")
    if with_dps:
        # Linked into the engine, so only its source has anywhere to go.
        sources["osrs-dps"] = only(run_build(args.dps_checkout, "--sdist"), "*.tar.gz")
        print(f"  dps: {sources['osrs-dps'].name}")

    print(f"  source: {bundle_source(sources)}")
    launchers()
    for extra in EXTRAS:
        shutil.copy2(PROJECT / extra, PAYLOAD / extra)
    # **The installer's own icon, copied flat into the payload root** - not
    # through `EXTRAS`, which mirrors a checkout-relative path onto the
    # payload and would put this under a `packaging/` subdirectory nothing
    # else there needs. `chunksim.iss`'s `SetupIconFile` and every `[Icons]`
    # entry point at `{app}\chunksim.ico`, so it has to sit beside
    # `chunksim.exe`, not just in the checkout the `.iss` is compiled from.
    shutil.copy2(PROJECT / "packaging" / "chunksim.ico", PAYLOAD / "chunksim.ico")

    problems = verify_payload(with_dps=with_dps)
    for problem in problems:
        print(f"  ! {problem}", file=sys.stderr)
    total = sum(p.stat().st_size for p in PAYLOAD.rglob("*") if p.is_file())
    print(f"  {total / 1e6:.1f} MB in {sum(1 for _ in PAYLOAD.rglob('*') if _.is_file())} files")
    print(f"  DPS pricing: {'bundled' if with_dps else 'ABSENT - estimates use scraped rates'}")
    return 1 if problems else 0


if __name__ == "__main__":
    raise SystemExit(main())
