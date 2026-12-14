#!/usr/bin/env python3
"""Integration tests for command-line DynLex source execution."""

from __future__ import annotations

import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


if len(sys.argv) != 2:
    raise SystemExit(f"Usage: {Path(sys.argv[0]).name} <compiler>")

COMPILER = Path(sys.argv.pop()).resolve()


class CommandLineSourceTests(unittest.TestCase):
    def run_dynlex(self, *arguments: str, cwd: Path | None = None) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [str(COMPILER), *arguments],
            cwd=cwd,
            capture_output=True,
            text=True,
            timeout=120,
        )

    def test_split_arguments_are_executed_as_source(self) -> None:
        result = self.run_dynlex("print", "line", "3")

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "3\n")

    def test_single_argument_is_executed_as_source(self) -> None:
        result = self.run_dynlex("print line 4")

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "4\n")

    def test_source_relative_path_uses_command_directory(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex command ") as directory:
            result = self.run_dynlex(
                'print line @intrinsic("source relative path", "data/../marker.txt")', cwd=Path(directory)
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout, f"{Path(directory).resolve() / 'marker.txt'}\n")

    def test_double_dash_forces_source_mode(self) -> None:
        result = self.run_dynlex("--", "print", "line", "5")

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "5\n")

    def test_default_optimization_and_explicit_overrides(self) -> None:
        for flags, expected in (
            ((), 2),
            (("-g",), 2),
            (("-O0",), 0),
            (("-O1",), 1),
            (("-O2",), 2),
            (("-O3",), 3),
            (("-Os",), 2),
            (("-Oz",), 2),
            (("-O3", "-O0"), 0),
            (("-O0", "-O2"), 2),
        ):
            with self.subTest(flags=flags):
                result = self.run_dynlex(*flags, "print line the build optimization level")
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout, f"{expected}\n")

    def test_multiline_source_is_executed_without_rewriting(self) -> None:
        result = self.run_dynlex(
            '''to get value doubled:
    return value + value
print line 4 doubled
'''
        )

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "8\n")

    def test_command_wrapper_uses_project_import_syntax(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-command-syntax-") as temporary_directory:
            root = Path(temporary_directory)
            (root / "config.dl").write_text(
                'dynlex options:\n    import: "importeer"\n',
                encoding="utf-8",
            )

            result = self.run_dynlex("print", "line", "6", cwd=root)

            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout, "6\n")

    def test_command_prelude_provides_file_move(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-command-move-") as temporary_directory:
            root = Path(temporary_directory)
            source = root / "source.txt"
            destination = root / "destination.txt"
            source.write_text("moved by DynLex\n", encoding="utf-8")

            result = self.run_dynlex(
                "move",
                '"source.txt"',
                "to",
                '"destination.txt"',
                cwd=root,
            )

            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertFalse(source.exists())
            self.assertEqual(destination.read_text(encoding="utf-8"), "moved by DynLex\n")

    def test_executed_program_failure_is_returned(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-command-move-failure-") as temporary_directory:
            result = self.run_dynlex(
                "move",
                '"missing.txt"',
                "to",
                '"destination.txt"',
                cwd=Path(temporary_directory),
            )

            self.assertNotEqual(result.returncode, 0)
            self.assertIn("missing.txt", result.stderr)

    def test_command_prelude_searches_file_contents(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-command-search-") as directory:
            root = Path(directory)
            (root / "nested").mkdir()
            literal = b"literal@_("
            (root / "plain.txt").write_bytes(b"before " + literal + literal)
            (root / "nested" / "binary.bin").write_bytes(b"\0" + literal + b"\0")
            (root / ".boundary.bin").write_bytes(b"x" * (1048576 - 5) + literal)
            (root / "absent.txt").write_bytes(b"literal@_?")
            (root / "empty.txt").write_bytes(b"")

            result = self.run_dynlex('find files containing "literal@_(" under "."', cwd=root)

            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stderr, "")
            self.assertEqual(sorted(result.stdout.splitlines()), sorted([
                "./plain.txt", "./nested/binary.bin", "./.boundary.bin",
            ]))

    def test_file_search_returns_no_match_status(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-command-search-empty-") as directory:
            result = self.run_dynlex('find files containing "missing" under "."', cwd=Path(directory))
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertEqual(result.stdout, "")
            self.assertEqual(result.stderr, "")

    def test_file_search_reports_missing_root_on_standard_error(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-command-search-missing-") as directory:
            result = self.run_dynlex('find files containing "x" under "missing"', cwd=Path(directory))
            self.assertEqual(result.returncode, 2)
            self.assertEqual(result.stdout, "")
            self.assertIn("missing", result.stderr)

    def test_empty_search_matches_empty_and_hidden_files(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-command-search-blank-") as directory:
            root = Path(directory)
            (root / "empty.txt").write_bytes(b"")
            (root / ".hidden").write_bytes(b"contents")
            result = self.run_dynlex('find files containing "" under "."', cwd=root)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stderr, "")
            self.assertEqual(sorted(result.stdout.splitlines()), ["./.hidden", "./empty.txt"])

    def test_file_search_requires_a_directory_root(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-command-search-file-root-") as directory:
            root = Path(directory)
            (root / "plain.txt").write_text("needle", encoding="utf-8")
            result = self.run_dynlex('find files containing "needle" under "plain.txt"', cwd=root)
            self.assertEqual(result.returncode, 2)
            self.assertEqual(result.stdout, "")
            self.assertIn("plain.txt", result.stderr)

    @unittest.skipIf(os.name == "nt", "POSIX symlink, FIFO and permission semantics")
    def test_file_search_skips_symlinks_and_special_files(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-command-search-links-") as directory:
            root = Path(directory)
            (root / "plain").write_text("needle", encoding="utf-8")
            (root / "cycle").symlink_to(root, target_is_directory=True)
            (root / "link").symlink_to(root / "plain")
            os.mkfifo(root / "fifo")
            result = self.run_dynlex('find files containing "needle" under "."', cwd=root)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout, "./plain\n")

    @unittest.skipUnless(os.name == "posix" and os.geteuid() != 0,
                         "Requires POSIX permissions without administrator privileges")
    def test_file_search_preserves_matches_when_entries_are_unreadable(self) -> None:
        with tempfile.TemporaryDirectory(prefix="dynlex-command-search-permissions-") as directory:
            root = Path(directory)
            blocked = root / "blocked"
            blocked.mkdir()
            denied = root / "denied"
            denied.write_text("needle", encoding="utf-8")
            (root / "plain").write_text("needle", encoding="utf-8")
            blocked.chmod(0)
            denied.chmod(0)
            try:
                result = self.run_dynlex('find files containing "needle" under "."', cwd=root)
            finally:
                blocked.chmod(0o700)
                denied.chmod(0o600)
            self.assertEqual(result.returncode, 2)
            self.assertEqual(result.stdout, "./plain\n")
            self.assertIn("./blocked", result.stderr)
            self.assertIn("./denied", result.stderr)

    def test_diagnostics_point_to_command_line_source(self) -> None:
        result = self.run_dynlex("this pattern cannot resolve")

        self.assertEqual(result.returncode, 1)
        self.assertIn("<command-line>:1:", result.stderr)
        self.assertNotIn("<command-wrapper>", result.stderr)


if __name__ == "__main__":
    unittest.main()
