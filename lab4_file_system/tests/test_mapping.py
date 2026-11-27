import concurrent.futures
import ctypes
import errno
import os
from pathlib import Path
import random
import resource
import shlex
import shutil
import signal
import subprocess
import tempfile
import time
import unittest


ROOT = Path(__file__).resolve().parents[1]
VOWELS = b"aeiouAEIOU"
LIBC = ctypes.CDLL(None, use_errno=True)
LIBC.sem_open.argtypes = [ctypes.c_char_p, ctypes.c_int]
LIBC.sem_open.restype = ctypes.c_void_p
LIBC.sem_close.argtypes = [ctypes.c_void_p]


def expected(data):
    lines = data.split(b"\n")
    lines = [line + b"\n" for line in lines[:-1]] + ([lines[-1]] if lines[-1] else [])
    return tuple(b"".join(lines[index::2]).translate(None, VOWELS) for index in range(2))


def wait_until(check, timeout=5):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        result = check()
        if result:
            return result
        time.sleep(0.01)
    raise AssertionError("Timed out waiting for a process or its output")


class MappingTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="lab4-test-")
        self.addCleanup(self.temp.cleanup)
        self.work = Path(self.temp.name)

    def run_master(self, data=b"", names=b"first\nsecond\n", program=None, **kwargs):
        result = subprocess.run([program or ROOT / "master"], input=names + data,
                                cwd=self.work, capture_output=True, timeout=15, **kwargs)
        self.assertEqual(list(self.work.glob(".lab4-map-*")), [])
        return result

    def check_data(self, data, **kwargs):
        result = self.run_master(data, **kwargs)
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors="replace"))
        self.assertEqual(result.stdout, b"")
        actual = tuple((self.work / name).read_bytes() for name in ("first", "second"))
        self.assertEqual(actual, expected(data))

    def start_interactive(self):
        shutil.copy2(ROOT / "master", self.work / "master")
        # Обёртка сохраняет PID и имена семафоров, затем заменяется настоящим slave.
        wrapper = self.work / "slave"
        wrapper.write_text('#!/bin/sh\nprintf "%s %s %s\\n" "$$" "$1" "$2" >> children.txt\n'
                           + "exec " + shlex.quote(str(ROOT / "slave")) + ' "$@"\n')
        wrapper.chmod(0o755)
        proc = subprocess.Popen([self.work / "master"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, cwd=self.work, start_new_session=True)

        def cleanup():
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            proc.wait(timeout=5)
            for stream in (proc.stdin, proc.stdout, proc.stderr):
                if stream:
                    stream.close()

        self.addCleanup(cleanup)
        proc.stdin.write(b"first\nsecond\n")
        proc.stdin.flush()
        trace = self.work / "children.txt"
        def read_children():
            rows = trace.read_text().splitlines() if trace.exists() else []
            return [row.split() for row in rows] if len(rows) == 2 else None
        rows = wait_until(read_children)
        children = [int(row[0]) for row in rows]
        names = [name for row in rows for name in row[1:]]
        self.assertEqual(len(names), 4)
        return proc, children, names

    def assert_semaphores_removed(self, names):
        for name in names:
            handle = LIBC.sem_open(name.encode(), 0)
            if handle not in (None, ctypes.c_void_p(-1).value):
                LIBC.sem_close(handle)
                self.fail(f"Semaphore was not removed: {name}")
            self.assertEqual(ctypes.get_errno(), errno.ENOENT)

    def assert_children_reaped(self, children):
        for pid in children:
            with self.assertRaises(ProcessLookupError):
                os.kill(pid, 0)

    def test_example(self):
        self.check_data(b"Hello World!\nBeautiful day\nAEIOUxyz\nlast line")
        self.assertEqual((self.work / "first").read_bytes(), b"Hll Wrld!\nxyz\n")
        self.assertEqual((self.work / "second").read_bytes(), b"Btfl dy\nlst ln")

    def test_empty_and_binary_lines(self):
        for data in (b"", b"\n", b"\n\n\n", b"AEIOUaeiou", b"\x00a\xffe\r\n\x00I\n",
                     "Привет, мир! Hello!\nЕщё строка\n".encode()):
            with self.subTest(data=data):
                self.check_data(data)

    def test_block_boundaries_and_long_line(self):
        for length in (4095, 4096, 4097, 8191, 8192, 8193, 1024 * 1024 + 17):
            with self.subTest(length=length):
                self.check_data((b"abcde" * ((length + 4) // 5))[:length] + b"\nsecond\nlast")

    def test_random_data(self):
        rng = random.Random(18)
        for index in range(20):
            data = bytes(rng.choice(b"abcdefAEIOUyz\n\r\x00\xff") for _ in range(rng.randrange(0, 2000)))
            with self.subTest(index=index):
                self.check_data(data)

    def test_filename_spaces_and_crlf(self):
        result = self.run_master(b"hello\r\nWORLD\r\n", b"first file\r\nsecond file\r\n")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual((self.work / "first file").read_bytes(), b"hll\r\n")
        self.assertEqual((self.work / "second file").read_bytes(), b"WRLD\r\n")

    def test_invalid_filenames(self):
        for names in (b"", b"\nsecond\n", b"first\n", b"a" * 8192 + b"\nsecond\n", b"fi\x00rst\nsecond\n"):
            with self.subTest(names=names[:20]):
                self.assertTrue(self.run_master(names=names).returncode & 1)

    def test_aliases_preserve_contents(self):
        first = self.work / "first"
        second = self.work / "second"
        for kind in ("same", "hard", "symbolic"):
            first.write_bytes(b"keep this content")
            if second.exists() or second.is_symlink():
                second.unlink()
            if kind == "hard":
                os.link(first, second)
            elif kind == "symbolic":
                second.symlink_to(first)
            names = b"first\nfirst\n" if kind == "same" else b"first\nsecond\n"
            with self.subTest(kind=kind):
                self.assertTrue(self.run_master(names=names).returncode & 1)
                self.assertEqual(first.read_bytes(), b"keep this content")

    def test_input_cannot_be_output(self):
        path = self.work / "input"
        original = b"input\nsecond\nHello\n"
        path.write_bytes(original)
        with path.open("rb") as source:
            result = subprocess.run([ROOT / "master"], stdin=source, capture_output=True, cwd=self.work, timeout=5)
        self.assertTrue(result.returncode & 1)
        self.assertEqual(path.read_bytes(), original)

    def test_open_and_exec_errors(self):
        self.assertTrue(self.run_master(names=b"missing/first\nsecond\n").returncode & 2)
        local_master = self.work / "master"
        shutil.copy2(ROOT / "master", local_master)
        result = self.run_master(b"Hello\nworld\n", program=local_master)
        self.assertEqual(result.returncode & 0x30, 0x30, result.stderr)

    def test_output_write_error(self):
        def limit_output():
            resource.setrlimit(resource.RLIMIT_FSIZE, (8192, 8192))
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        result = self.run_master(b"x" * 16384 + b"\n" + b"y" * 16384 + b"\n", preexec_fn=limit_output)
        self.assertEqual(result.returncode & 0x30, 0x30, result.stderr)

    def test_closed_stdin(self):
        result = subprocess.run([ROOT / "master"], preexec_fn=lambda: os.close(0),
                                capture_output=True, cwd=self.work, timeout=5)
        self.assertEqual(result.returncode, 2, result.stderr)

    def test_streaming_and_resource_cleanup(self):
        proc, children, names = self.start_interactive()
        proc.stdin.write(b"Hello\nworld\n")
        proc.stdin.flush()
        wait_until(lambda: (self.work / "first").read_bytes() == b"Hll\n" and
                   (self.work / "second").read_bytes() == b"wrld\n")
        proc.stdin.close()
        proc.stdin = None
        _, stderr = proc.communicate(timeout=5)
        self.assertEqual(proc.returncode, 0, stderr)
        self.assert_children_reaped(children)
        self.assert_semaphores_removed(names)

    def test_killed_child_does_not_block_parent(self):
        proc, children, names = self.start_interactive()
        os.kill(children[0], signal.SIGKILL)
        data = b"one\ntwo\nthree\nfour\n" + b"x" * 16384 + b"\nlast\n"
        proc.stdin.write(data)
        proc.stdin.close()
        proc.stdin = None
        _, stderr = proc.communicate(timeout=5)
        self.assertNotEqual(proc.returncode & 0x30, 0, stderr)
        outputs = tuple((self.work / name).read_bytes() for name in ("first", "second"))
        reference = expected(data)
        self.assertTrue(any(actual == wanted and actual for actual, wanted in zip(outputs, reference)))
        self.assert_children_reaped(children)
        self.assert_semaphores_removed(names)

    def test_system_call_failures(self):
        build = self.work / "build"
        build.mkdir()
        compiler = shlex.split(os.environ.get("CC", "cc"))
        flags = ["-std=c11", "-Wall", "-Wextra", "-Wpedantic", "-O2", "-D_POSIX_C_SOURCE=200809L",
                 "-I" + str(ROOT / "src")]
        replacements = ["-D" + name + "=test_" + name for name in
                        ("mkstemp", "ftruncate", "mmap", "sem_open", "fork", "waitpid")]
        for name in ("master", "common"):
            subprocess.run(compiler + flags + replacements + ["-c", str(ROOT / "src" / (name + ".c")),
                           "-o", str(build / (name + ".o"))], check=True, capture_output=True)
        subprocess.run(compiler + flags + ["-c", str(ROOT / "tests/faults.c"), "-o", str(build / "faults.o")],
                       check=True, capture_output=True)
        subprocess.run(compiler + [str(build / (name + ".o")) for name in ("master", "common", "faults")]
                       + ["-pthread", "-o", str(build / "master")], check=True, capture_output=True)
        shutil.copy2(ROOT / "slave", build / "slave")
        points = [f"{name}:{index}" for name, count in
                  (("mkstemp", 2), ("ftruncate", 4), ("mmap", 2), ("sem_open", 4), ("fork", 2))
                  for index in range(1, count + 1)]
        trace = self.work / "semaphores.txt"
        for point in points + ["waitpid:1"]:
            with self.subTest(point=point):
                trace.write_text("")
                env = dict(os.environ, LAB4_FAIL=point, LAB4_SEM_TRACE=str(trace))
                result = self.run_master(b"hello\nworld\n", program=build / "master", env=env)
                if point.startswith("waitpid"):
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual((self.work / "first").read_bytes(), b"hll\n")
                    self.assertEqual((self.work / "second").read_bytes(), b"wrld\n")
                else:
                    self.assertTrue(result.returncode & 2, result.stderr)
                self.assert_semaphores_removed(trace.read_text().splitlines())

    def test_parallel_runs(self):
        def run(index):
            with tempfile.TemporaryDirectory(dir=self.work) as directory:
                data = (b"hello\nWORLD\n" * 40) + str(index).encode()
                result = subprocess.run([ROOT / "master"], input=b"a\nb\n" + data,
                                        cwd=directory, capture_output=True, timeout=10)
                return result, tuple((Path(directory) / name).read_bytes() for name in ("a", "b")), expected(data)
        with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
            for result, actual, reference in pool.map(run, range(4)):
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(actual, reference)


if __name__ == "__main__":
    unittest.main(verbosity=2)
