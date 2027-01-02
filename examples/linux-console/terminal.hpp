#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace cvm2::console {

struct terminal_size {
    unsigned rows = 24;
    unsigned cols = 80;
    friend bool operator==(terminal_size, terminal_size) = default;
};

terminal_size clamp_size(unsigned rows, unsigned cols) noexcept;
std::string encode_resize(terminal_size size);

// Streaming UART-to-PTY parser. Valid CVM DCS packets are consumed and yielded
// as resize events; every other byte, including malformed/oversized packets,
// is returned unchanged to the guest terminal.
class resize_parser {
public:
    struct result {
        std::string passthrough;
        std::optional<terminal_size> resize;
    };
    result push(std::string_view bytes);
    result finish();
    void reset() noexcept;

private:
    enum class state : std::uint8_t { plain, esc, dcs } state_ = state::plain;
    std::string pending_;
};

// Filters the single internal bridge-ready marker from display output. The
// caller should still record the original UART bytes in FILEOUT and FEED.
class ready_filter {
public:
    struct result { std::string display; bool became_ready = false; };
    result push(char byte);
    std::string finish();
    bool ready() const noexcept { return ready_; }

private:
    std::string pending_;
    bool ready_ = false;
};

std::string xterm_key_sequence(unsigned virtual_key, unsigned modifiers = 0);

class terminal {
public:
    terminal();
    ~terminal();
    terminal(const terminal&) = delete;
    terminal& operator=(const terminal&) = delete;

    bool interactive() const noexcept;
    // Reads all currently available input; false means a redirected input
    // stream reached EOF. An empty string means no input is ready.
    bool read_available(std::string& bytes);
    std::optional<terminal_size> size() const noexcept;
    bool wait_for_input(unsigned timeout_ms) const noexcept;

private:
    struct impl;
    impl* p_;
};

} // namespace cvm2::console
