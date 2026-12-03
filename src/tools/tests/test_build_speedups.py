# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline regression tests for PCH, bounded build parallelism, and content-hash stamps."""
import hashlib
import os
import re
import shutil
import stat
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
APP = ROOT / "src" / "xbox-test" / "app"
TOOLS = ROOT / "src" / "tools"

MODIFIED_SCRIPTS = [
    APP / "build.sh",
    ROOT / "src" / "xbox-test" / "audio" / "build.sh",
    ROOT / "src" / "xbox-test" / "uwph" / "user32" / "build.sh",
    ROOT / "src" / "xbox-test" / "uwph" / "d3d10" / "build.sh",
    ROOT / "src" / "xbox-test" / "uwph" / "d3d9" / "build.sh",
    ROOT / "src" / "xbox-test" / "uwph" / "dsound" / "build.sh",
    APP / "tests" / "build-diag-fixtures.sh",
    APP / "tests" / "uwp-launcher-compile.sh",
    APP / "tests" / "play-runtime.sh",
    TOOLS / "build-wine-donors.sh",
    TOOLS / "build-d3d9-translator.sh",
    TOOLS / "build-vulkan-loader.sh",
    TOOLS / "fetch-gbe-fork.sh",
    TOOLS / "fetch-mono.sh",
    TOOLS / "build-fna.sh",
    TOOLS / "build-fna-native.sh",
]


def _make_exec(path: Path, body: str) -> None:
    path.write_text(body, encoding="utf-8")
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


def _sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


class PchAndLayoutInvariantsTest(unittest.TestCase):
    def test_pch_and_tls_slot0_guards(self) -> None:
        pch = (APP / "pch.h").read_text(encoding="utf-8")
        self.assertIn("_CRT_SECURE_NO_WARNINGS", pch)
        ws2_pos = pch.find("<winsock2.h>")
        win_pos = pch.find("<windows.h>")
        self.assertGreaterEqual(ws2_pos, 0)
        self.assertGreater(win_pos, ws2_pos, "<winsock2.h> must precede <windows.h> in pch.h")
        self.assertNotIn("__declspec(thread)", pch)
        self.assertNotIn("thread_local", pch)
        self.assertIn("<winrt/windows.foundation.collections.h>", pch)
        self.assertNotRegex(pch, r"<winrt/Windows\.")

        main_lines = (APP / "main.cpp").read_text(encoding="utf-8").splitlines()[:15]
        non_empty = [ln.strip() for ln in main_lines if ln.strip() and not ln.strip().startswith("//")]
        self.assertTrue(non_empty and non_empty[0] == '#include "pch.h"', f"Expected main.cpp to start with #include \"pch.h\", got {non_empty[:3]}")

        tls_slot0 = (APP / "host" / "tls_slot0.cpp").read_text(encoding="utf-8")
        self.assertNotIn("XBTEST_USE_PCH", tls_slot0)
        self.assertIn("__declspec(thread)", tls_slot0)

    def test_app_build_sh_structure(self) -> None:
        text = (APP / "build.sh").read_text(encoding="utf-8")
        self.assertIn("--pch pch.h", text)
        self.assertIn("/FIpch.h", text)
        self.assertIn("$out/obj/winrt", text)
        self.assertIn("--static-lib", text)
        self.assertIn("vendor.lib", text)
        self.assertIn("qrcodegen.cpp", text)
        self.assertIn("UWPH_USER32_SKIP_OFFDEVICE=1", text)
        self.assertIn("STAMP_DIR=", text)
        self.assertIn("play-tls-00.dll", text)
        self.assertNotRegex(text, r"seq\s+-w\s+0\s+15[^\n]*build\.sh")

        self.assertRegex(text, r"(?m)^\s*host/tls_slot0\.cpp\s+main\.cpp\s+\\$")
        self.assertIn('--link-arg "$out/obj/x86_host.lib"', text)
        self.assertIn('--out "$out/obj/x86_host.lib" x86_host.cpp', text)
        self.assertLess(text.index("run_par build_x86_host_lib"), text.index("run_par build_xbtest"))

        runner = (APP / "tests" / "play-runtime.sh").read_text(encoding="utf-8")
        self.assertIn("host/tls_slot0.cpp tests/play-runner.cpp tests/play-runner-launch.cpp x86_host.cpp", runner)
        smoke = (APP / "tests" / "uwp-launcher-compile.sh").read_text(encoding="utf-8")
        self.assertIn("check_unit 1 x86_host.cpp", smoke)
        self.assertIn('check_unit "" x86_host.cpp', smoke)

        mono_idx = text.find("fetch-mono.sh")
        fna_idx = text.find("build-fna.sh")
        native_idx = text.find("build-fna-native.sh")
        self.assertTrue(0 <= mono_idx < fna_idx < native_idx)
        self.assertIn("SHA256SUMS-d3d9translator", text)
        self.assertIn("SOURCE-d3d9translator.txt", text)

    def test_bash_syntax_for_all_modified_scripts(self) -> None:
        for script in MODIFIED_SCRIPTS:
            with self.subTest(script=script.relative_to(ROOT)):
                res = subprocess.run(["bash", "-n", str(script)], capture_output=True, text=True)
                self.assertEqual(res.returncode, 0, res.stderr)

    def test_dry_run_entrypoints(self) -> None:
        for script_name in ("build-wine-donors.sh", "build-d3d9-translator.sh", "build-vulkan-loader.sh"):
            with self.subTest(script=script_name):
                res = subprocess.run(["bash", str(TOOLS / script_name), "--dry-run"], capture_output=True, text=True)
                self.assertEqual(res.returncode, 0, res.stderr)


class StampCachingBehaviorTest(unittest.TestCase):
    def test_x86_archive_reuses_ui_edits_and_tracks_transitive_headers(self) -> None:
        script = (APP / "build.sh").read_text(encoding="utf-8")
        function = script[script.index("build_x86_host_lib() {"):script.index("# Phase A:")]
        command = 'set -eu; out=out; CB=cb; clang_ver=clang; FORCE_REBUILD=$1\n' + function + 'build_x86_host_lib'
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            for name in ("out/obj", "cb/include", "cb/scripts", "host/x86", "shared", "uwph"):
                (root / name).mkdir(parents=True)
            for name, contents in {
                "x86_host.cpp": '#include "host/x86/core.h"\n',
                "host/x86/core.h": '#include "../../shared/api.h"\n',
                "shared/api.h": '#include "../uwph/types.h"\n',
                "uwph/types.h": "// first version\n",
                "x86_route.h": "// report\n",
                "cb/include/msvc-compat.h": "// shim\n",
            }.items():
                (root / name).write_text(contents, encoding="utf-8")
            _make_exec(root / "cb/scripts/build.sh", '#!/bin/bash\nprintf x >> calls\nprintf archive > "$4"\n')

            def archive(force: str = "0") -> str:
                res = subprocess.run(["bash", "-c", command, "build.sh", force], cwd=root, capture_output=True, text=True)
                self.assertEqual(res.returncode, 0, res.stderr)
                return (root / "calls").read_text(encoding="utf-8")

            self.assertEqual(archive(), "x")
            (root / "main.cpp").write_text("// UI-only edit\n", encoding="utf-8")
            self.assertEqual(archive(), "x")
            (root / "uwph/types.h").write_text("// new version\n", encoding="utf-8")
            self.assertEqual(archive(), "xx")
            self.assertEqual(archive(force="1"), "xxx")

    def _stub_toolchain_env(self, bin_dir: Path, log_file: Path) -> dict[str, str]:
        _make_exec(
            bin_dir / "x86_64-w64-mingw32-g++",
            f"""#!/usr/bin/env bash
if [[ "${{1:-}}" == "--version" ]]; then echo "x86_64-w64-mingw32-g++ (stub) 14.0"; exit 0; fi
if [[ "${{1:-}}" == -print-file-name=* ]]; then echo "{bin_dir}/libkernel32.a"; exit 0; fi
echo "g++" >> "{log_file}"
out=""
for ((i=1; i<=$#; i++)); do
  if [[ "${{!i}}" == "-o" ]]; then j=$((i+1)); out="${{!j}}"; fi
done
[[ -n "$out" ]] && : > "$out"
""",
        )
        _make_exec(
            bin_dir / "x86_64-w64-mingw32-dlltool",
            f"""#!/usr/bin/env bash
echo "dlltool" >> "{log_file}"
out=""
for ((i=1; i<=$#; i++)); do
  if [[ "${{!i}}" == "-l" ]]; then j=$((i+1)); out="${{!j}}"; fi
done
[[ -n "$out" ]] && : > "$out"
""",
        )
        _make_exec(
            bin_dir / "lld-link",
            f"""#!/usr/bin/env bash
if [[ "${{1:-}}" == "--version" ]]; then echo "LLD 19.0"; exit 0; fi
echo "lld-link" >> "{log_file}"
for arg in "$@"; do
  case "$arg" in
    /out:*) printf 'PE' > "${{arg#/out:}}" ;;
  esac
done
""",
        )
        # Keep real system tools reachable while forcing lld-link / mingw stubs ahead of system.
        # Wrap PATH with a python3 wrapper or shadow lld-link-19 -> lld-link too.
        _make_exec(bin_dir / "lld-link-19", f'#!/usr/bin/env bash\nexec "{bin_dir}/lld-link" "$@"\n')
        (bin_dir / "libkernel32.a").write_text("stub", encoding="utf-8")
        env = os.environ.copy()
        env["PATH"] = f"{bin_dir}:{env.get('PATH', '')}"
        return env

    def test_audio_build_caching_and_stamp_dir(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            bin_dir = root / "bin"
            bin_dir.mkdir()
            log = root / "calls.log"
            out = root / "layout"
            stamps = root / "stamps"
            env = self._stub_toolchain_env(bin_dir, log)
            env["STAMP_DIR"] = str(stamps)
            script = str(ROOT / "src" / "xbox-test" / "audio" / "build.sh")

            res1 = subprocess.run(["bash", script, str(out)], env=env, capture_output=True, text=True)
            self.assertEqual(res1.returncode, 0, res1.stderr)
            self.assertTrue((out / "audio-tone.dll").is_file())
            self.assertTrue((stamps / ".audio-tone.stamp").is_file())
            self.assertEqual([p.name for p in out.iterdir()], ["audio-tone.dll"])
            cold_calls = log.read_text(encoding="utf-8").splitlines()
            self.assertEqual(cold_calls, ["g++", "lld-link"])

            log.unlink()
            res2 = subprocess.run(["bash", script, str(out)], env=env, capture_output=True, text=True)
            self.assertEqual(res2.returncode, 0, res2.stderr)
            self.assertFalse(log.exists(), "Warm cache hit should not invoke compiler or linker")

            (out / "audio-tone.dll").unlink()
            res3 = subprocess.run(["bash", script, str(out)], env=env, capture_output=True, text=True)
            self.assertEqual(res3.returncode, 0, res3.stderr)
            self.assertEqual(log.read_text(encoding="utf-8").splitlines(), ["g++", "lld-link"])

            log.unlink()
            env_force = env.copy()
            env_force["FORCE_REBUILD"] = "1"
            res4 = subprocess.run(["bash", script, str(out)], env=env_force, capture_output=True, text=True)
            self.assertEqual(res4.returncode, 0, res4.stderr)
            self.assertEqual(log.read_text(encoding="utf-8").splitlines(), ["g++", "lld-link"])

    def test_user32_split_stamps_and_skip_offdevice(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            bin_dir = root / "bin"
            bin_dir.mkdir()
            log = root / "calls.log"
            env = self._stub_toolchain_env(bin_dir, log)

            cb = root / "cb"
            (cb / "scripts").mkdir(parents=True)
            (cb / "include").mkdir(parents=True)
            (cb / "include" / "msvc-compat.h").write_text("// stub\n", encoding="utf-8")
            _make_exec(
                bin_dir / "clang-cl",
                '#!/usr/bin/env bash\nif [[ "${1:-}" == "--version" ]]; then echo "clang-cl 19.0"; fi\n',
            )
            _make_exec(
                cb / "scripts" / "build.sh",
                f"""#!/usr/bin/env bash
out=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --out) out="$2"; shift 2 ;;
    *) shift ;;
  esac
done
echo "cb:$(basename "$out")" >> "{log}"
printf 'PE' > "$out"
""",
            )
            # Bypass check-unwind-data.py only by wrapping python3 for check-unwind-data.py calls.
            real_python = os.environ.get("PYTHON3") or shutil.which("python3")
            _make_exec(
                bin_dir / "python3",
                f"""#!/usr/bin/env bash
for a in "$@"; do
  if [[ "$a" == *check-unwind-data.py ]]; then
    echo "unwind" >> "{log}"
    exit 0
  fi
done
exec "{real_python}" "$@"
""",
            )

            out = root / "u32out"
            script = str(ROOT / "src" / "xbox-test" / "uwph" / "user32" / "build.sh")

            env_skip = env.copy()
            env_skip["UWP_CROSSBUILD"] = str(cb)
            env_skip["UWPH_USER32_SKIP_OFFDEVICE"] = "1"
            r1 = subprocess.run(["bash", script, str(out)], env=env_skip, capture_output=True, text=True)
            self.assertEqual(r1.returncode, 0, r1.stderr)
            self.assertTrue((out / "layout" / "uwph-u32c.dll").is_file())
            self.assertTrue((out / "layout" / "u32c-test.exe").is_file())
            self.assertFalse((out / "layout" / "u32c-offdevice.exe").exists())
            self.assertIn("cb:uwph-u32c.dll", log.read_text(encoding="utf-8"))
            self.assertNotIn("cb:u32c-offdevice.exe", log.read_text(encoding="utf-8"))

            # Warm run with skip=1 does zero work.
            log.unlink()
            r2 = subprocess.run(["bash", script, str(out)], env=env_skip, capture_output=True, text=True)
            self.assertEqual(r2.returncode, 0, r2.stderr)
            self.assertFalse(log.exists())

            # Switching skip=0 builds ONLY u32c-offdevice.exe; UWP targets stay cached.
            env_full = env.copy()
            env_full["UWP_CROSSBUILD"] = str(cb)
            env_full["UWPH_USER32_SKIP_OFFDEVICE"] = "0"
            r3 = subprocess.run(["bash", script, str(out)], env=env_full, capture_output=True, text=True)
            self.assertEqual(r3.returncode, 0, r3.stderr)
            self.assertTrue((out / "layout" / "u32c-offdevice.exe").is_file())
            self.assertEqual(log.read_text(encoding="utf-8").splitlines(), ["cb:u32c-offdevice.exe"])

            # Warm run with skip=0 does zero work.
            log.unlink()
            r4 = subprocess.run(["bash", script, str(out)], env=env_full, capture_output=True, text=True)
            self.assertEqual(r4.returncode, 0, r4.stderr)
            self.assertFalse(log.exists())

    def test_fetch_gbe_fork_and_fetch_mono_stamps(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            repo = root / "repo"
            (repo / "src" / "tools").mkdir(parents=True)
            bin_dir = root / "bin"
            bin_dir.mkdir()
            log = root / "fetch.log"

            payload_gbe = b"gbe-archive"
            payload_lic = b"LGPLv3"
            payload_mono = b"mono-msi"
            payload_mono_lic = b"MIT"
            (repo / "deps.pin").write_text(
                "\n".join([
                    f"gbe-fork-win https://example.invalid/v1/gbe.7z {_sha256_bytes(payload_gbe)}",
                    f"gbe-fork-license https://example.invalid/v1/LICENSE {_sha256_bytes(payload_lic)}",
                    f"mono-win-x64 https://example.invalid/mono.msi {_sha256_bytes(payload_mono)}",
                    f"mono-license https://example.invalid/mono-LICENSE {_sha256_bytes(payload_mono_lic)}",
                ]) + "\n",
                encoding="utf-8",
            )
            shutil.copy2(TOOLS / "fetch-gbe-fork.sh", repo / "src" / "tools" / "fetch-gbe-fork.sh")
            shutil.copy2(TOOLS / "fetch-mono.sh", repo / "src" / "tools" / "fetch-mono.sh")
            (repo / "src" / "tools" / "check-steam-provider-exports.py").write_text("import sys\n", encoding="utf-8")

            src_dir = root / "payloads"
            src_dir.mkdir()
            (src_dir / "gbe.7z").write_bytes(payload_gbe)
            (src_dir / "LICENSE").write_bytes(payload_lic)
            (src_dir / "mono.msi").write_bytes(payload_mono)
            (src_dir / "mono-LICENSE").write_bytes(payload_mono_lic)

            _make_exec(
                bin_dir / "curl",
                f"""#!/usr/bin/env bash
out=""; url=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    -o) out="$2"; shift 2 ;;
    -f*|-s*|-S*|-L*|--retry) [[ "$1" == "--retry" ]] && shift 2 || shift ;;
    *) url="$1"; shift ;;
  esac
done
echo "curl:$(basename "$url")" >> "{log}"
cp "{src_dir}/$(basename "$url")" "$out"
""",
            )
            _make_exec(
                bin_dir / "7z",
                f"""#!/usr/bin/env bash
echo "7z" >> "{log}"
out=""
for a in "$@"; do
  case "$a" in -o*) out="${{a#-o}}" ;; esac
done
mkdir -p "$out/release/regular/x64" "$out/release/regular/x86" "$out/release/steamclient_experimental"
printf 'x' > "$out/release/regular/x64/steam_api64.dll"
printf 'x' > "$out/release/regular/x86/steam_api.dll"
printf 'x' > "$out/release/steamclient_experimental/steamclient64.dll"
printf 'x' > "$out/release/steamclient_experimental/steamclient.dll"
""",
            )
            _make_exec(
                bin_dir / "msiextract",
                f"""#!/usr/bin/env bash
echo "msiextract" >> "{log}"
dir="$2"
mkdir -p "$dir/Mono/bin" "$dir/Mono/lib/mono/4.5" "$dir/Mono/etc/mono/4.5"
printf 'x' > "$dir/Mono/bin/mono-2.0-sgen.dll"
printf 'x' > "$dir/Mono/bin/MonoPosixHelper.dll"
printf 'x' > "$dir/Mono/bin/libmono-btls-shared.dll"
printf '<configuration></configuration>\\n' > "$dir/Mono/etc/mono/config"
""",
            )
            env = os.environ.copy()
            env["PATH"] = f"{bin_dir}:{env.get('PATH', '')}"

            gbe_out = root / "gbe-out"
            gbe_script = str(repo / "src" / "tools" / "fetch-gbe-fork.sh")
            self.assertEqual(subprocess.run(["bash", gbe_script, str(gbe_out)], env=env, capture_output=True, text=True).returncode, 0)
            self.assertTrue((gbe_out / ".gbe-fork.stamp").is_file())
            self.assertIn("7z", log.read_text(encoding="utf-8"))

            log.unlink()
            res_gbe_warm = subprocess.run(["bash", gbe_script, str(gbe_out)], env=env, capture_output=True, text=True)
            self.assertEqual(res_gbe_warm.returncode, 0, res_gbe_warm.stderr)
            self.assertIn("(cached)", res_gbe_warm.stdout)
            self.assertFalse(log.exists())

            mono_out = root / "mono-out"
            mono_stamps = root / "mono-stamps"
            env_mono = env.copy()
            env_mono["STAMP_DIR"] = str(mono_stamps)
            mono_script = str(repo / "src" / "tools" / "fetch-mono.sh")
            r_mono = subprocess.run(["bash", mono_script, str(mono_out)], env=env_mono, capture_output=True, text=True)
            self.assertEqual(r_mono.returncode, 0, r_mono.stderr)
            self.assertTrue((mono_stamps / ".mono.stamp").is_file())
            self.assertFalse((mono_out / ".mono.stamp").exists(), "STAMP_DIR must keep .mono.stamp out of layout")
            self.assertIn("msiextract", log.read_text(encoding="utf-8"))

            log.unlink()
            r_mono_warm = subprocess.run(["bash", mono_script, str(mono_out)], env=env_mono, capture_output=True, text=True)
            self.assertEqual(r_mono_warm.returncode, 0, r_mono_warm.stderr)
            self.assertIn("(cached)", r_mono_warm.stdout)
            self.assertFalse(log.exists())

            env_mono_force = env_mono.copy()
            env_mono_force["FORCE_REBUILD"] = "1"
            r_mono_force = subprocess.run(["bash", mono_script, str(mono_out)], env=env_mono_force, capture_output=True, text=True)
            self.assertEqual(r_mono_force.returncode, 0, r_mono_force.stderr)
            self.assertIn("msiextract", log.read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
