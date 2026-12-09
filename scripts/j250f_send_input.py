#!/usr/bin/env python3
"""Send one keyboard shortcut or pointer action to the J250F WinPE receiver."""

import argparse
import struct

from usb.util import dispose_resources

from j250f_pyusb import PID, VID, REQ_MEM_READ, REQ_MEM_WRITE, REQ_SET_ADDR
from j250f_pyusb import ctrl_in, ctrl_out, open_device


MAILBOX = 0xD8007000
KEYS = {"enter": 0x0D, "escape": 0x1B, "tab": 9, "space": 0x20,
        "left": 0x25, "up": 0x26, "right": 0x27, "down": 0x28}
KEYS.update({f"f{n}": 0x6F + n for n in range(1, 13)})
MODIFIERS = {"shift": 1, "ctrl": 2, "alt": 4}


def shortcut(text):
    *mods, name = text.lower().split("+")
    vk = KEYS.get(name)
    if len(name) == 1 and name.isascii() and name.isalnum():
        vk = ord(name.upper())
    if vk is None or any(mod not in MODIFIERS for mod in mods):
        raise argparse.ArgumentTypeError("Use a shortcut such as shift+f10 or ctrl+a.")
    mask = sum(MODIFIERS[mod] for mod in set(mods))
    return (1 << 22) | (mask << 8) | vk


def send(dev, event):
    address = struct.pack("<Q", MAILBOX)
    ctrl_out(dev, REQ_SET_ADDR, address)
    previous, = struct.unpack("<I", ctrl_in(dev, REQ_MEM_READ, 4))
    sequence = (previous >> 24) % 255 + 1
    ctrl_out(dev, REQ_SET_ADDR, address)
    ctrl_out(dev, REQ_MEM_WRITE, struct.pack("<I", (sequence << 24) | event))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_subparsers(dest="action", required=True)
    key = action.add_parser("key", help="send a key or shortcut")
    key.add_argument("shortcut", type=shortcut)
    for kind in ("move", "click", "right-click"):
        pointer = action.add_parser(kind, help=f"{kind} at phone screen coordinates")
        pointer.add_argument("x", type=int)
        pointer.add_argument("y", type=int)
    args = parser.parse_args()

    if args.action == "key":
        event = args.shortcut
    else:
        if not (0 <= args.x < 540 and 0 <= args.y < 960):
            parser.error("Coordinates must fit the 540 × 960 screen.")
        event = ((2 if args.action == "move" else 3) << 22) | (args.y << 10) | args.x
        if args.action == "right-click":
            event |= 1 << 20

    dev = open_device(VID, PID)
    try:
        send(dev, event)
    finally:
        dispose_resources(dev)
    print("Input posted to mailbox. The Windows receiver must be running to process it.")


if __name__ == "__main__":
    main()
