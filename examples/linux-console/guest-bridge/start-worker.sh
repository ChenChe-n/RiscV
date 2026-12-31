#!/bin/sh
set -eu
status=/var/log/cvm-serial-pty-status.log
stage=validate-files
record_failure() {
    rc=$?
    if [ "$rc" -ne 0 ]; then
        printf '%s bridge-start-failed rc=%s at=%s\n' "$(date -Is)" "$rc" "$stage" >>"$status"
    fi
}
trap record_failure EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
if [ ! -x /usr/local/sbin/cvm-serial-pty ] ||
   [ ! -s /etc/systemd/system/cvm-serial-pty.service ]; then
    printf '%s bridge-start-failed reason=missing-files\n' "$(date -Is)" >>"$status"
    exit 1
fi
printf '%s takeover-worker-started\n' "$(date -Is)" >>"$status"
printf 'E2E_TAKEOVER_WORKER_STARTED\n'
stage=disable-old-gettys
systemctl disable tty-shell.service >/dev/null 2>&1 || true
systemctl disable serial-getty@ttyS0.service >/dev/null 2>&1 || true
stage=mask-old-gettys
rm -f /etc/systemd/system/tty-shell.service
rm -rf /etc/systemd/system/tty-shell.service.d
rm -rf /etc/systemd/system/serial-getty@ttyS0.service.d
systemctl mask --force tty-shell.service
systemctl mask --force serial-getty@ttyS0.service
printf '%s old-gettys-masked\n' "$(date -Is)" >>"$status"
printf 'E2E_OLD_GETTYS_MASKED\n'
stage=daemon-reload
systemctl daemon-reload
stage=start-bridge
if /bin/systemctl start cvm-serial-pty.service; then
    printf '%s bridge-started\n' "$(date -Is)" >>"$status"
    printf 'E2E_BRIDGE_SERVICE_STARTED\n'
else
    rc=$?
    printf '%s bridge-start-failed rc=%s\n' "$(date -Is)" "$rc" >>"$status"
    exit "$rc"
fi
