#!/usr/bin/env python3
"""Tests of tools/hako.py (no build, no network)."""
from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True
SPEC = importlib.util.spec_from_file_location("athrill_riscv_hako", Path(__file__).with_name("hako.py"))
assert SPEC is not None and SPEC.loader is not None
hako = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = hako
SPEC.loader.exec_module(hako)


class HakoTest(unittest.TestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve() / "athrill-target-riscv"
        self.root.mkdir()

    def context(self, platform_name: str, text: str = "version: 1\n") -> "hako.BuildContext":
        manifest = self.root / "hakoniwa-build.yaml"
        manifest.write_text(text, encoding="utf-8")
        with mock.patch.object(hako, "_host_platform", return_value=(platform_name, "x64")):
            return hako.create_context(manifest, self.root)

    def test_manifest_of_the_repository_is_the_default(self) -> None:
        manifest = Path(__file__).resolve().parents[1] / "hakoniwa-build.yaml"
        self.assertEqual(hako.resolve_config(hako.load_simple_yaml(manifest)), hako.DEFAULT_CONFIG)

    def test_unknown_key_is_an_error(self) -> None:
        with self.assertRaises(hako.ConfigError):
            self.context("linux", "version: 1\nfeatures:\n  jti: true\n")

    def test_windows_builds_with_zig_and_other_hosts_with_their_compiler(self) -> None:
        toolchain = self.root.parent / "athrill-device" / "cmake" / "zig-windows.cmake"
        self.assertIn(f"-DCMAKE_TOOLCHAIN_FILE={toolchain}", hako.configure_command(self.context("windows")))
        for name in ("macos", "linux"):
            command = hako.configure_command(self.context(name))
            self.assertNotIn("CMAKE_TOOLCHAIN_FILE", "\n".join(command))
            self.assertIn(f"-DATHRILL_DEVICE_YAML_SOURCE_DIR={self.root.parent / 'libyaml'}", command)
            self.assertIn("-DATHRILL_ENABLE_JIT=ON", command)
        self.assertIn("-DATHRILL_ENABLE_JIT=OFF", hako.configure_command(self.context("windows")))

    def test_the_two_chips_do_not_share_a_name(self) -> None:
        esp32c3 = self.context("linux")
        rv64 = self.context("linux", "version: 1\nbuild:\n  chip: rv64\n")
        self.assertIn("-DRISCV_ESP32C3=ON", hako.configure_command(esp32c3))
        self.assertNotIn("-DRISCV_ESP32C3=ON", hako.configure_command(rv64))
        for key in ("component", "installed_name"):
            self.assertNotEqual(esp32c3.chip[key], rv64.chip[key])
        with self.assertRaises(hako.ConfigError):
            self.context("linux", "version: 1\nbuild:\n  chip: esp32\n")

    def test_smoke_asks_for_the_output_the_clock_limit_and_the_jit(self) -> None:
        expected = hako.CHIPS["esp32c3"]["expected"]
        output = "\n".join(expected) + f"\nEXIT for timeout({hako.SMOKE_CLOCKS}).\nINFO: JIT blocks run=31\n"
        self.assertIsNone(hako.smoke_problem(output, expected, 1, True))
        self.assertIsNotNone(hako.smoke_problem(output, expected, 0, True))
        self.assertIsNotNone(hako.smoke_problem(output.replace("squared: 55", "squared: 54"), expected, 1, True))
        self.assertIsNotNone(hako.smoke_problem(output.replace("EXIT", ""), expected, 1, True))
        self.assertIsNotNone(hako.smoke_problem(output.replace("run=31", "run=0"), expected, 1, True))
        self.assertIsNone(hako.smoke_problem(output.replace("run=31", "run=0"), expected, 1, False))

    def test_receipt_names_the_sources_and_the_toolchain(self) -> None:
        text = hako.write_receipt(self.context("windows"), self.root / "prefix").read_text(encoding="utf-8")
        for line in ("  id: athrill-target-riscv", "  toolchain: zig", "  target_esp32c3: true", "  jit: false",
                     "  libyaml_commit: ", '  - path: "bin/athrill3-esp32c3.exe"'):
            self.assertIn(line, text)


if __name__ == "__main__":
    unittest.main()
