import os
import queue
import signal
import subprocess
import threading
import time
import unittest


class NetworkTest(unittest.TestCase):
    def setUp(self):
        self.process = subprocess.Popen(
            ["./controller"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            text=True, bufsize=1
        )
        self.lines = queue.Queue()
        self.reader = threading.Thread(target=self.read_lines, daemon=True)
        self.reader.start()
        self.addCleanup(self.close)

    def read_lines(self):
        for line in self.process.stdout:
            self.lines.put(line.rstrip("\n"))

    def close(self):
        self.process.stdin.close()
        try:
            self.assertEqual(self.process.wait(timeout=6), 0)
        finally:
            if self.process.poll() is None:
                self.process.kill()
                self.process.wait()
            self.reader.join(timeout=2)
            self.process.stdout.close()

    def send(self, command):
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()

    def reply(self):
        return self.lines.get(timeout=5)

    def check(self, command, expected):
        self.send(command)
        self.assertEqual(self.reply(), expected)

    def create(self, node):
        self.send(f"create {node} -1")
        response = self.reply()
        self.assertRegex(response, r"^Ok: [1-9][0-9]*$")
        return int(response.split()[1])

    def test_dictionary_and_removal(self):
        for node in range(1, 8):
            self.create(node)
            self.check(f"exec {node} Key {node}", f"Ok:{node}")
        self.check("create 3 999", "Error: Already exists")
        self.check("exec 3 Missing", "Ok:3: 'Missing' not found")
        self.check("exec 6 Key -9223372036854775808", "Ok:6")
        self.check("exec 6 Key", "Ok:6: -9223372036854775808")
        self.check("exec 2 bad_key", "Error:2: Invalid arguments")
        self.check("exec 2 Key 9223372036854775808", "Error:2: Invalid arguments")
        self.check("remove 2", "Ok")
        self.check("remove 1", "Ok")
        self.check("exec 3 Key", "Ok:3: 3")
        self.check("exec 5 Key", "Ok:5: 5")
        self.check("exec 6 Key", "Ok:6: -9223372036854775808")
        self.check("exec 7 Key", "Ok:7: 7")
        self.check("exec 2 Key", "Error:2: Not found")
        self.check("ping 1", "Error: Not found")
        self.create(2)
        self.check("exec 2 Key", "Ok:2: 'Key' not found")
        self.check("heartbit 0", "Error: Invalid interval")

    def test_process_lifecycle(self):
        for node in (10, 12):
            self.send(f"create {node} 999")
            reply = self.reply()
            self.assertRegex(reply, r"^Ok: [1-9][0-9]*$")
            pid = int(reply.split()[1])
            os.kill(pid, 0)
        self.check("exec 10 MyVar 5", "Ok:10")
        self.check("exec 12 MyVar", "Ok:12: 'MyVar' not found")
        self.check("exec 10 MyVar", "Ok:10: 5")
        self.check("remove 12", "Ok")
        with self.assertRaises(ProcessLookupError):
            os.kill(pid, 0)
        self.check("remove 12", "Error: Not found")
        self.check("exec 10 MyVar", "Ok:10: 5")

    def test_dictionary_growth(self):
        self.create(-7)
        keys = [f"Key{i:02}" for i in reversed(range(20))]
        keys.append("A" * 8192)
        for value, key in enumerate(keys):
            self.check(f"exec -7 {key} {value}", "Ok:-7")
        self.check("exec -7 Key07 -42", "Ok:-7")
        for value, key in enumerate(keys):
            expected = -42 if key == "Key07" else value
            self.check(f"exec -7 {key}", f"Ok:-7: {expected}")

    def test_failure_and_async(self):
        pids = [self.create(node) for node in range(1, 6)]
        self.check("heartbit 250", "Ok")
        time.sleep(1.25)
        os.kill(pids[1], signal.SIGKILL)
        self.assertEqual({self.reply(), self.reply()}, {
            "Heartbit: node 2 is unavailable now",
            "Heartbit: node 4 is unavailable now"
        })
        self.send("exec 4 Key\nexec 5 Key 42")
        self.assertEqual(self.reply(), "Ok:5")
        self.assertEqual(self.reply(), "Error:4: Node is unavailable")
        self.check("ping 1", "Ok: 1")
        self.check("ping 2", "Ok: 0")
        self.check("remove 4", "Error: Node is unavailable")
        self.check("create 6", "Error: Parent is unavailable")
        self.check("exec 5 Key", "Ok:5: 42")


if __name__ == "__main__":
    unittest.main(verbosity=2)
