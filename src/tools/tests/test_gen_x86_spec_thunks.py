#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline unit tests for src/tools/gen-x86-spec-thunks.py."""
import importlib.util
import json
import pathlib
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]
GEN_PATH = ROOT / "src/tools/gen-x86-spec-thunks.py"
spec = importlib.util.spec_from_file_location("gen_x86_spec_thunks", GEN_PATH)
gen = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gen)

SAMPLE_SPEC = """
# Synthetic Wine .spec covering i386 selection, conventions, and rejections.
@ stdcall Sleep(long)
@ stdcall -ret64 GetTickCount64()
@ cdecl -ret64 _lseeki64(long int64 long)
@ varargs wsprintfA(str str)
@ stdcall -arch=win64 Only64(ptr)
@ stdcall -arch=i386 ArchSpecific(long ptr)
@ stdcall -arch=win64 ArchSpecific(ptr ptr ptr)
@ stdcall Forwarded(long) NTDLL.RtlForwarded
@ stdcall -register RegOnly(long)
@ stdcall -syscall SysOnly(long)
@ stdcall -ret16 Ret16Only(long)
@ fastcall FastOnly(long)
@ stub StubOnly(long)
@ stdcall InternalTarget(long) NtInternalImpl
"""


class GenX86SpecThunksTests(unittest.TestCase):
    def test_parse_select_and_emit(self):
        entries = gen.parse_spec(SAMPLE_SPEC)
        allowlist = {
            "wine": "synthetic-1.0",
            "modules": {
                "test.dll": {
                    "spec": "dlls/test/test.spec",
                    "functions": {
                        "Sleep": {"ret": "void", "names": ["ms"], "bind": True},
                        "GetTickCount64": {"ret": "i64", "names": [], "bind": True},
                        "_lseeki64": {"ret": "i64", "names": ["fd", "off", "origin"], "bind": True},
                        "wsprintfA": {"ret": "u32", "names": ["buf", "fmt"], "bind": True},
                        "ArchSpecific": {"ret": "u32"},
                        "InternalTarget": {"ret": "u32"},
                    },
                }
            },
        }
        rows = gen.collect(allowlist, {"test.dll": SAMPLE_SPEC})
        by_name = {r["name"]: r for r in rows}
        self.assertEqual([r["name"] for r in rows], sorted(by_name, key=str.lower))
        self.assertEqual(by_name["Sleep"]["conv"], "Stdcall")
        self.assertEqual(by_name["Sleep"]["slots"], 1)
        self.assertEqual(by_name["_lseeki64"]["conv"], "Cdecl")
        self.assertEqual(by_name["_lseeki64"]["slots"], 4)  # long + int64(2) + long
        self.assertTrue(by_name["wsprintfA"]["varargs"])
        self.assertEqual(by_name["wsprintfA"]["conv"], "Cdecl")
        self.assertEqual(by_name["ArchSpecific"]["slots"], 2)  # picked i386 over win64
        self.assertEqual(by_name["InternalTarget"]["slots"], 1)  # non-dotted target is allowed
        out1 = gen.emit(rows, gen.provenance_for(allowlist, {"test.dll": SAMPLE_SPEC}))
        out2 = gen.emit(rows, gen.provenance_for(allowlist, {"test.dll": SAMPLE_SPEC}))
        self.assertEqual(out1, out2)
        self.assertIn("bind_test_Sleep", out1)
        self.assertIn("bind_test__lseeki64", out1)
        self.assertIn("c.reg[EDX] = uint32_t(v >> 32);", out1)
        self.assertNotIn("bind_test_ArchSpecific", out1)

    def test_rejects_bad_spec_lines(self):
        with self.assertRaises(gen.SpecError):
            gen.parse_spec("@ bogus Foo(long)\n")
        with self.assertRaises(gen.SpecError):
            gen.parse_spec("@ stdcall Foo(weirdtype)\n")
        with self.assertRaises(gen.SpecError):
            gen.parse_spec("not a spec line\n")
        # An unclosed argument list must not parse as a zero-argument export.
        with self.assertRaisesRegex(gen.SpecError, "unbalanced parenthesis"):
            gen.parse_spec("@ stdcall Foo(long\n")
        self.assertEqual(gen.parse_spec("@ stdcall Foo()\n")[0].args, ())

    def test_rejects_non_marshallable_entries(self):
        entries = gen.parse_spec(SAMPLE_SPEC)
        for name in ("Only64", "StubOnly", "Missing"):
            with self.assertRaises(gen.SpecError, msg=name):
                gen.select(entries, name)
        for name in ("Forwarded", "RegOnly", "SysOnly", "Ret16Only", "FastOnly"):
            entry = gen.select(entries, name)
            with self.assertRaises(gen.SpecError, msg=name):
                gen.signature("test.dll", name, entry, "u32", None)

    def test_ret64_and_names_validation(self):
        entries = gen.parse_spec(SAMPLE_SPEC)
        with self.assertRaises(gen.SpecError):
            gen.signature("test.dll", "GetTickCount64", gen.select(entries, "GetTickCount64"), "u32", None)
        with self.assertRaises(gen.SpecError):
            gen.signature("test.dll", "Sleep", gen.select(entries, "Sleep"), "i64", None)
        with self.assertRaises(gen.SpecError):
            gen.signature("test.dll", "Sleep", gen.select(entries, "Sleep"), "void", ["a", "b"])
        with self.assertRaises(gen.SpecError):
            gen.signature("test.dll", "Sleep", gen.select(entries, "Sleep"), "void", ["1bad"])

    def test_cli_generate_and_check(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            spec_file = root / "dlls/test/test.spec"
            spec_file.parent.mkdir(parents=True)
            spec_file.write_text(SAMPLE_SPEC)
            allow = root / "allow.json"
            allow.write_text(json.dumps({
                "wine": "synthetic-1.0",
                "modules": {"test.dll": {"spec": "dlls/test/test.spec", "functions": {"Sleep": {"ret": "void"}}}},
            }))
            out = root / "out.h"
            self.assertEqual(gen.main(["--wine-root", str(root), "--allowlist", str(allow), "--output", str(out)]), 0)
            self.assertEqual(gen.main(["--wine-root", str(root), "--allowlist", str(allow), "--output", str(out), "--check"]), 0)
            out.write_text(out.read_text() + "// stale\n")
            self.assertEqual(gen.main(["--wine-root", str(root), "--allowlist", str(allow), "--output", str(out), "--check"]), 1)

    def test_checked_in_allowlist_valid(self):
        data = gen.load_allowlist(gen.ALLOWLIST)
        total = sum(len(m["functions"]) for m in data["modules"].values())
        self.assertGreaterEqual(total, 80)


if __name__ == "__main__":
    unittest.main()
