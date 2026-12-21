#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for apt-install Ubuntu source scoping, Mesa tarball caching, and CI wiring."""
import hashlib
import io
import os
import re
import shutil
import stat
import subprocess
import tarfile
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
ACTION = ROOT / ".github/actions/apt-install/action.yml"
CI = ROOT / ".github/workflows/ci.yml"
MESA_TEST = ROOT / "src/tools/tests/test_mesa_patches_apply.sh"


def _make_exec(path: Path, body: str) -> None:
    path.write_text(body, encoding="utf-8")
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


def _build_fixture_tarball(path: Path, top: str) -> str:
    content = b"line1\nline2\nline3\n"
    with tarfile.open(path, "w:xz") as tf:
        info = tarfile.TarInfo(name=f"{top}/hello.txt")
        info.size = len(content)
        tf.addfile(info, io.BytesIO(content))
    return hashlib.sha256(path.read_bytes()).hexdigest()


class AptInstallActionTest(unittest.TestCase):
    def test_update_and_install_are_restricted_to_ubuntu_sources(self) -> None:
        text = ACTION.read_text(encoding="utf-8")
        self.assertIn('if [ -f "$sources_file" ]; then', text)
        self.assertIn('-o Dir::Etc::sourcelist="$sources_file"', text)
        self.assertIn('-o Dir::Etc::sourceparts="-"', text)
        self.assertIn("-o APT::Get::List-Cleanup=0", text)
        update = re.search(r"sudo apt-get update[^\n]*", text)
        install = re.search(r"sudo apt-get install[^\n]*", text)
        self.assertIsNotNone(update)
        self.assertIsNotNone(install)
        self.assertIn('"${update_scope[@]}"', update.group(0))
        self.assertIn('"${update_scope[@]}"', install.group(0))

    def test_ci_wires_test_and_mesa_cache(self) -> None:
        text = CI.read_text(encoding="utf-8")
        self.assertIn("python3 -I src/tools/tests/test_apt_install_action.py", text)
        self.assertIn("${{ runner.temp }}/mesa-tarball", text)
        self.assertIn("key: mesa-src-${{ hashFiles('deps.pin') }}", text)

    def test_mesa_patch_script_bounds_curl_and_keeps_strict_patch(self) -> None:
        text = MESA_TEST.read_text(encoding="utf-8")
        for flag in ("--connect-timeout", "--speed-limit", "--speed-time", "--max-time", "--retry", "--retry-delay", "--retry-all-errors"):
            self.assertIn(flag, text)
        self.assertIn("patch --batch --fuzz=0", text)

    def test_deps_pin_mesa_mirror_matches_primary_sha(self) -> None:
        pins = {}
        for line in (ROOT / "deps.pin").read_text(encoding="utf-8").splitlines():
            parts = line.split()
            if len(parts) >= 3 and parts[0] in ("mesa-src", "mesa-src-mirror"):
                pins[parts[0]] = (parts[1], parts[2])
        self.assertIn("mesa-src", pins)
        self.assertIn("mesa-src-mirror", pins)
        self.assertTrue(pins["mesa-src-mirror"][0].startswith("https://"))
        self.assertEqual(pins["mesa-src-mirror"][1], pins["mesa-src"][1])

    def test_mesa_tarball_cache_miss_hit_corrupt_and_bad_sha(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            repo = root / "repo"
            (repo / "src/tools/tests").mkdir(parents=True)
            (repo / "patches/mesa-src").mkdir(parents=True)
            bin_dir = root / "bin"
            bin_dir.mkdir()
            cache_dir = root / "cache"
            log_file = root / "curl.log"

            top = "mesa-0.0.1"
            tar_name = f"{top}.tar.xz"
            good_tar = root / tar_name
            sha = _build_fixture_tarball(good_tar, top)

            (repo / "deps.pin").write_text(
                f"mesa-src https://example.invalid/{tar_name} {sha}\n",
                encoding="utf-8",
            )
            (repo / "patches/mesa-src/0001-test.patch").write_text(
                "--- a/hello.txt\n"
                "+++ b/hello.txt\n"
                "@@ -1,3 +1,3 @@\n"
                " line1\n"
                "-line2\n"
                "+line2-patched\n"
                " line3\n",
                encoding="utf-8",
            )
            script = repo / "src/tools/tests/test_mesa_patches_apply.sh"
            shutil.copy2(MESA_TEST, script)

            _make_exec(
                bin_dir / "curl",
                f"""#!/usr/bin/env bash
out=""; url=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    -o) out="$2"; shift 2 ;;
    --connect-timeout|--speed-limit|--speed-time|--max-time|--retry|--retry-delay|--proto) shift 2 ;;
    -*) shift ;;
    *) url="$1"; shift ;;
  esac
done
echo "$url" >> "{log_file}"
if [[ "${{STUB_FAIL_PRIMARY:-0}}" == "1" && "$url" == https://example.invalid/* ]]; then
  exit 28
fi
cp "$STUB_TARBALL_SRC" "$out"
""",
            )

            env = os.environ.copy()
            env["PATH"] = f"{bin_dir}:{env.get('PATH', '')}"
            env["MESA_TARBALL_CACHE_DIR"] = str(cache_dir)
            env["STUB_TARBALL_SRC"] = str(good_tar)

            cached_tar = cache_dir / tar_name

            # Cold miss: downloads once, passes, populates cache, leaves no temp files
            r1 = subprocess.run(["bash", str(script)], env=env, capture_output=True, text=True)
            self.assertEqual(r1.returncode, 0, r1.stdout + r1.stderr)
            self.assertIn("MESA PATCHES PASS", r1.stdout)
            self.assertEqual(len(log_file.read_text(encoding="utf-8").splitlines()), 1)
            self.assertTrue(cached_tar.is_file())
            self.assertEqual(hashlib.sha256(cached_tar.read_bytes()).hexdigest(), sha)
            self.assertEqual(list(cache_dir.glob(".*.tmp.*")), [])

            # Warm hit: zero curl calls
            log_file.unlink()
            r2 = subprocess.run(["bash", str(script)], env=env, capture_output=True, text=True)
            self.assertEqual(r2.returncode, 0, r2.stdout + r2.stderr)
            self.assertIn("MESA PATCHES PASS", r2.stdout)
            self.assertFalse(log_file.exists())

            # Corrupt cache file: re-downloads once, heals cache, leaves no temp files
            cached_tar.write_bytes(b"corrupt data")
            r3 = subprocess.run(["bash", str(script)], env=env, capture_output=True, text=True)
            self.assertEqual(r3.returncode, 0, r3.stdout + r3.stderr)
            self.assertIn("MESA PATCHES PASS", r3.stdout)
            self.assertEqual(len(log_file.read_text(encoding="utf-8").splitlines()), 1)
            self.assertEqual(hashlib.sha256(cached_tar.read_bytes()).hexdigest(), sha)
            self.assertEqual(list(cache_dir.glob(".*.tmp.*")), [])

            # Bad SHA-256 from curl: fails and does not populate cache
            shutil.rmtree(cache_dir)
            bad_tar = root / "bad.tar.xz"
            bad_tar.write_bytes(b"wrong bytes")
            env_bad = env.copy()
            env_bad["STUB_TARBALL_SRC"] = str(bad_tar)
            r4 = subprocess.run(["bash", str(script)], env=env_bad, capture_output=True, text=True)
            self.assertNotEqual(r4.returncode, 0)
            self.assertIn("FAIL SHA-256 mismatch", r4.stdout + r4.stderr)
            self.assertFalse(cached_tar.exists())

            # RUNNER_TEMP default fallback when MESA_TARBALL_CACHE_DIR is unset
            runner_temp = root / "runner-temp"
            runner_cache_tar = runner_temp / "mesa-tarball" / tar_name
            env_rt = env.copy()
            env_rt.pop("MESA_TARBALL_CACHE_DIR", None)
            env_rt["RUNNER_TEMP"] = str(runner_temp)
            if log_file.exists():
                log_file.unlink()
            r5 = subprocess.run(["bash", str(script)], env=env_rt, capture_output=True, text=True)
            self.assertEqual(r5.returncode, 0, r5.stdout + r5.stderr)
            self.assertIn("MESA PATCHES PASS", r5.stdout)
            self.assertEqual(len(log_file.read_text(encoding="utf-8").splitlines()), 1)
            self.assertTrue(runner_cache_tar.is_file())
            self.assertEqual(hashlib.sha256(runner_cache_tar.read_bytes()).hexdigest(), sha)
            self.assertEqual(list((runner_temp / "mesa-tarball").glob(".*.tmp.*")), [])

            log_file.unlink()
            r6 = subprocess.run(["bash", str(script)], env=env_rt, capture_output=True, text=True)
            self.assertEqual(r6.returncode, 0, r6.stdout + r6.stderr)
            self.assertIn("MESA PATCHES PASS", r6.stdout)
            self.assertFalse(log_file.exists())

            # local_tar under third_party/mesa-d3d12-build/ takes precedence over cache and curl
            local_dir = repo / "third_party/mesa-d3d12-build"
            local_dir.mkdir(parents=True)
            shutil.copy2(good_tar, local_dir / tar_name)
            shutil.rmtree(runner_temp)
            r7 = subprocess.run(["bash", str(script)], env=env_rt, capture_output=True, text=True)
            self.assertEqual(r7.returncode, 0, r7.stdout + r7.stderr)
            self.assertIn("MESA PATCHES PASS", r7.stdout)
            self.assertFalse(log_file.exists())
            self.assertFalse(runner_cache_tar.exists())

            # Mirror fallback when primary URL fails and mirror SHA-256 matches primary
            (local_dir / tar_name).unlink()
            (repo / "deps.pin").write_text(
                f"mesa-src https://example.invalid/{tar_name} {sha}\n"
                f"mesa-src-mirror https://mirror.invalid/{tar_name} {sha}\n",
                encoding="utf-8",
            )
            env_mirror = env.copy()
            env_mirror["STUB_FAIL_PRIMARY"] = "1"
            r8 = subprocess.run(["bash", str(script)], env=env_mirror, capture_output=True, text=True)
            self.assertEqual(r8.returncode, 0, r8.stdout + r8.stderr)
            self.assertIn("MESA PATCHES PASS", r8.stdout)
            calls = log_file.read_text(encoding="utf-8").splitlines()
            self.assertEqual(calls, [f"https://example.invalid/{tar_name}", f"https://mirror.invalid/{tar_name}"])
            self.assertEqual(hashlib.sha256(cached_tar.read_bytes()).hexdigest(), sha)

            # Mirror with mismatched SHA-256 is never called when primary fails
            shutil.rmtree(cache_dir)
            log_file.unlink()
            (repo / "deps.pin").write_text(
                f"mesa-src https://example.invalid/{tar_name} {sha}\n"
                f"mesa-src-mirror https://mirror.invalid/{tar_name} {'0' * 64}\n",
                encoding="utf-8",
            )
            r9 = subprocess.run(["bash", str(script)], env=env_mirror, capture_output=True, text=True)
            self.assertNotEqual(r9.returncode, 0)
            calls = log_file.read_text(encoding="utf-8").splitlines()
            self.assertEqual(calls, [f"https://example.invalid/{tar_name}"])
            self.assertFalse(cached_tar.exists())


if __name__ == "__main__":
    unittest.main()
