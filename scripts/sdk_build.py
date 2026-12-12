# Copyright (C) 2026 Mai Ooizumi
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build the pinned S2SDK from source."""

import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[1]
MANIFEST = ROOT / "runtime/s2sdk.json"
SDK_UPSTREAM = "https://github.com/untrustedmodders/plugify-plugin-s2sdk.git"
SDK_FORK = "https://github.com/Mai-Ooizumi/plugify-plugin-s2sdk.git"
FORK_TESTS = ("convar_lifecycle_tests", "convar_manager_tests")
STEAMRT_BASE_IMAGE = (
    "registry.gitlab.steamos.cloud/steamrt/sniper/sdk@"
    "sha256:bb30053d3cd19d35c76ae69b2790dbaa1430448006f8240cb6d7e723f2d1940e"
)
STEAMRT_BUILD_IMAGE = "funrounds-steamrt-gcc14:sniper-20261026-gcc14.2.0"
STEAMRT_DOCKERFILE = ROOT / "scripts/docker/steamrt-gcc14.Dockerfile"
GCC_PACKAGE = "gcc-14-monolithic"
GCC_PACKAGE_VERSION = "1:14.2.0-19~steamrt3.1+bsrt3.1"
GCC_VERSION = "14.2.0"
SOURCESDK_PATH = "external/sourcesdk"


def validate_manifest(manifest):
    expected_fields = {"version", "repository", "commit", "sourcesdk_commit"}
    if set(manifest) != expected_fields:
        raise ValueError(f"SDK manifest must contain exactly: {', '.join(sorted(expected_fields))}")
    version = manifest.get("version")
    commit = manifest.get("commit", "")
    sourcesdk_commit = manifest.get("sourcesdk_commit", "")
    repository = manifest.get("repository", "")
    if not version or not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version):
        raise ValueError("SDK manifest must pin a stable version")
    if not re.fullmatch(r"[0-9a-f]{40}", commit) or not re.fullmatch(r"[0-9a-f]{40}", sourcesdk_commit):
        raise ValueError("SDK manifest must pin the source and SourceSDK commits")
    if repository not in (SDK_UPSTREAM, SDK_FORK):
        raise ValueError("SDK manifest must use the official S2SDK repository or the maintained Imomoe fork")
    return {
        "version": version,
        "repository": repository,
        "commit": commit,
        "sourcesdk_commit": sourcesdk_commit,
    }


def read_spec(path=MANIFEST):
    if not path.is_file():
        raise FileNotFoundError(f"S2SDK source manifest is missing: {path}")
    return validate_manifest(json.loads(path.read_text(encoding="utf-8")))


def checked(command, cwd=None, capture=False):
    print("+ " + subprocess.list2cmdline([str(item) for item in command]))
    try:
        return subprocess.run(
            [str(item) for item in command],
            cwd=cwd,
            check=True,
            text=True,
            stdout=subprocess.PIPE if capture else None,
            stderr=subprocess.STDOUT if capture else None,
        )
    except subprocess.CalledProcessError as error:
        if capture and error.stdout:
            print(error.stdout, file=sys.stderr, end="" if error.stdout.endswith("\n") else "\n")
        raise


def git_command(*arguments):
    command = ["git", "-c", "core.fsmonitor=false"]
    if sys.platform == "win32":
        # SourceSDK's recursive Protobuf paths can exceed MAX_PATH in worktrees.
        command += ["-c", "core.longpaths=true"]
    return [*command, *arguments]


def capture_version(command):
    return checked(command, capture=True).stdout.splitlines()[0]


def host_name():
    if sys.platform == "win32":
        return "windows-x64"
    if sys.platform.startswith("linux"):
        return "linux-x64"
    raise RuntimeError("Only Windows and Linux x64 builds are supported")


def build_platform(parser, container_image):
    target = host_name()
    if target == "linux-x64" and container_image != STEAMRT_BASE_IMAGE:
        parser.error(f"Linux builds require --container-image {STEAMRT_BASE_IMAGE}")
    if target == "windows-x64" and container_image:
        parser.error("--container-image is only valid for Linux builds")
    return target


def prepare_steamrt_build_image(base_image):
    checked([
        "docker", "build", "--file", STEAMRT_DOCKERFILE,
        "--build-arg", f"STEAMRT_SDK_IMAGE={base_image}",
        "--tag", STEAMRT_BUILD_IMAGE, STEAMRT_DOCKERFILE.parent,
    ])
    image_id = checked(
        ["docker", "image", "inspect", "--format={{.Id}}", STEAMRT_BUILD_IMAGE],
        capture=True,
    ).stdout.strip()
    if not re.fullmatch(r"sha256:[0-9a-f]{64}", image_id):
        raise RuntimeError(f"Docker returned an invalid Steam Runtime image ID: {image_id}")

    def run_in_image(*command):
        return checked(
            ["docker", "run", "--rm", "--network", "none", STEAMRT_BUILD_IMAGE, *command],
            capture=True,
        ).stdout.strip()

    package_version = run_in_image("dpkg-query", "-W", "-f=${Version}", GCC_PACKAGE)
    c_compiler_version = run_in_image("gcc-14", "-dumpfullversion")
    compiler_version = run_in_image("g++-14", "-dumpfullversion")
    default_compiler = run_in_image(
        "bash", "-lc",
        "test \"$(gcc -dumpfullversion)\" = \"$1\" "
        "&& test \"$(g++ -dumpfullversion)\" = \"$1\" && printf '%s' \"$1\"",
        "bash", GCC_VERSION,
    )
    if (package_version != GCC_PACKAGE_VERSION or c_compiler_version != GCC_VERSION
            or compiler_version != GCC_VERSION or default_compiler != GCC_VERSION):
        raise RuntimeError(
            "Prepared Steam Runtime compiler does not match the pinned GCC environment: "
            f"package={package_version}, gcc-14={c_compiler_version}, "
            f"g++-14={compiler_version}, default={default_compiler}"
        )
    return {
        "base_image": base_image,
        "prepared_image": STEAMRT_BUILD_IMAGE,
        "image_id": image_id,
        "compiler_package": f"{GCC_PACKAGE}={package_version}",
        "c_compiler_version": c_compiler_version,
        "compiler_version": compiler_version,
    }


def container_argument(item, mounts):
    value = str(item)
    definition = ""
    if value.startswith("-D") and "=" in value:
        definition, value = value.split("=", 1)
        definition += "="
    path = Path(value)
    if path.is_absolute():
        path = path.resolve()
        for host, container in mounts:
            if path.is_relative_to(host):
                return definition + (Path(container) / path.relative_to(host)).as_posix()
    return str(item)


def checked_build(command, image=None, capture=False):
    if not image:
        return checked(command, capture=capture)
    image_name, mounts = image
    docker = [
        "docker", "run", "--rm", "--network", "none",
        "--user", f"{os.getuid()}:{os.getgid()}",
        "--env", "HOME=/tmp",
    ]
    for host, container in mounts:
        docker += ["--volume", f"{host}:{container}"]
    return checked([
        *docker, "--workdir", "/workspace", image_name,
        *(container_argument(item, mounts) for item in command),
    ], capture=capture)


def submodule_url(source, path):
    paths = checked(
        git_command("-C", source, "config", "--file", ".gitmodules", "--get-regexp", r"^submodule\..*\.path$"),
        capture=True,
    ).stdout.splitlines()
    for line in paths:
        key, _, configured_path = line.partition(" ")
        if configured_path == path:
            name = key.removeprefix("submodule.").removesuffix(".path")
            return checked(
                git_command("-C", source, "config", "--file", ".gitmodules", "--get", f"submodule.{name}.url"),
                capture=True,
            ).stdout.strip()
    raise RuntimeError(f"SDK source does not configure a submodule at {path}")


def verify_sourcesdk_origin(source):
    expected = submodule_url(source, SOURCESDK_PATH)
    actual = checked(
        git_command("-C", source / SOURCESDK_PATH, "remote", "get-url", "origin"), capture=True
    ).stdout.strip()
    if actual != expected:
        raise RuntimeError(f"Unexpected SourceSDK source origin: {actual}; expected {expected}")


def validate_submodule_status(output, sourcesdk_commit):
    sourcesdk_status = None
    for line in output.splitlines():
        state = line[:1]
        fields = line[1:].split()
        if len(fields) < 2:
            raise RuntimeError(f"Unrecognized recursive submodule status: {line}")
        commit, path = fields[:2]
        if state != " ":
            raise RuntimeError("Recursive SDK submodules are not at their pinned gitlink commits")
        if path == SOURCESDK_PATH:
            sourcesdk_status = commit
    if sourcesdk_status != sourcesdk_commit:
        raise RuntimeError(
            f"Recursive SDK SourceSDK submodule does not match its manifest pin: "
            f"{sourcesdk_status}; expected {sourcesdk_commit}"
        )


def read_cmake_cache(build, source, image=None):
    values = {}
    for line in (build / "CMakeCache.txt").read_text(encoding="utf-8").splitlines():
        if line.startswith(("#", "//")):
            continue
        key, separator, value = line.partition("=")
        if separator:
            name, _, _ = key.partition(":")
            values[name] = value
    # ServerFixes pairs against this same SourceSDK path inside SteamRT.
    expected = source / SOURCESDK_PATH
    if image:
        expected = Path(container_argument(expected, image[1]))
    cached = values.get("sourcesdk_SOURCE_DIR")
    if not cached or Path(cached) != expected:
        raise RuntimeError(f"CMake cache identifies SourceSDK at {cached}; expected {expected}")
    compiler_files = list((build / "CMakeFiles").glob("*/CMakeCXXCompiler.cmake"))
    if compiler_files:
        compiler_config = compiler_files[0].read_text(encoding="utf-8")
        for name in ("ID", "VERSION"):
            match = re.search(rf'^set\(CMAKE_CXX_COMPILER_{name} "([^"]*)"\)', compiler_config, re.MULTILINE)
            if match:
                values[f"CMAKE_CXX_COMPILER_{name}"] = match.group(1)
    if image and (values.get("CMAKE_CXX_COMPILER_ID") != "GNU"
                  or values.get("CMAKE_CXX_COMPILER_VERSION") != GCC_VERSION):
        raise RuntimeError(
            "Linux SDK must use the pinned Steam Runtime GCC compiler: "
            f"{values.get('CMAKE_CXX_COMPILER_ID')} {values.get('CMAKE_CXX_COMPILER_VERSION')}"
        )
    return values


def visual_studio_generator(installation_version, capabilities):
    major = installation_version.split(".", 1)[0]
    matches = [
        item["name"]
        for item in capabilities.get("generators", [])
        if item.get("name", "").startswith(f"Visual Studio {major} ")
    ]
    if len(matches) != 1:
        raise RuntimeError(f"CMake has no unique Visual Studio {major} generator: {matches}")
    return matches[0]


def windows_cmake_generator():
    configured = os.environ.get("CMAKE_GENERATOR")
    if configured:
        return configured
    installer = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"))
    vswhere = installer / "Microsoft Visual Studio/Installer/vswhere.exe"
    if not vswhere.is_file():
        raise RuntimeError(f"Cannot locate Visual Studio using vswhere: {vswhere}")
    version = checked([vswhere, "-latest", "-property", "installationVersion"], capture=True).stdout.strip()
    capabilities = json.loads(checked(["cmake", "-E", "capabilities"], capture=True).stdout)
    return visual_studio_generator(version, capabilities)


def verify_source(spec, source):
    origin = checked(git_command("-C", source, "remote", "get-url", "origin"), capture=True).stdout.strip()
    if origin != spec["repository"]:
        raise RuntimeError(f"Unexpected SDK source origin: {origin}")
    head = checked(git_command("-C", source, "rev-parse", "HEAD"), capture=True).stdout.strip()
    if head != spec["commit"]:
        raise RuntimeError(f"Unexpected SDK source commit: {head}; expected {spec['commit']}")
    if (source / "version.txt").read_text(encoding="utf-8").strip() != spec["version"]:
        raise ValueError(f"SDK source version does not match the selected {spec['version']}")
    verify_sourcesdk_origin(source)
    submodules = checked(
        git_command("-C", source, "submodule", "status", "--recursive"), capture=True
    ).stdout
    validate_submodule_status(submodules, spec["sourcesdk_commit"])
    paths = [line[1:].split()[1] for line in submodules.splitlines()]
    for path in sorted(paths, key=lambda item: item.count("/"), reverse=True):
        status = checked(
            git_command(
                "-C", source / path, "status", "--porcelain", "--untracked-files=all", "--ignore-submodules=none"
            ),
            capture=True,
        ).stdout
        if status:
            raise RuntimeError(f"Recursive SDK submodule working tree is not clean at {path}:\n{status.rstrip()}")
    status = checked(
        git_command("-C", source, "status", "--porcelain", "--untracked-files=all", "--ignore-submodules=none"),
        capture=True,
    ).stdout
    if status:
        raise RuntimeError(f"SDK source working tree is not clean:\n{status.rstrip()}")
    checked([sys.executable, ROOT / "scripts/verify-provider.py", "--sdk-source", source])
    return submodules


def clone_source(spec, source):
    checked(git_command("init", str(source)))
    checked(git_command("-C", source, "remote", "add", "origin", spec["repository"]))
    checked(git_command("-C", source, "fetch", "--depth=1", "origin", spec["commit"]))
    checked(git_command("-C", source, "checkout", "--detach", spec["commit"]))
    checked(git_command("-C", source, "submodule", "update", "--init", "--recursive", "--depth", "1"))
    return verify_source(spec, source)


def cmake_platform_arguments():
    if sys.platform == "win32":
        common = [
            "-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded",
            "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded$<$<CONFIG:Debug>:Debug>",
        ]
        # Pick the latest installed Visual Studio that this CMake advertises.
        generator = ["-G", windows_cmake_generator(), "-A", "x64"]
    else:
        common = [
            "-DCMAKE_BUILD_TYPE=Release",
            "-DCMAKE_C_COMPILER=/usr/bin/gcc-14",
            "-DCMAKE_CXX_COMPILER=/usr/bin/g++-14",
        ]
        generator = ["-G", "Ninja"]
    return generator, common


def build_targets(build, targets, image=None):
    build_command = ["cmake", "--build", build, "--target", *targets, "--config", "Release",
                     "--parallel", "1" if sys.platform == "win32" else str(min(4, os.cpu_count() or 1))]
    if sys.platform == "win32":
        build_command.extend(["--", "/nr:false"])
    checked_build(build_command, image=image)


def require_tests_passed(output, expected, suite):
    passed = set(re.findall(
        r"^\s*\d+/\d+\s+Test\s+#\d+:\s+(\S+)\s+.*\bPassed\b",
        output,
        re.MULTILINE,
    ))
    expected = set(expected)
    if passed != expected:
        missing = sorted(expected - passed)
        unexpected = sorted(passed - expected)
        raise RuntimeError(
            f"CTest must run and pass exactly the expected {suite} tests; "
            f"missing={missing}, unexpected={unexpected}"
        )


def run_ctest(build, selection, expected, suite, image=None):
    command = ["ctest", "--test-dir", build, "--build-config", "Release", *selection,
               "--output-on-failure"]
    try:
        result = checked_build(command, image=image, capture=True)
    except subprocess.CalledProcessError as error:
        print(error.stdout or "", end="")
        raise
    print(result.stdout, end="")
    require_tests_passed(result.stdout, expected, suite)


def configure(source, build, repository, image=None):
    generator, common = cmake_platform_arguments()
    tests = FORK_TESTS if repository == SDK_FORK else ()
    options = [
        "-DSOURCESDK_GAME_TARGET=cs2",
        "-Dprotobuf_WITH_ZLIB=OFF",
    ]
    if tests:
        options.append("-DSOURCESDK_ENABLE_TESTS=ON")
    checked_build(["cmake", "-S", source, "-B", build, *generator, *common, *options], image=image)
    build_targets(build, ("plugify-plugin-s2sdk", *tests), image)
    if tests:
        run_ctest(build, ("-R", "^(" + "|".join(tests) + ")$"), tests, "SDK", image)
    return tests


def stage_sdk_configs(build, output):
    names = ("s2sdk.gamedata.jsonc", "s2sdk.settings.jsonc", "s2sdk.translations.jsonc")
    configs = [(name, find_output(build, name, f"Release/{name}")) for name in names]
    for name, source in configs:
        shutil.copy2(source, output / name)


def find_output(build, *relative_paths):
    for relative in relative_paths:
        path = build / relative
        if path.is_file():
            return path
    raise FileNotFoundError("Build output missing: " + " or ".join(str(build / path) for path in relative_paths))


def find_binary(build, target):
    if target == "windows-x64":
        return find_output(build, "Release/plugify-plugin-s2sdk.dll", "plugify-plugin-s2sdk.dll")
    return find_output(build, "libplugify-plugin-s2sdk.so")
