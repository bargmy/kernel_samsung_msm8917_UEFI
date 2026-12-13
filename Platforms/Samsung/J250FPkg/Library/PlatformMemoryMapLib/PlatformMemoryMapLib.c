#include <Library/BaseLib.h>
#include <Library/PlatformMemoryMapLib.h>
#include <J250fRuntimeBreadcrumb.h>
#include <Protocol/J250fDisplaySync.h>
#include <Protocol/J250fDisplayHandoff.h>
#include <Protocol/J250fGpuHandoff.h>

static ARM_MEMORY_REGION_DESCRIPTOR_EX gDeviceMemoryDescriptorEx[] = {
    /* Name               Address     Length      HobOption        ResourceAttribute    ArmAttributes
                                                          ResourceType          MemoryType */

    /* DDR Regions */
    /* Low DRAM: Quarantined & Protected Handoff Staging Area (Bootloader BootShim, Staged Payload, ATAGS/DTB at 0x81E00000) */
    {"Bootloader Handoff",0x80000000, 0x02000000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
    {"Low DRAM Reserved", 0x82000000, 0x02300000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
    {"ADSP Reserved",     0x8c200000, 0x01800000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
#if defined(J250F_WCNSS_TRIAL) && J250F_WCNSS_TRIAL
    {"WCNSS Reserved",    0x8da00000, 0x00700000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
#endif

    /* System RAM between the Venus and modem reservations. */
    {"RAM below modem",   0x90000000, 0x03000000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},

    /* High DRAM: UEFI Execution Regions (Quarantined away from Qualcomm TrustZone 0x84300000-0x86000000) */
    {"UEFI FD",           0x99000000, 0x00300000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
    {"CPU Vectors",       0x99300000, 0x00010000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
    {"UEFI Stack",        0x99310000, 0x00080000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
    {"Log Buffer",        0x99390000, 0x00010000, AddMem, SYS_MEM, SYS_MEM_CAP, RtData, WRITE_BACK_XN},
    {"Info Blk",          0x993a0000, 0x00001000, AddMem, SYS_MEM, SYS_MEM_CAP, RtData, WRITE_BACK_XN},
    {"DXE Heap",          0x993a1000, 0x0eb5f000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},

    /* RAM crash log (J250fRamLog.h): survives warm/watchdog reset, write-through. */
    {"RAM Log",           0xa7f00000, 0x000ff000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_THROUGH_XN},
    {"Reset Breadcrumb", J250F_BREADCRUMB_BASE, SIZE_4KB, AddMem, SYS_MEM, SYS_MEM_CAP, RtData, UNCACHED_UNBUFFERED_XN},

    /* Continuous Splash Hardware Framebuffer (Samsung J250F Rev00-Rev04, 540x960 32bpp) */
    {"Display Reserved",  0xa8000000, 0x00300000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_THROUGH_XN},

    /* Physical banks reported by the J250F kernel. DRAM ends at 0xb0000000
       in the lower bank and resumes at 0xc0000000. */
    {"RAM Partition 2",   0xa8300000, 0x00200000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"Windows GOP Buffer", J250F_SHADOW_BASE, J250F_SHADOW_SIZE, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_THROUGH_XN},
    {"RAM Partition 2",   0xa8700000, 0x07900000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    /* TWRP reports the entire [0xc0000000, 0xf0000000) bank as RAM.
       Preserve CPU1MON, audio, storage traces and the parking pages in
       the first two MiB at D8000000, and the WCNSS handoff at D9000000. */
    {"RAM Partition 3",   0xc0000000, 0x18000000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    /* CPU1 runs with its MMU off. The ownership page must have no cached
       alias on CPU0, otherwise a visible ACK would not establish exclusion. */
    {"Upper RAM Reserved",0xd8000000, 0x0000c000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
    {"Display Handoff", J250_DISPLAY_HANDOFF_ADDRESS, J250_DISPLAY_HANDOFF_BYTES,
       AddMem, MEM_RES, PRESENT | INITIALIZED | TESTED | UNCACHEABLE,
       Reserv, UNCACHED_UNBUFFERED_XN},
    {"Upper RAM Reserved",0xd800d000, 0x001f3000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
    {"RAM between IPC",   0xd8200000, 0x00600000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    /* No cached CPU alias for GPU commands, fences or page-table walks. */
    {"GPU DMA Arena", J250_GPU_ARENA_BASE, J250_GPU_ARENA_BYTES,
       AddMem, MEM_RES, PRESENT | INITIALIZED | TESTED | UNCACHEABLE,
       Reserv, UNCACHED_UNBUFFERED_XN},
    {"WCNSS handoff",     0xd9000000, 0x00100000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
    {"Upper system RAM",  0xd9100000, 0x16f00000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},

    // Samsung DTS SMEM: reserved shared APPS/RPM memory, uncached device map.
    {"RPM SMEM", 0x86300000, 0x00100000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE},

    /* Register regions (Qualcomm Snapdragon 425 MSM8917 MMIO windows, 1MB section aligned) */
    {"MPM / PS_HOLD",     0x00400000, 0x00100000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
    {"TLMM/GCC/MDSS/SPMI",0x01000000, 0x02000000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
    {"SDCC / BLSP / USB", 0x07800000, 0x00200000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
    {"IMEM",              0x08600000, 0x00100000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
#if defined(J250F_WCNSS_TRIAL) && J250F_WCNSS_TRIAL
    {"WCNSS MMIO",        0x0A000000, 0x00300000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
#endif
    {"GIC / APCS / Timer",0x0B000000, 0x00200000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},

    /* Terminator for MMU */
    {"Terminator", 0, 0, 0, 0, 0, 0, 0}};

ARM_MEMORY_REGION_DESCRIPTOR_EX *GetPlatformMemoryMap()
{
    return gDeviceMemoryDescriptorEx;
}
