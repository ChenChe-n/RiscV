#include <cstdio>
#include <string>

#include "terminal.hpp"

int main() {
    cvm2::console::terminal term;
    auto report_size = [&] {
        const auto size = term.size().value_or(cvm2::console::terminal_size{});
        std::printf("SIZE=%u,%u\n", size.rows, size.cols);
        std::fflush(stdout);
    };
    report_size();
    for (;;) {
        std::string input;
        if (!term.read_available(input)) return 2;
        for (unsigned char byte : input) {
            if (byte == 'q') return 0;
            if (byte == 'r') report_size();
            else std::printf("BYTE=%02x\n", byte);
        }
        std::fflush(stdout);
        term.wait_for_input(50);
    }
}
