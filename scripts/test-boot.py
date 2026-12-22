#!/usr/bin/env python3
"""Exercise the native boot path under SeaBIOS and OVMF."""

import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import time


def wait_for_log(qemu, debug, console, expected):
    deadline = time.monotonic() + 25
    while time.monotonic() < deadline:
        debug_log = read_log(debug)
        if expected in debug_log or expected in read_log(console):
            return
        if "BOOT_FAIL" in debug_log or qemu.poll() is not None:
            break
        time.sleep(0.05)
    raise RuntimeError(
        f"Did not report {expected.strip()!r}\n"
        f"Debug port:\n{read_log(debug)}\nSerial port:\n{read_log(console)}"
    )


def send_key(monitor, key):
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as connection:
        connection.settimeout(2)
        connection.connect(str(monitor))
        with connection.makefile("rwb") as stream:
            stream.readline()  # QMP greeting
            for command in (
                {"execute": "qmp_capabilities"},
                {"execute": "send-key", "arguments": {
                    "keys": [{"type": "qcode", "data": key}], "hold-time": 80,
                }},
            ):
                stream.write(json.dumps(command).encode() + b"\n")
                stream.flush()
                while True:
                    response = json.loads(stream.readline())
                    if "error" in response:
                        raise RuntimeError(f"Could not send {key!r}: {response['error']}")
                    if "return" in response:
                        break


def disk_arguments(image, other, boot_first):
    if other is None:
        return ["-drive", f"format=raw,file={image},snapshot=on"]

    attached = (image, other) if boot_first else (other, image)
    args = []
    for slot, disk in enumerate(attached):
        drive = f"disk{slot}"
        boot_index = 1 if disk == image else 2
        args += [
            "-drive", f"if=none,id={drive},format=raw,file={disk},snapshot=on",
            "-device", f"virtio-blk-pci,drive={drive},addr=0x{5 + slot:x},bootindex={boot_index}",
        ]
    return args


def run_qemu(mode, firmware, image, work, headless_text=False, recovery=False,
             other_disk=None, boot_first=True):
    debug = work / f"{mode}.debug"
    console = work / f"{mode}.console"
    monitor = work / f"{mode}.qmp"
    for path in (debug, console, monitor):
        path.unlink(missing_ok=True)
    args = [
        "qemu-system-x86_64", "-machine", "pc,accel=tcg", "-m", "128", "-smp", "2",
        "-display", "none", "-monitor", "none", "-no-reboot",
        "-qmp", f"unix:{monitor},server=on,wait=off",
        "-debugcon", f"file:{debug}", "-serial", f"file:{console}",
    ]
    args += disk_arguments(image, other_disk, boot_first)
    if mode == "UEFI":
        args += ["-bios", firmware]
    if headless_text:
        args += ["-vga", "none"]

    with subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE) as qemu:
        try:
            if headless_text:
                wait_for_log(qemu, debug, console, "KREXO BOOT MANAGER (text mode)")
            if recovery:
                errors = [
                    "[BOOT] Boot failed: Truncated (short.elf): invalid ELF program header table",
                    "[BOOT] Boot failed: Missing (missing.elf): Kernel file not found",
                    "[BOOT] Boot failed: Wrong revision (badrev.elf): Unsupported Krexo protocol revision",
                ]
                for i, error in enumerate(errors):
                    wait_for_log(qemu, debug, console, error)
                    if i == 0:
                        time.sleep(1.25)
                        if read_log(debug).count(error) != 1:
                            raise RuntimeError("The failed entry retried without keyboard input")
                    send_key(monitor, "down")
                    time.sleep(0.15)
                    send_key(monitor, "ret")
            wait_for_log(qemu, debug, console, "BOOT_OK\n")
        finally:
            if qemu.poll() is None:
                qemu.terminate()
            try:
                _, stderr = qemu.communicate(timeout=3)
            except subprocess.TimeoutExpired:
                qemu.kill()
                _, stderr = qemu.communicate()
            if stderr and qemu.returncode:
                print(stderr.decode(errors="replace"), file=sys.stderr, end="")


def read_log(path):
    return path.read_text(errors="replace") if path.exists() else ""


def copy_to_image(image, source, target):
    subprocess.run(["mcopy", "-o", "-i", f"{image}@@1M", str(source), target], check=True)


def create_image(image, layout):
    subprocess.run(["bash", "scripts/mkdisk.sh"],
                   env={**os.environ, "DISK_IMG": str(image), "DISK_LAYOUT": layout},
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)


def check_boot_volume(firmware, work, other, config):
    boot = work / "gpt.img"
    create_image(boot, "gpt")
    subprocess.run(["sfdisk", "--verify", str(boot)], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)

    # Both disks are bootable and carry a configuration and a kernel. The
    # kernel name is unique to each disk, and only the GPT disk can pass.
    config.write_text("TIMEOUT=1\n:Decoy\nKERNEL_PATH=decoy.elf\nCMDLINE=wrong-volume\n")
    copy_to_image(other, config, "::/krexo.conf")
    copy_to_image(other, "build/boot-test.elf", "::/decoy.elf")
    config.write_text("TIMEOUT=1\n:GPT boot volume\nKERNEL_PATH=good.elf\nCMDLINE=boot-test\n")
    copy_to_image(boot, config, "::/krexo.conf")
    copy_to_image(boot, "build/boot-test.elf", "::/good.elf")

    for mode in ("BIOS", "UEFI"):
        for boot_first in (True, False):
            run_qemu(mode, firmware, boot, work, other_disk=other, boot_first=boot_first)
        print(f"{mode}: booted from the GPT VirtIO volume in both disk orders", flush=True)


def main(firmware):
    if not Path(firmware).is_file():
        raise RuntimeError("OVMF firmware unavailable. Set OVMF_PATH to an OVMF image.")

    with tempfile.TemporaryDirectory(prefix="krexo-boot-") as tmp:
        work = Path(tmp)
        image = work / "disk.img"
        create_image(image, "mbr")

        config = work / "krexo.conf"
        config.write_text("TIMEOUT=1\n:Boot smoke test\nKERNEL_PATH=kernel.elf\nCMDLINE=boot-test\n")
        copy_to_image(image, config, "::/krexo.conf")
        copy_to_image(image, "boot.efi", "::/EFI/BOOT/BOOTX64.EFI")

        # The smoke kernel is linked away from the stock kernel's address.
        copy_to_image(image, "build/boot-test.elf", "::/kernel.elf")
        for mode in ("BIOS", "UEFI"):
            run_qemu(mode, firmware, image, work)
            print(f"{mode}: native kernel handoff passed", flush=True)

        kernel = Path("build/boot-test.elf").read_bytes()
        truncated = work / "short.elf"
        truncated.write_bytes(kernel[:64])
        copy_to_image(image, truncated, "::/short.elf")

        # Change the base revision request in an otherwise valid kernel. Rescue
        # uses the same load addresses, so this also checks reservation cleanup.
        prefix = struct.pack("<QQQQ", 0x2474FA8644A44516, 0x2474FA8644A44517,
                             0x619F72767073286F, 0xC1D5F29D2F218774)
        request = prefix + struct.pack("<QQ", 0, 0)
        if kernel.count(request) != 1:
            raise RuntimeError("Smoke kernel does not contain one base revision request")
        bad_revision = work / "badrev.elf"
        bad_revision.write_bytes(kernel.replace(request, prefix + struct.pack("<QQ", 0, 1)))
        copy_to_image(image, bad_revision, "::/badrev.elf")

        for text in (False, True):
            cmdline = "boot-test-text" if text else "boot-test"
            config.write_text(
                "TIMEOUT=1\n:Truncated\nKERNEL_PATH=short.elf\n"
                ":Missing\nKERNEL_PATH=missing.elf\n"
                ":Wrong revision\nKERNEL_PATH=badrev.elf\n"
                f":Rescue\nKERNEL_PATH=kernel.elf\nCMDLINE={cmdline}\n"
            )
            copy_to_image(image, config, "::/krexo.conf")
            for mode in ("BIOS", "UEFI"):
                run_qemu(mode, firmware, image, work, headless_text=text, recovery=True)
                menu = "text" if text else "graphical"
                print(f"{mode}: {menu} menu recovered from three errors and booted Rescue",
                      flush=True)

        check_boot_volume(firmware, work, image, config)


if __name__ == "__main__":
    try:
        main(sys.argv[1])
    except subprocess.CalledProcessError as error:
        if error.stderr:
            print(error.stderr.decode(errors="replace"), file=sys.stderr)
        sys.exit(str(error))
    except RuntimeError as error:
        sys.exit(str(error))
