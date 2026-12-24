"""`python -m chunksim`: the native program, found and run.

The command line is C++ and is installed beside the interpreter, so this only
says where. It exists because `python -m` is how somebody names *which*
installation they mean, and that has to keep working.
"""

from __future__ import annotations

import os
import subprocess
import sys
import sysconfig
from pathlib import Path


def program() -> Path | None:
    """This installation's `chunksim`, or `None` if there is none to run.

    An install puts it with the interpreter's other scripts, the Windows
    payload one directory above the package's, and a checkout that has only
    been built leaves it in the build tree.
    """
    name = "chunksim.exe" if os.name == "nt" else "chunksim"
    package = Path(__file__).resolve().parent
    for directory in (
        package.parent.parent / "build" / "engine",
        Path(sysconfig.get_path("scripts")),
        Path(sysconfig.get_path("scripts", f"{os.name}_user")),
        package.parent.parent,
    ):
        if (directory / name).is_file():
            return directory / name
    return None


def main() -> int:
    """Hand over to it, keeping its exit code."""
    found = program()
    if found is None:
        print("chunksim: the native program is not installed; run `make engine` or reinstall", file=sys.stderr)
        return 1
    command = [str(found), *sys.argv[1:]]
    if os.name == "nt":
        # `execv` on Windows starts a second process and returns at once.
        return subprocess.call(command)
    os.execv(found, command)


if __name__ == "__main__":
    raise SystemExit(main())
