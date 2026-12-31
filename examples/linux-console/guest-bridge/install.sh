#!/bin/sh
set -eu
if [ "$(id -u)" -ne 0 ]; then echo "run as root" >&2; exit 1; fi
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
binary=${1:-"$here/cvm-serial-pty"}
if [ ! -x "$binary" ]; then echo "missing executable helper: $binary (run build.sh first)" >&2; exit 1; fi
backup=/root/cvm-serial-pty-backup
status=/var/log/cvm-serial-pty-status.log
stage=initialize
record_failure() {
    rc=$?
    if [ "$rc" -ne 0 ]; then
        printf '%s install-failed rc=%s at=%s\n' "$(date -Is)" "$rc" "$stage" >>"$status"
        printf 'E2E_INSTALL_FAILED rc=%s stage=%s\n' "$rc" "$stage"
    fi
}
trap record_failure EXIT
printf '%s install-requested %s\n' "$(date -Is)" "${binary}" >>"$status"
stage=backup-getty-state
mkdir -p "$backup"
if [ ! -e "$backup/installed.marker" ]; then
    systemctl is-enabled tty-shell.service >"$backup/tty-shell.enabled" 2>&1 || true
    systemctl is-active tty-shell.service >"$backup/tty-shell.active" 2>&1 || true
    systemctl is-enabled serial-getty@ttyS0.service >"$backup/serial-getty.enabled" 2>&1 || true
    systemctl is-active serial-getty@ttyS0.service >"$backup/serial-getty.active" 2>&1 || true
    [ ! -e /etc/systemd/system/tty-shell.service ] || cp -a /etc/systemd/system/tty-shell.service "$backup/tty-shell.service"
    [ ! -e /etc/systemd/system/serial-getty@ttyS0.service ] || cp -a /etc/systemd/system/serial-getty@ttyS0.service "$backup/serial-getty@ttyS0.service"
    [ ! -e /etc/systemd/system/tty-shell.service.d ] || cp -a /etc/systemd/system/tty-shell.service.d "$backup/tty-shell.service.d"
    [ ! -e /etc/systemd/system/serial-getty@ttyS0.service.d ] || cp -a /etc/systemd/system/serial-getty@ttyS0.service.d "$backup/serial-getty@ttyS0.service.d"
    touch "$backup/installed.marker"
fi
stage=install-files
install -D -m 0755 "$binary" /usr/local/sbin/cvm-serial-pty
install -D -m 0644 "$here/cvm-serial-pty.service" /etc/systemd/system/cvm-serial-pty.service
install -D -m 0755 "$here/start-worker.sh" /usr/local/sbin/cvm-serial-pty-start-worker
install -D -m 0644 "$here/cvm-serial-pty-takeover.service" /etc/systemd/system/cvm-serial-pty-takeover.service
install -D -m 0755 "$here/rollback-worker.sh" /usr/local/sbin/cvm-serial-pty-rollback-worker
install -D -m 0644 "$here/cvm-serial-pty-rollback.service" /etc/systemd/system/cvm-serial-pty-rollback.service
test -s /usr/local/sbin/cvm-serial-pty
test -s /etc/systemd/system/cvm-serial-pty.service
test -s /usr/local/sbin/cvm-serial-pty-start-worker
test -s /etc/systemd/system/cvm-serial-pty-takeover.service
test -s /usr/local/sbin/cvm-serial-pty-rollback-worker
test -s /etc/systemd/system/cvm-serial-pty-rollback.service
{
    wc -c /usr/local/sbin/cvm-serial-pty /etc/systemd/system/cvm-serial-pty.service \
        /usr/local/sbin/cvm-serial-pty-start-worker /etc/systemd/system/cvm-serial-pty-takeover.service \
        /usr/local/sbin/cvm-serial-pty-rollback-worker /etc/systemd/system/cvm-serial-pty-rollback.service
    sha256sum /usr/local/sbin/cvm-serial-pty /etc/systemd/system/cvm-serial-pty.service \
        /usr/local/sbin/cvm-serial-pty-start-worker /etc/systemd/system/cvm-serial-pty-takeover.service \
        /usr/local/sbin/cvm-serial-pty-rollback-worker /etc/systemd/system/cvm-serial-pty-rollback.service
} > /var/log/cvm-e2e-installed-identity.log
stage=daemon-reload
systemctl daemon-reload
stage=enable-bridge
systemctl enable cvm-serial-pty.service
stage=queue-takeover
systemctl start --no-block cvm-serial-pty-takeover.service
printf '%s takeover-scheduled\n' "$(date -Is)" >>"$status"
stage=complete
trap - EXIT
echo E2E_INSTALL_SCHEDULED
echo "Installed and enabled. Takeover is scheduled in 2s; kernel console=ttyS0 remains enabled."
