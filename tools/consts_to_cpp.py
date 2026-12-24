"""Turn a Python module's constant into the C++ initialiser for it, comments kept.

The tables in `costing/` are hand-written and most entries carry the sentence
that justifies them, so they are converted rather than retyped. Developer tool
for the port; it goes when the port is done.

    python tools/consts_to_cpp.py src/chunksim/costing/gathering.py PROFILES
"""

import ast
import io
import re
import sys
import tokenize
from pathlib import Path


def cpp_name(name: str) -> str:
    return "k" + "".join(part.capitalize() for part in name.strip("_").lower().split("_"))


def quote(literal: str) -> str:
    text = ast.literal_eval(literal)
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def indent(text: str) -> str:
    """Re-indent by bracket depth, since the converter drops the original's."""
    out, depth = [], 0
    for line in (raw.strip() for raw in text.split("\n")):
        code = "" if line.startswith("//") else re.sub(r'"(?:[^"\\]|\\.)*"', "", line).split("//")[0]
        closing = len(code) - len(code.lstrip(")}]"))
        out.append(("  " * max(0, depth - closing) + line).rstrip())
        depth += sum(code.count(c) for c in "([{") - sum(code.count(c) for c in ")]}")
    return "\n".join(out)


def convert(source: str) -> str:
    """One expression. Dicts and tuples become braces; a call keeps its name."""
    tokens = [t for t in tokenize.generate_tokens(io.StringIO("(\n" + source + "\n)").readline)
              if t.type not in (tokenize.NEWLINE, tokenize.INDENT, tokenize.DEDENT, tokenize.ENDMARKER)][1:-1]
    closes: dict[int, int] = {}
    commas: dict[int, bool] = {}
    stack: list[int] = []
    for at, token in enumerate(tokens):
        if token.type == tokenize.OP and token.string in "([{":
            stack.append(at)
            commas[at] = False
        elif token.type == tokenize.OP and token.string in ")]}":
            closes[stack.pop()] = at
        elif token.type == tokenize.OP and token.string == "," and stack:
            commas[stack[-1]] = True
    out: list[str] = []
    kinds: list[str] = []  # what each open bracket is
    skip: set[int] = set()
    pair_open = [False]

    def keywords(at: int) -> bool:
        """Whether the call opening at `at` passes its arguments by name."""
        inside = [t for t in tokens[at + 1 : closes[at]] if t.type not in (tokenize.NL, tokenize.COMMENT)]
        return len(inside) > 1 and inside[1].string == "="

    for at, token in enumerate(tokens):
        text, kind = token.string, token.type
        if at in skip:
            continue
        if kind == tokenize.NL:
            out.append("\n")
        elif kind == tokenize.COMMENT:
            out.append(re.sub(r"^#:? ?", "// ", text).rstrip() if text.strip("#: ") else "//")
        elif kind == tokenize.STRING:
            out.append(quote(text) + " ")
        elif kind == tokenize.NAME and text in ("frozenset", "tuple", "set"):
            skip |= {at + 1, closes[at + 1]}
        elif kind == tokenize.NAME:
            called = tokens[at + 1].string == "(" if at + 1 < len(tokens) else False
            named = tokens[at + 1].string == "=" if at + 1 < len(tokens) else False
            out.append({"True": "true", "False": "false", "None": "{}"}.get(
                text, text if called or not text.strip("_").isupper() else cpp_name(text)) if not named else f"p.{text}")
        elif text in "([{" and kind == tokenize.OP:
            call = text == "(" and at > 0 and tokens[at - 1].type == tokenize.NAME
            grouping = text == "(" and not call and not commas[at]
            record = call and keywords(at)
            if record:  # built field by field, so the order is the source's own
                name = out.pop()
                out.append(f"[] {{\n{name} p;")
            kinds.append("record" if record else "call" if call else "group" if grouping else "dict" if text == "{" else "tuple")
            pair_open.append(False)
            if not record:
                out.append("(" if grouping else "{")
        elif text in ")]}" and kind == tokenize.OP:
            if pair_open.pop():
                while out and out[-1] == "\n":
                    out.pop()
                out.append("}")
            closing = kinds.pop()
            out.append(")" if closing == "group" else "return p;\n}()" if closing == "record" else "}")
        elif text == ":" and kinds and kinds[-1] == "dict":
            back = len(out) - 1  # the key is whatever follows the last entry
            while back >= 0 and out[back].startswith('"'):
                back -= 1
            out.insert(back + 1, "{")
            out.append(", ")
            pair_open[-1] = True
        elif text == ",":
            if pair_open[-1]:
                out.append("}")
                pair_open[-1] = False
            out.append("; " if kinds and kinds[-1] == "record" else ", ")
        else:
            out.append(f" {text} " if text in ("*", "/", "+", "=") else text)
    return indent("".join(out)).strip("\n").replace(" ,", ",").replace('" }', '"}').replace('" )', '")')


def constant(path: Path, name: str) -> tuple[str, str]:
    """The comment above `name`, and its value, both converted."""
    text = path.read_text()
    lines = text.split("\n")
    for node in ast.parse(text).body:
        target = node.target if isinstance(node, ast.AnnAssign) else node.targets[0] if isinstance(node, ast.Assign) else None
        if isinstance(target, ast.Name) and target.id == name and node.value is not None:
            first = node.lineno - 1
            while first > 0 and lines[first - 1].startswith("#"):
                first -= 1
            above = "\n".join(re.sub(r"^#:? ?", "// ", line).rstrip() for line in lines[first : node.lineno - 1])
            start, end = node.value.lineno - 1, node.value.end_lineno or 0
            body = lines[start:end]
            body[-1] = body[-1][: node.value.end_col_offset] if start != end - 1 else body[-1]
            if start == end - 1:
                body[0] = body[0][node.value.col_offset : node.value.end_col_offset]
            else:
                body[0] = body[0][node.value.col_offset :]
            return above, convert("\n".join(body))
    raise KeyError(name)


if __name__ == "__main__":
    for wanted in sys.argv[2:]:
        comment, value = constant(Path(sys.argv[1]), wanted)
        print(f"{comment}\n{cpp_name(wanted)} = {value};\n")
