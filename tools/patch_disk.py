#!/usr/bin/env python3
"""把 riscv64 Debian 根分区按 cvm 的引导路径做适配（在宿主挂载点上执行）。

用法：mount /dev/loopXp1 /mnt/vmroot && python3 tools/patch_disk.py [挂载点]

改动集中在这里，便于核对与回退：
  - cmdline 去掉人为放大的 systemd 超时，关掉状态行输出（串口在解释执行下
    每个字符都要走 UART）
  - hosts 解析去掉 resolve 插件，避免 dns 模块被 [!UNAVAIL=return] 短路
  - mask 掉依赖 dev-ttyS0.device 的串口 getty，登录交给 tty-shell.service
  - 永久禁用运行不需要的周期维护单元与无人使用的 socket
  - 显式启用 tty-shell.service，保证 mask 掉 getty 后仍有登录 shell

只动 /etc 与 /boot/grub/grub.cfg，不动内核、initrd、EFI 分区与 fstab。
每个被覆盖的文件先留一份 .cvm-bak；重复执行是幂等的。

刻意保留：grub-common.service（引导记录 oneshot）、remote-fs.target（空目标）、
systemd-resolved / systemd-timesyncd（按需激活，apt 走 HTTPS 时依赖正确时间）、
tty-shell.service 与全部基本 target、device 依赖。
"""
import os
import shutil
import sys

ROOT = sys.argv[1] if len(sys.argv) > 1 else "/mnt/vmroot"
GRUB = os.path.join(ROOT, "boot/grub/grub.cfg")
SYSD = os.path.join(ROOT, "etc/systemd/system")


def patch_cmdline():
    old = ("systemd.default_device_timeout_sec=900 "
           "systemd.default_timeout_start_sec=900")
    new = "systemd.show_status=0"
    with open(GRUB, "r", encoding="utf-8", errors="surrogateescape") as f:
        text = f.read()
    n = text.count(old)
    if n == 0:
        if new in text:
            print("cmdline: 已是目标状态")
            return
        raise SystemExit("cmdline: 找不到预期的 900 秒参数，停止改动")
    backup = GRUB + ".cvm-bak"
    if not os.path.exists(backup):
        shutil.copy2(GRUB, backup)
    with open(GRUB, "w", encoding="utf-8", errors="surrogateescape") as f:
        f.write(text.replace(old, new))
    print("cmdline: %d 处 linux 行去掉 900 秒超时并关闭状态行；备份 %s" % (n, backup))


def patch_nsswitch():
    path = os.path.join(ROOT, "etc/nsswitch.conf")
    old = "hosts:          files myhostname resolve [!UNAVAIL=return] dns"
    new = "hosts:          files myhostname dns"
    with open(path, "r", encoding="utf-8", errors="surrogateescape") as f:
        text = f.read()
    if old not in text:
        if new in text:
            print("nsswitch: 已是目标状态")
            return
        raise SystemExit("nsswitch: hosts 行不是预期内容，停止改动")
    backup = path + ".cvm-bak"
    if not os.path.exists(backup):
        shutil.copy2(path, backup)
    with open(path, "w", encoding="utf-8", errors="surrogateescape") as f:
        f.write(text.replace(old, new))
    print("nsswitch: 去掉 resolve 插件，dns 模块不再被 [!UNAVAIL=return] 短路；备份 %s" % backup)


def mask(name):
    path = os.path.join(SYSD, name)
    if os.path.lexists(path):
        if not os.path.islink(path) and not os.path.exists(path + ".cvm-bak"):
            shutil.copy2(path, path + ".cvm-bak")
        os.unlink(path)
    os.symlink("/dev/null", path)


def main():
    patch_cmdline()
    patch_nsswitch()

    # 引导路径上会失败或长跑的单元：串口 getty 依赖 dev-ttyS0.device，
    # 在没有 udev 设备单元的环境里会把登录拖进超时
    boot = [
        "serial-getty@ttyS0.service",
        "getty@tty1.service",
        "e2scrub_reap.service",
        "systemd-networkd.service",
        "unattended-upgrades.service",
        "ssh.service",
        "sshd.service",
        "ssh.socket",
        "cloud-init-main.service",
        "cloud-config.service",
        "cloud-init-local.service",
        "cloud-final.service",
        "cloud-init-network.service",
        "cloud-init-hotplugd.socket",
    ]
    # 周期维护单元：按需触发的后台任务，不是 Linux 运行的组成部分。
    # mask 掉不影响 apt 手动运行、不影响登录、不影响包数据库一致性
    maintenance = [
        "apt-daily.timer",
        "apt-daily-upgrade.timer",
        "dpkg-db-backup.timer",
        "e2scrub_all.timer",
        "fstrim.timer",
        "man-db.timer",
        "systemd-networkd.socket",
        "uuidd.socket",
    ]
    for name in boot + maintenance:
        mask(name)
    print("masked: %d 个引导单元 + %d 个维护单元" % (len(boot), len(maintenance)))

    wants = os.path.join(SYSD, "multi-user.target.wants")
    os.makedirs(wants, exist_ok=True)
    link = os.path.join(wants, "tty-shell.service")
    if os.path.lexists(link):
        os.unlink(link)
    os.symlink("/etc/systemd/system/tty-shell.service", link)
    print("enabled: tty-shell.service（登录 shell，不依赖任何 device 单元）")


if __name__ == "__main__":
    main()
