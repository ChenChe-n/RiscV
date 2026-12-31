#!/bin/sh
set -eu
if [ "$(id -u)" -ne 0 ]; then echo "run as root" >&2; exit 1; fi
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
install -D -m 0755 "$here/rollback-worker.sh" /usr/local/sbin/cvm-serial-pty-rollback-worker
install -D -m 0644 "$here/cvm-serial-pty-rollback.service" /etc/systemd/system/cvm-serial-pty-rollback.service
systemctl daemon-reload
systemctl start --no-block cvm-serial-pty-rollback.service
echo E2E_ROLLBACK_SCHEDULED
echo "Rollback scheduled in 2s; this bridge shell will disconnect when tty-shell returns."
