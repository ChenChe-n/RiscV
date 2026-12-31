#include "framework/framework.hpp"
#include "terminal.hpp"

using cvm2test::check;
using cvm2test::check_eq;

CVMT_CASE(terminal_resize_codec_clamps_and_round_trips) {
    using namespace cvm2::console;
    const auto frame = encode_resize({1200, 0});
    resize_parser parser;
    resize_parser::result result;
    for (char c : frame) {
        auto one = parser.push(std::string_view(&c, 1));
        if (one.resize) result.resize = one.resize;
        check(one.passthrough.empty(), "valid frame has no PTY bytes");
    }
    check(result.resize.has_value(), "valid frame produces resize");
    check_eq(result.resize->rows, 1000u, "rows clamp to upper bound");
    check_eq(result.resize->cols, 1u, "columns clamp to lower bound");
    check(clamp_size(0, 1001) == terminal_size{1, 1000}, "size clamp bounds both dimensions");
}

CVMT_CASE(terminal_resize_parser_preserves_invalid_and_partial_packets) {
    using namespace cvm2::console;
    resize_parser parser;
    const std::string ordinary = "x\x1b[31mhello\x1b[0m";
    auto a = parser.push(ordinary);
    check_eq(a.passthrough, ordinary, "ordinary ANSI remains unchanged");
    check(!a.resize, "ordinary ANSI is not a resize");

    auto b = parser.push("\x1bP+CVM;W;24;80;0000\x1b\\tail");
    check(!b.resize, "bad checksum is rejected");
    check_eq(b.passthrough, "\x1bP+CVM;W;24;80;0000\x1b\\tail", "invalid frame passes unchanged");

    auto c = parser.push("\x1bP+CVM;W;24");
    check(c.passthrough.empty(), "partial frame is buffered");
    auto d = parser.finish();
    check_eq(d.passthrough, "\x1bP+CVM;W;24", "unfinished frame passes unchanged at end");

    const std::string oversized = "\x1bP" + std::string(70, 'Q');
    auto e = parser.push(oversized);
    check_eq(e.passthrough, oversized, "oversized private sequence is forwarded unchanged");
}

CVMT_CASE(terminal_ready_filter_hides_only_exact_marker) {
    using namespace cvm2::console;
    ready_filter filter;
    const std::string prefix = "prompt\x1bP+CVM;REA";
    std::string shown;
    for (char c : prefix) shown += filter.push(c).display;
    check_eq(shown, "prompt", "partial readiness marker stays hidden");
    const std::string suffix = "DY\x1b\\more";
    bool became = false;
    for (char c : suffix) { auto r = filter.push(c); shown += r.display; became |= r.became_ready; }
    check(became, "ready transition is reported");
    check(filter.ready(), "filter records ready state");
    check_eq(shown, "promptmore", "exact marker is hidden and following output is shown");
}

CVMT_CASE(terminal_key_encoder_emits_xterm_sequences) {
    using cvm2::console::xterm_key_sequence;
    check_eq(xterm_key_sequence(0x26), "\x1b[A", "Up mapping");
    check_eq(xterm_key_sequence(0x25, 1), "\x1b[1;2D", "Shift-Left mapping");
    check_eq(xterm_key_sequence(0x24), "\x1b[H", "Home mapping");
    check_eq(xterm_key_sequence(0x23, 4), "\x1b[1;5F", "Ctrl-End mapping");
    check_eq(xterm_key_sequence(0x2e), "\x1b[3~", "Delete mapping");
    check_eq(xterm_key_sequence(0x21), "\x1b[5~", "PageUp mapping");
    check_eq(xterm_key_sequence(0x22), "\x1b[6~", "PageDown mapping");
    check_eq(xterm_key_sequence(0x2d), "\x1b[2~", "Insert mapping");
    check_eq(xterm_key_sequence(0x70), "\x1bOP", "F1 mapping");
    check_eq(xterm_key_sequence(0x73), "\x1bOS", "F4 mapping");
    check_eq(xterm_key_sequence(0x74), "\x1b[15~", "F5 mapping");
    check_eq(xterm_key_sequence(0x7b), "\x1b[24~", "F12 mapping");
    check_eq(xterm_key_sequence(0x7b, 2), "\x1b[24;3~", "Alt-F12 mapping");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
