#!/bin/sh
set -eu
backup=/root/cvm-serial-pty-backup
status=/var/log/cvm-serial-pty-status.log
stage=initialize
finish() {
    rc=$?
    if [ "$rc" -ne 0 ]; then
        printf '%s rollback-failed stage=%s rc=%s\n' "$(date -Is)" "$stage" "$rc" >>"$status"
    fi
}
record_stage() {
    stage=$1
    printf '%s rollback-stage=%s\n' "$(date -Is)" "$stage" >>"$status"
}
trap finish EXIT
printf '%s rollback-started\n' "$(date -Is)" >>"$status"
printf 'E2E_ROLLBACK_WORKER_STARTED\n'
record_stage stop-bridge
systemctl disable --now cvm-serial-pty.service >/dev/null 2>&1 || true
record_stage stop-takeover
systemctl disable --now cvm-serial-pty-takeover.service >/dev/null 2>&1 || true
record_stage disable-rollback
systemctl disable cvm-serial-pty-rollback.service >/dev/null 2>&1 || true
record_stage remove-bridge-units
rm -f /etc/systemd/system/cvm-serial-pty.service
rm -f /etc/systemd/system/cvm-serial-pty-takeover.service
rm -f /etc/systemd/system/cvm-serial-pty-rollback.service
record_stage unmask-original-gettys
systemctl unmask tty-shell.service serial-getty@ttyS0.service >/dev/null 2>&1 || true
record_stage restore-unit-files
if [ -e "$backup/tty-shell.service" ]; then
    cp -a "$backup/tty-shell.service" /etc/systemd/system/tty-shell.service
fi
if [ -e "$backup/serial-getty@ttyS0.service" ]; then
    cp -a "$backup/serial-getty@ttyS0.service" /etc/systemd/system/serial-getty@ttyS0.service
fi
if [ -e "$backup/tty-shell.service.d" ]; then
    cp -a "$backup/tty-shell.service.d" /etc/systemd/system/tty-shell.service.d
fi
if [ -e "$backup/serial-getty@ttyS0.service.d" ]; then
    cp -a "$backup/serial-getty@ttyS0.service.d" /etc/systemd/system/serial-getty@ttyS0.service.d
fi
record_stage daemon-reload
systemctl daemon-reload
restore_unit() {
    unit=$1
    enabled_file=$2
    active_file=$3
    enabled=$(cat "$backup/$enabled_file" 2>/dev/null || echo disabled)
    active=$(cat "$backup/$active_file" 2>/dev/null || echo inactive)
    case "$enabled" in
        enabled|enabled-runtime|linked|linked-runtime) systemctl enable "$unit" >/dev/null 2>&1 || true ;;
        masked) systemctl mask --force "$unit" >/dev/null 2>&1 || true ;;
        masked-runtime) systemctl mask --runtime --force "$unit" >/dev/null 2>&1 || true ;;
        *) systemctl disable "$unit" >/dev/null 2>&1 || true ;;
    esac
    if [ "$active" = active ]; then
        systemctl start "$unit" >/dev/null 2>&1 || true
    else
        systemctl stop "$unit" >/dev/null 2>&1 || true
    fi
}
record_stage restore-tty-shell
restore_unit tty-shell.service tty-shell.enabled tty-shell.active
record_stage restore-serial-getty
restore_unit serial-getty@ttyS0.service serial-getty.enabled serial-getty.active
record_stage verify-restored-state
verify_unit() {
    unit=$1
    enabled_file=$2
    active_file=$3
    expected_enabled=$(cat "$backup/$enabled_file" 2>/dev/null || echo disabled)
    expected_active=$(cat "$backup/$active_file" 2>/dev/null || echo inactive)
    actual_enabled=$(systemctl is-enabled "$unit" 2>/dev/null || true)
    actual_active=$(systemctl is-active "$unit" 2>/dev/null || true)
    [ "$actual_enabled" = "$expected_enabled" ] &&
        [ "$actual_active" = "$expected_active" ]
}
verify_unit tty-shell.service tty-shell.enabled tty-shell.active
verify_unit serial-getty@ttyS0.service serial-getty.enabled serial-getty.active
record_stage remove-worker-files
rm -f /usr/local/sbin/cvm-serial-pty-rollback-worker
rm -f /usr/local/sbin/cvm-serial-pty-start-worker
printf '%s rollback-restored tty-shell=%s serial-getty=%s\n' "$(date -Is)" \
    "$(systemctl is-enabled tty-shell.service 2>/dev/null || true)" \
    "$(systemctl is-enabled serial-getty@ttyS0.service 2>/dev/null || true)" >>"$status"
sync
printf '\033P+CVM;E2E_ROLLBACK_RESTORED\033\\' >/dev/ttyS0
