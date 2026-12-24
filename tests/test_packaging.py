"""What the wheel must contain, asserted without building one.

**This file exists because the development loop does not build wheels.** An
editable install means the GUI is imported straight from the checkout, which is
the point - there is nothing to reinstall. What it also means is that what
`[tool.scikit-build]` leaves out is not exercised on every change, and leaving
out too much has one silent failure mode: **the checkout has the file, and the
wheel does not.** The first symptom would be an `ImportError` on someone else's
machine.

So the invariants the build used to check by accident are checked here on
purpose, in milliseconds and with no `dist/` involved. Building a wheel is still
worth doing before a release - `python -m zipfile -l dist/*.whl` is the
end-to-end version of these assertions - but it is no longer the only thing
standing between a new subdirectory and a broken install.

Named for the distribution rather than for a module, since that is what it is
about; there is no `packaging.py` to sit beside.
"""

from __future__ import annotations

import ast
import importlib.metadata as metadata
import importlib.util
import re
import subprocess
import sys
import tomllib
from pathlib import Path, PurePosixPath
from typing import Any

import pytest

from engine.store import cache

SRC = Path(__file__).resolve().parent.parent / "src"
PACKAGE = SRC / "chunksim"
PROJECT = SRC.parent


def _project() -> dict[str, Any]:
    return tomllib.loads((PROJECT / "pyproject.toml").read_text(encoding="utf-8"))


def _left_out(path: Path) -> bool:
    """Whether `wheel.exclude` keeps `path` out of the wheel."""
    name = path.relative_to(SRC).as_posix()
    return any(PurePosixPath(name).full_match(rule) for rule in _project()["tool"]["scikit-build"]["wheel"]["exclude"])


def _source_dirs() -> list[Path]:
    """Every directory under `src/` that holds Python this project wrote."""
    return sorted(
        {
            path.parent
            for path in PACKAGE.rglob("*.py")
            if "__pycache__" not in path.parts
        }
    )


def test_every_source_directory_is_an_importable_package() -> None:
    """The one failure mode an editable install hides.

    `packages.find` discovers packages, not directories: a subpackage that
    forgot its `__init__.py` imports fine from a checkout (Python 3 allows
    namespace packages) and is then missing from every wheel built afterwards.
    """
    missing = [
        directory.relative_to(SRC)
        for directory in _source_dirs()
        if not (directory / "__init__.py").is_file()
    ]

    assert missing == [], f"no __init__.py, so absent from the wheel: {missing}"


def test_what_ships_imports_nothing_that_does_not() -> None:
    """The GUI's Python and the engine's binding are all the Python there is to
    import: `engine/`, `cli2/` and `binding/` are C++, and stay out of the wheel."""
    shipped = [path for path in PACKAGE.rglob("*.py") if not _left_out(path)]
    assert PACKAGE / "gui" / "server.py" in shipped

    for path in shipped:
        for node in ast.walk(ast.parse(path.read_text(encoding="utf-8"))):
            names = [node.module or ""] if isinstance(node, ast.ImportFrom) else []
            names += [alias.name for alias in node.names] if isinstance(node, ast.Import) else []
            for name in names:
                if name.startswith("chunksim."):
                    assert name.split(".")[1] in ("gui", "_engine", "__main__"), f"{path.name} imports {name}"


def test_the_data_ships_with_the_package() -> None:
    """The GUI's own files, and every number the estimator spends.

    An editable install reads them out of the checkout whatever the wheel says,
    so one that lost them would serve a page with no HTML, or price every skill
    differently and say nothing about why.
    """
    for path in (
        PACKAGE / "gui" / "resources" / "index.html",
        PACKAGE / "gui" / "resources" / "app.js",
        PACKAGE / "gui" / "resources" / "style.css",
        *(PACKAGE / "heuristics" / f"{name}.json" for name in cache.SHIPPED_BLOBS),
        PACKAGE / "heuristics" / "overrides.json",
        PACKAGE / "heuristics" / "gathering.json",
    ):
        assert path.is_file() and not _left_out(path), path


def test_both_programs_are_installed() -> None:
    """`chunksim-gui` is a dotted string in `pyproject.toml` that nothing else
    checks, and `chunksim` is a native program that a build step puts in place.
    Losing either is an install that succeeds and a command that does not."""
    try:
        entries = metadata.distribution("chunksim").entry_points
    except metadata.PackageNotFoundError:  # pragma: no cover - fresh clone
        pytest.skip("chunksim is not installed into this environment")
    scripts = {entry.name: entry for entry in entries if entry.group == "console_scripts"}
    assert set(scripts) == {"chunksim-gui"}
    assert callable(scripts["chunksim-gui"].load())

    cmake = (PROJECT / "CMakeLists.txt").read_text(encoding="utf-8")
    assert "install(TARGETS chunksim RUNTIME DESTINATION ${SKBUILD_SCRIPTS_DIR})" in cmake


def test_python_m_chunksim_is_the_native_program() -> None:
    """`python -m chunksim` is how somebody says *which* installation they mean,
    so it has to answer as the program does, exit code included."""
    from chunksim.__main__ import program

    found = program()
    if found is None:  # pragma: no cover - nothing built
        pytest.skip("the program is not built")
    for arguments, code in ((["--help"], 0), (["nonsense"], 2)):
        run = [
            subprocess.run([*command, *arguments], capture_output=True, text=True)
            for command in ([str(found)], [sys.executable, "-m", "chunksim"])
        ]
        assert run[0].returncode == run[1].returncode == code
        assert (run[0].stdout, run[0].stderr) == (run[1].stdout, run[1].stderr)


def _installer_script() -> str:
    return (SRC.parent / "packaging" / "chunksim.iss").read_text(encoding="utf-8")


def test_the_installer_is_named_what_the_updater_looks_for() -> None:
    """**A cross-file contract with nothing else enforcing it.**

    `_installer_asset` finds the download among a release's assets by matching
    `INSTALLER_ASSET_SUFFIX` against each name. Inno Setup decides that name.
    Rename it on either side and the release still publishes, the check still
    reports an update, and the Download & Install button silently never
    appears - which is the sort of failure only a real release would surface.
    """
    from chunksim._engine import remote

    match = re.search(r"OutputBaseFilename=(\S+)", _installer_script())

    assert match is not None
    produced = match.group(1).replace("{#AppName}", "chunksim").replace("{#AppVersion}", "0.1.0")
    assert (produced + ".exe").endswith(remote.INSTALLER_ASSET_SUFFIX)


def test_the_installer_version_matches_the_project() -> None:
    """The installer names its own version, and `read_build` reads the wheel's.
    A drift shows up as an update that installs itself forever, or never."""
    with open(SRC.parent / "pyproject.toml", "rb") as handle:
        version = tomllib.load(handle)["project"]["version"]

    match = re.search(r'#define AppVersion "([^"]+)"', _installer_script())

    assert match is not None and match.group(1) == version


def test_a_release_is_numbered_by_the_updaters_own_comparison() -> None:
    """`set_version.py` runs before there is an engine for `build_info` to
    import, so it compares versions itself - and one it accepts that the updater
    does not call newer is a release no install is ever offered."""
    from chunksim.gui import build_info

    spec = importlib.util.spec_from_file_location("_sv", PROJECT / "packaging" / "set_version.py")
    assert spec is not None and spec.loader is not None
    script = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(script)
    versions = ["0.2", "0.2.0", "v0.2.1", "0.10.0", "0.9.9", "1", "1.0.0", "", "1.0rc1", "1..2", "-1"]

    for left in versions:
        for right in versions:
            assert script.is_newer(left, right) == build_info.is_newer(left, right), (left, right)


def test_the_installer_upgrades_rather_than_stacking() -> None:
    """A fixed `AppId` is what makes a new version replace the old one instead
    of leaving two entries in Add/Remove Programs - and what lets the in-app
    updater hand over with `/SILENT` and get a replacement."""
    script = _installer_script()

    assert re.search(r"^AppId=\{\{[0-9A-F-]{36}\}?$", script, re.MULTILINE), "AppId must be a fixed GUID"


def test_uninstalling_asks_before_deleting_anyones_maps() -> None:
    """Fetched maps re-download; simulated batches and hand-edited maps are the
    user's own work and nothing can recompute them. Deleting the data directory
    silently would be the most destructive thing this installer could do."""
    script = _installer_script()

    assert "localappdata}\\chunksim" in script
    assert "MB_DEFBUTTON2" in script, "the safe answer must be the default"
    assert "DelTree" in script and "mbConfirmation" in script


def test_a_shipped_blob_is_read_from_the_package_not_the_cache(tmp_path: Path) -> None:
    """A cache directory with no wiki blobs in it must still price, which is
    the whole point of shipping them. `blob_source` answers with the packaged
    copy only for an *installed* build - a checkout, real or a test fixture,
    is a closed world and reads its own."""
    for name in cache.SHIPPED_BLOBS:
        # No checkout and no cache copy under `tmp_path`, so an installed
        # build falls through to what it shipped with.
        assert cache.blob_source(name).is_file()
        # ...but an explicit root never reaches the developer's real config.
        assert not cache.blob_source(name, tmp_path).is_file()


def _builder() -> Any:
    spec = importlib.util.spec_from_file_location("_bw", PROJECT / "packaging" / "build_windows.py")
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def test_the_windows_build_names_its_calculator_or_refuses_one(tmp_path: Path) -> None:
    """**The licence depends on it.** CMake links any `osrs-dps` checkout it
    finds beside this one, so a build told nothing would ship that code without
    its source and never say so."""
    builder = _builder()

    assert builder.engine_defines(None, None) == {"CHUNKSIM_WITH_DPS": "OFF"}
    assert builder.engine_defines(None, tmp_path) == {"OSRS_DPS_DIR": tmp_path.resolve().as_posix()}


def test_a_payload_missing_a_half_is_a_build_failure(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    """An installer that is subtly wrong is what the check is for: each of these
    would build, install and start."""
    builder = _builder()
    monkeypatch.setattr(builder, "PAYLOAD", tmp_path)
    package = tmp_path / "app" / "chunksim"
    for name in (
        "python/python.exe", "python/pythonw.exe", "chunksim.exe", "chunksim-gui.cmd", "LICENSE", "chunksim.ico",
        "app/chunksim/__init__.py", "app/chunksim/gui/resources/app.js", "app/chunksim/heuristics/overrides.json",
        "app/chunksim/heuristics/wiki_rates.json", "app/chunksim/_engine.cp314-win_amd64.pyd",
        "app/chunksim-1.0.0.dist-info/METADATA", "source/chunksim-1.0.0.tar.gz", "source/osrs_dps-0.0.1.tar.gz",
    ):
        (tmp_path / name).parent.mkdir(parents=True, exist_ok=True)
        (tmp_path / name).write_text("")
    assert builder.verify_payload(with_dps=True) == []

    (tmp_path / "source" / "osrs_dps-0.0.1.tar.gz").unlink()
    assert builder.verify_payload(with_dps=False) == []
    assert "osrs-dps has no public repo" in builder.verify_payload(with_dps=True)[0]
    (package / "_engine.cp314-win_amd64.pyd").unlink()
    (tmp_path / "chunksim.exe").unlink()
    assert len(builder.verify_payload(with_dps=False)) == 2
