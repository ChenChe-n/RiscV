#!/usr/bin/env python3
import pathlib
import sys
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[3]
BRIDGE = ROOT / "examples" / "linux-console" / "guest-bridge"
E2E = ROOT / "tests" / "integration" / "terminal" / "console_e2e.py"
sys.path.insert(0, str(E2E.parent))
from console_e2e_commands import curses_ready_packet, curses_python_source, curses_shell_command


class DelayedWorkerUnitTests(unittest.TestCase):
    def test_generated_curses_program_compiles_with_nested_resize_body(self):
        token = "1234abcd5678ef90"
        source = curses_python_source(token)
        compile(source, "generated-curses-app", "exec")
        self.assertIn("s.keypad(True)", source)
        self.assertIn("curses.KEY_RESIZE", source)
        self.assertIn("E2E_CURSES_RESIZED", source)
        self.assertIn("            resize_seen.append(True)", source)
        self.assertLess(source.index("curses.wrapper(app)"),
                        source.index("print(\"E2E_CURSES_RESIZED\""))
        self.assertLess(source.index("s.getch() != -1"),
                        source.index("sys.stdout.write(bytes.fromhex"))
        self.assertLess(source.index("sys.stdout.write(bytes.fromhex"),
                        source.index("s.timeout(-1)"))
        packet = curses_ready_packet(token)
        self.assertEqual(packet, b"\x1bP+CVM;E2E_CURSES_READY;1234abcd5678ef90\x1b\\")
        command = curses_shell_command(token)
        self.assertIn(packet.hex(), command)
        self.assertNotIn(packet.decode("ascii"), command)

    def test_takeover_runs_in_simple_service_cgroup(self):
        text = (BRIDGE / "cvm-serial-pty-takeover.service").read_text(encoding="utf-8")
        self.assertIn("Type=simple", text)
        self.assertIn("ExecStartPre=/bin/sleep 2", text)
        self.assertIn("ExecStart=/usr/local/sbin/cvm-serial-pty-start-worker", text)

    def test_rollback_runs_in_simple_service_cgroup(self):
        text = (BRIDGE / "cvm-serial-pty-rollback.service").read_text(encoding="utf-8")
        self.assertIn("Type=simple", text)
        self.assertIn("ExecStartPre=/bin/sleep 2", text)
        self.assertIn("ExecStart=/usr/local/sbin/cvm-serial-pty-rollback-worker", text)

    def test_rollback_completion_follows_verified_restore(self):
        text = (BRIDGE / "rollback-worker.sh").read_text(encoding="utf-8")
        for stage in ("stop-bridge", "unmask-original-gettys", "restore-unit-files",
                      "daemon-reload", "restore-tty-shell", "restore-serial-getty",
                      "verify-restored-state"):
            with self.subTest(stage=stage):
                self.assertIn(f"record_stage {stage}", text)
        self.assertIn("rollback-failed stage=%s rc=%s", text)
        self.assertIn("verify_unit tty-shell.service", text)
        self.assertIn("verify_unit serial-getty@ttyS0.service", text)
        self.assertLess(text.index("rollback-restored tty-shell="),
                        text.index("E2E_ROLLBACK_RESTORED"))
        self.assertIn(r"printf '\033P+CVM;E2E_ROLLBACK_RESTORED\033\\' >/dev/ttyS0", text)

    def test_harness_waits_for_rollback_completion_and_shell_handshake(self):
        text = E2E.read_text(encoding="utf-8")
        self.assertIn("ROLLBACK_COMPLETION_TIMEOUT = 360", text)
        completion = text.index("executed rollback completion DCS")
        handshake = text.index("rollback_shell_ready = False")
        state_check = text.index("rollback_check = (")
        self.assertLess(completion, handshake)
        self.assertLess(handshake, state_check)
        self.assertIn("secrets.token_hex(8)", text[handshake:state_check])
        self.assertIn("for attempt in range(5)", text[handshake:state_check])
        self.assertNotIn("rollback to tty-shell root login prompt", text)

    def test_harness_waits_for_late_ready_and_bounds_timeout_diagnostics(self):
        text = E2E.read_text(encoding="utf-8")
        for marker in ("E2E_STAGED_IDENTITY_OK", "E2E_INSTALL_SCHEDULED",
                       "E2E_LIVE_DIAGNOSTICS_DONE", "E2E_ROLLBACK_SCHEDULED",
                       "E2E_ROLLBACK_RESTORED"):
            with self.subTest(marker=marker):
                self.assertIn(marker, text)
        self.assertIn("BRIDGE_READY_TIMEOUT = 360", text)
        self.assertIn('"E2E_INSTALL_SCHEDULED"', text)
        self.assertIn('BRIDGE_READY_TIMEOUT, "guest bridge readiness DCS marker"', text)
        self.assertIn("timeout 3s systemctl show cvm-serial-pty-takeover.service", text)
        self.assertIn("timeout 4s journalctl -b --no-pager -n 30", text)
        self.assertIn('run_command(command, "E2E_LIVE_DIAGNOSTICS_DONE", 25)', text)


if __name__ == "__main__":
    unittest.main()
