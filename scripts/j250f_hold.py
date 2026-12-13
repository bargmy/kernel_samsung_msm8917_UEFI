"""Inspect the J250F DEBUG firmware stop or resume its caller over CPU1MON."""
import argparse
import struct
import j250f_pyusb as usb

BASE = 0xA7FFF000
STOPS = {1: "before ExitBootServices", 2: "before firmware reset", 3: "before runtime reset"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--resume", action="store_true")
    args = parser.parse_args()
    dev = usb.open_device(usb.VID, usb.PID)
    if not usb.ctrl_in(dev, usb.REQ_PING, 8).startswith(b"CPU1MON"):
        raise SystemExit("CPU1MON required")
    record = usb.mem_read(dev, BASE, 80)
    magic, flags, reset = struct.unpack_from("<III", record)
    kernel, stop = struct.unpack_from("<II", record, 72)
    if magic != 0x3142524A or stop not in STOPS:
        raise SystemExit("No active firmware stop")
    print(STOPS[stop], f"kernel={kernel & ~1:#x} flags={flags:#x}")
    if stop == 3:
        print(f"reset type={reset} status={struct.unpack_from('<Q', record, 16)[0]:#x}")
    if args.resume:
        if usb.mem_read(dev, BASE + 76, 4) != struct.pack("<I", stop):
            raise SystemExit("Stop changed")
        usb.mem_write(dev, BASE + 76, bytes(4))
        print("Resume sent")


if __name__ == "__main__":
    main()
