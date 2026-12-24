"""Write one C++ file per `costing/` activity from its Python and a body.

A body file is split by `@@ module` lines. Each part is the logic by hand; the
module docstring, every function's docstring and every constant - with the
comment that justifies it - come from the Python, so none of it is retyped.

    @pre ... @end     code that has to come before the constants (their structs)
    @type NAME type   the C++ type of a constant the annotation does not decide
    @skip NAME        a constant the body defines itself
    @include "x.hpp"  a header beyond `activities.hpp`

Developer tool for the port; it goes when the port is done.
"""

import ast
import re
import sys
from pathlib import Path

from consts_to_cpp import constant, cpp_name
from docs_to_cpp import comment

SOURCE = Path("src/chunksim/costing")
TARGET = Path("src/chunksim/engine/costing")
TYPES = {
    "tuple[tuple[int, float], ...]": "const Steps",
    "dict[str, float]": "const Lut<double>",
    "Mapping[str, float]": "const Lut<double>",
    "Mapping[str, int]": "const Lut<int>",
    "dict[str, int]": "const Lut<int>",
    "dict[str, str]": "const Lut<const char*>",
    "Mapping[str, str]": "const Lut<const char*>",
    "dict[int, str]": "const std::map<int, const char*>",
    "tuple[str, ...]": "const std::vector<const char*>",
    "tuple[float, ...]": "const std::vector<double>",
    "tuple[int, ...]": "const std::vector<int>",
    "frozenset[str]": "const Names",
    "tuple[float, float]": "constexpr Ends",
}


def declared(node: ast.Assign | ast.AnnAssign, module: ast.Module) -> str | None:
    if isinstance(node, ast.AnnAssign):
        written = ast.unparse(node.annotation)
        return TYPES.get(written) or {"float": "constexpr double", "int": "constexpr int"}.get(written)
    value = node.value
    if isinstance(value, ast.Constant):
        return {float: "constexpr double", int: "constexpr int", str: "constexpr const char*"}.get(type(value.value))
    if isinstance(value, ast.Tuple) and value.elts:
        kinds = {type(e.value) for e in value.elts if isinstance(e, ast.Constant)}
        if kinds == {str}:
            return "const std::vector<const char*>"
        return "constexpr Ends" if len(value.elts) == 2 else None
    if isinstance(value, (ast.BinOp, ast.UnaryOp)):
        whole = all(isinstance(n.value, int) for n in ast.walk(value) if isinstance(n, ast.Constant))
        named = any(isinstance(n, ast.Name) for n in ast.walk(value))
        divides = any(isinstance(n, ast.Div) for n in ast.walk(value))
        return "constexpr int" if whole and not named and not divides else "constexpr double"
    return None


def build(name: str, body: str) -> str:
    path = SOURCE / f"{name}.py"
    tree = ast.parse(path.read_text())
    types = dict(re.findall(r"^@type (\w+) (.+)$", body, re.M))
    skips = set(re.findall(r"^@skip (\w+)$", body, re.M))
    includes = "".join(f"#include {wanted}\n" for wanted in re.findall(r"^@include (.+)$", body, re.M))
    before = "".join(re.findall(r"^@pre\n(.*?)^@end\n", body, re.M | re.S))
    body = re.sub(r"^@pre\n.*?^@end\n|^@(?:type|skip|include) [^\n]*\n", "", body, flags=re.M | re.S)
    out = [comment(ast.get_docstring(tree) or ""), '#include "costing/activities.hpp"\n' + includes,
           f"namespace chunksim::costing::{name} {{", "namespace {\n"]
    if before:
        out.append(before)
    for node in tree.body:
        if not isinstance(node, (ast.Assign, ast.AnnAssign)):
            continue
        target = node.target if isinstance(node, ast.AnnAssign) else node.targets[0]
        if not isinstance(target, ast.Name) or target.id in skips or target.id.startswith("__"):
            continue
        kind = types.get(target.id) or declared(node, tree)
        if kind is None:
            raise SystemExit(f"{name}.{target.id}: no type; give one with @type or @skip")
        above, value = constant(path, target.id)
        out.append((above + "\n" if above else "") + f"{kind} {cpp_name(target.id)} = {value};")
    docs = {n.name.strip("_"): ast.get_docstring(n) for n in ast.walk(tree) if isinstance(n, ast.FunctionDef)}

    def documented(match: re.Match[str]) -> str:
        said = docs.pop(match[1], None)
        return (comment(said) + "\n" if said else "") + match[0]

    body = re.sub(r"^(?!\s|return|if|for|using|struct|namespace)[\w:<>,&* ]+?\b(\w+)\([^;]*?\)(?: const)? \{", documented, body, flags=re.M)
    head, marker, tail = body.partition("@public\n")
    if not marker:
        raise SystemExit(f"{name}: no @public")
    return "\n".join([*out, "", head.strip("\n"), "\n}  // namespace\n", tail.strip("\n"),
                      f"\n}}  // namespace chunksim::costing::{name}\n"])


if __name__ == "__main__":
    for source in sys.argv[1:]:
        parts = re.split(r"^@@ (\w+)\n", Path(source).read_text(), flags=re.M)
        for name, body in zip(parts[1::2], parts[2::2]):
            (TARGET / f"{name}.cpp").write_text(build(name, body))
            print(name, end=" ")
    print()
