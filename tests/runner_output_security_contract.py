"""Security contracts for the generation-bound runner output channel."""

from __future__ import annotations

import os
from pathlib import Path
import stat
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
REQUEST_ID = "s0-g1-security-contract"


def open_directory_at(parent_fd: int, name: str) -> int:
    return os.open(name, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=parent_fd)


def create_anchored_output(group: Path, request_id: str) -> int:
    group_fd = os.open(group, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        runner_fd = open_directory_at(group_fd, "MosaicRunner")
        try:
            output_fd = open_directory_at(runner_fd, "output")
            try:
                name = request_id + ".log"
                try:
                    os.unlink(name, dir_fd=output_fd)
                except FileNotFoundError:
                    pass
                fd = os.open(
                    name,
                    os.O_WRONLY | os.O_APPEND | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW,
                    0o600,
                    dir_fd=output_fd,
                )
                info = os.fstat(fd)
                if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
                    os.close(fd)
                    raise OSError("unsafe output inode")
                return fd
            finally:
                os.close(output_fd)
        finally:
            os.close(runner_fd)
    finally:
        os.close(group_fd)


def open_anchored_output_for_read(group: Path, request_id: str) -> int:
    group_fd = os.open(group, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        runner_fd = open_directory_at(group_fd, "MosaicRunner")
        try:
            output_fd = open_directory_at(runner_fd, "output")
            try:
                fd = os.open(request_id + ".log", os.O_RDONLY | os.O_NOFOLLOW, dir_fd=output_fd)
                info = os.fstat(fd)
                if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
                    os.close(fd)
                    raise OSError("unsafe output inode")
                return fd
            finally:
                os.close(output_fd)
        finally:
            os.close(runner_fd)
    finally:
        os.close(group_fd)


class RunnerOutputSecurityContracts(unittest.TestCase):
    def test_writer_is_immune_to_preplanted_symlink_and_ancestor_swap(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            group = Path(temporary) / "group"
            output = group / "MosaicRunner" / "output"
            output.mkdir(parents=True)
            victim = Path(temporary) / "victim"
            victim.write_bytes(b"HOST-SECRET")
            log = output / f"{REQUEST_ID}.log"
            log.symlink_to(victim)

            fd = create_anchored_output(group, REQUEST_ID)
            safe_runner = group / "MosaicRunner.safe"
            (group / "MosaicRunner").rename(safe_runner)
            attacker = Path(temporary) / "attacker"
            (attacker / "output").mkdir(parents=True)
            (group / "MosaicRunner").symlink_to(attacker, target_is_directory=True)
            try:
                os.write(fd, b"guest-output")
            finally:
                os.close(fd)

            self.assertEqual(victim.read_bytes(), b"HOST-SECRET")
            self.assertEqual((safe_runner / "output" / f"{REQUEST_ID}.log").read_bytes(), b"guest-output")

    def test_reader_stays_bound_to_original_inode_after_swap(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            group = Path(temporary) / "group"
            output = group / "MosaicRunner" / "output"
            output.mkdir(parents=True)
            log = output / f"{REQUEST_ID}.log"
            log.write_bytes(b"guest-output")
            fd = open_anchored_output_for_read(group, REQUEST_ID)

            safe_runner = group / "MosaicRunner.safe"
            (group / "MosaicRunner").rename(safe_runner)
            attacker = Path(temporary) / "attacker"
            (attacker / "output").mkdir(parents=True)
            (attacker / "output" / f"{REQUEST_ID}.log").write_bytes(b"HOST-SECRET")
            (group / "MosaicRunner").symlink_to(attacker, target_is_directory=True)
            try:
                self.assertEqual(os.pread(fd, 64, 0), b"guest-output")
            finally:
                os.close(fd)

    def test_production_sources_keep_descriptor_bound_contract(self) -> None:
        runner = (ROOT / "ios/MosaicAOT/Sources/MosaicAOTRunnerHandler.swift").read_text()
        host = (ROOT / "apps/mobile-host/src/runtime/runner/MosaicRunnerExecution.mm").read_text()
        local = (ROOT / "apps/mobile-host/src/runtime/launch/MosaicLocalGuestExecution.mm").read_text()

        for token in ("openat(", "O_NOFOLLOW", "fstat(fd", "info.st_nlink == 1", "captureOutput(to: outputFD)"):
            self.assertIn(token, runner)
        self.assertNotIn("open(url.path, O_WRONLY | O_APPEND", runner)

        for token in ("OpenRunnerOutputFD", "O_NOFOLLOW", "pread(fd", "st.st_nlink != 1", "kRunnerOutputCarryLimit"):
            self.assertIn(token, host)
        self.assertNotIn("dataWithContentsOfURL:outputURL", host)
        self.assertNotIn("fileHandleForReadingFromURL:outputURL", host)
        self.assertIn("kMaximumCarryBytes = 64 * 1024", local)


if __name__ == "__main__":
    unittest.main()
