"""Package or flash a Candis firmware build."""

import argparse
import hashlib
import json
import os
import tempfile
import time
import zipfile
from pathlib import Path, PurePosixPath

import esptool
import serial
from esptool.cmds import detect_flash_size
from serial.tools.list_ports import comports


def same_connector(first, second):
    if first.location and second.location:
        return first.location.split(":")[0] == second.location.split(":")[0]
    return bool(first.serial_number and second.serial_number and
                first.serial_number.replace(":", "").lower() == second.serial_number.replace(":", "").lower())


def enter_rom(device, full=False):
    if (device.vid, device.pid) == (0x303A, 0x0020):
        return device
    products = ("Candis", "XiaoZhi Candis", "MicroPixel Candis") if full else ("Candis", "XiaoZhi Candis")
    if (device.vid, device.pid) != (0x303A, 0x4001) or device.product not in products:
        raise ValueError("Select the Candis application or ESP32-S31 ROM CDC port")
    with serial.Serial(device.device, 115200, timeout=1, exclusive=True) as port:
        try:
            port.baudrate = 1200
            time.sleep(0.12)
        except (OSError, serial.SerialException):
            pass  # The USB device can detach before the control transfer returns.
    deadline = time.monotonic() + 12
    while time.monotonic() < deadline:
        for port in comports():
            if (port.vid, port.pid) == (0x303A, 0x0020) and same_connector(device, port):
                if not os.access(port.device, os.R_OK | os.W_OK):
                    continue
                return port
        time.sleep(0.1)
    raise TimeoutError("ROM did not enumerate on the selected connector. Use BOOT and PWRON.")


def read_build(build):
    files = {name: (build / name).read_bytes() for name in ("config/sdkconfig.json", "flasher_args.json")}
    config = json.loads(files["config/sdkconfig.json"])
    if config.get("IDF_TARGET") != "esp32s31" or not config.get("BOARD_TYPE_CANDIS"):
        raise ValueError("Expected an ESP32-S31 Candis build")
    flash = json.loads(files["flasher_args.json"])
    images = {}
    # Candis 16 MiB layout. No erase sector below ota_0 may intersect NVS.
    limits = {0x2000: 0x6000, 0x8000: 0x1000, 0xD000: 0x2000, 0x20000: 0x3F0000, 0x800000: 0x800000}
    for address, name in flash["flash_files"].items():
        offset = int(address, 0)
        path = PurePosixPath(name)
        if (path.is_absolute() or ".." in path.parts or str(path) != name or "\\" in name or
                name in files or name in ("flash.py", "SHA256SUMS", "merged-binary.bin")):
            raise ValueError(f"Invalid flash image path: {name}")
        if offset not in limits or offset in images:
            raise ValueError(f"Unexpected flash offset: {address}")
        data = (build / name).read_bytes()
        if not 0 < len(data) <= limits[offset]:
            raise ValueError(f"Invalid flash image size: {name}")
        images[offset] = files[name] = data
    if images.keys() != limits.keys():
        raise ValueError("Incomplete Candis partition layout")
    for address, data in sorted(images.items()):
        print(f"{address:#08x} {len(data):8d} bytes  sha256 {hashlib.sha256(data).hexdigest()}")
    return images, files


def load_build(build):
    images, _ = read_build(build)
    return images


def package_build(build, destination):
    images, files = read_build(build)
    merged = (build / "merged-binary.bin").read_bytes()
    if len(merged) > 16 * 1024 * 1024:
        raise ValueError("Merged image exceeds Candis flash capacity")
    end = 0
    for address, data in sorted(images.items()):
        if merged[end:address].strip(b"\xff") or merged[address:address + len(data)] != data:
            raise ValueError("Merged image does not match the flash segments")
        end = address + len(data)
    if merged[end:].strip(b"\xff"):
        raise ValueError("Unexpected data after the last flash segment")
    files["merged-binary.bin"] = merged
    files["flash.py"] = Path(__file__).read_bytes()
    files["SHA256SUMS"] = "".join(
        f"{hashlib.sha256(files[name]).hexdigest()}  {name}\n" for name in sorted(files)
    ).encode()

    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=destination.parent) as tmp:
        candidate = Path(tmp) / "candis.zip"
        with zipfile.ZipFile(candidate, "w") as archive:
            for name in sorted(files):
                archive.writestr(zipfile.ZipInfo(name), files[name], zipfile.ZIP_DEFLATED)
        candidate.replace(destination)
    print(f"Created {destination}")


def reset_to_application(esp):
    # ESP32-S31 LP_SYSTEM_REG_SYS_CTRL_REG.FORCE_DOWNLOAD_BOOT.
    reg = 0x20700008
    mask = 1 << 2
    if esp.read_reg(reg) & mask:
        esp.write_reg(reg, 0, mask)
        if esp.read_reg(reg) & mask:
            raise RuntimeError("ROM download request still asserted")
    esptool.reset_chip(esp, "watchdog-reset")


def wait_for_application(mac):
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        for port in comports():
            if (port.vid, port.pid) == (0x303A, 0x4001) and (port.serial_number or "").lower() == mac:
                if not os.access(port.device, os.R_OK | os.W_OK):
                    continue
                print(f"Application CDC ready on {port.device}")
                return
        time.sleep(0.1)
    raise TimeoutError("Application CDC did not return after reset")


def prepare_segments(esp, images, check_only, full):
    if full:
        return sorted(images.items()), None
    table = images[0x8000]
    if esptool.read_flash(esp, 0x8000, len(table), no_progress=True) != table:
        raise ValueError("Existing partition table differs. Check the NVS layout before migration.")
    if check_only:
        return [], None
    nvs = esptool.read_flash(esp, 0x9000, 0x4000, no_progress=True)
    segments = []
    for address, data in sorted(images.items()):
        if address in (0x2000, 0x8000, 0xD000):
            if esptool.read_flash(esp, address, len(data), no_progress=True) == data:
                continue
        segments.append((address, data))
    return segments, nvs


def update(device, images, check_only, full=False):
    if full and check_only:
        raise ValueError("Full installation cannot be combined with a read-only check")
    rom = enter_rom(device, full=full)
    from_application = device.pid == 0x4001
    with esptool.detect_chip(rom.device, connect_mode="no-reset", connect_attempts=3) as chip:
        if chip.CHIP_NAME != "ESP32-S31":
            raise ValueError("Unexpected ROM chip")
        mac = bytes(chip.read_mac()).hex()
        if from_application and mac != (device.serial_number or "").lower():
            raise ValueError("ROM identity differs from the application USB serial number")

        esp = chip
        try:
            esp = esptool.run_stub(chip)
            esptool.attach_flash(esp)
            capacity = detect_flash_size(esp)
            print(chip.get_chip_description(), mac, capacity)
            if capacity != "16MB":
                raise ValueError("Expected 16 MB flash")
            segments, nvs = prepare_segments(esp, images, check_only, full)
        except Exception as check_error:
            if from_application:
                # The identified application is intact. A manually selected ROM stays in ROM.
                try:
                    reset_to_application(esp)
                    wait_for_application(mac)
                except Exception as recovery_error:
                    raise check_error from recovery_error
            raise

        if full:
            esptool.erase_flash(esp)
        if segments:
            esptool.write_flash(esp, segments, no_progress=True)
        if full:
            esptool.verify_flash(esp, segments)
        elif nvs is not None:
            if esptool.read_flash(esp, 0x9000, 0x4000, no_progress=True) != nvs:
                raise RuntimeError("NVS readback mismatch")
            print("NVS readback identical")
        reset_to_application(esp)
    wait_for_application(mac)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port")
    parser.add_argument("--build-dir", type=Path, default=Path("build"))
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check-only", action="store_true", help="Check handover and partition table, then reboot")
    mode.add_argument("--full", action="store_true", help="Erase the 16 MiB flash, including NVS, and install all segments")
    mode.add_argument("--package", type=Path, metavar="ZIP", help="Create a standalone flash archive")
    args = parser.parse_args()
    if args.package is not None:
        if args.port:
            parser.error("--package operates on the build directory only")
        package_build(args.build_dir, args.package)
        return
    if not args.port:
        parser.error("--port is required for flashing")
    images = load_build(args.build_dir)
    ports = [port for port in comports() if os.path.realpath(port.device) == os.path.realpath(args.port)]
    if len(ports) != 1:
        parser.error("Selected serial port is unavailable")
    update(ports[0], images, check_only=args.check_only, full=args.full)


if __name__ == "__main__":
    main()
