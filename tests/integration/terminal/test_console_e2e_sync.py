#!/usr/bin/env python3
import unittest

from console_e2e_sync import has_complete_line, prompt_present, stopped_job_line


class CompleteLineTests(unittest.TestCase):
    def test_prompt_mode_carriage_return_prefix(self):
        self.assertTrue(has_complete_line(b"\rTOKEN\r\n", b"TOKEN"))

    def test_bracketed_paste_disable_then_carriage_return(self):
        self.assertTrue(has_complete_line(b"\x1b[?2004l\rTOKEN\r\n", b"TOKEN"))

    def test_multiple_leading_csi_sequences(self):
        data = b"\x1b[0m\x1b[?2004h\x1b[?2004l\rTOKEN\r\n"
        self.assertTrue(has_complete_line(data, b"TOKEN"))

    def test_pass12_curses_restoration_controls(self):
        data = (b"\x1b[?1049l\x1b[23;0;0t\r\x1b[?1l\x1b>E2E_CURSES_RESIZED\r\n"
                b"E2E_CURSES_DONE\r\n")
        self.assertTrue(has_complete_line(data, b"E2E_CURSES_RESIZED"))

    def test_leading_two_byte_escape_sequences(self):
        self.assertTrue(has_complete_line(b"\x1b>E2E\r\n", b"E2E"))
        self.assertTrue(has_complete_line(b"\x1b=E2E\r\n", b"E2E"))
        self.assertFalse(has_complete_line(b"\x1b>echo E2E\r\n", b"E2E"))
        self.assertFalse(has_complete_line(b"\x1b>XE2E\r\n", b"E2E"))
        self.assertFalse(has_complete_line(b"\x1b>E2EX\r\n", b"E2E"))
        self.assertFalse(has_complete_line(b"\x1bXE2E\r\n", b"E2E"))

    def test_newline_prefix(self):
        self.assertTrue(has_complete_line(b"\nTOKEN\r\n", b"TOKEN"))

    def test_bare_line(self):
        self.assertTrue(has_complete_line(b"TOKEN\r\n", b"TOKEN"))

    def test_embedded_echo_does_not_match(self):
        data = b"root# echo TOKEN; printf ok\r\n"
        self.assertFalse(has_complete_line(data, b"TOKEN"))
        self.assertFalse(has_complete_line(b"\x1b[?2004l\rroot# echo TOKEN; printf ok\r\n", b"TOKEN"))

    def test_prefix_and_suffix_do_not_match(self):
        self.assertFalse(has_complete_line(b"XTOKEN\r\nTOKENX\r\n", b"TOKEN"))

    def test_blank_lines_are_ignored(self):
        self.assertFalse(has_complete_line(b"\r\n\n", b"TOKEN"))
        self.assertTrue(has_complete_line(b"\r\nTOKEN\r\n\r\n", b"TOKEN"))

    def test_prompt_must_be_current_unterminated_suffix(self):
        prompt = b"root@localhost:~# "
        self.assertTrue(prompt_present(b"\x1b[?2004h" + prompt, prompt))
        self.assertFalse(prompt_present(b"\r\n" + prompt + b"echo later\r\n", prompt))

    def test_stopped_job_status_line(self):
        self.assertTrue(stopped_job_line(b"\r[1]+  Stopped                 sleep 5\r\n"))
        self.assertFalse(stopped_job_line(b"echo Stopped\r\n"))

    def test_pass5_uart_filein_fragment(self):
        captured = (b"\x1b[?2004hroot@localhost:~# echo E2E_FILEIN_OK; printf done\r\n"
                    b"\x1b[?2004l\rE2E_FILEIN_OK\r\nE2E_FILEIN_COMMAND_DONE\r\n")
        self.assertTrue(has_complete_line(captured, b"E2E_FILEIN_OK"))
        self.assertFalse(has_complete_line(captured, b"E2E_FILEIN_OK;"))

    def test_captured_guest_markers(self):
        captured = (b"\x1b[?2004l\rE2E_TERM=xterm-256color\r\n"
                    b"\x1b[0m\rE2E_APT_UPDATE_OK\r\n"
                    b"\x1b[?2004l\rE2E_CURSES_RESIZED\r\n"
                    b"E2E_ROLLBACK_STATES_OK\r\n")
        for marker in (b"E2E_TERM=xterm-256color", b"E2E_APT_UPDATE_OK",
                       b"E2E_CURSES_RESIZED", b"E2E_ROLLBACK_STATES_OK"):
            with self.subTest(marker=marker):
                self.assertTrue(has_complete_line(captured, marker))


if __name__ == "__main__":
    unittest.main()
