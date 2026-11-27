import ctypes
import errno
import math
from pathlib import Path
import platform
import random
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
TMP = ROOT / "tmp"
TMP.mkdir(exist_ok=True)


def as_float(value):
    return ctypes.c_float(value).value


def expected_primes(first, last):
    cnt = 0
    for num in range(first, last + 1):
        if num < 2:
            continue
        if all(num % div for div in range(2, math.isqrt(num) + 1)):
            cnt += 1
    return cnt


class LibrariesTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.libraries = []
        for num in (1, 2):
            library = ctypes.CDLL(str(ROOT / "lib" / f"libimplementation{num}.so"), use_errno=True)
            library.derivative.argtypes = [ctypes.c_float, ctypes.c_float]
            library.derivative.restype = ctypes.c_float
            library.prime_count.argtypes = [ctypes.c_int32, ctypes.c_int32]
            library.prime_count.restype = ctypes.c_int32
            cls.libraries.append(library)

    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="libraries-", dir=TMP)
        self.addCleanup(temporary.cleanup)
        self.work = Path(temporary.name)

    def run_program(self, name, data=b"", cwd=ROOT):
        return subprocess.run([ROOT / name], input=data, cwd=cwd, capture_output=True, timeout=15)

    def prepare_libraries(self):
        shutil.copytree(ROOT / "lib", self.work / "lib")

    def compile_library(self, source):
        source_file = self.work / "replacement.c"
        source_file.write_text(source)
        compiler = ["cc"]
        shared_flag = "-shared"
        if platform.system() == "Darwin":
            shared_flag = "-dynamiclib"
        target = self.work / "lib" / "libimplementation2.so"
        subprocess.run(compiler + [shared_flag, "-fPIC", "-I", str(ROOT / "src" / "include"),
                                  str(source_file), "-o", str(target)],
                       check=True, capture_output=True, timeout=30)

    def test_prime_intervals(self):
        intervals = [(1, 1), (1, 2), (2, 2), (3, 3), (4, 4), (1, 10), (1, 10000)]
        generator = random.Random(9)
        for _ in range(100):
            first = generator.randint(1, 1000)
            intervals.append((first, first + generator.randint(0, 100)))
        for first, last in intervals:
            expected = expected_primes(first, last)
            for library in self.libraries:
                with self.subTest(first=first, last=last, library=library._name):
                    self.assertEqual(library.prime_count(first, last), expected)

    def test_sieve_large_interval(self):
        self.assertEqual(self.libraries[1].prime_count(1, 1000000), 78498)

    def test_naive_near_integer_limit(self):
        self.assertEqual(self.libraries[0].prime_count(2147483646, 2147483646), 0)
        result = self.run_program("linking", b"2 2147483646 2147483646\n")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"0\n")

    def test_derivative_formulas(self):
        for point in (-5.0, -1.0, 0.0, 1.0, 5.0):
            for step in (-0.1, -0.01, -0.001, 0.1, 0.01, 0.001, 2 ** -24):
                step = as_float(step)
                expected = (
                    (math.cos(point + step) - math.cos(point)) / step,
                    (math.cos(point + step) - math.cos(point - step)) / (2 * step),
                )
                for index, library in enumerate(self.libraries):
                    with self.subTest(point=point, step=step, implementation=index + 1):
                        actual = library.derivative(point, step)
                        self.assertAlmostEqual(actual, as_float(expected[index]), delta=2e-7)

    def test_derivative_accuracy(self):
        exact = -math.sin(1.0)
        for library in self.libraries:
            large_error = abs(library.derivative(1.0, 0.1) - exact)
            small_error = abs(library.derivative(1.0, 0.01) - exact)
            self.assertLess(small_error, large_error / 5)
        forward_error = abs(self.libraries[0].derivative(1.0, 0.1) - exact)
        central_error = abs(self.libraries[1].derivative(1.0, 0.1) - exact)
        self.assertLess(central_error, forward_error)

    def test_invalid_contract_arguments(self):
        for library in self.libraries:
            for first, last in ((0, 10), (-1, 2), (3, 2)):
                ctypes.set_errno(0)
                self.assertEqual(library.prime_count(first, last), -1)
                self.assertEqual(ctypes.get_errno(), errno.EDOM)
            for point, step in ((1, 0), (1, -0.0), (math.inf, 1), (1, math.nan)):
                ctypes.set_errno(0)
                self.assertTrue(math.isnan(library.derivative(point, step)))
                self.assertEqual(ctypes.get_errno(), errno.EDOM)
            ctypes.set_errno(0)
            self.assertTrue(math.isnan(library.derivative(1e30, 0.01)))
            self.assertEqual(ctypes.get_errno(), errno.ERANGE)

    def test_linking_commands(self):
        result = self.run_program("linking", b"1 1 0.1\n2 1 10\n2 1 1\n1 1 -0.1")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stderr, b"")
        lines = result.stdout.splitlines()
        self.assertAlmostEqual(float(lines[0]), self.libraries[0].derivative(1, 0.1), delta=1e-8)
        self.assertEqual(lines[1:3], [b"4", b"0"])
        self.assertAlmostEqual(float(lines[3]), self.libraries[0].derivative(1, -0.1), delta=1e-8)

    def test_repeated_switching(self):
        commands = []
        expected = []
        current = 1
        for _ in range(20):
            commands.extend(["1 0 0.1", "1 0 -0.1", "2 1 10", "0"])
            expected.extend([
                self.libraries[current - 1].derivative(0, 0.1),
                self.libraries[current - 1].derivative(0, -0.1),
                "4",
            ])
            current = 3 - current
            expected.append(f"Library: {current}")
        result = self.run_program("runtime", ("\n".join(commands) + "\n").encode())
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stderr, b"")
        lines = result.stdout.decode().splitlines()
        self.assertEqual(len(lines), len(expected))
        for actual, value in zip(lines, expected):
            if isinstance(value, float):
                self.assertAlmostEqual(float(actual), value, delta=1e-8)
            else:
                self.assertEqual(actual, value)

    def test_invalid_input_and_recovery(self):
        invalid_lines = [
            b"9", b"0 extra", b"1", b"1 2", b"1 2 3 4", b"2 1 10 extra",
            b"1 nan 0.1", b"1 0 inf", b"1 1 0", b"1 1 -0", b"1 1e100 1",
            b"1 1 1e-100", b"1 1x 0.1", b"1 1e30 0.01", b"2 0 10",
            b"2 10 1", b"2 1 2147483648", b"2 -2147483649 1",
            b"2 1 9223372036854775808", b"2 1 -9223372036854775809", b"2 1.5 10", b"2 1 10x",
            b"2 1 10\x00ignored", b"x" * 10000,
        ]
        for program in ("linking", "runtime"):
            for line in invalid_lines:
                with self.subTest(program=program, line=line[:50]):
                    result = self.run_program(program, line + b"\n2 1 10\n")
                    self.assertEqual(result.returncode, 1)
                    self.assertEqual(result.stdout, b"4\n")
                    self.assertTrue(result.stderr)
                    self.assertFalse(result.stderr.rstrip().endswith(b"."))

    def test_linking_rejects_switch(self):
        result = self.run_program("linking", b"0\n2 1 10\n")
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stdout, b"4\n")
        self.assertIn(b"only in runtime", result.stderr)

    def test_empty_input_and_whitespace(self):
        for program in ("linking", "runtime"):
            for data in (b"", b" \n\t\r\n", b"\t2\t1 10\r\n"):
                result = self.run_program(program, data)
                self.assertEqual(result.returncode, 0, result.stderr)
                expected = b""
                if b"2" in data:
                    expected = b"4\n"
                self.assertEqual(result.stdout, expected)

    def test_missing_initial_library(self):
        result = self.run_program("runtime", cwd=self.work)
        self.assertEqual(result.returncode, 1)
        self.assertIn(b"dlopen ./lib/libimplementation1.so", result.stderr)

    def test_missing_next_library_keeps_current(self):
        self.prepare_libraries()
        (self.work / "lib" / "libimplementation2.so").unlink()
        result = self.run_program("runtime", b"0\n1 0 0.1\n2 1 10\n", cwd=self.work)
        self.assertEqual(result.returncode, 1)
        self.assertIn(b"dlopen ./lib/libimplementation2.so", result.stderr)
        lines = result.stdout.splitlines()
        self.assertAlmostEqual(float(lines[0]), self.libraries[0].derivative(0, 0.1), delta=1e-8)
        self.assertEqual(lines[1:], [b"4"])

    def test_invalid_library_file_keeps_current(self):
        self.prepare_libraries()
        (self.work / "lib" / "libimplementation2.so").write_bytes(b"invalid library\n")
        result = self.run_program("runtime", b"0\n2 1 10\n", cwd=self.work)
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stdout, b"4\n")
        self.assertIn(b"dlopen", result.stderr)

    def test_missing_contract_symbols_keep_current(self):
        self.prepare_libraries()
        sources = (
            ("#include \"types.h\"\n"
             "int32_t prime_count(int32_t a, int32_t b) { return b - a; }\n", b"derivative"),
            ("#include \"types.h\"\n"
             "float32_t derivative(float32_t a, float32_t h) { return a + h; }\n", b"prime_count"),
        )
        for source, missing in sources:
            self.compile_library(source)
            result = self.run_program("runtime", b"0\n2 1 10\n", cwd=self.work)
            self.assertEqual(result.returncode, 1)
            self.assertEqual(result.stdout, b"4\n")
            self.assertIn(b"dlsym " + missing, result.stderr)

    def test_linking_runs_from_another_directory(self):
        result = self.run_program("linking", b"2 1 10\n", cwd=self.work)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b"4\n")

    def test_link_dependencies(self):
        if platform.system() == "Darwin":
            command = ["otool", "-L"]
        else:
            command = ["readelf", "-d"]
        first = subprocess.check_output(command + [str(ROOT / "linking")])
        second = subprocess.check_output(command + [str(ROOT / "runtime")])
        self.assertIn(b"libimplementation1.so", first)
        self.assertNotIn(b"libimplementation1.so", second)
        self.assertNotIn(b"libimplementation2.so", second)


if __name__ == "__main__":
    with (ROOT / "tests" / "results.txt").open("w") as stream:
        suite = unittest.defaultTestLoader.loadTestsFromTestCase(LibrariesTests)
        result = unittest.TextTestRunner(stream=stream, verbosity=2).run(suite)
    print((ROOT / "tests" / "results.txt").read_text(), end="")
    raise SystemExit(not result.wasSuccessful())
