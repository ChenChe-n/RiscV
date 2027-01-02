#include "terminal.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#ifdef _WIN32
#include <fcntl.h>
#endif
#include <limits>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <conio.h>
#include <io.h>
#else
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace cvm2::console {
namespace {
constexpr std::string_view ready_marker = "\x1bP+CVM;READY\x1b\\";
constexpr std::string_view resize_prefix = "\x1bP+CVM;W;";

unsigned crc16(std::string_view s) noexcept {
    unsigned crc = 0xffff;
    for (unsigned char c : s) {
        crc ^= static_cast<unsigned>(c) << 8;
        for (int bit = 0; bit != 8; ++bit)
            crc = (crc & 0x8000) ? ((crc << 1) ^ 0x1021) & 0xffff : (crc << 1) & 0xffff;
    }
    return crc;
}

bool parse_uint(std::string_view s, unsigned& value) noexcept {
    if (s.empty() || s.size() > 4) return false;
    value = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + static_cast<unsigned>(c - '0');
    }
    return true;
}

bool parse_resize(std::string_view packet, terminal_size& size) noexcept {
    constexpr std::string_view st = "\x1b\\";
    if (!packet.starts_with(resize_prefix) || !packet.ends_with(st)) return false;
    packet.remove_prefix(resize_prefix.size());
    packet.remove_suffix(st.size());
    const auto a = packet.find(';');
    const auto b = a == packet.npos ? packet.npos : packet.find(';', a + 1);
    if (a == packet.npos || b == packet.npos || packet.find(';', b + 1) != packet.npos) return false;
    unsigned rows = 0, cols = 0;
    if (!parse_uint(packet.substr(0, a), rows) || !parse_uint(packet.substr(a + 1, b - a - 1), cols)) return false;
    const auto check = packet.substr(b + 1);
    if (check.size() != 4) return false;
    unsigned supplied = 0;
    for (char c : check) {
        supplied <<= 4;
        if (c >= '0' && c <= '9') supplied |= static_cast<unsigned>(c - '0');
        else if (c >= 'A' && c <= 'F') supplied |= static_cast<unsigned>(c - 'A' + 10);
        else return false;
    }
    const auto data = packet.substr(0, b);
    if (crc16(std::string("CVM;W;") + std::string(data)) != supplied) return false;
    size = clamp_size(rows, cols);
    return true;
}

} // namespace

terminal_size clamp_size(unsigned rows, unsigned cols) noexcept {
    return {std::clamp(rows, 1u, 1000u), std::clamp(cols, 1u, 1000u)};
}

std::string encode_resize(terminal_size size) {
    size = clamp_size(size.rows, size.cols);
    const std::string body = "W;" + std::to_string(size.rows) + ";" + std::to_string(size.cols);
    const std::string crc_data = "CVM;" + body;
    char check[5];
    std::snprintf(check, sizeof check, "%04X", crc16(crc_data));
    return std::string(resize_prefix) + std::to_string(size.rows) + ";" +
           std::to_string(size.cols) + ";" + check + "\x1b\\";
}

resize_parser::result resize_parser::push(std::string_view bytes) {
    result out;
    for (char c : bytes) {
        if (state_ == state::plain) {
            if (c == '\x1b') { pending_ = c; state_ = state::esc; }
            else out.passthrough.push_back(c);
        } else if (state_ == state::esc) {
            pending_.push_back(c);
            if (c == 'P') state_ = state::dcs;
            else { out.passthrough += pending_; pending_.clear(); state_ = state::plain; }
        } else {
            pending_.push_back(c);
            if (pending_.size() > 64) {
                out.passthrough += pending_; pending_.clear(); state_ = state::plain;
            } else if (pending_.size() >= 2 && pending_[pending_.size() - 2] == '\x1b' && c == '\\') {
                terminal_size s;
                if (parse_resize(pending_, s)) out.resize = s;
                else out.passthrough += pending_;
                pending_.clear(); state_ = state::plain;
            }
        }
    }
    return out;
}

resize_parser::result resize_parser::finish() {
    result out; out.passthrough = std::move(pending_); reset(); return out;
}
void resize_parser::reset() noexcept { pending_.clear(); state_ = state::plain; }

ready_filter::result ready_filter::push(char byte) {
    result out;
    if (ready_) { out.display.push_back(byte); return out; }
    pending_.push_back(byte);
    while (!pending_.empty() && !ready_marker.starts_with(pending_)) {
        out.display.push_back(pending_.front());
        pending_.erase(0, 1);
    }
    if (pending_ == ready_marker) { pending_.clear(); ready_ = true; out.became_ready = true; }
    return out;
}
std::string ready_filter::finish() { std::string out = std::move(pending_); pending_.clear(); return out; }

std::string xterm_key_sequence(unsigned key, unsigned mod) {
    const unsigned m = mod ? mod + 1 : 1;
    const char* final = nullptr;
    switch (key) {
    case 0x25: final = "D"; break; case 0x26: final = "A"; break;
    case 0x27: final = "C"; break; case 0x28: final = "B"; break;
    }
    if (final) return mod ? "\x1b[1;" + std::to_string(m) + final : std::string("\x1b[") + final;
    unsigned code = 0;
    if (key == 0x24 || key == 0x23)
        return mod ? "\x1b[1;" + std::to_string(m) + (key == 0x24 ? "H" : "F")
                   : (key == 0x24 ? "\x1b[H" : "\x1b[F");
    switch (key) { case 0x21: code=5; break; case 0x22: code=6; break;
        case 0x2d: code=2; break; case 0x2e: code=3; break;
        default: break; }
    if (key >= 0x70 && key <= 0x73) {
        const char fn = static_cast<char>('P' + (key - 0x70));
        return mod ? "\x1b[1;" + std::to_string(m) + fn : std::string("\x1bO") + fn;
    }
    switch (key) { case 0x74: code=15; break; case 0x75: code=17; break;
        case 0x76: code=18; break; case 0x77: code=19; break; case 0x78: code=20; break;
        case 0x79: code=21; break; case 0x7a: code=23; break; case 0x7b: code=24; break; default: break; }
    if (code == 0) return {};
    if (key >= 0x21 && key <= 0x2e) return mod ? "\x1b[" + std::to_string(code) + ";" + std::to_string(m) + "~" : "\x1b[" + std::to_string(code) + "~";
    return mod ? "\x1b[" + std::to_string(code) + ";" + std::to_string(m) + "~" : "\x1b[" + std::to_string(code) + "~";
}

struct terminal::impl {
    bool interactive = false;
#ifdef _WIN32
    HANDLE in = INVALID_HANDLE_VALUE, out = INVALID_HANDLE_VALUE;
    DWORD in_mode = 0, out_mode = 0, cp = 0;
    bool have_in_mode = false, have_out_mode = false, have_cp = false, vt_input = false;
    DWORD in_type = FILE_TYPE_UNKNOWN;
    int stdout_mode = -1;
#else
    int fd = STDIN_FILENO;
    int size_fd = STDIN_FILENO;
    termios saved{};
    bool have_termios = false;
#endif
};

terminal::terminal() : p_(new impl) {
#ifdef _WIN32
    p_->in = GetStdHandle(STD_INPUT_HANDLE); p_->out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (p_->in != INVALID_HANDLE_VALUE) p_->in_type = GetFileType(p_->in);
    p_->have_in_mode = p_->in != INVALID_HANDLE_VALUE && GetConsoleMode(p_->in, &p_->in_mode);
    p_->have_out_mode = p_->out != INVALID_HANDLE_VALUE && GetConsoleMode(p_->out, &p_->out_mode);
    if (p_->have_out_mode) {
        p_->cp = GetConsoleOutputCP(); p_->have_cp = p_->cp != 0;
        SetConsoleOutputCP(CP_UTF8);
        SetConsoleMode(p_->out, p_->out_mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN);
    }
    p_->stdout_mode = _setmode(_fileno(stdout), _O_BINARY);
    if (p_->have_in_mode && p_->have_out_mode) {
        DWORD mode = p_->in_mode & ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT | ENABLE_QUICK_EDIT_MODE);
        mode |= ENABLE_EXTENDED_FLAGS;
        p_->vt_input = SetConsoleMode(p_->in, mode | ENABLE_VIRTUAL_TERMINAL_INPUT) != 0;
        if (!p_->vt_input) SetConsoleMode(p_->in, mode | ENABLE_WINDOW_INPUT);
    }
    p_->interactive = p_->have_in_mode && p_->have_out_mode;
#else
    if (!isatty(p_->fd) && isatty(STDOUT_FILENO)) p_->size_fd = STDOUT_FILENO;
    if (isatty(p_->fd) && tcgetattr(p_->fd, &p_->saved) == 0) {
        termios raw = p_->saved;
        raw.c_iflag &= static_cast<tcflag_t>(~(BRKINT | ICRNL | INPCK | ISTRIP | IXON));
        raw.c_oflag &= static_cast<tcflag_t>(~OPOST);
        raw.c_cflag |= CS8;
        raw.c_lflag &= static_cast<tcflag_t>(~(ECHO | ICANON | IEXTEN | ISIG));
        raw.c_cc[VMIN] = 0; raw.c_cc[VTIME] = 0;
        if (tcsetattr(p_->fd, TCSAFLUSH, &raw) == 0) { p_->have_termios = true; p_->interactive = true; }
    }
#endif
}

terminal::~terminal() {
#ifdef _WIN32
    if (p_->have_in_mode) SetConsoleMode(p_->in, p_->in_mode);
    if (p_->have_out_mode) SetConsoleMode(p_->out, p_->out_mode);
    if (p_->have_cp) SetConsoleOutputCP(p_->cp);
    if (p_->stdout_mode >= 0) _setmode(_fileno(stdout), p_->stdout_mode);
#else
    if (p_->have_termios) tcsetattr(p_->fd, TCSAFLUSH, &p_->saved);
#endif
    delete p_;
}
bool terminal::interactive() const noexcept { return p_->interactive; }

bool terminal::read_available(std::string& bytes) {
    bytes.clear();
#ifdef _WIN32
    if (!p_->have_in_mode) {
        if (p_->in_type == FILE_TYPE_PIPE) {
            DWORD available = 0;
            if (!PeekNamedPipe(p_->in, nullptr, 0, nullptr, &available, nullptr)) return false;
            if (available == 0) return true;
            char b[256]; DWORD n = 0;
            if (!ReadFile(p_->in, b, std::min<DWORD>(available, sizeof b), &n, nullptr)) return false;
            bytes.assign(b, b + n);
        } else {
            const int fd = _fileno(stdin);
            if (fd < 0) return false;
            if (p_->in_type == FILE_TYPE_DISK || _kbhit()) {
                char b[256]; int n = _read(fd, b, sizeof b);
                if (n > 0) bytes.assign(b, b + n); else if (n == 0) return false;
            }
        }
        return true;
    }
    if (p_->vt_input) {
        DWORD available = 0;
        if (!GetNumberOfConsoleInputEvents(p_->in, &available) || available == 0) return true;
        char buf[256]; DWORD n = 0;
        if (ReadFile(p_->in, buf, sizeof buf, &n, nullptr) && n) bytes.assign(buf, buf + n);
        return true;
    }
    DWORD count = 0;
    if (!GetNumberOfConsoleInputEvents(p_->in, &count) || count == 0) return true;
    std::array<INPUT_RECORD, 128> records{}; DWORD got = 0;
    if (!ReadConsoleInputW(p_->in, records.data(), std::min<DWORD>(count, records.size()), &got)) return true;
    for (DWORD i = 0; i < got; ++i) if (records[i].EventType == KEY_EVENT) {
        const auto& k = records[i].Event.KeyEvent; if (!k.bKeyDown) continue;
        unsigned mod = 0; const DWORD st = k.dwControlKeyState;
        if (st & SHIFT_PRESSED) mod |= 1;
        if (st & (LEFT_ALT_PRESSED|RIGHT_ALT_PRESSED)) mod |= 2;
        if (st & (LEFT_CTRL_PRESSED|RIGHT_CTRL_PRESSED)) mod |= 4;
        auto seq = xterm_key_sequence(k.wVirtualKeyCode, mod);
        if (!seq.empty()) { for (WORD r=0; r<k.wRepeatCount; ++r) bytes += seq; continue; }
        wchar_t wc = k.uChar.UnicodeChar;
        if (wc) {
            char utf8[4]; int n = WideCharToMultiByte(CP_UTF8, 0, &wc, 1, utf8, sizeof utf8, nullptr, nullptr);
            for (int r=0; r<k.wRepeatCount && n>0; ++r) bytes.append(utf8, n);
        }
    }
    return true;
#else
    pollfd p{p_->fd, POLLIN, 0}; int ready;
    do { ready = ::poll(&p, 1, 0); } while (ready < 0 && errno == EINTR);
    if (ready <= 0) return true;
    char buf[256]; ssize_t n;
    do { n = ::read(p_->fd, buf, sizeof buf); } while (n < 0 && errno == EINTR);
    if (n == 0) return false;
    if (n > 0) bytes.assign(buf, static_cast<std::size_t>(n));
    return true;
#endif
}

std::optional<terminal_size> terminal::size() const noexcept {
#ifdef _WIN32
    if (!p_->have_out_mode) return std::nullopt;
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (!GetConsoleScreenBufferInfo(p_->out, &info)) return std::nullopt;
    return clamp_size(static_cast<unsigned>(info.srWindow.Bottom-info.srWindow.Top+1),
                      static_cast<unsigned>(info.srWindow.Right-info.srWindow.Left+1));
#else
    winsize ws{};
    if (ioctl(p_->size_fd, TIOCGWINSZ, &ws) != 0 || ws.ws_row == 0 || ws.ws_col == 0) return std::nullopt;
    return clamp_size(ws.ws_row, ws.ws_col);
#endif
}

bool terminal::wait_for_input(unsigned ms) const noexcept {
#ifdef _WIN32
    if (p_->have_in_mode) {
        DWORD count = 0; if (GetNumberOfConsoleInputEvents(p_->in, &count) && count) return true;
        Sleep(ms); return false;
    }
    Sleep(ms); return _kbhit() != 0;
#else
    pollfd p{p_->fd, POLLIN, 0}; int r;
    do { r = ::poll(&p, 1, static_cast<int>(ms)); } while (r < 0 && errno == EINTR);
    return r > 0 && (p.revents & POLLIN);
#endif
}

} // namespace cvm2::console
