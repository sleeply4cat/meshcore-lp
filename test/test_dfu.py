"""Exercise tools/dfu.py without accessing USB hardware."""
import sys
from pathlib import Path
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import dfu


def port(node, sn, location, pid=0x00B3, iface="nRF Serial"):
    return SimpleNamespace(device=node, vid=0x239A, pid=pid, serial_number=sn,
                           location=location, interface=iface)


class TestDFU(unittest.TestCase):
    def setUp(self):
        self.app = port("/dev/ttyACM1", "A", "1-2:1.0", 0x8029)
        self.other = port("/dev/ttyACM0", "B", "1-3:1.0")
        self.boot = port("/dev/ttyACM2", "A", "1-2:1.1")
        ports = patch.object(dfu.list_ports, "comports")
        self.ports = ports.start()
        self.addCleanup(ports.stop)

    def test_auto_requires_one_board(self):
        self.ports.return_value = [self.app]
        self.assertEqual(dfu.select_target("auto"), self.app)
        self.ports.return_value = [self.app, self.other]
        with self.assertRaisesRegex(SystemExit, "set PORT"):
            dfu.select_target("auto")

    def test_port_and_renumbering(self):
        self.ports.return_value = [self.other, self.app]
        with patch.object(dfu.os.path, "realpath", side_effect=lambda p: self.app.device if p == "by-id" else p):
            target = dfu.identity(dfu.select_target("by-id"))
        self.assertIsNone(dfu.find_boot(target))
        self.ports.return_value = [self.other, self.boot]
        self.assertEqual(dfu.find_boot(target), self.boot.device)

    def test_missing_or_ambiguous(self):
        self.ports.return_value = [self.other, port("no-id", None, None)]
        for name in ["missing", "no-id"]:
            with self.assertRaises(SystemExit):
                dfu.select_target(name)
        self.ports.return_value = [self.boot, port("duplicate", "A", "1-2")]
        with self.assertRaises(SystemExit):
            dfu.find_boot(dfu.identity(self.app))

    def test_matching_requires_all_available_identifiers(self):
        self.ports.return_value = [port("moved", "A", "1-3"), port("replaced", "B", "1-2")]
        self.assertIsNone(dfu.find_boot(dfu.identity(self.app)))
        self.assertEqual(dfu.find_boot((None, "1-2")), "replaced")
        self.assertEqual(dfu.find_boot(("A", "")), "moved")

    def test_shared_pid(self):
        self.assertFalse(dfu.is_boot(port("arduino", "A", "1-2", iface="TinyUSB Serial")))
        self.assertTrue(dfu.is_boot(self.boot))

    @patch("builtins.print")
    @patch.object(dfu.subprocess, "run")
    @patch.object(dfu.time, "sleep")
    @patch.object(dfu.shutil, "which", return_value="adafruit-nrfutil")
    @patch.object(sys, "argv", ["dfu.py", "/dev/ttyACM2", __file__])
    def test_retry_after_disconnect(self, which, sleep, run, output):
        self.ports.side_effect = [[self.boot], [self.boot], [self.other]]
        run.return_value = SimpleNamespace(returncode=0, stdout="Failed to upgrade target\n")
        with self.assertRaisesRegex(SystemExit, "disappeared"):
            dfu.main()
        run.assert_called_once()
        self.assertIn(self.boot.device, run.call_args.args[0])


if __name__ == "__main__":
    unittest.main()
