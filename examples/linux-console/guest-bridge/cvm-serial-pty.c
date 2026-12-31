#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#ifndef TIOCSWINSZ
#error "Linux PTY window-size ioctl is required"
#endif

static const char ready_marker[] = "\033P+CVM;READY\033\\";
static const char resize_prefix[] = "\033P+CVM;W;";
static char pending[65];
static size_t pending_len;
static struct winsize current_size = {24, 80, 0, 0};
static int master_fd = -1;
static int serial_fd = -1;
static pid_t shell_pid = -1;
static struct termios serial_saved;
static int have_serial_saved;
static volatile sig_atomic_t stopping;

static void stop_handler(int sig) { (void)sig; stopping = 1; }

static uint16_t crc16(const unsigned char *s, size_t n) {
    uint16_t crc = 0xffff;
    for (size_t i = 0; i < n; ++i) {
        crc ^= (uint16_t)s[i] << 8;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    return crc;
}

static int write_all(int fd, const char *buf, size_t n) {
    while (n) {
        ssize_t w = write(fd, buf, n);
        if (w > 0) { buf += w; n -= (size_t)w; continue; }
        if (w < 0 && errno == EINTR) continue;
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd p = {fd, POLLOUT, 0};
            int r; do { r = poll(&p, 1, -1); } while (r < 0 && errno == EINTR);
            if (r > 0) continue;
        }
        return -1;
    }
    return 0;
}

static int parse_uint(const char *s, size_t n, unsigned *v) {
    if (!n || n > 4) return 0;
    unsigned x = 0;
    for (size_t i = 0; i < n; ++i) {
        if (s[i] < '0' || s[i] > '9') return 0;
        x = x * 10 + (unsigned)(s[i] - '0');
    }
    *v = x; return 1;
}

static int parse_resize(const char *s, size_t n, unsigned *rows, unsigned *cols) {
    const size_t prefix_n = sizeof(resize_prefix) - 1;
    if (n < prefix_n + 2 || memcmp(s, resize_prefix, prefix_n) != 0 ||
        s[n - 2] != '\033' || s[n - 1] != '\\') return 0;
    const char *body = s + prefix_n;
    size_t body_n = n - prefix_n - 2;
    size_t a = 0;
    while (a < body_n && body[a] != ';') ++a;
    if (a == body_n) return 0;
    size_t second = a + 1;
    while (second < body_n && body[second] != ';') ++second;
    if (second == body_n || body_n - second - 1 != 4) return 0;
    unsigned r, c;
    if (!parse_uint(body, a, &r) || !parse_uint(body + a + 1, second - a - 1, &c)) return 0;
    unsigned expected = 0;
    for (size_t i = second + 1; i < body_n; ++i) {
        const char x = body[i]; expected <<= 4;
        if (x >= '0' && x <= '9') expected |= (unsigned)(x - '0');
        else if (x >= 'A' && x <= 'F') expected |= (unsigned)(x - 'A' + 10);
        else return 0;
    }
    char data[32];
    int len = snprintf(data, sizeof(data), "CVM;W;%.*s", (int)second, body);
    if (len < 0 || crc16((const unsigned char *)data, (size_t)len) != expected) return 0;
    if (r < 1) r = 1;
    if (r > 1000) r = 1000;
    if (c < 1) c = 1;
    if (c > 1000) c = 1000;
    *rows = r; *cols = c; return 1;
}

static int apply_size(unsigned rows, unsigned cols) {
    current_size.ws_row = (unsigned short)rows;
    current_size.ws_col = (unsigned short)cols;
    return ioctl(master_fd, TIOCSWINSZ, &current_size);
}

static int feed_serial_byte(char byte) {
    static int state;
    if (state == 0) {
        if (byte == '\033') { pending[0] = byte; pending_len = 1; state = 1; return 0; }
        return write_all(master_fd, &byte, 1);
    }
    if (state == 1) {
        pending[pending_len++] = byte;
        if (byte == 'P') { state = 2; return 0; }
        if (write_all(master_fd, pending, pending_len) != 0) return -1;
        pending_len = 0; state = 0; return 0;
    }
    pending[pending_len++] = byte;
    if (pending_len >= 2 && pending[pending_len - 2] == '\033' && byte == '\\') {
        unsigned rows, cols;
        if (parse_resize(pending, pending_len, &rows, &cols)) {
            if (apply_size(rows, cols) != 0) return -1;
        } else if (write_all(master_fd, pending, pending_len) != 0) return -1;
        pending_len = 0; state = 0; return 0;
    }
    if (pending_len == sizeof(pending)) {
        if (write_all(master_fd, pending, pending_len) != 0) return -1;
        pending_len = 0; state = 0;
    }
    return 0;
}

static pid_t start_shell(const char *slave_name) {
    pid_t pid = fork();
    if (pid != 0) return pid;
    if (setsid() < 0) _exit(126);
    int slave = open(slave_name, O_RDWR);
    if (slave < 0 || ioctl(slave, TIOCSCTTY, 0) < 0) _exit(126);
    (void)ioctl(slave, TIOCSWINSZ, &current_size);
    if (serial_fd >= 0) close(serial_fd);
    if (master_fd >= 0) close(master_fd);
    (void)dup2(slave, STDIN_FILENO); (void)dup2(slave, STDOUT_FILENO); (void)dup2(slave, STDERR_FILENO);
    if (slave > STDERR_FILENO) close(slave);
    setenv("TERM", "xterm-256color", 1);
    setenv("LANG", "C.UTF-8", 0);
    setenv("HOME", "/root", 1);
    execl("/bin/bash", "-bash", "--login", (char *)NULL);
    _exit(127);
}

static int open_serial(const char *path) {
    int fd = open(path, O_RDWR | O_NOCTTY);
    if (fd < 0) return -1;
    struct termios t;
    if (tcgetattr(fd, &serial_saved) != 0) { close(fd); return -1; }
    have_serial_saved = 1;
    t = serial_saved;
    cfmakeraw(&t); (void)cfsetispeed(&t, B115200); (void)cfsetospeed(&t, B115200);
    t.c_cflag |= CLOCAL | CREAD;
    t.c_cflag &= (tcflag_t)~(CSTOPB | PARENB | CRTSCTS);
    t.c_cflag = (t.c_cflag & (tcflag_t)~CSIZE) | CS8;
    if (tcsetattr(fd, TCSANOW, &t) != 0) { close(fd); return -1; }
    tcflush(fd, TCIOFLUSH);
    return fd;
}

int main(int argc, char **argv) {
    const char *serial_path = argc > 1 ? argv[1] : "/dev/ttyS0";
    serial_fd = open_serial(serial_path);
    if (serial_fd < 0) { perror("cvm-serial-pty: open serial"); return 1; }
    (void)signal(SIGTERM, stop_handler);
    (void)signal(SIGINT, stop_handler);
    master_fd = posix_openpt(O_RDWR | O_NOCTTY);
    if (master_fd < 0 || grantpt(master_fd) != 0 || unlockpt(master_fd) != 0) {
        perror("cvm-serial-pty: open PTY"); goto done;
    }
    char *slave_name = ptsname(master_fd);
    if (!slave_name) { perror("cvm-serial-pty: ptsname"); goto done; }
    int slave = open(slave_name, O_RDWR | O_NOCTTY);
    if (slave < 0) { perror("cvm-serial-pty: configure PTY"); goto done; }
    close(slave); // Keep the PTY's canonical/echo/signal line discipline for Bash.
    (void)apply_size(24, 80);
    shell_pid = start_shell(slave_name);
    if (shell_pid < 0) { perror("cvm-serial-pty: fork shell"); goto done; }
    if (write_all(serial_fd, ready_marker, sizeof(ready_marker) - 1) != 0) goto done;

    for (; !stopping;) {
        struct pollfd fds[2] = {{serial_fd, POLLIN, 0}, {master_fd, POLLIN, 0}};
        int rc; do { rc = poll(fds, 2, 500); } while (rc < 0 && errno == EINTR);
        if (rc < 0) { perror("cvm-serial-pty: poll"); break; }
        if (fds[0].revents & (POLLIN | POLLHUP)) {
            char buf[512]; ssize_t n = read(serial_fd, buf, sizeof(buf));
            if (n > 0) for (ssize_t i = 0; i < n; ++i) if (feed_serial_byte(buf[i]) != 0) goto done;
        }
        if (fds[1].revents & (POLLIN | POLLHUP)) {
            char buf[512]; ssize_t n = read(master_fd, buf, sizeof(buf));
            if (n > 0 && write_all(serial_fd, buf, (size_t)n) != 0) break;
        }
        int status;
        if (shell_pid > 0 && waitpid(shell_pid, &status, WNOHANG) == shell_pid) {
            shell_pid = start_shell(slave_name);
            if (shell_pid < 0) break;
        }
    }
done:
    if (shell_pid > 0) { (void)kill(-shell_pid, SIGHUP); (void)waitpid(shell_pid, NULL, 0); }
    if (master_fd >= 0) close(master_fd);
    if (serial_fd >= 0) {
        if (have_serial_saved) (void)tcsetattr(serial_fd, TCSANOW, &serial_saved);
        close(serial_fd);
    }
    return 1;
}
