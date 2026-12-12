# Display 235 GPU preparation

This overlay extends the Display 234 ownership changes and preserves the
Wi-Fi 233 preparation. Its additional ACPI resources are GPU CSR
`0x01C00000/0x10000`, GPU SMMU `0x01F00000/0x10000`, and the reserved
noncached arena `0xD8800000/0x800000`. The development device remains
`ACPI\HNBD0001`. The arena is reserved from the upper RAM bank and reduces usable RAM by 8 MiB.

The shared power provider now prepares the nominal 200 MHz GPU core clock,
SMMU/bus clocks and GPU power domain, uses acknowledged active/sleep CX and
BIMC-GPU votes, proves ME/VBIF halt, and asks secure firmware to restore GPU
SMMU routing for device18/context0. The bounded SCM32 probe and transaction
preserve continuation registers. GPU preparation success is separate from
storage-provider success. A valid per-request RPM NACK is reported without
poisoning the shared channel; transport/framing/timeout uncertainty remains
latched. There is no second RPM client or guessed SMMU bypass configuration.

The 256-byte `JGPU` descriptor at `0xD800C200` records preparation stages and
raw SCM status. After the final live scanout is known, GOP adds the active
framebuffer fields and the EBS flag. A ready descriptor has build235,
stage12, flags`0x3F` and zero last/SCM statuses. It is immutable after EBS.
It certifies checked preparation only, not a GPU execution result. The chip
ID and nominal clock rate come from the supplied board sources.

The Windows driver still acquires the `JHD1` display ownership handshake at
`0xD800C000` before touching framebuffer pixels. It then validates resources
and routing, builds restricted SMMU tables, initializes the real command
processor and checks all four GPU copy/fill kernels against scratch pixels
and canaries. Windows diagnostics are separate at `0xD800C400`.

CPU1 stops drawing after the acknowledged acquire and never automatically
reclaims the display. USB writes to GPU registers, SMMU registers and the
GPU arena are blocked after EBS. GPU/SMMU register reads are blocked while
Windows owns the display. Read-only framebuffer and report capture remain
available. Before handing the framebuffer back, Windows must prove GPU DMA
halt and complete SMMU teardown.

Power and clock votes are held, including during CPU presentation fallback.
There is no GPU DVFS, runtime power collapse, full graphics rendering KMD/UMD,
or validated deep resume in this revision. Windows adapter sleep halts the
GPU and returns to CPU presentation at D0 until the next device start. The
supplied downstream KGSL cold-start workaround differs from the mainline
startup used here; applicability to this fixed compute path needs phone data.

Rebuild the monitor and display SSDT with the existing scripts, then use
your full Project Mu build. This overlay contains source and regenerated
embedded headers, not a complete flashable image. The combined Display 235
driver package contains implementation sources, licenses, provenance,
hardware-test instructions and the read-only report decoder.
