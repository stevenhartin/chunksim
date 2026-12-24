"""Turn a Python module's docstring into a C++ header comment.

The docstrings are this project's documentation, so a ported module's moves with
it word for word. Developer tool for the port; it goes when the port is done.

    python tools/docs_to_cpp.py src/chunksim/derive/bis.py
"""

import ast
import sys
from pathlib import Path


def comment(text: str, indent: str = "") -> str:
    return "\n".join(f"{indent}// {line}".rstrip() for line in text.strip("\n").split("\n"))


def header(path: Path) -> str:
    return comment(ast.get_docstring(ast.parse(path.read_text())) or "")


if __name__ == "__main__":
    for name in sys.argv[1:]:
        print(header(Path(name)))
