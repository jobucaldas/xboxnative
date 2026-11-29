#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate checked x86 thunk signatures and binders from Wine .spec files.

A Wine .spec line gives a function's calling convention and its stack layout
("@ stdcall CreateWindowExW(long wstr wstr long long long long long long long long ptr)")
but not its return type, what a pointer points at, who owns it or how a handle
is treated. This tool therefore reads the spec only for the allowlisted functions
named in src/tools/x86-spec-allowlist.json; the allowlist carries what the spec
cannot (the return kind, optional parameter names, and whether a typed binder is
wanted). Everything the spec does say is checked: the convention, the argument
types, the slot count, -ret64 against the declared return kind, the architecture
filter, and that no export is forwarded or implemented in registers.

Output (default src/xbox-test/app/host/x86/x86_spec_generated.h):
  * kSignatures: one row per allowlisted function, sorted by (dll, lowercase name).
  * bind_<dll>_<name>(Registry&, Handler&) for entries with "bind": true. The binder
    decodes the stack slots into typed arguments and calls Handler::<name>(Cpu&, ...),
    so a hand-written marshaller that disagrees with the spec stops compiling.
The output is deterministic (no timestamps, no host paths).
"""
import argparse
import hashlib
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
ALLOWLIST = ROOT / "src/tools/x86-spec-allowlist.json"
DEFAULT_OUTPUT = ROOT / "src/xbox-test/app/host/x86/x86_spec_generated.h"

# Stack slots (dwords) each Wine argument type occupies in a 32-bit call.
ARG_SLOTS = {"long": 1, "ptr": 1, "str": 1, "wstr": 1, "float": 1, "int64": 2, "double": 2}
# winebuild's other argument/export types are valid .spec text but not marshalled here.
KNOWN_ARG_TYPES = ARG_SLOTS.keys() | {"byte", "word", "int128", "segptr", "segstr"}
CALLING = {"stdcall": "Stdcall", "cdecl": "Cdecl", "varargs": "Cdecl"}
KNOWN_EXPORT_TYPES = CALLING.keys() | {"pascal", "thiscall", "fastcall", "stub", "extern", "variable"}
# What the function returns, which the .spec does not say. i64 is EDX:EAX.
RETURN_KINDS = ("void", "u32", "bool", "handle", "ptr", "i64")
I386_ARCHES = {"i386", "win32"}
IDENTIFIER = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
LINE = re.compile(
    r"^(?P<ordinal>@|\d+)\s+(?P<kind>[a-z0-9]+)\s+(?P<flags>(?:-\S+\s+)*)(?P<name>[^\s(]+)\s*"
    r"(?:\((?P<args>[^)]*)\))?\s*(?P<target>\S+)?$")


class SpecError(ValueError):
    pass


class Entry:
    """One export line of a .spec file."""

    def __init__(self, line_number, ordinal, kind, flags, name, args, target):
        self.line_number, self.ordinal, self.kind = line_number, ordinal, kind
        self.flags, self.name, self.args, self.target = flags, name, args, target
        self.arches = set()
        for flag in flags:
            if flag.startswith("-arch="):
                self.arches |= set(flag[len("-arch="):].split(","))

    def applies_to_i386(self):
        """winebuild keeps an entry for a target when no -arch is given or one names it."""
        return not self.arches or bool(self.arches & I386_ARCHES)


def parse_spec(text):
    """Parses a Wine .spec file. Unknown export kinds or malformed lines are errors:
    a spec the tool cannot read must not silently shrink the allowlist."""
    entries = []
    for number, raw in enumerate(text.splitlines(), 1):
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        match = LINE.match(line)
        if not match:
            raise SpecError(f"line {number}: cannot parse {raw.strip()!r}")
        kind = match["kind"]
        # An unclosed argument list would otherwise parse as a no-argument export whose
        # "target" is the leftover text, silently yielding a zero-slot signature.
        if match["args"] is None and "(" in line:
            raise SpecError(f"line {number}: unbalanced parenthesis in {raw.strip()!r}")
        if kind not in KNOWN_EXPORT_TYPES:
            raise SpecError(f"line {number}: unknown export type {kind!r}")
        args = tuple(match["args"].split()) if match["args"] is not None else ()
        if kind in CALLING or kind in {"pascal", "thiscall", "fastcall"}:
            for arg in args:
                if arg not in KNOWN_ARG_TYPES:
                    raise SpecError(f"line {number}: unknown argument type {arg!r}")
        entries.append(Entry(number, match["ordinal"], kind, tuple(match["flags"].split()),
                             match["name"], args, match["target"]))
    return entries


def select(entries, name):
    """The one entry that exports `name` on i386; error if absent or ambiguous."""
    found = [e for e in entries if e.name == name and e.kind != "stub" and e.applies_to_i386()]
    if not found:
        raise SpecError(f"{name}: no i386 export in the spec")
    if len(found) > 1:
        raise SpecError(f"{name}: {len(found)} i386 exports (lines {', '.join(str(e.line_number) for e in found)})")
    return found[0]


def signature(dll, name, entry, ret, names):
    """Validates one allowlisted entry against its spec line and returns its row."""
    where = f"{dll}!{name} (spec line {entry.line_number})"
    if entry.kind not in CALLING:
        raise SpecError(f"{where}: {entry.kind} exports are not marshalled (only stdcall, cdecl, varargs)")
    # A target after the arguments is a forward ("NTDLL.RtlFoo") or an implementation name
    # ("NtUserShowWindow"): only the dotted form means the DLL does not implement the export.
    if entry.target and "." in entry.target:
        raise SpecError(f"{where}: forwarded to {entry.target}; allowlist the target module's export instead")
    if "-register" in entry.flags or "-syscall" in entry.flags:
        raise SpecError(f"{where}: register/syscall exports cannot be marshalled from the stack")
    for flag in entry.flags:
        if flag.startswith("-ret16") or flag in {"-fastcall", "-thiscall"}:
            raise SpecError(f"{where}: flag {flag} is not a plain 32-bit stack call")
    for arg in entry.args:
        if arg not in ARG_SLOTS:
            raise SpecError(f"{where}: argument type {arg!r} is not marshalled")
    if ret not in RETURN_KINDS:
        raise SpecError(f"{where}: return kind {ret!r} is not one of {', '.join(RETURN_KINDS)}")
    if ("-ret64" in entry.flags) != (ret == "i64"):
        raise SpecError(f"{where}: -ret64 {'is' if '-ret64' in entry.flags else 'is not'} in the spec but the return kind is {ret!r}")
    if names is not None and len(names) != len(entry.args):
        raise SpecError(f"{where}: {len(names)} parameter names for {len(entry.args)} arguments")
    if names is not None:
        for parameter in names:
            if not IDENTIFIER.match(parameter):
                raise SpecError(f"{where}: parameter name {parameter!r} is not an identifier")
    if not IDENTIFIER.match(name):
        raise SpecError(f"{where}: export name is not a C identifier")
    return {
        "dll": dll, "name": name, "conv": CALLING[entry.kind], "varargs": entry.kind == "varargs",
        "slots": sum(ARG_SLOTS[arg] for arg in entry.args), "args": entry.args, "ret": ret, "names": names,
    }


def load_allowlist(path):
    data = json.loads(pathlib.Path(path).read_text())
    if set(data) - {"wine", "modules"}:
        raise SpecError(f"allowlist: unexpected keys {sorted(set(data) - {'wine', 'modules'})}")
    for dll, module in data["modules"].items():
        if dll != dll.lower() or not dll.endswith(".dll"):
            raise SpecError(f"allowlist: module {dll!r} must be a lowercase .dll name")
        if set(module) - {"spec", "functions"}:
            raise SpecError(f"allowlist: {dll}: unexpected keys {sorted(set(module) - {'spec', 'functions'})}")
        for name, item in module["functions"].items():
            if set(item) - {"ret", "names", "bind"} or "ret" not in item:
                raise SpecError(f"allowlist: {dll}!{name}: needs \"ret\"; may have \"names\" and \"bind\" only")
    return data


def collect(allowlist, spec_texts):
    """allowlist: parsed JSON. spec_texts: {dll: spec text}. Returns rows sorted by (dll, name)."""
    rows = []
    for dll, module in allowlist["modules"].items():
        if dll not in spec_texts:
            raise SpecError(f"no spec text for {dll}")
        entries = parse_spec(spec_texts[dll])
        for name, item in module["functions"].items():
            row = signature(dll, name, select(entries, name), item["ret"], item.get("names"))
            row["bind"] = bool(item.get("bind"))
            rows.append(row)
    rows.sort(key=lambda r: (r["dll"], r["name"].lower()))
    seen = set()
    for row in rows:
        key = (row["dll"], row["name"].lower())
        if key in seen:
            raise SpecError(f"{row['dll']}!{row['name']}: listed twice (export names are case-insensitive here)")
        seen.add(key)
    return rows


# --- C++ emission -----------------------------------------------------------------------------

RET_ENUM = {"void": "Void", "u32": "U32", "bool": "Bool", "handle": "Handle", "ptr": "Ptr", "i64": "I64"}
CPP_ARG = {"long": "int32_t", "ptr": "GuestPtr", "str": "GuestStr", "wstr": "GuestWStr",
           "int64": "int64_t", "float": "float", "double": "double"}
CPP_RET = {"void": "void", "u32": "uint32_t", "bool": "bool", "handle": "uint32_t", "ptr": "GuestPtr", "i64": "int64_t"}


def decode(arg, slot):
    """C++ expression decoding the argument that starts at stack slot `slot`."""
    if arg == "long":
        return f"int32_t(c.arg({slot}))"
    if arg in ("ptr", "str", "wstr"):
        return f"{CPP_ARG[arg]}{{c.arg({slot})}}"
    if arg == "int64":
        return f"int64_t(uint64_t(c.arg({slot})) | uint64_t(c.arg({slot + 1})) << 32)"
    if arg == "float":
        return f"float_from_bits(c.arg({slot}))"
    return f"double_from_bits(uint64_t(c.arg({slot})) | uint64_t(c.arg({slot + 1})) << 32)"


def binder(row):
    args, slot, decoded = row["args"], 0, []
    for arg in args:
        decoded.append(decode(arg, slot))
        slot += ARG_SLOTS[arg]
    call = f"h.{row['name']}(c" + "".join(", " + d for d in decoded) + ")"
    ret = row["ret"]
    if ret == "void":
        body = f"{call}; return 0;"
    elif ret == "bool":
        body = f"return {call} ? 1u : 0u;"
    elif ret == "i64":
        body = f"const uint64_t v = uint64_t({call}); c.reg[EDX] = uint32_t(v >> 32); return uint32_t(v);"
    elif ret == "ptr":
        body = f"return {call}.addr;"
    else:
        body = f"return uint32_t({call});"
    names = row["names"] or [""] * len(args)
    shown = ", ".join(f"{arg} {name}".strip() for arg, name in zip(args, names)) or "no arguments"
    fn = f"bind_{row['dll'][:-4]}_{row['name']}"
    note = ", more arguments follow the declared ones" if row["varargs"] else ""
    return (
        f"// {row['dll']}!{row['name']}: {row['conv'].lower()} ({shown}){note} -> {ret}\n"
        f"template <class H> inline void {fn}(Registry& r, H& h) {{\n"
        f"    r.add(\"{row['dll']}\", \"{row['name']}\", Conv::{row['conv']}, {row['slots']}, [&h](Cpu& c) -> uint32_t {{ {body} }});\n"
        f"}}\n")


def emit(rows, provenance):
    out = [
        "// SPDX-License-Identifier: GPL-3.0-or-later",
        "// Generated by src/tools/gen-x86-spec-thunks.py from Wine .spec files and",
        "// src/tools/x86-spec-allowlist.json. Do not edit; rerun the tool.",
        f"// Inputs: {provenance}",
        "#pragma once",
        "#include <cstdint>",
        "#include <cstring>",
        "#include \"x86_pe.h\"",
        "namespace x86::spec {",
        "enum class Ret : uint8_t { Void, U32, Bool, Handle, Ptr, I64 };",
        "// Guest addresses keep the kind the .spec gives them, so a handler that takes a wstr cannot be",
        "// handed (or hand back) a plain integer without saying so.",
        "struct GuestPtr { uint32_t addr; };",
        "struct GuestStr { uint32_t addr; };",
        "struct GuestWStr { uint32_t addr; };",
        "struct Signature {",
        "    const char* dll; const char* name; Conv conv;",
        "    uint8_t slots;     // stack dwords of the declared arguments (callee-popped for Stdcall)",
        "    bool varargs;      // more arguments follow the declared ones; the caller pops them",
        "    Ret ret;",
        "    const char* args;  // .spec argument types, space separated",
        "};",
        "inline constexpr Signature kSignatures[] = {",
    ]
    for row in rows:
        out.append(f"    {{\"{row['dll']}\", \"{row['name']}\", Conv::{row['conv']}, {row['slots']}, "
                   f"{'true' if row['varargs'] else 'false'}, Ret::{RET_ENUM[row['ret']]}, \"{' '.join(row['args'])}\"}},")
    out += [
        "};",
        "inline constexpr unsigned kSignatureCount = sizeof kSignatures / sizeof kSignatures[0];",
        "inline float float_from_bits(uint32_t bits) { float v; std::memcpy(&v, &bits, 4); return v; }",
        "inline double double_from_bits(uint64_t bits) { double v; std::memcpy(&v, &bits, 8); return v; }",
        "",
    ]
    for row in rows:
        if row["bind"]:
            out.append(binder(row))
    out.append("}  // namespace x86::spec")
    return "\n".join(out) + "\n"


def provenance_for(allowlist, spec_texts):
    digests = ", ".join(f"{dll} {hashlib.sha256(spec_texts[dll].encode()).hexdigest()[:16]}" for dll in sorted(spec_texts))
    return f"{allowlist.get('wine', 'unpinned Wine')}; spec sha256 prefixes: {digests}"


def spec_texts_for(allowlist, wine_root):
    texts = {}
    for dll, module in allowlist["modules"].items():
        path = pathlib.Path(wine_root) / module["spec"]
        if not path.is_file():
            raise SpecError(f"{dll}: spec file {module['spec']} not found under {wine_root}")
        texts[dll] = path.read_text(encoding="utf-8", errors="strict")
    return texts


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--wine-root", required=True, help="a Wine source tree (the release pinned as wine-src in deps.pin)")
    parser.add_argument("--allowlist", default=str(ALLOWLIST))
    parser.add_argument("--output", default=str(DEFAULT_OUTPUT))
    parser.add_argument("--check", action="store_true", help="fail when --output differs from what would be generated")
    args = parser.parse_args(argv)
    try:
        allowlist = load_allowlist(args.allowlist)
        texts = spec_texts_for(allowlist, args.wine_root)
        text = emit(collect(allowlist, texts), provenance_for(allowlist, texts))
    except (SpecError, OSError, json.JSONDecodeError, UnicodeDecodeError) as error:
        print(f"gen-x86-spec-thunks: {error}", file=sys.stderr)
        return 1
    output = pathlib.Path(args.output)
    if args.check:
        if not output.is_file() or output.read_text() != text:
            print(f"gen-x86-spec-thunks: {output} is stale; rerun without --check", file=sys.stderr)
            return 1
        return 0
    output.write_text(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
