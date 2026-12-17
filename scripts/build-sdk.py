#!/usr/bin/env python3
# Copyright (C) 2026 Mai Ooizumi
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build the manifest-pinned S2SDK and stage its matching delivery inputs."""

import argparse
import json
import os
from pathlib import Path
import re
import shutil

import sdk_build as sdk
from package import package, validate_binary, validate_native_manifest


ROOT = Path(__file__).resolve().parents[1]
NATIVE_VERSION = json.loads((ROOT / "imomoe_native_base.pplugin").read_bytes())["version"]


def build_mounts(workspace, source):
    mounts = [(ROOT, "/workspace")]
    if not workspace.is_relative_to(ROOT):
        mounts.append((workspace, "/build-workspace"))
    if not any(source.is_relative_to(host) for host, _ in mounts):
        mounts.append((source, "/sdk-source"))
    return mounts


def checked_workspace(value, target):
    local_root = (ROOT / ".work").resolve()
    shared_root = os.environ.get("IMOMOE_WORK_ROOT")
    work_root = Path(shared_root).resolve() if shared_root else local_root
    if value is None:
        platform = "windows" if target == "windows-x64" else "linux"
        parent = work_root / "sessions" if shared_root else local_root
        value = parent / f"nativebase-{platform}"
    workspace = (ROOT / value).resolve()
    allowed_roots = (local_root, work_root)
    if not any(workspace != parent and workspace.is_relative_to(parent) for parent in allowed_roots):
        raise ValueError(f"Build workspace must be a new directory under {allowed_roots[0]} or {work_root}")
    if workspace.exists():
        raise FileExistsError(f"Build workspace already exists; choose a new named path: {workspace}")
    return workspace


def checked_resume_source(value):
    source = (ROOT / value).resolve()
    if not source.is_dir():
        raise FileNotFoundError(f"Resume source does not exist: {source}")
    return source


def generate_sdk_cpp_imports(generator, output):
    sdk.checked([generator, "-manifest", ROOT / "bindings/s2sdk.pplugin", "-output", output,
                 "-lang", "cpp", "-overwrite"])
    include = output / "external/plugify/include"
    if not (include / "s2sdk/s2sdk.hpp").is_file():
        raise FileNotFoundError(f"C++ S2SDK imports missing from {include}")
    return include


def cmake_definition(name, path):
    return f"-D{name}={Path(path)}"


def configure_native(source, generated_sdk_include, build, image=None, *, protobuf_library, tier0_library=None):
    generator, common = sdk.cmake_platform_arguments()
    options = [
        "-DFUNROUNDS_NATIVE_BUILD_TESTS=ON",
        "-DFUNROUNDS_NATIVE_LIFECYCLE_PROBE=OFF",
        cmake_definition("FUNROUNDS_PLUGIFY_INCLUDE_DIR", source / "external/plugify/include"),
        cmake_definition("FUNROUNDS_S2SDK_SOURCE_DIR", source),
        cmake_definition("FUNROUNDS_S2SDK_GENERATED_INCLUDE_DIR", generated_sdk_include),
        cmake_definition("FUNROUNDS_PROTOBUF_LIBRARY", protobuf_library),
    ]
    if tier0_library is not None:
        options.append(cmake_definition("FUNROUNDS_TIER0_IMPORT_LIBRARY", tier0_library))
    native_source = ROOT
    sdk.checked_build(["cmake", "-S", native_source, "-B", build, *generator, *common, *options], image=image)
    selection = ("-L", "^nativebase$")
    listing = sdk.checked_build(["ctest", "--test-dir", build, "-C", "Release", *selection, "--show-only=json-v1"],
                                image=image, capture=True)
    tests = [test["name"] for test in json.loads(listing.stdout)["tests"]]
    if not tests:
        raise RuntimeError("NativeBase CMake project registered no boundary tests")
    sdk.build_targets(build, ("imomoe-native-base", *tests), image)
    sdk.run_ctest(build, selection, tests, "native boundary", image)
    return tests


def stage_native(build, output, target):
    if target == "windows-x64":
        binary_name = "imomoe-native-base.dll"
        binary = sdk.find_output(build, "bin/Release/imomoe-native-base.dll", "Release/bin/imomoe-native-base.dll",
                                 "Release/imomoe-native-base.dll", "bin/imomoe-native-base.dll")
    else:
        binary_name = "libimomoe-native-base.so"
        binary = sdk.find_output(build, "bin/libimomoe-native-base.so")
    validate_binary(binary, target)
    native_package = output / "imomoe_native_base"
    (native_package / "bin").mkdir(parents=True)
    (native_package / "gamedata").mkdir()
    shutil.copy2(binary, native_package / "bin" / binary_name)
    shutil.copy2(sdk.find_output(build, "imomoe_native_base.pplugin"), native_package / "imomoe_native_base.pplugin")
    shutil.copy2(ROOT / "LICENSE", native_package / "LICENSE")
    shutil.copy2(sdk.find_output(build, "gamedata/imomoe-native-base.jsonc"),
                 native_package / "gamedata/imomoe-native-base.jsonc")
    return native_package, binary_name


def native_source_identity():
    if not (ROOT / ".git").exists():
        return {"source_commit": None, "source_state": "source_archive"}
    commit = sdk.checked(sdk.git_command("-C", ROOT, "rev-parse", "HEAD"), capture=True).stdout.strip()
    changes = sdk.checked(
        sdk.git_command("-C", ROOT, "status", "--porcelain"), capture=True
    ).stdout.strip()
    return {"source_commit": commit, "source_state": "working_tree_modified" if changes else "git_checkout"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--generator", required=True, type=Path, help="plugify-gen v1.2.15 executable")
    parser.add_argument(
        "--work-dir", type=Path,
        help="new workspace; defaults to IMOMOE_WORK_ROOT/sessions/nativebase-{windows,linux} "
             "or .work/nativebase-{windows,linux}",
    )
    parser.add_argument("--dist", type=Path, help="output folder for the two platform install ZIPs")
    parser.add_argument("--container-image", help="exact pinned Valve Steam Runtime Sniper SDK base image for Linux builds")
    parser.add_argument("--resume-source", type=Path, help="reuse a clean pinned SDK checkout")
    args = parser.parse_args()

    target = sdk.build_platform(parser, args.container_image)
    generator = args.generator.resolve()
    if not generator.is_file():
        parser.error(f"Missing plugify-gen executable: {generator}")
    generator_version = sdk.capture_version([generator, "-version"])
    if not re.fullmatch(r"plugify-generator vv?1\.2\.15", generator_version):
        parser.error(f"Expected plugify-gen v1.2.15, got {generator_version}")
    workspace = checked_workspace(args.work_dir, target)
    spec = sdk.read_spec()
    provider = json.loads((ROOT / "bindings/s2sdk.pplugin").read_text(encoding="utf-8"))
    if provider["version"] != spec["version"]:
        raise ValueError(f"Provider version {provider['version']} differs from SDK manifest {spec['version']}")

    resume_source = checked_resume_source(args.resume_source) if args.resume_source else None
    if resume_source:
        submodules = sdk.verify_source(spec, resume_source)

    workspace.mkdir(parents=True)
    source = resume_source or workspace / "source"
    if not resume_source:
        submodules = sdk.clone_source(spec, source)
    build = workspace / "build"
    output = workspace / "output"
    output.mkdir()
    native_build = workspace / "native-build"
    generated_sdk = workspace / "generated-s2sdk"
    build_environment = sdk.prepare_steamrt_build_image(args.container_image) if target == "linux-x64" else None

    image = (sdk.STEAMRT_BUILD_IMAGE, build_mounts(workspace, source)) if build_environment else None
    generated_sdk_include = generate_sdk_cpp_imports(generator, generated_sdk)
    sdk_tests = sdk.configure(source, build, spec["repository"], image=image)
    cmake_cache = sdk.read_cmake_cache(build, source, image)

    protobuf_dir = build / "external/sourcesdk/thirdparty/protobuf"
    library = protobuf_dir / ("libprotobuf.a" if target == "linux-x64" else "Release/libprotobuf.lib")
    tier0_library = build / "tier0-named/tier0-named.lib" if target == "windows-x64" else None
    native_tests = configure_native(source, generated_sdk_include, native_build, image=image,
                                    protobuf_library=library, tier0_library=tier0_library)

    binary_path = sdk.find_binary(build, target)
    sdk_name = binary_path.name
    validate_binary(binary_path, target)

    shutil.copy2(binary_path, output / sdk_name)
    sdk.stage_sdk_configs(build, output)
    shutil.copy2(sdk.find_output(build, "plugify-plugin-s2sdk.pplugin", "Release/plugify-plugin-s2sdk.pplugin"),
                 output / "plugify-plugin-s2sdk.pplugin")
    native_package, native_binary_name = stage_native(native_build, output, target)
    native_manifest = json.loads((native_package / "imomoe_native_base.pplugin").read_text(encoding="utf-8"))
    package_version = NATIVE_VERSION
    validate_native_manifest(native_manifest, package_version, spec["version"])
    cmake_generator = cmake_cache.get("CMAKE_GENERATOR", "unknown")
    environment = args.container_image or os.environ.get("FUNROUNDS_SDK_BUILD_ENVIRONMENT", f"native-{target}")
    build_record = {
        "platform": target,
        "sdk_version": spec["version"],
        "repository": spec["repository"],
        "commit": spec["commit"],
        "sourcesdk_commit": spec["sourcesdk_commit"],
        "recursive_submodules": submodules.splitlines(),
        "provider": "plugify-plugin-s2sdk.pplugin",
        "cpp_imports": "bindings/s2sdk.pplugin",
        "provider_version": provider["version"],
        "package_version": package_version,
        "native": {
            **native_source_identity(),
            "manifest": "imomoe_native_base/imomoe_native_base.pplugin",
            "version": native_manifest["version"],
            "entry": native_manifest["entry"],
            "dependencies": {item["name"]: item["constraints"] for item in native_manifest["dependencies"]},
            "lifecycle_probe": False,
            "boundary_tests": native_tests,
            "artifacts": [
                f"imomoe_native_base/bin/{native_binary_name}",
                "imomoe_native_base/imomoe_native_base.pplugin",
                "imomoe_native_base/LICENSE",
                "imomoe_native_base/gamedata/imomoe-native-base.jsonc",
            ],
        },
        "generator": generator_version,
        "build_environment": build_environment or environment,
        "source_reused": resume_source is not None,
        "cmake": sdk.checked_build(
            ["cmake", "--version"], image=image,
            capture=True,
        ).stdout.splitlines()[0],
        "cmake_generator": cmake_generator,
        "git": sdk.capture_version(sdk.git_command("--version")),
        "compiler": cmake_cache.get("CMAKE_CXX_COMPILER_ID", cmake_cache.get("CMAKE_CXX_COMPILER", "selected by " + cmake_generator)),
        "compiler_version": cmake_cache.get("CMAKE_CXX_COMPILER_VERSION"),
        "sdk_tests": list(sdk_tests),
        "artifacts": [
            sdk_name,
            "s2sdk.gamedata.jsonc",
            "s2sdk.settings.jsonc",
            "s2sdk.translations.jsonc",
            "plugify-plugin-s2sdk.pplugin",
            *[path.relative_to(output).as_posix() for path in sorted(native_package.rglob("*")) if path.is_file()],
        ],
    }
    (output / "sdk-build.json").write_text(json.dumps(build_record, indent=2) + "\n", encoding="utf-8")
    if args.dist:
        package(output, args.dist, source / "LICENSE")
    print(f"SDK delivery inputs: {output}")
    for path in sorted(output.iterdir()):
        print(f"  {path.name} ({path.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
