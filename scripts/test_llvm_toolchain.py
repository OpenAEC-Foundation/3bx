#!/usr/bin/env python3
from __future__ import annotations

import os
import subprocess
import tempfile
import unittest
from pathlib import Path


PROJECT_DIR = Path(__file__).resolve().parent.parent
SCRIPTS_DIR = PROJECT_DIR / "scripts"
PINNED_REPOSITORY = "https://github.com/OpenAEC-Foundation/llvm-project.git"
PINNED_REVISION = "5bd80996805552ae907c6e7d8190f27a3983b706"
PINNED_SCHEMA = "3"
BASH_EXECUTABLE = os.environ.get("DYNLEX_TEST_BASH")
if not BASH_EXECUTABLE:
    raise RuntimeError("DYNLEX_TEST_BASH must name the Bash executable selected by scripts/test.sh")
if not Path(BASH_EXECUTABLE).is_file():
    raise RuntimeError(f"DYNLEX_TEST_BASH does not name a file: {BASH_EXECUTABLE}")


def native_paths(shell_paths: list[str]) -> list[Path]:
    if os.name != "nt":
        return [Path(path) for path in shell_paths]
    completed = subprocess.run(
        [BASH_EXECUTABLE, "-c", 'cygpath -w "$@"', BASH_EXECUTABLE, *shell_paths],
        check=True,
        capture_output=True,
        text=True,
    )
    return [Path(path) for path in completed.stdout.splitlines()]


class LlvmToolchainTests(unittest.TestCase):
    def test_profile_patches_private_sources_and_resumes_interrupted_builds(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-llvm-patches-") as directory:
            root = Path(directory)
            patches = root / "third_party/llvm"
            patches.mkdir(parents=True)
            for name in ("llvm", "cmake", "libc", "third-party"):
                (root / "source" / name).mkdir(parents=True)
            (root / "source/llvm/test").mkdir()
            original = root / "source/llvm/input"
            original.write_bytes(b"original\n")
            (patches / "IR.patch").write_bytes(
                b"--- a/llvm/input\n+++ b/llvm/input\n@@ -1 +1 @@\n-original\n+patched\n"
            )
            completed = subprocess.run(
                [BASH_EXECUTABLE, "-c", '''
set -euo pipefail
export DYNLEX_LLVM_CACHE_DIR="$PWD"
. "$1"
DYNLEX_LLVM_PROJECT_DIR="$PWD"
prepare() { dynlex_prepare_llvm_profile "$DYNLEX_LLVM_NATIVE_BUILD_DIR" "$DYNLEX_LLVM_NATIVE_INSTALL_DIR" native; }
prepare
touch native/build/compiled
prepare
test -f native/build/compiled
DYNLEX_LLVM_TOOLCHAIN_SCHEMA=changed
prepare
test ! -f native/build/compiled
''', BASH_EXECUTABLE, str(SCRIPTS_DIR / "llvm_toolchain.sh")],
                cwd=root, capture_output=True, text=True,
            )
            self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
            self.assertFalse((root / "native/build/source/llvm/test").exists())
            self.assertEqual(original.read_bytes(), b"original\n")
            self.assertEqual((root / "native/build/source/llvm/input").read_bytes(), b"patched\n")

    def test_native_backend_follows_the_bootstrap_target_under_emulation(self) -> None:
        cases = (
            ("x86_64", "aarch64-pc-windows-msvc", "AArch64"),
            ("arm64", "x86_64-apple-darwin", "X86"),
            ("x86_64", "arm-unknown-linux-gnueabihf", "ARM"),
            ("x86_64", "riscv64-unknown-linux-gnu", "RISCV"),
        )
        completed = subprocess.run(
            [BASH_EXECUTABLE, "-c", '''
set -euo pipefail
uname() {
    if [ "$1" = -m ]; then printf '%s\\n' "$FIXTURE_MACHINE"; else command uname "$@"; fi
}
. "$1"
shift
fixture_clang() { printf '%s\\n' "$FIXTURE_TRIPLE"; }
DYNLEX_LLVM_BOOTSTRAP_CC=fixture_clang
while [ "$#" -gt 0 ]; do
    FIXTURE_MACHINE=$1 FIXTURE_TRIPLE=$2
    dynlex_host_llvm_target
    shift 2
done
''',
             BASH_EXECUTABLE, str(SCRIPTS_DIR / "llvm_toolchain.sh"),
             *(value for machine, triple, _ in cases for value in (machine, triple))],
            capture_output=True, text=True,
        )
        self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
        self.assertEqual(completed.stdout.splitlines(), [expected for _, _, expected in cases])

    def test_native_cache_requires_a_registered_native_backend(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-llvm-native-backend-") as directory:
            install = Path(directory)
            (install / "lib/cmake/llvm").mkdir(parents=True)
            (install / "lib/cmake/llvm/LLVMConfig.cmake").touch()
            (install / "include/llvm/Config").mkdir(parents=True)
            (install / "bin").mkdir()
            for name in ("llvm-tblgen", "llvm-dwarfdump"):
                tool = install / "bin" / name
                tool.write_text("#!/bin/sh\nexit 0\n", newline="\n")
                tool.chmod(0o755)
            completed = subprocess.run(
                [BASH_EXECUTABLE, "-c", '''
set -euo pipefail
. "$1"
# Fixture tools are portable shell scripts on every test host.
DYNLEX_LLVM_HOST_EXECUTABLE_SUFFIX=""
classify_cache() {
    if dynlex_llvm_install_is_current "$1" "$2"; then echo CURRENT; else echo STALE; fi
}
for profile in native web; do
    dynlex_llvm_marker_contents "$profile" > "$2/.dynlex-llvm-toolchain"
    header="$2/include/llvm/Config/llvm-config.h"
    printf '#define LLVM_NATIVE_TARGET LLVMInitializeX86Target\\n' > "$header"
    classify_cache "$profile" "$2"
    printf '/* #undef LLVM_NATIVE_TARGET */\\n' > "$header"
    classify_cache "$profile" "$2"
    rm "$header"
    classify_cache "$profile" "$2"
done
''', BASH_EXECUTABLE, str(SCRIPTS_DIR / "llvm_toolchain.sh"), str(install)],
                capture_output=True, text=True,
            )
            self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
            self.assertEqual(completed.stdout.splitlines(),
                             ["CURRENT", "STALE", "STALE", "CURRENT", "CURRENT", "CURRENT"])

    def test_changing_llvm_install_reselects_its_matching_lld_package(self) -> None:
        cmake = (PROJECT_DIR / "CMakeLists.txt").read_text(encoding="utf-8")
        start = cmake.index('set(DYNLEX_LLD_TOOLCHAIN_MARKER ')
        end = cmake.index('include_directories(SYSTEM ${LLD_INCLUDE_DIRS})', start)
        selection = cmake[start:end]
        with tempfile.TemporaryDirectory(prefix="dynlex-lld-selection-") as temporary_directory:
            root = Path(temporary_directory)
            identity = f"{PINNED_REVISION}:{PINNED_SCHEMA}:native"
            for name in ("old", "new"):
                prefix = root / name
                package = prefix / "lib" / "cmake" / "lld"
                package.mkdir(parents=True)
                (prefix / ".dynlex-lld-toolchain").write_text(identity, encoding="utf-8")
                (package / "LLDConfig.cmake").write_text(
                    f'set(LLD_INCLUDE_DIRS "{prefix.as_posix()}/include")\n', encoding="utf-8")
            source = root / "project"
            source.mkdir()
            (source / "CMakeLists.txt").write_text(
                'cmake_minimum_required(VERSION 3.25)\nproject(LldSelection NONE)\n'
                f'set(DYNLEX_LLVM_INSTALL_DIR "{(root / "new").as_posix()}")\n'
                f'set(DYNLEX_EXPECTED_LLVM_TOOLCHAIN_ID "{identity}")\n'
                + selection + '\nfile(WRITE "${CMAKE_BINARY_DIR}/selected.txt" "${LLD_INCLUDE_DIRS}")\n',
                encoding="utf-8")
            build = root / "build"
            subprocess.run(
                ["cmake", "-S", str(source), "-B", str(build), "-G", "Ninja",
                 f'-DLLD_DIR={(root / "old" / "lib" / "cmake" / "lld").as_posix()}'],
                check=True, capture_output=True, text=True)
            self.assertEqual((build / "selected.txt").read_text(), (root / "new" / "include").as_posix())

    def test_windows_checkout_keeps_shell_inputs_lf_terminated(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-lf-checkout-") as temporary_directory:
            checkout_root = Path(temporary_directory)
            subprocess.run(
                [
                    "git",
                    "-C",
                    str(PROJECT_DIR),
                    "-c",
                    "core.autocrlf=true",
                    "checkout-index",
                    "--force",
                    f"--prefix={checkout_root}/",
                    "--",
                    "metadata/LLVM_TOOLCHAIN",
                    "metadata/LLVM_MINGW_TOOLCHAIN",
                    "metadata/VCPKG_TOOLCHAIN",
                    "metadata/release-manifest.txt",
                    "scripts/llvm_toolchain.sh",
                    "scripts/release-asset.sh",
                    "scripts/install_release.sh",
                ],
                check=True,
                capture_output=True,
            )

            for relative_path in (
                "metadata/LLVM_TOOLCHAIN",
                "metadata/LLVM_MINGW_TOOLCHAIN",
                "metadata/VCPKG_TOOLCHAIN",
                "metadata/release-manifest.txt",
                "scripts/llvm_toolchain.sh",
                "scripts/release-asset.sh",
                "scripts/install_release.sh",
            ):
                contents = (checkout_root / relative_path).read_bytes()
                self.assertNotIn(b"\r\n", contents, relative_path)

    def test_linked_worktrees_share_the_primary_toolchain_cache(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-llvm-worktree-") as temporary_directory:
            temporary_root = Path(temporary_directory)
            primary = temporary_root / "primary"
            linked = temporary_root / "linked"
            (primary / "scripts").mkdir(parents=True)
            (primary / "metadata").mkdir()
            (primary / "scripts" / "llvm_toolchain.sh").write_text(
                (SCRIPTS_DIR / "llvm_toolchain.sh").read_text(encoding="utf-8"),
                encoding="utf-8",
            )
            (primary / "metadata" / "LLVM_TOOLCHAIN").write_text(
                (PROJECT_DIR / "metadata" / "LLVM_TOOLCHAIN").read_text(encoding="utf-8"),
                encoding="utf-8",
            )

            subprocess.run(["git", "init", str(primary)], check=True, capture_output=True)
            subprocess.run(["git", "-C", str(primary), "add", "."], check=True, capture_output=True)
            subprocess.run(
                [
                    "git",
                    "-C",
                    str(primary),
                    "-c",
                    "user.name=DynLex Tests",
                    "-c",
                    "user.email=tests@dynlex.invalid",
                    "commit",
                    "-m",
                    "fixture",
                ],
                check=True,
                capture_output=True,
            )
            subprocess.run(
                ["git", "-C", str(primary), "worktree", "add", "--detach", str(linked), "HEAD"],
                check=True,
                capture_output=True,
            )

            environment = os.environ.copy()
            environment.pop("DYNLEX_LLVM_CACHE_DIR", None)
            resolved_caches = []
            for checkout in (primary, linked):
                completed = subprocess.run(
                    [
                        BASH_EXECUTABLE,
                        "-c",
                        '. "$1"; printf "%s\\n" "$DYNLEX_LLVM_CACHE_DIR"',
                        BASH_EXECUTABLE,
                        str(checkout / "scripts" / "llvm_toolchain.sh"),
                    ],
                    capture_output=True,
                    env=environment,
                    text=True,
                )
                self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
                resolved_caches.append(completed.stdout.strip())

            expected_cache = primary.resolve() / ".cache" / "llvm-toolchain"
            self.assertEqual(native_paths(resolved_caches), [expected_cache, expected_cache])

    def test_toolchain_pin_and_cache_layout_have_one_source_of_truth(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-llvm-contract-") as temporary_directory:
            environment = os.environ.copy()
            environment["DYNLEX_LLVM_CACHE_DIR"] = temporary_directory
            completed = subprocess.run(
                [
                    BASH_EXECUTABLE,
                    "-c",
                    """
set -euo pipefail
. "$1"
printf '%s\\n' \
    "$DYNLEX_LLVM_REPOSITORY" \
    "$DYNLEX_LLVM_REVISION" \
    "$DYNLEX_LLVM_MAJOR_VERSION" \
    "$DYNLEX_LLVM_SOURCE_DIR" \
    "$DYNLEX_LLVM_NATIVE_INSTALL_DIR" \
    "$DYNLEX_LLVM_WEB_INSTALL_DIR"
""",
                    BASH_EXECUTABLE,
                    str(SCRIPTS_DIR / "llvm_toolchain.sh"),
                ],
                capture_output=True,
                env=environment,
                text=True,
            )
            self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
            cache_directory = Path(temporary_directory)
            output = completed.stdout.splitlines()
            self.assertEqual(output[:3], [PINNED_REPOSITORY, PINNED_REVISION, "23"])
            self.assertEqual(
                native_paths(output[3:]),
                [
                    cache_directory / "source",
                    cache_directory / "native" / "install",
                    cache_directory / "web" / "install",
                ],
            )

    def test_build_entrypoints_always_use_the_pinned_toolchain(self) -> None:
        native_build = (SCRIPTS_DIR / "build.sh").read_text(encoding="utf-8")
        web_build = (SCRIPTS_DIR / "build_web.sh").read_text(encoding="utf-8")

        self.assertIn('. "$SCRIPT_DIR/llvm_toolchain.sh"', native_build)
        self.assertIn("dynlex_ensure_llvm_toolchain native", native_build)
        self.assertIn('. "$SCRIPT_DIR/llvm_toolchain.sh"', web_build)
        self.assertIn("dynlex_ensure_llvm_toolchain web", web_build)

        for contents in (native_build, web_build):
            self.assertNotIn("llvm_version.sh", contents)
            self.assertNotIn("${LLVM_DIR", contents)
            self.assertNotIn("${DYNLEX_LLVM_VERSION", contents)

        toolchain = (SCRIPTS_DIR / "llvm_toolchain.sh").read_text(encoding="utf-8")
        self.assertIn("llvm-tblgen;llvm-dwarfdump", toolchain)
        self.assertIn("sparse-checkout set llvm cmake libc third-party", toolchain)
        self.assertIn("for source_component in llvm cmake libc third-party", toolchain)
        self.assertNotIn("mapfile", toolchain)
        self.assertNotIn("native_arguments", toolchain)
        cmake = (PROJECT_DIR / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertNotIn("add_definitions(${LLVM_DEFINITIONS})", cmake)
        self.assertRegex(
            cmake,
            r"separate_arguments\(DYNLEX_LLVM_COMPILE_OPTIONS NATIVE_COMMAND \"\$\{LLVM_DEFINITIONS\}\"\)",
        )
        self.assertRegex(
            cmake,
            r"function\(dynlex_link_llvm target\)[\s\S]*target_compile_options\(\$\{target\} PRIVATE \$\{DYNLEX_LLVM_COMPILE_OPTIONS\}\)",
        )
        debug_test = (SCRIPTS_DIR / "test_debug_info.py").read_text(encoding="utf-8")
        self.assertIn('SCRIPTS_DIR / "llvm_toolchain.sh"', debug_test)
        self.assertIn('"$DYNLEX_LLVM_NATIVE_INSTALL_DIR"', debug_test)
        self.assertNotIn('repo_root / ".cache" / "llvm-toolchain"', debug_test)
        self.assertNotIn("shutil.which", debug_test)

    def test_windows_native_llvm_uses_and_records_the_static_crt(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-llvm-windows-crt-") as temporary_directory:
            environment = os.environ.copy()
            environment["DYNLEX_LLVM_CACHE_DIR"] = temporary_directory
            completed = subprocess.run(
                [
                    BASH_EXECUTABLE,
                    "-c",
                    """
set -euo pipefail
uname() {
    if [ "$1" = -s ]; then
        printf '%s\n' MINGW64_NT
    else
        command uname "$@"
    fi
}
. "$1"
dynlex_llvm_marker_contents native
dynlex_llvm_marker_contents web
dynlex_native_llvm_cmake_arguments
""",
                    BASH_EXECUTABLE,
                    str(SCRIPTS_DIR / "llvm_toolchain.sh"),
                ],
                capture_output=True,
                env=environment,
                text=True,
            )
            self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
            self.assertEqual(
                completed.stdout.splitlines(),
                [
                    f"{PINNED_REVISION}:{PINNED_SCHEMA}:native:static-msvc-crt",
                    f"{PINNED_REVISION}:{PINNED_SCHEMA}:web",
                    "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded",
                ],
            )

    def test_lld_profiles_install_only_the_required_linker_and_reuse_the_cache(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-lld-profiles-") as temporary_directory:
            environment = os.environ.copy()
            environment["DYNLEX_LLVM_CACHE_DIR"] = temporary_directory
            completed = subprocess.run(
                [BASH_EXECUTABLE, "-c", r'''
set -euo pipefail
. "$1"
dynlex_prepare_llvm_source() { :; }
dynlex_resolve_bootstrap_compilers() {
    DYNLEX_LLVM_BOOTSTRAP_CC=fixture-clang
    DYNLEX_LLVM_BOOTSTRAP_CXX=fixture-clang++
}
dynlex_require_command() { :; }
emcmake() { "$@"; }
cmake() {
    printf '%s\n' "$*"
    mkdir -p "$DYNLEX_LLVM_CACHE_DIR/$profile/install/lib/cmake/lld"
    touch "$DYNLEX_LLVM_CACHE_DIR/$profile/install/lib/cmake/lld/LLDConfig.cmake"
}
dynlex_build_lld native
dynlex_build_lld web
dynlex_build_lld native
dynlex_build_lld web
cat "$DYNLEX_LLVM_NATIVE_INSTALL_DIR/.dynlex-lld-toolchain"
cat "$DYNLEX_LLVM_WEB_INSTALL_DIR/.dynlex-lld-toolchain"
''', BASH_EXECUTABLE, str(SCRIPTS_DIR / "llvm_toolchain.sh")],
                capture_output=True, env=environment, text=True,
            )
            self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
            lines = completed.stdout.splitlines()
            self.assertEqual(len(lines), 6, completed.stdout)
            for configure, build in (lines[:2], lines[2:4]):
                self.assertIn("-DLLVM_DISTRIBUTION_COMPONENTS=lldWasm;lldCommon;lld-headers;lld-cmake-exports", configure)
                self.assertIn("-DLLVM_INCLUDE_TESTS=OFF", configure)
                self.assertIn("--target install-lldWasm install-lldCommon install-lld-headers install-lld-cmake-exports", build)
            self.assertIn("-DCMAKE_CXX_COMPILER=fixture-clang++", lines[0])
            self.assertNotIn("-DCMAKE_CXX_COMPILER=fixture-clang++", lines[2])
            self.assertIn("/native/install/lib/cmake/llvm", lines[0].replace("\\", "/"))
            self.assertIn("/web/install/lib/cmake/llvm", lines[2].replace("\\", "/"))
            native_profile = "native:static-msvc-crt" if os.name == "nt" else "native"
            self.assertEqual(lines[4:], [f"{PINNED_REVISION}:{PINNED_SCHEMA}:{native_profile}", f"{PINNED_REVISION}:{PINNED_SCHEMA}:web"])

    def test_windows_bootstrap_compiler_path_names_the_exe_file(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-llvm-windows-exe-") as temporary_directory:
            compiler = Path(temporary_directory) / "clang.exe"
            compiler.write_text("fixture\n", encoding="utf-8")
            completed = subprocess.run(
                [
                    BASH_EXECUTABLE,
                    "-c",
                    """
set -euo pipefail
. "$1"
DYNLEX_LLVM_HOST_EXECUTABLE_SUFFIX=.exe
dynlex_complete_host_executable_path "$2"
""",
                    BASH_EXECUTABLE,
                    str(SCRIPTS_DIR / "llvm_toolchain.sh"),
                    str(compiler.with_suffix("")),
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
            self.assertEqual(completed.stdout.strip(), str(compiler))

    def test_configured_bootstrap_compilers_override_path_discovery(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-llvm-bootstrap-") as temporary_directory:
            temporary_root = Path(temporary_directory)
            configured_directory = temporary_root / "configured"
            path_directory = temporary_root / "path"
            configured_directory.mkdir()
            path_directory.mkdir()

            for directory, version in (
                (configured_directory, 22),
                (path_directory, 19),
            ):
                for compiler_name in ("clang.exe", "clang++.exe"):
                    compiler = directory / compiler_name
                    compiler.write_text(
                        f"#!/usr/bin/env bash\nprintf 'clang version {version}.1.0\\n'\n",
                        encoding="utf-8",
                    )
                    compiler.chmod(0o755)

            environment = os.environ.copy()
            environment["PATH"] = f"{path_directory}:{environment['PATH']}"
            environment["DYNLEX_LLVM_BOOTSTRAP_CC"] = str(
                configured_directory / "clang.exe"
            )
            environment["DYNLEX_LLVM_BOOTSTRAP_CXX"] = str(
                configured_directory / "clang++.exe"
            )
            completed = subprocess.run(
                [
                    BASH_EXECUTABLE,
                    "-c",
                    """
set -euo pipefail
. "$1"
DYNLEX_LLVM_HOST_EXECUTABLE_SUFFIX=.exe
dynlex_resolve_bootstrap_compilers
printf '%s\n%s\n' "$DYNLEX_LLVM_BOOTSTRAP_CC" "$DYNLEX_LLVM_BOOTSTRAP_CXX"
""",
                    BASH_EXECUTABLE,
                    str(SCRIPTS_DIR / "llvm_toolchain.sh"),
                ],
                capture_output=True,
                env=environment,
                text=True,
            )
            self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
            self.assertEqual(
                native_paths(completed.stdout.splitlines()),
                [
                    configured_directory / "clang.exe",
                    configured_directory / "clang++.exe",
                ],
            )

    def test_configured_bootstrap_compilers_must_be_provided_as_a_pair(self) -> None:
        environment = os.environ.copy()
        environment["DYNLEX_LLVM_BOOTSTRAP_CC"] = "/configured/clang"
        environment.pop("DYNLEX_LLVM_BOOTSTRAP_CXX", None)
        completed = subprocess.run(
            [
                BASH_EXECUTABLE,
                "-c",
                '. "$1"; dynlex_resolve_bootstrap_compilers',
                BASH_EXECUTABLE,
                str(SCRIPTS_DIR / "llvm_toolchain.sh"),
            ],
            capture_output=True,
            env=environment,
            text=True,
        )
        self.assertNotEqual(completed.returncode, 0)
        self.assertIn(
            "DYNLEX_LLVM_BOOTSTRAP_CC and DYNLEX_LLVM_BOOTSTRAP_CXX must be configured together",
            completed.stderr,
        )

    def test_normal_native_build_is_optimized_without_disabling_invariants(self) -> None:
        native_build = (SCRIPTS_DIR / "build.sh").read_text(encoding="utf-8")
        cmake = (PROJECT_DIR / "CMakeLists.txt").read_text(encoding="utf-8")

        self.assertIn("BUILD_TYPE=Optimized", native_build)
        self.assertIn("--debug) BUILD_TYPE=Debug", native_build)
        self.assertIn('CMAKE_CXX_FLAGS_OPTIMIZED', cmake)
        self.assertIn("-O2 -g", cmake)
        self.assertNotRegex(cmake, r'CMAKE_CXX_FLAGS_OPTIMIZED[^\n]*NDEBUG')

    def test_codegen_uses_the_llvm_23_apis(self) -> None:
        codegen_directory = PROJECT_DIR / "src" / "cpp" / "compiler" / "codegen"
        source = "\n".join(
            path.read_text(encoding="utf-8")
            for path in sorted(codegen_directory.glob("*"))
            if path.suffix in {".cpp", ".h", ".inl"}
        )

        self.assertIn("->hasTerminator()", source)
        self.assertNotIn("basicBlockHasTerminator", source)
        self.assertNotRegex(source, r"!\s*[^;\n]*->getTerminator\(\)")
        self.assertIn("llvm::CondBrInst", source)
        self.assertNotIn("llvm::BranchInst", source)
        self.assertIn("llvm::Triple targetTriple", source)
        self.assertIn("llvm::ArrayRef<llvm::Metadata *>{}", source)

    def test_cmake_requires_the_pinned_llvm_major(self) -> None:
        cmake = (PROJECT_DIR / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn('set(DYNLEX_LLVM_METADATA_FILE "${CMAKE_SOURCE_DIR}/metadata/LLVM_TOOLCHAIN")', cmake)
        self.assertIn('set(DYNLEX_REQUIRED_LLVM_VERSION "${DYNLEX_LLVM_MAJOR}")', cmake)
        self.assertIn(
            'if(NOT LLVM_PACKAGE_VERSION VERSION_EQUAL "${DYNLEX_REQUIRED_LLVM_VERSION}.0.0git")',
            cmake,
        )
        self.assertIn("include/llvm/Support/VCSRevision.h", cmake)
        self.assertIn("${DYNLEX_LLVM_REPOSITORY}", cmake)
        self.assertIn("${DYNLEX_LLVM_REQUIRED_PROFILE}", cmake)
        self.assertIn("include(cmake/Packaging.cmake)", cmake)
        packaging = (PROJECT_DIR / "cmake/Packaging.cmake").read_text(encoding="utf-8")
        self.assertIn("CPACK_DEBIAN_PACKAGE_DEPENDS", packaging)
        for package in (
            "binutils",
            "build-essential",
            "clang",
            "libc6-dev",
            "libfreetype-dev",
            "libglfw3-dev",
            "libvulkan-dev",
        ):
            self.assertIn(package, packaging)
        self.assertNotIn("libgl-dev", cmake + packaging)
        self.assertNotIn("zlib1.dll", cmake + packaging)

    def test_launchpad_package_bundles_and_builds_the_pinned_source(self) -> None:
        control = (PROJECT_DIR / "packaging/launchpad/debian/control").read_text(encoding="utf-8")
        rules = (PROJECT_DIR / "packaging/launchpad/debian/rules").read_text(encoding="utf-8")
        source_builder = (
            PROJECT_DIR / "packaging/launchpad/scripts/build-source-package.sh"
        ).read_text(encoding="utf-8")

        self.assertNotIn("llvm-20-dev", control)
        self.assertNotIn("DYNLEX_LLVM_VERSION", rules)
        self.assertIn("./scripts/build_llvm.sh native", rules)
        self.assertIn('"$DYNLEX_LLVM_SOURCE_DIR"', source_builder)
        self.assertIn(".cache/llvm-toolchain/source", source_builder)
        self.assertIn(".dynlex-llvm-source", source_builder)
        self.assertIn("--exclude=.git", source_builder)
        self.assertNotIn("--exclude=/libc", source_builder)
        self.assertNotIn("--exclude=/third-party", source_builder)


if __name__ == "__main__":
    unittest.main()
