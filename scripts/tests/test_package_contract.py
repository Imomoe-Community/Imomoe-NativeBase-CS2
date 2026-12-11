# SPDX-License-Identifier: AGPL-3.0-or-later
"""Regressions for the SDK build pin and the loadable runtime floor."""

import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch


SCRIPTS = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("nativebase_builder", SCRIPTS / "build-sdk.py")
builder = importlib.util.module_from_spec(spec)
with patch.object(sys, "path", [str(SCRIPTS), *sys.path]):
    spec.loader.exec_module(builder)


class PackageContractTests(unittest.TestCase):
    def test_build_workspace_defaults_and_explicit_override(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp).resolve()
            repo = base / "repo"
            shared = base / "shared"
            with patch.object(builder, "ROOT", repo):
                with patch.dict("os.environ", {"IMOMOE_WORK_ROOT": str(shared)}):
                    self.assertEqual(builder.checked_workspace(None, "windows-x64"), shared / "sessions/nativebase-windows")
                    explicit = Path(".work/custom")
                    self.assertEqual(builder.checked_workspace(explicit, "windows-x64"), repo / explicit)
                with patch.dict("os.environ", {"IMOMOE_WORK_ROOT": ""}):
                    self.assertEqual(builder.checked_workspace(None, "linux-x64"), repo / ".work/nativebase-linux")

    def test_paired_sdk_may_be_newer_than_runtime_floor(self):
        manifest = {"name": "imomoe_native_base", "version": "0.5.0", "entry": "bin/imomoe-native-base",
                    "dependencies": [{"name": "s2sdk", "constraints": ">=3.5.2"},
                                     {"name": "polyhook", "constraints": ">=2.5.7"}]}
        for sdk in ("3.5.2", "3.10.0"):
            builder.validate_native_manifest(manifest, "0.5.0", sdk)
        with self.assertRaisesRegex(ValueError, "below"):
            builder.validate_native_manifest(manifest, "0.5.0", "3.5.1")

    def test_switching_to_upstream_preserves_both_source_pins(self):
        lock = {**builder.read_spec(), "repository": "https://github.com/untrustedmodders/plugify-plugin-s2sdk.git"}
        self.assertEqual(builder.validate_manifest(lock), lock)
        with self.assertRaisesRegex(ValueError, "repository"):
            builder.validate_manifest({**lock, "repository": "https://example.org/other.git"})
        with self.assertRaisesRegex(ValueError, "commits"):
            builder.validate_manifest({**lock, "sourcesdk_commit": "main"})

    def test_packager_rejects_a_staged_build_from_a_different_repository(self):
        lock = builder.read_spec()
        record = {"repository": "https://example.org/other.git", "sdk_version": lock["version"],
                  "commit": lock["commit"], "sourcesdk_commit": lock["sourcesdk_commit"]}
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            (base / "sdk-build.json").write_text(json.dumps(record), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "pinned SDK source"):
                builder.package(base, base / "out", base / "LICENSE")

    def test_build_runs_only_the_selected_sources_test_targets(self):
        for repository, tests in ((builder.SDK_FORK, builder.FORK_TESTS), (builder.SDK_UPSTREAM, ())):
            with (
                self.subTest(repository=repository),
                patch.object(builder, "cmake_platform_arguments", return_value=([], [])),
                patch.object(builder, "checked_build") as cmake,
                patch.object(builder, "build_targets") as build,
                patch.object(builder, "run_ctest") as ctest,
            ):
                self.assertEqual(builder.configure("source", "out", repository), tests)
                build.assert_called_once_with("out", ("plugify-plugin-s2sdk", *tests), None)
                self.assertEqual("-DSOURCESDK_ENABLE_TESTS=ON" in cmake.call_args.args[0], bool(tests))
                if tests:
                    self.assertEqual(ctest.call_args.args[2], tests)
                else:
                    ctest.assert_not_called()
