# SPDX-License-Identifier: AGPL-3.0-or-later
"""Regressions for the SDK build pin and the loadable runtime floor."""

import importlib.util
import json
import struct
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
sdk = builder.sdk


class PackageContractTests(unittest.TestCase):
    def test_build_workspace_defaults_and_explicit_override(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp).resolve()
            repo = base / "repo"
            shared = base / "shared"
            with patch.object(builder, "ROOT", repo):
                with patch("os.environ", {"IMOMOE_WORK_ROOT": str(shared)}):
                    self.assertEqual(builder.checked_workspace(None, "windows-x64"), shared / "sessions/nativebase-windows")
                    explicit = Path(".work/custom")
                    self.assertEqual(builder.checked_workspace(explicit, "windows-x64"), repo / explicit)
                with patch("os.environ", {"IMOMOE_WORK_ROOT": ""}):
                    self.assertEqual(builder.checked_workspace(None, "linux-x64"), repo / ".work/nativebase-linux")

    def test_missing_resume_source_does_not_consume_the_build_workspace(self):
        with tempfile.TemporaryDirectory() as tmp, patch("os.environ", {"IMOMOE_WORK_ROOT": tmp}):
            workspace = Path(tmp) / "build"
            args = ["build-sdk.py", "--generator", sys.executable, "--work-dir", str(workspace),
                    "--resume-source", str(Path(tmp) / "pinned-sdk")]
            if sdk.host_name() == "linux-x64":
                args += ["--container-image", sdk.STEAMRT_BASE_IMAGE]
            with (
                patch.object(sys, "argv", args),
                patch.object(sdk, "capture_version", return_value="plugify-generator vv1.2.15"),
                self.assertRaisesRegex(FileNotFoundError, "Resume source"),
            ):
                builder.main()
            self.assertFalse(workspace.exists())

    def test_cache_uses_the_same_sourcesdk_mount_as_cmake(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            workspace = root / "build with spaces"
            workspace.mkdir()
            cache = workspace / "CMakeCache.txt"
            for source, guest in ((builder.ROOT / ".work/sdk", "/workspace/.work/sdk"),
                                  (workspace / "source", "/build-workspace/source"),
                                  (root / "cache/sdk", "/sdk-source")):
                with self.subTest(source=source):
                    mounts = builder.build_mounts(workspace, source)
                    image = (sdk.STEAMRT_BUILD_IMAGE, mounts)
                    self.assertEqual(sdk.container_argument(f"-DSDK={source}", mounts), f"-DSDK={guest}")
                    cache.write_text(f"sourcesdk_SOURCE_DIR:STATIC={guest}/external/sourcesdk\n"
                                     "CMAKE_CXX_COMPILER_ID:STRING=GNU\n"
                                     f"CMAKE_CXX_COMPILER_VERSION:STRING={sdk.GCC_VERSION}\n", encoding="utf-8")
                    sdk.read_cmake_cache(workspace, source, image)
                    with self.assertRaisesRegex(RuntimeError, "SourceSDK"):
                        sdk.read_cmake_cache(workspace, source / "other", image)

    def test_binary_header_must_match_the_selected_platform(self):
        host = sdk.host_name()
        other = "linux-x64" if host == "windows-x64" else "windows-x64"
        binary = Path(sys.executable)
        builder.validate_binary(binary, host)
        with self.assertRaisesRegex(ValueError, other):
            builder.validate_binary(binary, other)

    def test_paired_sdk_may_be_newer_than_runtime_floor(self):
        manifest = {"name": "imomoe_native_base", "version": "0.5.0", "entry": "bin/imomoe-native-base",
                    "dependencies": [{"name": "s2sdk", "constraints": ">=3.5.2"},
                                     {"name": "polyhook", "constraints": ">=2.5.7"}]}
        for version in ("3.5.2", "3.10.0"):
            builder.validate_native_manifest(manifest, "0.5.0", version)
        with self.assertRaisesRegex(ValueError, "below"):
            builder.validate_native_manifest(manifest, "0.5.0", "3.5.1")

    def test_switching_to_upstream_preserves_both_source_pins(self):
        lock = {**sdk.read_spec(), "repository": "https://github.com/untrustedmodders/plugify-plugin-s2sdk.git"}
        self.assertEqual(sdk.validate_manifest(lock), lock)
        with self.assertRaisesRegex(ValueError, "repository"):
            sdk.validate_manifest({**lock, "repository": "https://example.org/other.git"})
        with self.assertRaisesRegex(ValueError, "commits"):
            sdk.validate_manifest({**lock, "sourcesdk_commit": "main"})

    def test_packager_rejects_a_staged_build_from_a_different_repository(self):
        lock = sdk.read_spec()
        record = {"repository": "https://example.org/other.git", "sdk_version": lock["version"],
                  "commit": lock["commit"], "sourcesdk_commit": lock["sourcesdk_commit"]}
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            (base / "sdk-build.json").write_text(json.dumps(record), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "pinned SDK source"):
                builder.package(base, base / "out", base / "LICENSE")

    def test_build_runs_only_the_selected_sources_test_targets(self):
        for repository, tests in ((sdk.SDK_FORK, ("convar_lifecycle_tests", "convar_manager_tests")),
                                  (sdk.SDK_UPSTREAM, ())):
            with (
                self.subTest(repository=repository),
                patch.object(sdk, "cmake_platform_arguments", return_value=([], [])),
                patch.object(sdk, "checked_build") as cmake,
                patch.object(sdk, "build_targets") as build,
                patch.object(sdk, "run_ctest") as ctest,
            ):
                self.assertEqual(sdk.configure("source", "out", repository), tests)
                build.assert_called_once_with("out", ("plugify-plugin-s2sdk", *tests), None)
                self.assertEqual("-DSOURCESDK_ENABLE_TESTS=ON" in cmake.call_args.args[0], bool(tests))
                if tests:
                    selection = ("-R", "^(" + "|".join(tests) + ")$")
                    ctest.assert_called_once_with("out", selection, tests, "SDK", None)
                else:
                    ctest.assert_not_called()

    def test_pe64_tier0_import_validator_rejects_ordinal_and_accepts_named(self):
        def make_pe(thunk_value):
            pe = bytearray(0x400)
            pe[0:2] = b"MZ"
            struct.pack_into("<I", pe, 0x3C, 0x80)
            pe[0x80:0x84] = b"PE\0\0"
            struct.pack_into("<H", pe, 0x86, 1)  # 1 section
            struct.pack_into("<H", pe, 0x94, 0xF0)  # optional header size
            struct.pack_into("<H", pe, 0x98, 0x20B)  # PE32+
            struct.pack_into("<II", pe, 0x98 + 120, 0x1000, 0x40)  # import dir RVA
            sec = 0x98 + 0xF0
            struct.pack_into("<IIII", pe, sec + 8, 0x200, 0x1000, 0x200, 0x200)
            struct.pack_into("<I", pe, sec + 36, 0x40000040)
            # Import descriptor at file 0x200 (RVA 0x1000), name at 0x1040, thunk at 0x1050
            struct.pack_into("<IIIII", pe, 0x200, 0x1050, 0, 0, 0x1040, 0x1050)
            pe[0x240:0x24A] = b"tier0.dll\0"
            struct.pack_into("<Q", pe, 0x250, thunk_value)
            pe[0x262:0x26D] = b"g_pMemAlloc"
            return bytes(pe)

        with tempfile.TemporaryDirectory() as tmp:
            ordinal_dll = Path(tmp) / "ordinal.dll"
            named_dll = Path(tmp) / "named.dll"
            ordinal_dll.write_bytes(make_pe((1 << 63) | 42))
            named_dll.write_bytes(make_pe(0x1060))
            self.assertEqual(sdk.find_windows_pe_ordinal_imports(ordinal_dll), [42])
            self.assertEqual(sdk.find_windows_pe_ordinal_imports(named_dll), [])
            sdk.assert_no_ordinal_tier0_imports(named_dll)
            with self.assertRaisesRegex(ValueError, "by ordinal"):
                sdk.assert_no_ordinal_tier0_imports(ordinal_dll)
