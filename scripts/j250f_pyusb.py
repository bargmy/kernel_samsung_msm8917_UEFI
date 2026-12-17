#!/usr/bin/env python3
"""Always-active J250F UEFI PyUSB super-access client (VID 1209 / PID 8919).

Requires: pip install pyusb (and libusb-package + WinUSB driver on Windows).
"""
import argparse
import pathlib
import shutil
import struct
import subprocess
import sys
import time

VID = 0x1209
PID = 0x8919
TIMEOUT_MS = 15000
PKT_MAX = 512

REQ_PING = 0x80
REQ_SET_ADDR = 0x81
REQ_MEM_READ = 0x82
REQ_MEM_WRITE = 0x83
REQ_CMD_EXEC = 0x84
REQ_CMD_READ = 0x85
REQ_EFI_RESET = 0x86
REQ_EFI_WRITE = 0x87
REQ_EFI_EXEC = 0x88
REQ_SYS_INFO = 0x89
REQ_REBOOT = 0x8A
REQ_JOB_STATUS = 0x8B
REQ_CPU1_STATUS = 0x90
REQ_CPU1_WDT = 0x91
REQ_REBOOT_RECOVERY = 0x92
REQ_USB_WINDOWS = 0x93

JOB_STATES = {0: "IDLE", 1: "QUEUED", 2: "RUNNING", 3: "DONE"}
JOB_TYPES = {0: "NONE", 1: "CMD", 2: "EFI"}


def open_device(vid: int, pid: int):
    import usb.core
    backend = None
    try:
        import libusb_package
        backend = libusb_package.get_libusb1_backend()
    except ImportError:
        pass
    dev = usb.core.find(idVendor=vid, idProduct=pid, backend=backend)
    if dev is None:
        raise SystemExit(f"J250F PyUSB device ({vid:04x}:{pid:04x}) not found.")
    try:
        dev.set_configuration(1)
    except Exception:
        pass
    return dev


def ctrl_in(dev, req: int, length: int, value: int = 0, index: int = 0) -> bytes:
    return bytes(dev.ctrl_transfer(0xC0, req, value, index, length, timeout=TIMEOUT_MS))


def ctrl_out(dev, req: int, data: bytes = b"", value: int = 0, index: int = 0) -> None:
    dev.ctrl_transfer(0x40, req, value, index, data, timeout=TIMEOUT_MS)


def job_status(dev):
    pkt = ctrl_in(dev, REQ_JOB_STATUS, 56)
    state, jtype, hb, cmd_len, timer_cnt, poll_cnt, ebs_cnt, _, last_st, flags, last_poll_st = struct.unpack("<8I3Q", pkt)
    return {
        "state": state,
        "state_name": JOB_STATES.get(state, str(state)),
        "type": jtype,
        "type_name": JOB_TYPES.get(jtype, str(jtype)),
        "heartbeat": hb,
        "cmd_len": cmd_len,
        "timer_callbacks": timer_cnt,
        "usb_polls": poll_cnt,
        "ebs_attempts": ebs_cnt,
        "last_status": last_st,
        "flags": flags,
        "last_poll_status": last_poll_st,
    }


def wait_job_done(dev, timeout_s: float = 15.0):
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        st = job_status(dev)
        if st["state"] in (0, 3):
            return st
        time.sleep(0.02)
    raise TimeoutError("Timed out waiting for async PyUSB job")


def cmd_exec(dev, text: str) -> str:
    raw = text.encode("ascii", errors="replace")[:511]
    ctrl_out(dev, REQ_CMD_EXEC, raw)
    wait_job_done(dev)
    chunks = []
    while True:
        pkt = ctrl_in(dev, REQ_CMD_READ, PKT_MAX)
        if len(pkt) < 4:
            break
        rem = struct.unpack("<I", pkt[:4])[0]
        data = pkt[4:]
        if data:
            chunks.append(data)
        if rem <= len(data) or not data:
            break
    return b"".join(chunks).decode("utf-8", errors="replace")


def mem_read(dev, addr: int, size: int) -> bytes:
    out = bytearray()
    while len(out) < size:
        n = min(PKT_MAX, size - len(out))
        ctrl_out(dev, REQ_SET_ADDR, struct.pack("<Q", addr + len(out)))
        out.extend(ctrl_in(dev, REQ_MEM_READ, n))
    return bytes(out)


def mem_write(dev, addr: int, data: bytes) -> None:
    for off in range(0, len(data), PKT_MAX):
        ctrl_out(dev, REQ_SET_ADDR, struct.pack("<Q", addr + off))
        ctrl_out(dev, REQ_MEM_WRITE, data[off:off + PKT_MAX])


def run_efi(dev, data: bytes) -> int:
    ctrl_out(dev, REQ_EFI_RESET)
    for off in range(0, len(data), PKT_MAX):
        ctrl_out(dev, REQ_EFI_WRITE, data[off:off + PKT_MAX])
    res = ctrl_in(dev, REQ_EFI_EXEC, 8)
    q_status = struct.unpack("<Q", res)[0]
    if q_status != 0:
        return q_status
    return wait_job_done(dev, timeout_s=60.0)["last_status"]


RAMLOG_BASE = 0xA7F00000
RAMLOG_HALF = 0x80000


def read_ramlog(dev, base: int):
    """Return (seq, text) for one half of the RAM crash log, or None."""
    magic, head, seq, _ = struct.unpack("<4I", mem_read(dev, base, 16))
    if magic != 0x4A4C4F47 or head == 0 or head > RAMLOG_HALF - 16:
        return None
    return seq, mem_read(dev, base + 16, head).decode("utf-8", errors="replace")


def dump_sdcc_commands(dev):
    base = 0xD8010000
    header = struct.unpack("<8I", mem_read(dev, base, 32))
    magic, count, hz, full, caps, caps2, gcc, words = header
    if magic != 0x5344434D or not count or not hz:
        print("No SDHCI command trace recorded.")
        return
    if count > 512:
        raise SystemExit(f"Invalid SDHCI trace entry count: {count}")
    words = words or 16
    if words not in (16, 22):
        raise SystemExit(f"Unsupported SDHCI trace record size: {words}")

    nominal_mhz = (caps >> 8) & 0xFF
    print(f"caps=0x{caps:08X} caps2=0x{caps2:08X} gcc=0x{gcc:08X} "
          f"advertised_base={nominal_mhz} MHz")
    raw = mem_read(dev, base + 32, count * words * 4)
    first, = struct.unpack_from("<I", raw)
    previous_command = None
    dma_modes = ("SDMA", "ADMA1", "ADMA2-32", "ADMA2-64")
    for record in struct.iter_unpack(f"<{words}I", raw):
        (tick, block, arg, command, r0, r1, r2, r3, present, host, clock,
         irq, enable, signal, adma, auto_host2) = record[:16]
        ms = ((tick - first) & 0xFFFFFFFF) * 1000 / hz
        flags = command >> 16
        cmd = (flags >> 8) & 0x3F
        transfer = command & 0xFFFF
        size = block & 0xFFF
        mode = "no-data"
        if flags & 0x20:
            mode = dma_modes[(host >> 3) & 3] if transfer & 1 else "PIO"
        annotation = ""
        key = (flags, arg, transfer, block)
        if cmd == 8 and key != previous_command:
            if flags & 0x20 and arg == 0 and size == 512 and transfer & 0x10:
                annotation = " MMC SEND_EXT_CSD"
            elif not flags & 0x20 and arg & 0xFF == 0xAA:
                annotation = " SD SEND_IF_COND"
        previous_command = key
        print(
            f"{ms:10.3f} ms  CMD{cmd:02} flags=0x{flags & 0xFF:02X} "
            f"arg=0x{arg:08X} block={size}x{block >> 16} "
            f"xfer=0x{transfer:04X} {mode}{annotation}\n"
            f"  rsp={r0:08X}/{r1:08X}/{r2:08X}/{r3:08X} "
            f"present={present:08X} irq={irq:08X} enable={enable:08X} signal={signal:08X}\n"
            f"  host={host:08X} host2={auto_host2 >> 16:04X} "
            f"clock={clock:08X} adma_err={adma & 0xFF:02X} auto_cmd_err={auto_host2 & 0xFFFF:04X}"
        )
        if words == 22:
            xfer16, dll, vendor, vendor_caps, core, gcc = record[16:]
            print(f"  xfer16={xfer16:04X} dll={dll:08X} vendor={vendor:08X} "
                  f"vendor_caps={vendor_caps:08X} core={core:08X} gcc={gcc:08X}")
    if full:
        print("SDHCI command trace reached its buffer limit.")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--vid", type=lambda x: int(x, 0), default=VID)
    p.add_argument("--pid", type=lambda x: int(x, 0), default=PID)
    sub = p.add_subparsers(dest="action", required=True)

    sub.add_parser("ping")
    sub.add_parser("info")
    sub.add_parser("status")
    sub.add_parser("reboot")
    recovery = sub.add_parser("reboot-recovery", help="reboot from WinPE to TWRP")
    recovery.add_argument("--serial", help="ADB serial to verify in recovery")
    sub.add_parser("shell")
    sub.add_parser("ramlog", help="print RAM crash log of the previous and current boot")

    mr = sub.add_parser("mem-read")
    mr.add_argument("addr", type=lambda x: int(x, 0))
    mr.add_argument("size", type=lambda x: int(x, 0))
    mr.add_argument("--out", type=pathlib.Path)

    mw = sub.add_parser("mem-write")
    mw.add_argument("addr", type=lambda x: int(x, 0))
    mw_grp = mw.add_mutually_exclusive_group(required=True)
    mw_grp.add_argument("--hex")
    mw_grp.add_argument("--file", type=pathlib.Path)

    cm = sub.add_parser("cmd")
    cm.add_argument("command", nargs=argparse.REMAINDER)

    re_p = sub.add_parser("run-efi")
    re_p.add_argument("efi", type=pathlib.Path)

    handoff = sub.add_parser("usb-windows", help="release USB to WP8.1; paired recovery firmware/driver reclaim failed enumeration after 60s")
    handoff.add_argument("--check", action="store_true", help="only check Windows readiness")
    sub.add_parser("usb-return", help="show CPU1MON USB recovery count and last startup-watchdog snapshot")
    sub.add_parser("cpu1-status", help="read CPU1 monitor mailbox and crash record")
    sub.add_parser("cpu1-log", help="dump live CPU1 event log from 0xD8002000")
    sub.add_parser("cpu1-sdcc-trace", help="dump passive SDCC handoff register changes")
    sub.add_parser("cpu1-sdcc-commands", help="dump sampled Windows SDHCI command and error status")

    cb = sub.add_parser("cpu1-bugcheck", help="read captured KeBugCheckEx context at kbase+0x1DF780")
    cb.add_argument("--translations", action="store_true", help="show IRP and stack PAR from diagnostic firmware")
    cb.add_argument("kbase", type=lambda x: int(x, 0))

    cp = sub.add_parser("cpu1-peek", help="read 32-bit word via CPU1 monitor")
    cp.add_argument("addr", type=lambda x: int(x, 0))

    cd = sub.add_parser("cpu1-dump", help="dump physical memory via CPU1 monitor")
    cd.add_argument("addr", type=lambda x: int(x, 0))
    cd.add_argument("size", type=lambda x: int(x, 0))
    cd.add_argument("out", type=pathlib.Path)

    cw = sub.add_parser("cpu1-wdt", help="control MSM8917 watchdog via CPU1 monitor")
    cw.add_argument("op", choices=("off", "kick"))

    a = p.parse_args()
    if a.action == "reboot-recovery" and a.serial and not shutil.which("adb"):
        p.error("--serial requires adb on PATH")
    dev = open_device(a.vid, a.pid)

    if a.action == "ping":
        pkt = ctrl_in(dev, REQ_PING, 16)
        magic = pkt[:12].decode("ascii", errors="replace")
        flags = struct.unpack("<I", pkt[12:16])[0]
        print(f"magic={magic} flags=0x{flags:08x} (disk={bool(flags&1)} bds={bool(flags&2)})")
    elif a.action == "info":
        vals = struct.unpack("<6Q", ctrl_in(dev, REQ_SYS_INFO, 48))
        names = ("gST", "gBS", "gRT", "ImageHandle", "CursorAddr", "StageSize")
        for k, v in zip(names, vals):
            print(f"{k}: 0x{v:016x}")
    elif a.action == "status":
        st = job_status(dev)
        print(
            f"state={st['state_name']} type={st['type_name']} "
            f"heartbeat={st['heartbeat']} timer_callbacks={st['timer_callbacks']} "
            f"usb_polls={st['usb_polls']} ebs_attempts={st['ebs_attempts']} "
            f"cmd_len={st['cmd_len']} last_status=0x{st['last_status']:016x} "
            f"last_poll_status=0x{st['last_poll_status']:016x} flags=0x{st['flags']:08x}"
        )
    elif a.action == "mem-read":
        data = mem_read(dev, a.addr, a.size)
        if a.out:
            a.out.write_bytes(data)
            print(f"Wrote {len(data)} bytes to {a.out}")
        else:
            for off in range(0, len(data), 16):
                row = data[off:off + 16]
                hexpart = " ".join(f"{b:02x}" for b in row)
                asc = "".join(chr(b) if 32 <= b <= 126 else "." for b in row)
                print(f"{a.addr + off:08x}: {hexpart:<47}  {asc}")
    elif a.action == "mem-write":
        data = bytes.fromhex(a.hex) if a.hex else a.file.read_bytes()
        mem_write(dev, a.addr, data)
        print(f"Wrote {len(data)} bytes to 0x{a.addr:08x}")
    elif a.action == "cmd":
        print(cmd_exec(dev, " ".join(a.command)), end="")
    elif a.action == "run-efi":
        status = run_efi(dev, a.efi.read_bytes())
        print(f"EFI_STATUS: 0x{status:016x}")
    elif a.action == "ramlog":
        for title, base in (("PREVIOUS BOOT", RAMLOG_BASE + RAMLOG_HALF),
                            ("CURRENT BOOT", RAMLOG_BASE)):
            entry = read_ramlog(dev, base)
            print(f"===== {title} =====")
            if entry is None:
                print("(empty)")
            else:
                print(f"(sequence {entry[0]})")
                print(entry[1], end="")
    elif a.action == "reboot":
        ctrl_out(dev, REQ_REBOOT)
        print("Reboot requested.")
    elif a.action == "reboot-recovery":
        ctrl_out(dev, REQ_REBOOT_RECOVERY)
        print("Recovery reboot requested.", flush=True)
        if a.serial:
            adb = ["adb", "-s", a.serial]
            try:
                subprocess.run([*adb, "wait-for-recovery"], timeout=90, check=True)
                version = subprocess.check_output(
                    [*adb, "shell", "getprop", "ro.twrp.version"], timeout=10, text=True
                ).strip()
            except (subprocess.TimeoutExpired, subprocess.CalledProcessError) as error:
                raise SystemExit(f"Could not verify TWRP on {a.serial}: {error}") from error
            if not version:
                raise SystemExit(f"{a.serial} is in recovery, but did not report a TWRP version.")
            print(f"TWRP {version} connected on {a.serial}.")
    elif a.action == "usb-windows":
        if mem_read(dev, 0xD8053100, 4) != b"ARM1":
            raise SystemExit("Windows USB handoff is not armed. Check firmware and J250Keys; USB retained.")
        if a.check:
            print("Windows USB handoff armed. CPU1MON still connected.")
        else:
            ctrl_out(dev, REQ_USB_WINDOWS, value=0x5750)
            print("Handoff requested. If Windows gets no USB address in 60s, recovery builds request CPU1MON back. Hold Home at Project Mu startup to stay in CPU1MON.")
    elif a.action == "usb-return":
        owner, watch, cmd, sts, port, addr, count = struct.unpack("<4s4s5I", mem_read(dev, 0xD8053100, 28))
        print(f"owner={owner!r} watch={watch!r} returns={count} cmd={cmd:#x} sts={sts:#x} port={port:#x} addr={addr >> 25}")
        if watch == b'TIME' and count:
            otg, cfg, intr, mode, ep = struct.unpack('<5I', mem_read(dev, 0xD805311C, 20))
            print(f"DEBUG 267+ otg={otg:#x} bsv={(otg>>11)&1} cfg2={cfg:#x} intr={intr:#x} mode={mode:#x} ep={ep:#x}")
    elif a.action == "cpu1-status":
        pkt = ctrl_in(dev, REQ_CPU1_STATUS, 120)
        mb = struct.unpack("<16I", pkt[:64])
        cr = struct.unpack("<14I", pkt[64:120])
        print(
            f"magic=0x{mb[0]:08x} ver={mb[1]} state={mb[2]} mpidr=0x{mb[3]:08x} "
            f"cpsr=0x{mb[4]:08x} sctlr=0x{mb[5]:08x} hb={mb[6]} "
            f"cntpct=0x{(mb[8] << 32) | mb[7]:016x}"
        )
        print(
            f"usb_handoff={mb[9]} usb_state={mb[10]} usb_resets={mb[11]} "
            f"usb_setups={mb[12]} wdt_en=0x{mb[13]:08x} wdt_sts=0x{mb[14]:08x} "
            f"kernel_base=0x{mb[15]:08x}"
        )
        if cr[0] == 0x43525348:
            print(
                f"CRASH code=0x{cr[1]:08x} args={cr[2]:08x},{cr[3]:08x},{cr[4]:08x},{cr[5]:08x} "
                f"pc={cr[6]:08x} lr={cr[7]:08x} sp={cr[8]:08x} cpsr={cr[9]:08x} "
                f"dfsr={cr[10]:08x} dfar={cr[11]:08x} ifsr={cr[12]:08x} ifar={cr[13]:08x}"
            )
    elif a.action == "cpu1-peek":
        val = struct.unpack("<I", mem_read(dev, a.addr, 4))[0]
        print(f"0x{a.addr:08x}: 0x{val:08x}")
    elif a.action == "cpu1-dump":
        data = mem_read(dev, a.addr, a.size)
        a.out.write_bytes(data)
        print(f"Wrote {len(data)} bytes from 0x{a.addr:08x} to {a.out}")
    elif a.action == "cpu1-wdt":
        ctrl_out(dev, REQ_CPU1_WDT, value=0 if a.op == "off" else 1)
        print(f"WDT {a.op} sent.")
    elif a.action == "cpu1-log":
        magic, count, dropped, _ = struct.unpack("<4I", mem_read(dev, 0xD8002000, 16))
        if magic != 0x43314C47:
            print(f"(no CPU1LOG magic=0x{magic:08x})")
        else:
            count = min(count, 120)
            print(f"[CPU1LOG] count={count} dropped={dropped}")
            if count > 0:
                raw = mem_read(dev, 0xD8002010, count * 24)
                for i in range(count):
                    t, tag, a0, a1, a2, a3 = struct.unpack("<6I", raw[i * 24:(i + 1) * 24])
                    tag_s = tag.to_bytes(4, "little").decode("ascii", errors="replace")
                    print(f"[CPU1LOG] #{i} t=0x{t:08x} {tag_s} a0={a0:08x} a1={a1:08x} a2={a2:08x} a3={a3:08x}")
    elif a.action == "cpu1-sdcc-trace":
        trace_base = 0xD8001200
        magic, count, hz, _ = struct.unpack("<4I", mem_read(dev, trace_base, 16))
        if magic != 0x53444343 or not count or not hz:
            print("No SDCC handoff trace recorded.")
        elif count > 64:
            raise SystemExit(f"Invalid SDCC trace entry count: {count}")
        else:
            raw = mem_read(dev, trace_base + 16, count * 16)
            first, = struct.unpack_from("<I", raw)
            for tick, power, clock, signal in struct.iter_unpack("<4I", raw):
                ms = ((tick - first) & 0xFFFFFFFF) * 1000 / hz
                if not power & (1 << 31):
                    print(f"{ms:10.3f} ms  AHB clock gated")
                    continue
                print(
                    f"{ms:10.3f} ms  request=0x{power & 0xF:X} "
                    f"ack=0x{(power >> 4) & 0xF:X} slot_power=0x{(power >> 8) & 0xFF:02X} "
                    f"clock=0x{clock & 0xFFFF:04X} reset=0x{clock >> 24:02X} "
                    f"irq_signal=0x{signal:08X}"
                )
            if count == 64:
                print("SDCC trace reached its 64-entry limit.")
    elif a.action == "cpu1-sdcc-commands":
        dump_sdcc_commands(dev)
    elif a.action == "cpu1-bugcheck":
        record = mem_read(dev, a.kbase + 0x1DF780, 56 if a.translations else 48)
        vals = struct.unpack_from("<12I", record)
        print(
            f"code=0x{vals[0]:08x} args={vals[1]:08x},{vals[2]:08x},{vals[3]:08x},{vals[4]:08x}\n"
            f"lr={vals[5]:08x} sp={vals[6]:08x} cpsr={vals[7]:08x}\n"
            f"dfsr={vals[8]:08x} dfar={vals[9]:08x} ifsr={vals[10]:08x} ifar={vals[11]:08x}"
        )
        if a.translations:
            irp_par, stack_par = struct.unpack_from("<2I", record, 48)
            print(f"irp_par=0x{irp_par:08x} stack_par=0x{stack_par:08x}")
    elif a.action == "shell":
        while True:
            try:
                line = input("j250f-pyusb> ").strip()
            except (EOFError, KeyboardInterrupt):
                print()
                break
            if not line:
                continue
            if line in ("quit", "exit"):
                break
            print(cmd_exec(dev, line), end="")


if __name__ == "__main__":
    main()
