"""Put a Python module's documentation onto the C++ that ports it, in place.

    python tools/port_docs.py src/chunksim/costing/slayer.py engine/costing/slayer.{hpp,cpp}

The module docstring goes to the top of the first file. Every function, struct,
property and constant in either that shares a name with one in the Python, and
that has no comment yet, gets that one's docstring or `#:` comment - once, at
its first appearance. Developer tool for the port; it goes when the port is done.
"""

import ast
import re
import sys
from pathlib import Path

from consts_to_cpp import cpp_name
from docs_to_cpp import comment

DECLARED = re.compile(r"^(?P<pad>\s*)(?!return\b|using\b|if\b|for\b|else\b|//|#)(?:(?:struct|class) (?P<type>\w+)|"
                      r"[\w:<>,&*\[\] ]*?[\w>&*] \*?&?(?P<name>\w+)(?P<call>\(|\s*[={;]|\[))")


def above(lines: list[str], node: ast.stmt) -> str | None:
    first = at = node.lineno - 1
    while first > 0 and re.match(r"\s*#", lines[first - 1]):
        first -= 1
    said = [re.sub(r"^\s*#:? ?", "", line) for line in lines[first:at]]
    return "\n".join(said) or None


def documentation(path: Path) -> tuple[str, dict[str, str]]:
    text = path.read_text()
    tree, lines = ast.parse(text), text.split("\n")
    found: dict[str, str] = {}

    def visit(body: list[ast.stmt], prefix: str = "") -> None:
        for node in body:
            if isinstance(node, (ast.FunctionDef, ast.ClassDef)):
                name = node.name.strip("_") if isinstance(node, ast.FunctionDef) else node.name.lstrip("_")
                if said := ast.get_docstring(node):
                    found[prefix + name] = said
                if isinstance(node, ast.ClassDef):
                    visit(node.body, f"{name}.")
            elif isinstance(node, (ast.Assign, ast.AnnAssign)):
                target = node.target if isinstance(node, ast.AnnAssign) else node.targets[0]
                if isinstance(target, ast.Name) and (said := above(lines, node)):
                    found[prefix + (target.id if prefix else cpp_name(target.id))] = said

    visit(tree.body)
    return ast.get_docstring(tree) or "", found


def main() -> None:
    top, docs = documentation(Path(sys.argv[1]))
    for number, name in enumerate(sys.argv[2:]):
        path = Path(name)
        out: list[str] = []
        inside = ""
        for line in path.read_text().split("\n"):
            match = DECLARED.match(line)
            if match and match["pad"] in ("", "  "):
                pad = match["pad"]
                if match["type"]:
                    key = match["type"]
                    if line.endswith("{"):
                        inside = key
                else:
                    key = f"{inside}.{match['name']}" if pad and inside else match["name"] if not pad else ""
                if key not in docs and pad and match["name"] and match["call"] == "(":
                    key = match["name"]  # a free function in Python, a method here
                said = docs.pop(key, None)
                if said and not (out and out[-1].lstrip().startswith("//")):
                    out.append(comment(said, pad))
            if line.startswith("}"):
                inside = ""
            out.append(line)
        text = "\n".join(out)
        if number == 0 and top and not text.startswith("//"):
            text = comment(top) + "\n" + text
        path.write_text(text)
    print(f"{Path(sys.argv[1]).stem}: undocumented in C++: {', '.join(docs) or 'none'}")


if __name__ == "__main__":
    main()
