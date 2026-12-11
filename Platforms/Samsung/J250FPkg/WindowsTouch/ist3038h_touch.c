/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Standalone Windows RT 8.1 ARM32 WDM HID minidriver for Imagis IST3038H
 * (ACPI\IST3038) on Samsung Galaxy J2 Pro (SM-J250F, MSM8917).
 *
 * Talks directly to MSM8917 TLMM MMIO (0x01000000):
 *   - GPIO 10: I2C3 SDA (bit-banged)
 *   - GPIO 11: I2C3 SCL (bit-banged)
 *   - GPIO 65: IST3038H INT (active-low input)
 *   - GPIO 91: IST3038H power enable (active-high output)
 */
#include <wdm.h>
#include <ntiologc.h>
#include "armddk.h"
#include <hidport.h>

_Static_assert(sizeof(IO_STACK_LOCATION) == 0x28, "Windows RT ARM32 IRP stack ABI");

static inline ULONG ArmReadReg32(volatile ULONG *Reg)
{
    ULONG v = *Reg;
    __asm__ volatile("dsb sy" ::: "memory");
    return v;
}

static inline VOID ArmWriteReg32(volatile ULONG *Reg, ULONG Val)
{
    __asm__ volatile("dsb sy" ::: "memory");
    *Reg = Val;
}

#undef READ_REGISTER_ULONG
#undef WRITE_REGISTER_ULONG
#define READ_REGISTER_ULONG(r)     ArmReadReg32((volatile ULONG *)(r))
#define WRITE_REGISTER_ULONG(r, v) ArmWriteReg32((volatile ULONG *)(r), (v))

#define TLMM_PHYS_BASE     0x01000000ULL
#define TLMM_SPAN          0x0005C000U
#define GPIO_CFG(b, p)     ((PULONG)((PUCHAR)(b) + ((ULONG)(p) * 0x1000U)))
#define GPIO_IN_OUT(b, p)  ((PULONG)((PUCHAR)(b) + ((ULONG)(p) * 0x1000U) + 4U))
#define GPIO_INTR_CFG(b, p) ((PULONG)((PUCHAR)(b) + ((ULONG)(p) * 0x1000U) + 8U))
#define GPIO_INTR_STATUS(b, p) ((PULONG)((PUCHAR)(b) + ((ULONG)(p) * 0x1000U) + 12U))
#define GPIO_INTR_ENABLE    1U
#define GPIO_INTR_RAW       (1U << 4)
#define GPIO_INTR_FALLING   ((2U << 2) | (1U << 1))

#define GPIO_I2C_SDA       10U
#define GPIO_I2C_SCL       11U
#define GPIO_TOUCH_INT     65U
#define GPIO_TOUCH_PWR     91U

#define IST3038_I2C_ADDR   0x50U
#define IST30XX_HIB_INTR   0xB00B0104U
#define IST30XX_HIB_STATUS 0xB00B0100U
#define IST30XX_HIB_COORD  0xB80B0108U /* Coordinate register with burst access. */
#define IST30XX_HIB_CMD    0xB00B011CU
#define IST30XX_I2C_CTRL   0xB0000000U
#define IST30XX_I2C_32BIT  0x003912D8U
#define IST30XX_CHIP_ID    0xC0001000U
#define IST3038H_ID        0x038DU
#define IST30XX_START      0x00010001U
#define TOUCH_REPORT_ID    1U
#define TOUCH_CAPS_ID      2U
#define TOUCH_CERT_ID      0x44U
#define TOUCH_CONTACTS     10U
#define TOUCH_REPORT_SIZE  (1U + TOUCH_CONTACTS * 6U + 3U)
#define TOUCH_QUEUE_SIZE   8U
#define TOUCH_STATUS_MAGIC 0x75U
#define TOUCH_STATUS_DOWN  (1U << 20)

typedef struct {
    USHORT X;
    USHORT Y;
} TOUCH_POSITION;

#define TOUCH_MAX_X        539
#define TOUCH_MAX_Y        959

typedef struct _IST3038_EXT {
    PDEVICE_OBJECT  LowerDevice;
    PUCHAR          TlmmBase;
    KSPIN_LOCK      Lock;
    KMUTEX          HardwareLock;
    IO_CSQ          ReadQueue;
    LIST_ENTRY      Reads;
    HANDLE          PollThread;
    KEVENT          StopEvent;
    BOOLEAN         Started;
    BOOLEAN         PnpStarted;
    ULONG           SavedConfig[4];
    ULONG           SavedPower;
    ULONG           SavedInterruptConfig;
    USHORT          ActiveContacts;
    TOUCH_POSITION  Positions[TOUCH_CONTACTS];
    UCHAR           Reports[TOUCH_QUEUE_SIZE][TOUCH_REPORT_SIZE];
    ULONG           ReportHead;
    ULONG           ReportCount;
} IST3038_EXT, *PIST3038_EXT;

#define FINGER_COLLECTION \
    0x09, 0x22, \
    0xA1, 0x02, \
    0x09, 0x42, \
    0x15, 0x00, \
    0x25, 0x01, \
    0x75, 0x01, \
    0x95, 0x01, \
    0x81, 0x02, \
    0x95, 0x07, \
    0x81, 0x03, \
    0x09, 0x51, \
    0x75, 0x08, \
    0x95, 0x01, \
    0x25, TOUCH_CONTACTS - 1, \
    0x81, 0x02, \
    0xA4, \
    0x05, 0x01, \
    0x75, 0x10, \
    0x95, 0x01, \
    0x35, 0x00, \
    0x55, 0x0E, \
    0x65, 0x11, \
    0x09, 0x30, \
    0x26, TOUCH_MAX_X & 0xFF, TOUCH_MAX_X >> 8, \
    0x46, 0x6F, 0x02, \
    0x81, 0x02, \
    0x09, 0x31, \
    0x26, TOUCH_MAX_Y & 0xFF, TOUCH_MAX_Y >> 8, \
    0x46, 0x53, 0x04, \
    0x81, 0x02, \
    0xB4, \
    0xC0

/* Each frame carries ten fixed contact slots plus scan time and contact count. */
static const UCHAR g_ReportDescriptor[] = {
    0x05, 0x0D,       /* Digitizers */
    0x09, 0x04,       /* Touch Screen */
    0xA1, 0x01,       /* Application */
    0x85, TOUCH_REPORT_ID,
    FINGER_COLLECTION, FINGER_COLLECTION, FINGER_COLLECTION, FINGER_COLLECTION,
    FINGER_COLLECTION, FINGER_COLLECTION, FINGER_COLLECTION, FINGER_COLLECTION,
    FINGER_COLLECTION, FINGER_COLLECTION,
    0x09, 0x56,       /* Scan Time, 100 microsecond units */
    0x75, 0x10,
    0x95, 0x01,
    0x27, 0xFF, 0xFF, 0x00, 0x00,
    0x35, 0x00,
    0x47, 0xFF, 0xFF, 0x00, 0x00,
    0x55, 0x0C,
    0x66, 0x01, 0x10,
    0x81, 0x02,
    0x55, 0x00,
    0x65, 0x00,
    0x45, 0x00,
    0x25, TOUCH_CONTACTS,
    0x75, 0x08,
    0x09, 0x54,       /* Contact Count */
    0x81, 0x02,
    0x85, TOUCH_CAPS_ID,
    0x09, 0x55,       /* Contact Count Maximum */
    0xB1, 0x02,
    0x85, TOUCH_CERT_ID,
    0x06, 0x00, 0xFF, /* Vendor-defined certification status */
    0x09, 0xC5,
    0x26, 0xFF, 0x00,
    0x96, 0x00, 0x01,
    0xB1, 0x02,
    0xC0
};

/* Microsoft publishes this sample for hardware without a production THQA blob.
 * https://learn.microsoft.com/windows-hardware/design/component-guidelines/touchscreen-required-hid-top-level-collections
 */
static const UCHAR TouchCertificationSample[256] = {
    0xfc, 0x28, 0xfe, 0x84, 0x40, 0xcb, 0x9a, 0x87, 0x0d, 0xbe, 0x57, 0x3c, 0xb6, 0x70, 0x09, 0x88,
    0x07, 0x97, 0x2d, 0x2b, 0xe3, 0x38, 0x34, 0xb6, 0x6c, 0xed, 0xb0, 0xf7, 0xe5, 0x9c, 0xf6, 0xc2,
    0x2e, 0x84, 0x1b, 0xe8, 0xb4, 0x51, 0x78, 0x43, 0x1f, 0x28, 0x4b, 0x7c, 0x2d, 0x53, 0xaf, 0xfc,
    0x47, 0x70, 0x1b, 0x59, 0x6f, 0x74, 0x43, 0xc4, 0xf3, 0x47, 0x18, 0x53, 0x1a, 0xa2, 0xa1, 0x71,
    0xc7, 0x95, 0x0e, 0x31, 0x55, 0x21, 0xd3, 0xb5, 0x1e, 0xe9, 0x0c, 0xba, 0xec, 0xb8, 0x89, 0x19,
    0x3e, 0xb3, 0xaf, 0x75, 0x81, 0x9d, 0x53, 0xb9, 0x41, 0x57, 0xf4, 0x6d, 0x39, 0x25, 0x29, 0x7c,
    0x87, 0xd9, 0xb4, 0x98, 0x45, 0x7d, 0xa7, 0x26, 0x9c, 0x65, 0x3b, 0x85, 0x68, 0x89, 0xd7, 0x3b,
    0xbd, 0xff, 0x14, 0x67, 0xf2, 0x2b, 0xf0, 0x2a, 0x41, 0x54, 0xf0, 0xfd, 0x2c, 0x66, 0x7c, 0xf8,
    0xc0, 0x8f, 0x33, 0x13, 0x03, 0xf1, 0xd3, 0xc1, 0x0b, 0x89, 0xd9, 0x1b, 0x62, 0xcd, 0x51, 0xb7,
    0x80, 0xb8, 0xaf, 0x3a, 0x10, 0xc1, 0x8a, 0x5b, 0xe8, 0x8a, 0x56, 0xf0, 0x8c, 0xaa, 0xfa, 0x35,
    0xe9, 0x42, 0xc4, 0xd8, 0x55, 0xc3, 0x38, 0xcc, 0x2b, 0x53, 0x5c, 0x69, 0x52, 0xd5, 0xc8, 0x73,
    0x02, 0x38, 0x7c, 0x73, 0xb6, 0x41, 0xe7, 0xff, 0x05, 0xd8, 0x2b, 0x79, 0x9a, 0xe2, 0x34, 0x60,
    0x8f, 0xa3, 0x32, 0x1f, 0x09, 0x78, 0x62, 0xbc, 0x80, 0xe3, 0x0f, 0xbd, 0x65, 0x20, 0x08, 0x13,
    0xc1, 0xe2, 0xee, 0x53, 0x2d, 0x86, 0x7e, 0xa7, 0x5a, 0xc5, 0xd3, 0x7d, 0x98, 0xbe, 0x31, 0x48,
    0x1f, 0xfb, 0xda, 0xaf, 0xa2, 0xa8, 0x6a, 0x89, 0xd6, 0xbf, 0xf2, 0xd3, 0x32, 0x2a, 0x9a, 0xe4,
    0xcf, 0x17, 0xb7, 0xb8, 0xf4, 0xe1, 0x33, 0x08, 0x24, 0x8b, 0xc4, 0x43, 0xa5, 0xe5, 0x24, 0xc2
};

static const HID_DESCRIPTOR g_HidDescriptor = {
    sizeof(HID_DESCRIPTOR),
    HID_HID_DESCRIPTOR_TYPE,
    0x0100,
    0x00,
    0x01,
    { { HID_REPORT_DESCRIPTOR_TYPE, sizeof(g_ReportDescriptor) } }
};

static void I2cSetLine(PUCHAR Tlmm, ULONG Pin, BOOLEAN High)
{
    ULONG cfg = READ_REGISTER_ULONG(GPIO_CFG(Tlmm, Pin));
    if (High) {
        WRITE_REGISTER_ULONG(GPIO_CFG(Tlmm, Pin), cfg & ~(1UL << 9));
    } else {
        ULONG io = READ_REGISTER_ULONG(GPIO_IN_OUT(Tlmm, Pin));
        WRITE_REGISTER_ULONG(GPIO_IN_OUT(Tlmm, Pin), io & ~2UL);
        WRITE_REGISTER_ULONG(GPIO_CFG(Tlmm, Pin), cfg | (1UL << 9));
    }
}

static BOOLEAN I2cReadPin(PUCHAR Tlmm, ULONG Pin)
{
    return (READ_REGISTER_ULONG(GPIO_IN_OUT(Tlmm, Pin)) & 1UL) != 0UL;
}

static void I2cDelay(void) { KeStallExecutionProcessor(5); }

static BOOLEAN RaiseClock(PUCHAR tlmm)
{
    I2cSetLine(tlmm, GPIO_I2C_SCL, TRUE);
    for (ULONG attempt = 0; attempt < 40; ++attempt) {
        I2cDelay();
        if (I2cReadPin(tlmm, GPIO_I2C_SCL))
            return TRUE;
    }
    return FALSE;
}

static BOOLEAN I2cStart(PUCHAR tlmm)
{
    I2cSetLine(tlmm, GPIO_I2C_SDA, TRUE);
    I2cDelay();
    if (!RaiseClock(tlmm) || !I2cReadPin(tlmm, GPIO_I2C_SDA))
        return FALSE;
    I2cSetLine(tlmm, GPIO_I2C_SDA, FALSE);
    I2cDelay();
    I2cSetLine(tlmm, GPIO_I2C_SCL, FALSE);
    I2cDelay();
    return TRUE;
}

static VOID I2cStop(PUCHAR tlmm)
{
    I2cSetLine(tlmm, GPIO_I2C_SCL, FALSE);
    I2cSetLine(tlmm, GPIO_I2C_SDA, FALSE);
    I2cDelay();
    RaiseClock(tlmm);
    I2cSetLine(tlmm, GPIO_I2C_SDA, TRUE);
    I2cDelay();
}

static BOOLEAN I2cWriteByte(PUCHAR tlmm, UCHAR byte)
{
    for (ULONG bit = 0; bit < 8; ++bit) {
        I2cSetLine(tlmm, GPIO_I2C_SDA, (byte & (0x80U >> bit)) != 0);
        I2cDelay();
        if (!RaiseClock(tlmm))
            return FALSE;
        I2cSetLine(tlmm, GPIO_I2C_SCL, FALSE);
        I2cDelay();
    }
    I2cSetLine(tlmm, GPIO_I2C_SDA, TRUE);
    I2cDelay();
    if (!RaiseClock(tlmm))
        return FALSE;
    BOOLEAN ack = !I2cReadPin(tlmm, GPIO_I2C_SDA);
    I2cSetLine(tlmm, GPIO_I2C_SCL, FALSE);
    I2cDelay();
    return ack;
}

static BOOLEAN I2cReadByte(PUCHAR tlmm, BOOLEAN ack, UCHAR *out)
{
    UCHAR value = 0;
    I2cSetLine(tlmm, GPIO_I2C_SDA, TRUE);
    for (ULONG bit = 0; bit < 8; ++bit) {
        I2cDelay();
        if (!RaiseClock(tlmm))
            return FALSE;
        value = (UCHAR)((value << 1) | I2cReadPin(tlmm, GPIO_I2C_SDA));
        I2cSetLine(tlmm, GPIO_I2C_SCL, FALSE);
    }
    I2cSetLine(tlmm, GPIO_I2C_SDA, !ack);
    I2cDelay();
    if (!RaiseClock(tlmm))
        return FALSE;
    I2cSetLine(tlmm, GPIO_I2C_SCL, FALSE);
    I2cSetLine(tlmm, GPIO_I2C_SDA, TRUE);
    I2cDelay();
    *out = value;
    return TRUE;
}

static BOOLEAN WriteWord(PUCHAR tlmm, ULONG word)
{
    return I2cWriteByte(tlmm, (UCHAR)(word >> 24)) &&
           I2cWriteByte(tlmm, (UCHAR)(word >> 16)) &&
           I2cWriteByte(tlmm, (UCHAR)(word >> 8)) &&
           I2cWriteByte(tlmm, (UCHAR)word);
}

static BOOLEAN ReadWords(PUCHAR tlmm, ULONG address, ULONG *words, ULONG count)
{
    BOOLEAN ok = I2cStart(tlmm) && I2cWriteByte(tlmm, IST3038_I2C_ADDR << 1) &&
                 WriteWord(tlmm, address);
    if (ok)
        ok = I2cStart(tlmm) && I2cWriteByte(tlmm, (IST3038_I2C_ADDR << 1) | 1);
    for (ULONG i = 0; ok && i < count; ++i) {
        ULONG word = 0;
        for (ULONG j = 0; j < 4; ++j) {
            UCHAR byte;
            ok = I2cReadByte(tlmm, i + 1 < count || j < 3, &byte);
            if (!ok)
                break;
            word = (word << 8) | byte;
        }
        words[i] = word;
    }
    I2cStop(tlmm);
    return ok;
}

static BOOLEAN WriteRegister(PUCHAR tlmm, ULONG address, ULONG value)
{
    BOOLEAN ok = I2cStart(tlmm) && I2cWriteByte(tlmm, IST3038_I2C_ADDR << 1) &&
                 WriteWord(tlmm, address) && WriteWord(tlmm, value);
    I2cStop(tlmm);
    return ok;
}

static NTSTATUS CompleteIrp(PIRP irp, NTSTATUS status, ULONG_PTR bytes)
{
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = bytes;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static PIST3038_EXT QueueExtension(PIO_CSQ queue)
{
    return CONTAINING_RECORD(queue, IST3038_EXT, ReadQueue);
}

static NTSTATUS NTAPI InsertRead(PIO_CSQ queue, PIRP irp, PVOID context)
{
    UNREFERENCED_PARAMETER(context);
    PIST3038_EXT ext = QueueExtension(queue);
    if (!ext->Started)
        return STATUS_DEVICE_NOT_READY;
    InsertTailList(&ext->Reads, &irp->Tail.Overlay.ListEntry);
    return STATUS_SUCCESS;
}

static VOID NTAPI RemoveRead(PIO_CSQ queue, PIRP irp)
{
    UNREFERENCED_PARAMETER(queue);
    RemoveEntryList(&irp->Tail.Overlay.ListEntry);
}

static PIRP NTAPI PeekRead(PIO_CSQ queue, PIRP irp, PVOID context)
{
    UNREFERENCED_PARAMETER(context);
    PLIST_ENTRY head = &QueueExtension(queue)->Reads;
    PLIST_ENTRY next = irp ? irp->Tail.Overlay.ListEntry.Flink : head->Flink;
    return next == head ? NULL : CONTAINING_RECORD(next, IRP, Tail.Overlay.ListEntry);
}

static VOID NTAPI LockReads(PIO_CSQ queue, PKIRQL irql)
{
    KeAcquireSpinLock(&QueueExtension(queue)->Lock, irql);
}

static VOID NTAPI UnlockReads(PIO_CSQ queue, KIRQL irql)
{
    KeReleaseSpinLock(&QueueExtension(queue)->Lock, irql);
}

static VOID NTAPI CancelRead(PIO_CSQ queue, PIRP irp)
{
    UNREFERENCED_PARAMETER(queue);
    CompleteIrp(irp, STATUS_CANCELLED, 0);
}

static BOOLEAN ReadContacts(PIST3038_EXT ext, USHORT *active,
                            TOUCH_POSITION positions[TOUCH_CONTACTS])
{
    ULONG status, words[TOUCH_CONTACTS];
    if (!ReadWords(ext->TlmmBase, IST30XX_HIB_INTR, &status, 1) ||
        status == 0x8EAD8EADU || status == 0x8CA0D00EU ||
        (status & 0xFFFFFF00U) == 0xE11CE900U ||
        (status & 0xF0000FFFU) == 0x80000CABU || !(status & 0x800))
        return FALSE;

    ULONG count = (status >> 12) & 0xF;
    USHORT mask = (USHORT)(status & 0x3FF);
    ULONG activeCount = 0;
    for (ULONG i = 0; i < TOUCH_CONTACTS; ++i)
        activeCount += (mask >> i) & 1U;
    if (count != activeCount ||
        (count && !ReadWords(ext->TlmmBase, IST30XX_HIB_COORD, words, count)))
        return FALSE;

    ULONG checksum = (status & 0xFF) + ((status >> 8) & 0xFF) +
                     ((status >> 16) & 0xFF);
    ULONG wordIndex = 0;
    for (ULONG id = 0; id < TOUCH_CONTACTS; ++id) {
        if (!(mask & (1U << id)))
            continue;
        ULONG word = words[wordIndex++];
        for (ULONG shift = 0; shift < 32; shift += 8)
            checksum += (word >> shift) & 0xFF;
        ULONG x = (word >> 12) & 0xFFF;
        ULONG y = word & 0xFFF;
        if (x > TOUCH_MAX_X || y > TOUCH_MAX_Y)
            return FALSE;
        positions[id].X = (USHORT)x;
        positions[id].Y = (USHORT)y;
    }
    if ((checksum & 0xFF) != (status >> 24))
        return FALSE;
    /* Palm classification describes the frame, not a change in contact state. */
    *active = mask;
    return TRUE;
}

static BOOLEAN ControllerIsIdle(PIST3038_EXT ext)
{
    ULONG status;
    return ReadWords(ext->TlmmBase, IST30XX_HIB_STATUS, &status, 1) &&
           (status & 0xFF) == TOUCH_STATUS_MAGIC && !(status & TOUCH_STATUS_DOWN);
}

static BOOLEAN TouchInterruptPending(PIST3038_EXT ext)
{
    PUCHAR tlmm = ext->TlmmBase;
    PULONG status = GPIO_INTR_STATUS(tlmm, GPIO_TOUCH_INT);
    BOOLEAN latched = (READ_REGISTER_ULONG(status) & 1U) != 0;
    if (latched)
        WRITE_REGISTER_ULONG(status, 0);
    return latched || !I2cReadPin(tlmm, GPIO_TOUCH_INT);
}

static USHORT TouchScanTime(VOID)
{
    ULONGLONG ticks = KeQueryInterruptTime();
    ULONG remainder = 0;
    ULONG chunk = 0;
    /* Divide by 1000 in 16-bit steps. Only the low quotient word is reported. */
    for (int shift = 48; shift >= 0; shift -= 16) {
        chunk = (remainder << 16) | (USHORT)(ticks >> shift);
        remainder = chunk % 1000U;
    }
    return (USHORT)(chunk / 1000U);
}

static VOID PutWord(UCHAR *out, USHORT value)
{
    out[0] = (UCHAR)value;
    out[1] = (UCHAR)(value >> 8);
}

static VOID QueueFrame(PIST3038_EXT ext, USHORT active,
                       const TOUCH_POSITION positions[TOUCH_CONTACTS])
{
    USHORT included = active | ext->ActiveContacts;
    if (!included)
        return;

    ULONG tail = (ext->ReportHead + ext->ReportCount) % TOUCH_QUEUE_SIZE;
    UCHAR *out = ext->Reports[tail];
    RtlZeroMemory(out, TOUCH_REPORT_SIZE);
    out[0] = TOUCH_REPORT_ID;
    UCHAR count = 0;
    for (ULONG id = 0; id < TOUCH_CONTACTS; ++id) {
        if (!(included & (1U << id)))
            continue;
        BOOLEAN down = (active & (1U << id)) != 0;
        if (down)
            ext->Positions[id] = positions[id];
        UCHAR *contact = out + 1 + count++ * 6;
        contact[0] = down;
        contact[1] = (UCHAR)id;
        PutWord(contact + 2, ext->Positions[id].X);
        PutWord(contact + 4, ext->Positions[id].Y);
    }
    PutWord(out + TOUCH_REPORT_SIZE - 3, TouchScanTime());
    out[TOUCH_REPORT_SIZE - 1] = count;
    ext->ActiveContacts = active;
    ++ext->ReportCount;
}

static VOID NTAPI PollThreadProc(PVOID context)
{
    PIST3038_EXT ext = context;
    LARGE_INTEGER interval;
    interval.QuadPart = -20000LL;
    ULONGLONG lastFrame = KeQueryInterruptTime();
    while (KeWaitForSingleObject(&ext->StopEvent, Executive, KernelMode,
                                 FALSE, &interval) == STATUS_TIMEOUT) {
        while (ext->ReportCount) {
            PIRP irp = IoCsqRemoveNextIrp(&ext->ReadQueue, NULL);
            if (!irp)
                break;
            RtlCopyMemory(irp->UserBuffer, ext->Reports[ext->ReportHead], TOUCH_REPORT_SIZE);
            ext->ReportHead = (ext->ReportHead + 1) % TOUCH_QUEUE_SIZE;
            --ext->ReportCount;
            CompleteIrp(irp, STATUS_SUCCESS, TOUCH_REPORT_SIZE);
        }
        if (ext->ReportCount == TOUCH_QUEUE_SIZE)
            continue;

        TOUCH_POSITION positions[TOUCH_CONTACTS];
        USHORT active;
        if (TouchInterruptPending(ext) &&
            ReadContacts(ext, &active, positions)) {
            if (active || !ext->ActiveContacts || ControllerIsIdle(ext)) {
                QueueFrame(ext, active, positions);
                lastFrame = KeQueryInterruptTime();
            }
        }

        /* Recover a missed lift using the controller's actual idle state. */
        ULONGLONG now = KeQueryInterruptTime();
        if (ext->ReportCount < TOUCH_QUEUE_SIZE && ext->ActiveContacts &&
            now - lastFrame >= 500000ULL) {
            lastFrame = now;
            if (ControllerIsIdle(ext))
                QueueFrame(ext, 0, ext->Positions);
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS NTAPI DispatchInternalIoctl(PDEVICE_OBJECT DevObj, PIRP Irp)
{
    PIST3038_EXT Ext = (PIST3038_EXT)((PHID_DEVICE_EXTENSION)DevObj->DeviceExtension)->MiniDeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_NOT_SUPPORTED;
    ULONG_PTR info = 0;

    switch (sp->Parameters.DeviceIoControl.IoControlCode) {
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
        if (sp->Parameters.DeviceIoControl.OutputBufferLength >= sizeof(g_HidDescriptor)) {
            RtlCopyMemory(Irp->UserBuffer, &g_HidDescriptor, sizeof(g_HidDescriptor));
            info = sizeof(g_HidDescriptor);
            status = STATUS_SUCCESS;
        } else {
            status = STATUS_BUFFER_TOO_SMALL;
        }
        break;
    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        if (sp->Parameters.DeviceIoControl.OutputBufferLength >= sizeof(g_ReportDescriptor)) {
            RtlCopyMemory(Irp->UserBuffer, g_ReportDescriptor, sizeof(g_ReportDescriptor));
            info = sizeof(g_ReportDescriptor);
            status = STATUS_SUCCESS;
        } else {
            status = STATUS_BUFFER_TOO_SMALL;
        }
        break;
    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
        if (sp->Parameters.DeviceIoControl.OutputBufferLength >= sizeof(HID_DEVICE_ATTRIBUTES)) {
            PHID_DEVICE_ATTRIBUTES attr = (PHID_DEVICE_ATTRIBUTES)Irp->UserBuffer;
            attr->Size = sizeof(HID_DEVICE_ATTRIBUTES);
            attr->VendorID = 0x1B96;  /* Imagis */
            attr->ProductID = 0x3038; /* IST3038H */
            attr->VersionNumber = 0x0105;
            info = sizeof(HID_DEVICE_ATTRIBUTES);
            status = STATUS_SUCCESS;
        } else {
            status = STATUS_BUFFER_TOO_SMALL;
        }
        break;
    case IOCTL_HID_GET_FEATURE: {
        PHID_XFER_PACKET packet = Irp->UserBuffer;
        if (!packet || !packet->reportBuffer) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        if (packet->reportId == TOUCH_CAPS_ID && packet->reportBufferLen >= 2) {
            packet->reportBuffer[0] = TOUCH_CAPS_ID;
            packet->reportBuffer[1] = TOUCH_CONTACTS;
            info = 2;
        } else if (packet->reportId == TOUCH_CERT_ID &&
                   packet->reportBufferLen >= sizeof(TouchCertificationSample) + 1) {
            packet->reportBuffer[0] = TOUCH_CERT_ID;
            RtlCopyMemory(packet->reportBuffer + 1, TouchCertificationSample,
                          sizeof(TouchCertificationSample));
            info = sizeof(TouchCertificationSample) + 1;
        } else {
            break;
        }
        status = STATUS_SUCCESS;
        break;
    }
    case IOCTL_HID_READ_REPORT:
        if (!Irp->UserBuffer || sp->Parameters.DeviceIoControl.OutputBufferLength < TOUCH_REPORT_SIZE) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        status = IoCsqInsertIrpEx(&Ext->ReadQueue, Irp, NULL, NULL);
        if (NT_SUCCESS(status))
            return STATUS_PENDING;
        break;
    case IOCTL_HID_ACTIVATE_DEVICE:
    case IOCTL_HID_DEACTIVATE_DEVICE:
        status = STATUS_SUCCESS;
        break;
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = info;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static const ULONG TouchPins[] = {
    GPIO_I2C_SDA, GPIO_I2C_SCL, GPIO_TOUCH_INT, GPIO_TOUCH_PWR
};

static VOID StopTouch(PIST3038_EXT ext)
{
    KIRQL irql;
    KeAcquireSpinLock(&ext->Lock, &irql);
    ext->Started = FALSE;
    KeReleaseSpinLock(&ext->Lock, irql);
    if (ext->PollThread) {
        KeSetEvent(&ext->StopEvent, IO_NO_INCREMENT, FALSE);
        ZwWaitForSingleObject(ext->PollThread, FALSE, NULL);
        ZwClose(ext->PollThread);
        ext->PollThread = NULL;
    }
    PIRP irp;
    while ((irp = IoCsqRemoveNextIrp(&ext->ReadQueue, NULL)) != NULL)
        CompleteIrp(irp, STATUS_DEVICE_NOT_READY, 0);
    if (ext->TlmmBase) {
        WRITE_REGISTER_ULONG(GPIO_INTR_CFG(ext->TlmmBase, GPIO_TOUCH_INT),
                             ext->SavedInterruptConfig);
        WRITE_REGISTER_ULONG(GPIO_IN_OUT(ext->TlmmBase, GPIO_TOUCH_PWR), ext->SavedPower);
        for (ULONG i = 0; i < RTL_NUMBER_OF(TouchPins); ++i)
            WRITE_REGISTER_ULONG(GPIO_CFG(ext->TlmmBase, TouchPins[i]), ext->SavedConfig[i]);
        MmUnmapIoSpace(ext->TlmmBase, TLMM_SPAN);
        ext->TlmmBase = NULL;
    }
}

static VOID LogStartFailure(PDEVICE_OBJECT device, ULONG stage, NTSTATUS status, ULONG chip)
{
    PIO_ERROR_LOG_PACKET packet = IoAllocateErrorLogEntry(device,
        (UCHAR)(FIELD_OFFSET(IO_ERROR_LOG_PACKET, DumpData) + 2 * sizeof(ULONG)));
    if (!packet)
        return;
    packet->ErrorCode = IO_ERR_DRIVER_ERROR;
    packet->FinalStatus = status;
    packet->UniqueErrorValue = stage;
    packet->DumpDataSize = 2 * sizeof(ULONG);
    packet->DumpData[0] = stage;
    packet->DumpData[1] = chip;
    IoWriteErrorLogEntry(packet);
}

static NTSTATUS StartTouch(PDEVICE_OBJECT device, PIST3038_EXT ext)
{
    PHYSICAL_ADDRESS address;
    address.QuadPart = TLMM_PHYS_BASE;
    PUCHAR tlmm = MmMapIoSpace(address, TLMM_SPAN, MmNonCached);
    if (!tlmm) {
        LogStartFailure(device, 1, STATUS_INSUFFICIENT_RESOURCES, 0);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    ext->TlmmBase = tlmm;
    for (ULONG i = 0; i < RTL_NUMBER_OF(TouchPins); ++i)
        ext->SavedConfig[i] = READ_REGISTER_ULONG(GPIO_CFG(tlmm, TouchPins[i]));
    ext->SavedPower = READ_REGISTER_ULONG(GPIO_IN_OUT(tlmm, GPIO_TOUCH_PWR));
    PULONG interruptConfig = GPIO_INTR_CFG(tlmm, GPIO_TOUCH_INT);
    ext->SavedInterruptConfig = READ_REGISTER_ULONG(interruptConfig);
    WRITE_REGISTER_ULONG(GPIO_IN_OUT(tlmm, GPIO_TOUCH_PWR), ext->SavedPower | 2);
    WRITE_REGISTER_ULONG(GPIO_CFG(tlmm, GPIO_TOUCH_PWR), 0x200);
    WRITE_REGISTER_ULONG(GPIO_CFG(tlmm, GPIO_TOUCH_INT), 3);
    /* Latch falling edges locally without routing GPIO interrupts to Windows. */
    WRITE_REGISTER_ULONG(interruptConfig,
        (ext->SavedInterruptConfig & ~(GPIO_INTR_ENABLE | (7U << 1))) |
        GPIO_INTR_RAW | GPIO_INTR_FALLING);
    WRITE_REGISTER_ULONG(GPIO_INTR_STATUS(tlmm, GPIO_TOUCH_INT), 0);
    WRITE_REGISTER_ULONG(GPIO_CFG(tlmm, GPIO_I2C_SDA), 3);
    WRITE_REGISTER_ULONG(GPIO_CFG(tlmm, GPIO_I2C_SCL), 3);

    LARGE_INTEGER delay;
    delay.QuadPart = -600000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &delay);

    ULONG chipId = 0;
    ULONG stage = 0;
    if (!WriteRegister(tlmm, IST30XX_I2C_CTRL, IST30XX_I2C_32BIT))
        stage = 2;
    else if (!ReadWords(tlmm, IST30XX_CHIP_ID, &chipId, 1))
        stage = 3;
    else if ((chipId & 0xFFFF) != IST3038H_ID)
        stage = 4;
    else if (!WriteRegister(tlmm, IST30XX_HIB_CMD, IST30XX_START))
        stage = 5;
    if (stage) {
        LogStartFailure(device, stage, STATUS_IO_DEVICE_ERROR, chipId);
        StopTouch(ext);
        return STATUS_IO_DEVICE_ERROR;
    }

    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    KeClearEvent(&ext->StopEvent);
    ext->ActiveContacts = 0;
    ext->ReportHead = ext->ReportCount = 0;
    NTSTATUS status = PsCreateSystemThread(&ext->PollThread, SYNCHRONIZE, &attributes,
                                           NULL, NULL, PollThreadProc, ext);
    if (!NT_SUCCESS(status)) {
        LogStartFailure(device, 6, status, chipId);
        StopTouch(ext);
        return status;
    }
    KIRQL irql;
    KeAcquireSpinLock(&ext->Lock, &irql);
    ext->Started = TRUE;
    KeReleaseSpinLock(&ext->Lock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI DispatchPnp(PDEVICE_OBJECT device, PIRP irp)
{
    PHID_DEVICE_EXTENSION hid = device->DeviceExtension;
    PIST3038_EXT ext = hid->MiniDeviceExtension;
    UCHAR minor = IoGetCurrentIrpStackLocation(irp)->MinorFunction;
    if (minor == IRP_MN_START_DEVICE) {
        if (!IoForwardIrpSynchronously(ext->LowerDevice, irp))
            return CompleteIrp(irp, STATUS_UNSUCCESSFUL, 0);
        NTSTATUS status = irp->IoStatus.Status;
        KeWaitForSingleObject(&ext->HardwareLock, Executive, KernelMode, FALSE, NULL);
        if (NT_SUCCESS(status))
            status = StartTouch(device, ext);
        else
            LogStartFailure(device, 7, status, 0);
        ext->PnpStarted = NT_SUCCESS(status);
        KeReleaseMutex(&ext->HardwareLock, FALSE);
        return CompleteIrp(irp, status, 0);
    }
    if (minor == IRP_MN_STOP_DEVICE || minor == IRP_MN_SURPRISE_REMOVAL ||
        minor == IRP_MN_REMOVE_DEVICE) {
        KeWaitForSingleObject(&ext->HardwareLock, Executive, KernelMode, FALSE, NULL);
        ext->PnpStarted = FALSE;
        StopTouch(ext);
        KeReleaseMutex(&ext->HardwareLock, FALSE);
    }
    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(ext->LowerDevice, irp);
}

typedef struct {
    PIO_WORKITEM Item;
    PIRP Irp;
    KEVENT LowerDone;
    DEVICE_POWER_STATE State;
} TOUCH_POWER_WORK;

static NTSTATUS NTAPI PowerComplete(PDEVICE_OBJECT device, PIRP irp, PVOID context)
{
    UNREFERENCED_PARAMETER(device);
    UNREFERENCED_PARAMETER(irp);
    KeSetEvent(context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static VOID NTAPI ApplyDevicePower(PDEVICE_OBJECT device, PVOID context)
{
    TOUCH_POWER_WORK *work = context;
    PHID_DEVICE_EXTENSION hid = device->DeviceExtension;
    PIST3038_EXT ext = hid->MiniDeviceExtension;
    PIRP irp = work->Irp;
    BOOLEAN resume = work->State == PowerDeviceD0;
    KeWaitForSingleObject(&ext->HardwareLock, Executive, KernelMode, FALSE, NULL);
    if (!resume && ext->TlmmBase)
        StopTouch(ext);
    KeReleaseMutex(&ext->HardwareLock, FALSE);

    IoCopyCurrentIrpStackLocationToNext(irp);
    IoSetCompletionRoutine(irp, PowerComplete, &work->LowerDone, TRUE, TRUE, TRUE);
    PoCallDriver(ext->LowerDevice, irp);
    KeWaitForSingleObject(&work->LowerDone, Executive, KernelMode, FALSE, NULL);

    NTSTATUS status = irp->IoStatus.Status;
    KeWaitForSingleObject(&ext->HardwareLock, Executive, KernelMode, FALSE, NULL);
    if (ext->PnpStarted && !ext->TlmmBase && (resume == NT_SUCCESS(status)))
        StartTouch(device, ext); /* Restore input on D0 or after a rejected suspend. */
    KeReleaseMutex(&ext->HardwareLock, FALSE);
    IoFreeWorkItem(work->Item);
    ExFreePoolWithTag(work, 'pTsI');
    IoCompleteRequest(irp, IO_NO_INCREMENT);
}

static NTSTATUS NTAPI ForwardPower(PDEVICE_OBJECT device, PIRP irp)
{
    PHID_DEVICE_EXTENSION hid = device->DeviceExtension;
    PoStartNextPowerIrp(irp);
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    if (stack->MinorFunction == IRP_MN_SET_POWER &&
        stack->Parameters.Power.Type == DevicePowerState) {
        TOUCH_POWER_WORK *work = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*work), 'pTsI');
        if (!work)
            return CompleteIrp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
        work->Item = IoAllocateWorkItem(device);
        if (!work->Item) {
            ExFreePoolWithTag(work, 'pTsI');
            return CompleteIrp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
        }
        work->Irp = irp;
        work->State = stack->Parameters.Power.State.DeviceState;
        KeInitializeEvent(&work->LowerDone, NotificationEvent, FALSE);
        IoMarkIrpPending(irp);
        IoQueueWorkItem(work->Item, ApplyDevicePower, DelayedWorkQueue, work);
        return STATUS_PENDING;
    }
    IoSkipCurrentIrpStackLocation(irp);
    return PoCallDriver(hid->NextDeviceObject, irp);
}

static NTSTATUS NTAPI AddDevice(PDRIVER_OBJECT driver, PDEVICE_OBJECT device)
{
    UNREFERENCED_PARAMETER(driver);
    PHID_DEVICE_EXTENSION hid = device->DeviceExtension;
    PIST3038_EXT ext = hid->MiniDeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));
    ext->LowerDevice = hid->NextDeviceObject;
    InitializeListHead(&ext->Reads);
    KeInitializeSpinLock(&ext->Lock);
    KeInitializeMutex(&ext->HardwareLock, 0);
    KeInitializeEvent(&ext->StopEvent, NotificationEvent, FALSE);
    return IoCsqInitializeEx(&ext->ReadQueue, InsertRead, RemoveRead, PeekRead,
                             LockReads, UnlockReads, CancelRead);
}

static VOID NTAPI Unload(PDRIVER_OBJECT driver)
{
    UNREFERENCED_PARAMETER(driver);
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registryPath)
{
    HID_MINIDRIVER_REGISTRATION registration = {0};
    driver->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = DispatchInternalIoctl;
    driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = DispatchInternalIoctl;
    driver->MajorFunction[IRP_MJ_PNP] = DispatchPnp;
    driver->MajorFunction[IRP_MJ_POWER] = ForwardPower;
    driver->DriverExtension->AddDevice = AddDevice;
    driver->DriverUnload = Unload;
    registration.Revision = HID_REVISION;
    registration.DriverObject = driver;
    registration.RegistryPath = registryPath;
    registration.DeviceExtensionSize = sizeof(IST3038_EXT);
    return HidRegisterMinidriver(&registration);
}
