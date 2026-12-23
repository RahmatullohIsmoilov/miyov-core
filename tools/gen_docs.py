#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""Writes the reference part of the documentation, docs/reference, from the
Python package and the C headers. The pages are not kept in git.

Usage: gen_docs.py [output folder]
"""

from __future__ import annotations

import ast
import pathlib
import re
import sys
from typing import Dict, Iterator, List, Optional, Tuple, Union

ROOT = pathlib.Path(__file__).resolve().parents[1]
PACKAGE = ROOT / "bindings" / "python" / "miyov"
HEADERS = ("base", "window", "render", "text", "layout", "a11y", "desktop", "i18n", "print", "ui", "testing")
Function = Union[ast.FunctionDef, ast.AsyncFunctionDef]
Definition = Union[ast.ClassDef, Function]


# ---- Python ------------------------------------------------------------------------------------------

def text_of(node: Definition) -> str:
    """A docstring as Markdown: ``code`` and indented examples after ``::``."""
    out: List[str] = []
    code = False
    for line in (ast.get_docstring(node) or "").split("\n"):
        if code and line and not line.startswith(" "):
            out.append("```\n")
            code = False
        if code:
            out.append(line[4:] if line.startswith("    ") else line.strip())
        elif line.endswith("::"):
            out += [line[:-1], "", "```python"]
            code = True
        else:
            out.append(line.strip().replace("``", "`"))
    if code:
        while out[-1] == "":
            out.pop()
        out.append("```")
    return re.sub(r"```python\n\n+", "```python\n", "\n".join(out)).strip()


def signature(node: Function, name: str) -> str:
    arguments = ast.unparse(node.args)
    arguments = re.sub(r"^(self|cls)(: [^,]+)?(, )?", "", arguments)
    arguments = arguments.replace("**options: 'Unpack[WidgetOptions]'", "**options")
    returns = ast.unparse(node.returns) if node.returns is not None and node.name != "__init__" else ""
    result = f"{name}({arguments})"
    if returns not in ("", "None"):
        result += f" -> {returns}"
    result = result.replace("'", '"')
    return ("async " if isinstance(node, ast.AsyncFunctionDef) else "") + result


def is_marked(node: Function, mark: str) -> bool:
    return any(ast.unparse(d).split(".")[-1] == mark for d in node.decorator_list)


def member_lines(node: ast.ClassDef) -> Iterator[Tuple[str, str]]:
    """(signature, text) of the public methods and properties."""
    settable = {f.name for f in node.body if isinstance(f, ast.FunctionDef) and is_marked(f, "setter")}
    for item in node.body:
        if not isinstance(item, (ast.FunctionDef, ast.AsyncFunctionDef)) or item.name.startswith("_") or \
                is_marked(item, "setter") or is_marked(item, "overload"):
            continue
        about = text_of(item)
        if is_marked(item, "property"):
            kind = ast.unparse(item.returns).strip("'") if item.returns is not None else "object"
            yield f"{item.name}: {kind}".replace("'", '"'), about + ("" if item.name in settable else " Read-only.")
        else:
            yield signature(item, item.name), about


def class_page(node: ast.ClassDef, classes: Dict[str, ast.ClassDef]) -> List[str]:
    out = [f"### {node.name}", ""]
    bases = [ast.unparse(b) for b in node.bases]
    enum = "IntEnum" in bases or "IntFlag" in bases
    init = next((f for f in node.body if isinstance(f, ast.FunctionDef) and f.name == "__init__"
                 and not is_marked(f, "overload")), None)
    private = [b for b in bases if b.startswith("_") and b in classes]
    if init is None:
        for base in private:
            init = init or next((f for f in classes[base].body if isinstance(f, ast.FunctionDef)
                                 and f.name == "__init__"), None)
    if init is not None and not enum:
        out += ["```python", signature(init, node.name), "```", ""]
    out += [text_of(node), ""]
    fields = [f for f in node.body if isinstance(f, (ast.AnnAssign, ast.Assign))]
    if enum:
        names = [ast.unparse(t) for f in fields if isinstance(f, ast.Assign) for t in f.targets]
        out += [", ".join(f"`{name}`" for name in names), ""]
    elif any(ast.unparse(d).split("(")[0].endswith("dataclass") for d in node.decorator_list):
        out += [f"- `{ast.unparse(f)}`" for f in fields if isinstance(f, ast.AnnAssign)] + [""]
    members = list(member_lines(node))
    seen = {line.split("(")[0].split(":")[0] for line, _ in members}
    queue = list(private)
    while queue:  # what comes from bases that are not public themselves
        base = classes[queue.pop(0)]
        for line, about in member_lines(base):
            name = line.split("(")[0].split(":")[0]
            if name not in seen:
                seen.add(name)
                members.append((line, about))
        queue += [ast.unparse(b) for b in base.bases if ast.unparse(b).startswith("_") and ast.unparse(b) in classes]
    for base in bases:
        if base.startswith("_core."):
            members += [(line, about) for line, about in native_members(base[6:])
                        if line.split("(")[0].split(":")[0] not in seen]
    for line, about in members:
        flat = " ".join(about.split("```")[0].split())
        out.append(f"- `{line}`" + (f": {flat}" if flat else ""))
    return out + [""]


def native_members(name: str) -> Iterator[Tuple[str, str]]:
    """What miyov.core's classes have from the native module."""
    tree = ast.parse((PACKAGE / "_miyov" / "core.pyi").read_text(encoding="utf-8"))
    for node in tree.body:
        if isinstance(node, ast.ClassDef) and node.name == name:
            for line, about in member_lines(node):
                yield line.replace(": object", ""), about.replace("Read-only.", "").strip()


def python_page(title: str, main: str, modules: List[str]) -> str:
    """Every name in __all__ of the module `main`."""
    definitions: Dict[str, Definition] = {}
    classes: Dict[str, ast.ClassDef] = {}
    aliases: Dict[str, str] = {}
    names: List[str] = []
    module_text = ""
    for module in modules:
        tree = ast.parse((PACKAGE / f"{module}.py").read_text(encoding="utf-8"))
        if module == main:
            module_text = (ast.get_docstring(tree) or "").split("::")[0].split(", ", 1)[-1]
        for node in tree.body:
            if isinstance(node, ast.ClassDef):
                classes[node.name] = node
                definitions[node.name] = node
            elif isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)) and not is_marked(node, "overload"):
                definitions[node.name] = node
            elif isinstance(node, ast.Assign) and isinstance(node.targets[0], ast.Name):
                target = node.targets[0].id
                if target == "__all__" and module == main:
                    names = sorted(ast.literal_eval(node.value), key=str.lower)
                else:
                    aliases[target] = ast.unparse(node.value)
    widgets, others, enums, functions, types = [], [], [], [], []
    for name in names:
        node = definitions.get(name)
        if isinstance(node, ast.ClassDef):
            bases = {ast.unparse(b) for b in node.bases}
            page = class_page(node, classes)
            if bases & {"IntEnum", "IntFlag"}:
                enums += page
            elif is_widget(node, classes):
                widgets += page
            else:
                others += page
        elif node is not None:
            functions += [f"### {name}", "", "```python", signature(node, name), "```", "", text_of(node), ""]
        elif name in aliases:
            types += [f"- `{name}` = `{aliases[name]}`"]
    out = [f"# {title}", "", module_text.strip().rstrip(":"), ""]
    for heading, lines in (("Widgets", widgets), ("Classes", others), ("Functions", functions),
                           ("Constants", enums), ("Types", types)):
        if lines:
            out += [f"## {heading}", "", *lines]
    return "\n".join(out).rstrip() + "\n"


def is_widget(node: ast.ClassDef, classes: Dict[str, ast.ClassDef]) -> bool:
    if node.name == "Widget":
        return True
    bases = [classes.get(ast.unparse(b)) for b in node.bases]
    return any(b is not None and is_widget(b, classes) for b in bases)


# ---- C -------------------------------------------------------------------------------------------------

def c_blocks(source: str) -> Iterator[Tuple[Optional[str], str]]:
    """(comment, declaration) in the order of the header."""
    # Preprocessor lines that choose between compilers, and the indented
    # definitions inside of them, are not part of the interface.
    source = re.sub(r"^#(if|else|elif|endif|include|pragma| +define)(.*\\\n)*.*$", "", source, flags=re.M)
    position = 0
    token = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)
    comment: Optional[str] = None
    while position < len(source):
        space = re.match(r"\s+", source[position:])
        if space:
            if space.group().count("\n") > 1:
                comment = None  # it was about the section, not the next declaration
            position += space.end()
            continue
        found = token.match(source, position)
        if found:
            comment = found.group()
            position = found.end()
            continue
        if source.startswith("#define", position):
            end = re.compile(r"(?<!\\)\n").search(source, position)
        else:
            depth = 0
            end = None
            at = position
            while at < len(source):
                skipped = token.match(source, at)
                if skipped:
                    at = skipped.end()
                    continue
                depth += {"{": 1, "}": -1}.get(source[at], 0)
                if source[at] == ";" and depth == 0 or source[at] == "\n" and depth == 0 and \
                        re.match(r"MV_EXTERN_C_\w+$", source[position:at]):
                    end = re.compile("").match(source, at + 1)
                    break
                at += 1
        stop = end.end() if end else len(source)
        yield comment, source[position:stop].strip()
        comment = None
        position = stop


def c_text(comment: str) -> str:
    lines = [re.sub(r"^\s*(/\*+|\*/|\*|//)?\s?", "", line).replace("*/", "").rstrip() for line in comment.split("\n")]
    return re.sub(r"\n{3,}", "\n\n", "\n".join(line.strip() for line in lines)).strip()


def escaped(text: str) -> str:
    """Not inside `code`, which shows a backslash."""
    parts = text.split("`")
    parts[::2] = [re.sub(r"([<>*\[\]])", r"\\\1", part) for part in parts[::2]]
    return "`".join(parts)


def c_page() -> str:
    out = ["# C headers", "", "Everything is in `include/miyov/`; `miyov/miyov.h` includes it all. The interface is plain "
           "C11: opaque handles, function pointers, and a `mv_result` that says what went wrong.", ""]
    for name in HEADERS:
        source = (ROOT / "include" / "miyov" / f"{name}.h").read_text(encoding="utf-8")
        out += [f"## miyov/{name}.h", ""]
        for comment, declaration in c_blocks(source):
            if re.match(r"MV_EXTERN_C|#define (MIYOV|MV)_\w+_H\b|#define MV_\w*API\b|#undef", declaration):
                continue
            declaration = re.sub(r"\bMV_\w*API\s+", "", declaration)
            found = re.search(r"\b(mv_\w+)\s*\(", declaration) if "{" not in declaration else None
            if declaration.startswith("typedef"):
                found = re.search(r"\(\*(\w+)\)|(\w+)\s*;$", declaration)
            elif declaration.startswith(("enum", "struct", "#define")):
                found = re.search(r"(?:enum|struct|#define)\s+(\w+)", declaration)
            title = next((group for group in found.groups() if group), "") if found else ""
            if title and not (declaration.startswith("#define") and comment is None):
                out += [f"### {title}", ""]
            if comment:
                out += [escaped(c_text(comment)), ""]
            out += ["```c", declaration, "```", ""]
    return "\n".join(out).rstrip() + "\n"


def main() -> int:
    target = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "docs" / "reference"
    target.mkdir(parents=True, exist_ok=True)
    pages = {
        "python-miyov.md": python_page("Python: miyov", "__init__", [
            "_enums", "_style", "_locale", "core", "_base", "_app", "_widgets", "__init__"]),
        "python-core.md": python_page("Python: miyov.core", "core", ["_enums", "_style", "_aio", "core"]),
        "c.md": c_page(),
    }
    for name, page in pages.items():
        (target / name).write_text(page, encoding="utf-8")
        print(f"{target / name}: {page.count(chr(10) + '### ')} entries")
    return 0


if __name__ == "__main__":
    sys.exit(main())
