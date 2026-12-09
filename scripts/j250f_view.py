#!/usr/bin/env python3
"""View the J250F Windows framebuffer over CPU1MON USB."""

import argparse
import queue
import struct
import sys
import threading
import tkinter as tk

from PIL import Image, ImageTk
from usb.core import USBError
from usb.util import dispose_resources

from j250f_pyusb import PID, PKT_MAX, REQ_MEM_READ, REQ_SET_ADDR, VID, open_device
from j250f_send_input import send


WIDTH, HEIGHT = 540, 960
FRAMEBUFFER = 0xA8500000
FRAME_SIZE = WIDTH * HEIGHT * 4
TRANSFER_TIMEOUT_MS = 1000


def read_frame(dev, stop, pending=None):
    raw = bytearray()
    for offset in range(0, FRAME_SIZE, PKT_MAX):
        if stop.is_set():
            return None
        if pending is not None:
            try:
                event = pending.get_nowait()
            except queue.Empty:
                pass
            else:
                send(dev, event)
                # The receiver polls at 25 ms and this mailbox holds one event.
                if stop.wait(0.05):
                    return None
        length = min(PKT_MAX, FRAME_SIZE - offset)
        # CPU1MON does not advance its address after a read.
        dev.ctrl_transfer(0x40, REQ_SET_ADDR, 0, 0,
                          struct.pack("<Q", FRAMEBUFFER + offset), TRANSFER_TIMEOUT_MS)
        chunk = dev.ctrl_transfer(0xC0, REQ_MEM_READ, 0, 0, length, TRANSFER_TIMEOUT_MS)
        if len(chunk) != length:
            raise USBError(f"Short frame transfer at offset 0x{offset:x}")
        raw.extend(chunk)
    return Image.frombytes("RGB", (WIDTH, HEIGHT), bytes(raw), "raw", "BGRX")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scale", type=int, choices=(1, 2, 3), default=2,
                        help="divide the screen dimensions by this value (default: 2)")
    parser.add_argument("--control", action="store_true",
                        help="send clicks and shortcuts to the experimental WinPE receiver")
    args = parser.parse_args()
    if args.control and sys.platform != "win32":
        parser.error("--control requires a Windows host for virtual-key capture.")
    size = (WIDTH // args.scale, HEIGHT // args.scale)

    root = tk.Tk()
    root.title("J250F Windows screen")
    canvas = tk.Canvas(root, width=size[0], height=size[1], background="black",
                       highlightthickness=0)
    canvas.pack()
    screen = canvas.create_image(0, 0, anchor=tk.NW)
    status = tk.StringVar(value="Connecting to CPU1MON…")
    tk.Label(root, textvariable=status, anchor=tk.W).pack(fill=tk.X)

    stop = threading.Event()
    lock = threading.Lock()
    latest = None
    photo = None
    pending = queue.Queue(maxsize=8) if args.control else None

    def publish(frame, message):
        nonlocal latest
        with lock:
            latest = (frame, message)

    def capture():
        while not stop.is_set():
            dev = None
            try:
                dev = open_device(VID, PID)
                while not stop.is_set():
                    frame = read_frame(dev, stop, pending)
                    if frame is None:
                        break
                    if args.scale != 1:
                        frame = frame.resize(size, Image.Resampling.BOX)
                    publish(frame, "Connected • sending input" if args.control else "Connected • view only")
            except (USBError, SystemExit) as exc:
                if pending is not None:
                    while True:
                        try:
                            pending.get_nowait()
                        except queue.Empty:
                            break
                publish(None, f"Waiting for CPU1MON • {exc}")
            finally:
                if dev is not None:
                    dispose_resources(dev)
            stop.wait(1)

    def refresh():
        nonlocal latest, photo
        with lock:
            update, latest = latest, None
        if update is not None:
            frame, message = update
            status.set(message)
            if frame is not None:
                photo = ImageTk.PhotoImage(frame)
                canvas.itemconfigure(screen, image=photo)
        root.after(100, refresh)

    def close():
        stop.set()
        root.destroy()

    if pending is not None:
        def enqueue(event):
            try:
                pending.put_nowait(event)
            except queue.Full:
                root.bell()

        def click(event):
            canvas.focus_set()
            x = min(WIDTH - 1, max(event.x, 0) * args.scale)
            y = min(HEIGHT - 1, max(event.y, 0) * args.scale)
            enqueue((3 << 22) | ((event.num == 3) << 20) | (y << 10) | x)

        def keypress(event):
            vk = event.keycode
            if 0 < vk < 255 and vk not in (0x10, 0x11, 0x12, 0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5):
                modifiers = (event.state & 1) | ((event.state & 4) >> 1)
                if event.state & (0x20000 | 8):
                    modifiers |= 4
                enqueue((1 << 22) | (modifiers << 8) | vk)
            return "break"

        canvas.bind("<Button-1>", click)
        canvas.bind("<Button-3>", click)
        canvas.bind("<KeyPress>", keypress)

    root.protocol("WM_DELETE_WINDOW", close)
    threading.Thread(target=capture, daemon=True).start()
    refresh()
    root.mainloop()


if __name__ == "__main__":
    main()
