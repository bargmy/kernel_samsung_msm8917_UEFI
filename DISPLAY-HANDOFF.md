# J250F display ownership changes

Display 235 adds GPU preparation and DMA ownership constraints described in
[GPU-PREPARATION.md](GPU-PREPARATION.md). The display handshake below remains
compatible with Display 234.

These files extend the multicore firmware. They do not replace the Wi-Fi
233 ACPI device or its resource contract. The Windows miniport and this UEFI
must use the identical `J250fDisplayHandoff.h` / `j250_display_handoff.h` ABI.

## What changes on the phone

The existing firmware exposes a 540 × 960 BGRX GOP buffer at `0xA8500000`.
Samsung's inherited panel buffer can instead be packed BGR888 at `0xA8001000`.
The original firmware tries to move the inherited MDP pipe to the BGRX buffer
at ExitBootServices. If that transition fails, CPU1 periodically converts rows
from the GOP buffer into the panel buffer.

This change preserves that boot fallback. A native Windows driver can request
exclusive framebuffer **write** ownership. CPU1 finishes its current row,
executes a full system data barrier, and acknowledges the request. From that
acknowledgement until an explicit release, CPU1 does not copy any display rows.
There is no timer, heartbeat expiry, or automatic firmware reclaim. USB, keys,
battery polling and the existing diagnostic heartbeat continue independently.

Firmware GOP blits, its shadow timer, the framebuffer text console and the
memory drawing library stop drawing after ExitBootServices. Runtime drivers
use the null serial library, so a runtime log cannot repaint the panel or use
a stale physical framebuffer pointer after the OS virtual map changes.
Read-only USB framebuffer diagnostics remain available; a screenshot may
contain parts of two frames. USB writes to either framebuffer, the ownership
page or MDSS are refused after ExitBootServices, including an OUT transfer
whose data arrives after the request was first accepted. MDSS reads are also
refused while Windows owns the display because register reads may have side
effects. Arbitrary USB debug access is not a security boundary: these guards
cover direct display targets, not a hostile debugger rewriting executable code.

On an explicit driver handback, the Windows driver must first finish its own
frame writes and issue a full barrier, then send RELEASE and wait for its exact
acknowledgement. CPU1 may then resume the original fallback conversion. This
supports returning the original BGRX POST buffer to Windows basic display.
A stopped or hung driver never causes firmware to reclaim ownership by itself.

## Native Windows crash display

The baseline firmware replaced the matching RT 8.1 kernel's `KeBugCheckEx`
with a fixed capture-and-halt stub. That diagnostic path prevented Windows
from reaching a display miniport's `SystemDisplayEnable`/`SystemDisplayWrite`
callbacks. The new platform setting `J250F_LEGACY_BUGCHECK_TRAP` defaults to
`0`, retaining the normal Windows crash path. The historical stub bytes and
matching-kernel diagnostic code remain in the source. An explicitly selected
debug build can restore the old behavior with the platform build option
`-D J250F_LEGACY_BUGCHECK_TRAP=1`; that setting intentionally disables the
normal Windows crash-screen path again. The CPU1 kernel address/heartbeat
monitor remains enabled independently of this option.

## Published hardware information

The new ACPI device is `ACPI\HNBD0001` (`\_SB.JDIS`), a development identifier.
Its only memory resources are:

| Physical base | Bytes | Purpose |
| --- | ---: | --- |
| `0xD800C000` | `0x1000` | Ownership protocol page |
| `0xA8000000` | `0x300000` | Existing reserved panel memory |
| `0xA8500000` | `0x200000` | Existing reserved BGRX GOP memory |

The ownership page is already inside the platform's upper reserved DRAM.
It is after the CPU1 code window (`0xD8008000..0xD800BFFF`) and before the SDCC
command trace (`0xD8010000`). The UEFI memory map now splits the surrounding
write-back region so this page has one uncached mapping. The old memory-map
helper returned a pointer to a local stack array; that array is now static so
its contents remain valid when the caller installs the page tables.

The descriptor is 128 bytes, version 1, signature `JHD1` (`0x3144484A`). Its
framebuffer address, format, pitch and size come from matching the inherited
MDP source registers **after** the existing direct32 attempt. Publication
requires one matching source and one video-mode controller, exact 540 × 960
source/image/output dimensions, zero source and destination offsets, the known
BGR888 or BGRX8888 layout, and no compression, flips or deinterlacing. Ambiguous,
cropped, scaled, rotated or command-mode arrangements are not advertised as a
supported native display device. No guessed panel timing, DSI reset sequence,
power transition or GPU operation is introduced here.

`_STA` exposes the device only when the signature, version, byte count and
live/video/EBS flags are valid. The driver additionally requires the CPU1
monitor flag and a successful ownership exchange. The descriptor preserves
the original GOP buffer address and pitch for release. MDP register addresses
in the descriptor are diagnostic snapshots, not Windows MMIO resources.

## Protocol ordering

All fields are little-endian 32-bit words. Both participants map the ownership
page uncached. A Windows driver uses one serialized command producer:

1. Write `Command` (`1` = ACQUIRE, `2` = RELEASE).
2. Execute a full memory barrier.
3. Write a new, nonzero `RequestSequence`, skipping zero on wrap.
4. Poll `AckSequence` for that exact value; then validate `Status` and `Owner`.
5. Begin framebuffer writes only after a successful ACQUIRE acknowledgement.

CPU1 processes requests only between scanlines. It rereads the sequence around
the command, checks the published readiness flags, completes prior writes,
sets the owner and result, issues a full barrier, and writes the acknowledgement
last. A timeout does not confer ownership. A driver must not assume success,
write the framebuffer, or silently reuse a previously acknowledged sequence.

A firmware warm boot clears stale descriptor contents before the first console
output. ExitBootServices publication is one-time: a later callback cannot reset
an established owner or overwrite the Windows sequence fields.

## Regeneration and checks

The generated payload and AML header are included, so applying the source
changes does not require regenerating them. To regenerate after source edits:

```text
python3 scripts/build_j250f_cpu1.py
python3 scripts/build_j250f_display.py
```

The payload builder requires clang and LLD with the ARM target. It can use
`llvm-objcopy` or LLD's binary output. The AML builder requires ACPICA `iasl`.
The payload remains bounded by the 16 KiB code reservation.

The included host checks compile the actual ownership helper and MDP discovery
code with AddressSanitizer/UndefinedBehaviorSanitizer, using explicit mock MMIO
for the latter. They exercise sequence wrap and races, persistent exclusion,
explicit release, malformed descriptors, unsupported geometry, failed MDP
transition rollback and USB target exclusions. ACPICA executes the generated
SSDT against simulated SystemMemory, tests valid and invalid `_STA` cases,
and verifies the exact `_CRS`, `_HID` and `_CCA` values:

```text
python3 scripts/test_j250f_display.py --report display-uefi-tests.json
```

These checks access no phone hardware. The CPU1 payload was rebuilt with LLVM
19.1.7; the 219-byte SSDT was built with ACPICA 20260930 with zero errors and
warnings. A full Project Mu image has **not** been built or booted here; the
supplied UEFI archive does not contain its external Mu dependencies. Do not
interpret a host test or payload compilation as a validated firmware image.

For the first device test, keep the existing firmware recovery path available,
verify the new ACPI device is present, and collect the 128-byte ownership page
before and after the Windows adapter starts. An acknowledged Windows owner
with a static CPU1 display-copy path is the specific handoff result to verify.
The Windows driver package documents its own installation and diagnostics.
