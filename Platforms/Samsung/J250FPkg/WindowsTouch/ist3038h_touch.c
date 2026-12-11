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

#define GPIO_I2C_SDA       10U
#define GPIO_I2C_SCL       11U
#define GPIO_TOUCH_INT     65U
#define GPIO_TOUCH_PWR     91U

#define IST3038_I2C_ADDR   0x50U
#define IST30XX_HIB_INTR   0xB00B0104U
#define IST30XX_HIB_COORD  0xB80B0108U /* Coordinate register with burst access. */
#define IST30XX_HIB_CMD    0xB00B011CU
#define IST30XX_CHIP_ID    0xC0001000U
#define IST3038H_ID        0x038DU
#define IST30XX_START      0x00010001U
#define TOUCH_REPORT_ID    1U
#define TOUCH_CAPS_ID      2U
#define TOUCH_REPORT_SIZE  10U

#define TOUCH_MAX_X        539
#define TOUCH_MAX_Y        959

typedef struct _IST3038_EXT {
    PDEVICE_OBJECT  LowerDevice;
    PUCHAR          TlmmBase;
    KSPIN_LOCK      Lock;
    IO_CSQ          ReadQueue;
    LIST_ENTRY      Reads;
    HANDLE          PollThread;
    KEVENT          StopEvent;
    BOOLEAN         Started;
    ULONG           SavedConfig[4];
    ULONG           SavedPower;
    UCHAR           LastButtons;
    USHORT          LastX;
    USHORT          LastY;
} IST3038_EXT, *PIST3038_EXT;

/* Report ID, tip flags, contact ID, X, Y, scan time and contact count. */
static const UCHAR g_ReportDescriptor[] = {
    0x05, 0x0D,       /* Digitizers */
    0x09, 0x04,       /* Touch Screen */
    0xA1, 0x01,       /* Application */
    0x85, TOUCH_REPORT_ID,
    0x09, 0x22,       /* Finger logical collection */
    0xA1, 0x02,
    0x09, 0x42,       /* Tip Switch */
    0x15, 0x00,
    0x25, 0x01,
    0x75, 0x01,
    0x95, 0x01,
    0x81, 0x02,
    0x95, 0x07,
    0x81, 0x03,       /* Padding */
    0x09, 0x51,       /* Contact Identifier */
    0x75, 0x08,
    0x95, 0x01,
    0x81, 0x02,
    0xA4,             /* Save digitizer globals */
    0x05, 0x01,       /* Generic Desktop */
    0x75, 0x10,
    0x95, 0x01,
    0x35, 0x00,       /* Physical minimum */
    0x55, 0x0E,       /* 10^-2 cm (0.1 mm) */
    0x65, 0x11,       /* SI linear, length */
    0x09, 0x30,       /* X */
    0x26, TOUCH_MAX_X & 0xFF, TOUCH_MAX_X >> 8,
    0x46, 0x6F, 0x02, /* 62.3 mm */
    0x81, 0x02,
    0x09, 0x31,       /* Y */
    0x26, TOUCH_MAX_Y & 0xFF, TOUCH_MAX_Y >> 8,
    0x46, 0x53, 0x04, /* 110.7 mm */
    0x81, 0x02,
    0xB4,
    0xC0,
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
    0x25, 0x01,
    0x75, 0x08,
    0x09, 0x54,       /* Contact Count */
    0x81, 0x02,
    0x85, TOUCH_CAPS_ID,
    0x09, 0x55,       /* Contact Count Maximum */
    0xB1, 0x02,
    0xC0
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

static void I2cStart(PUCHAR Tlmm)
{
    I2cSetLine(Tlmm, GPIO_I2C_SDA, TRUE);
    I2cSetLine(Tlmm, GPIO_I2C_SCL, TRUE);
    I2cDelay();
    I2cSetLine(Tlmm, GPIO_I2C_SDA, FALSE);
    I2cDelay();
    I2cSetLine(Tlmm, GPIO_I2C_SCL, FALSE);
    I2cDelay();
}

static void I2cStop(PUCHAR Tlmm)
{
    I2cSetLine(Tlmm, GPIO_I2C_SDA, FALSE);
    I2cDelay();
    I2cSetLine(Tlmm, GPIO_I2C_SCL, TRUE);
    I2cDelay();
    I2cSetLine(Tlmm, GPIO_I2C_SDA, TRUE);
    I2cDelay();
}

static BOOLEAN I2cWriteByte(PUCHAR Tlmm, UCHAR Byte)
{
    BOOLEAN ack;
    for (ULONG i = 0; i < 8; i++) {
        I2cSetLine(Tlmm, GPIO_I2C_SDA, (Byte & (0x80U >> i)) != 0U);
        I2cDelay();
        I2cSetLine(Tlmm, GPIO_I2C_SCL, TRUE);
        I2cDelay();
        I2cSetLine(Tlmm, GPIO_I2C_SCL, FALSE);
        I2cDelay();
    }
    I2cSetLine(Tlmm, GPIO_I2C_SDA, TRUE);
    I2cDelay();
    I2cSetLine(Tlmm, GPIO_I2C_SCL, TRUE);
    I2cDelay();
    ack = !I2cReadPin(Tlmm, GPIO_I2C_SDA);
    I2cSetLine(Tlmm, GPIO_I2C_SCL, FALSE);
    I2cDelay();
    return ack;
}

static UCHAR I2cReadByte(PUCHAR Tlmm, BOOLEAN Ack)
{
    UCHAR val = 0;
    I2cSetLine(Tlmm, GPIO_I2C_SDA, TRUE);
    for (ULONG i = 0; i < 8; i++) {
        I2cDelay();
        I2cSetLine(Tlmm, GPIO_I2C_SCL, TRUE);
        I2cDelay();
        if (I2cReadPin(Tlmm, GPIO_I2C_SDA)) {
            val |= (UCHAR)(0x80U >> i);
        }
        I2cSetLine(Tlmm, GPIO_I2C_SCL, FALSE);
    }
    I2cSetLine(Tlmm, GPIO_I2C_SDA, !Ack);
    I2cDelay();
    I2cSetLine(Tlmm, GPIO_I2C_SCL, TRUE);
    I2cDelay();
    I2cSetLine(Tlmm, GPIO_I2C_SCL, FALSE);
    I2cSetLine(Tlmm, GPIO_I2C_SDA, TRUE);
    I2cDelay();
    return val;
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
    I2cStart(tlmm);
    BOOLEAN ok = I2cWriteByte(tlmm, IST3038_I2C_ADDR << 1) &&
                 WriteWord(tlmm, address);
    if (ok) {
        I2cStart(tlmm);
        ok = I2cWriteByte(tlmm, (IST3038_I2C_ADDR << 1) | 1);
    }
    if (ok) {
        for (ULONG i = 0; i < count; ++i) {
            ULONG word = 0;
            for (ULONG j = 0; j < 4; ++j)
                word = (word << 8) | I2cReadByte(tlmm, i + 1 < count || j < 3);
            words[i] = word;
        }
    }
    I2cStop(tlmm);
    return ok;
}

static BOOLEAN StartScan(PUCHAR tlmm)
{
    I2cStart(tlmm);
    BOOLEAN ok = I2cWriteByte(tlmm, IST3038_I2C_ADDR << 1) &&
                 WriteWord(tlmm, IST30XX_HIB_CMD) &&
                 WriteWord(tlmm, IST30XX_START);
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

static BOOLEAN ReadContact(PIST3038_EXT ext, UCHAR *button, USHORT *x, USHORT *y)
{
    ULONG status, words[10];
    if (!ReadWords(ext->TlmmBase, IST30XX_HIB_INTR, &status, 1) ||
        !(status & 0x800))
        return FALSE;

    ULONG count = (status >> 12) & 0xF;
    if (count > RTL_NUMBER_OF(words) ||
        (count && !ReadWords(ext->TlmmBase, IST30XX_HIB_COORD, words, count)))
        return FALSE;

    ULONG checksum = (status & 0xFF) + ((status >> 8) & 0xFF) +
                     ((status >> 16) & 0xFF);
    for (ULONG i = 0; i < count; ++i)
        for (ULONG shift = 0; shift < 32; shift += 8)
            checksum += (words[i] >> shift) & 0xFF;
    if ((checksum & 0xFF) != (status >> 24))
        return FALSE;

    if (count) {
        ULONG rawX = (words[0] >> 12) & 0xFFF;
        ULONG rawY = words[0] & 0xFFF;
        if (rawX > TOUCH_MAX_X || rawY > TOUCH_MAX_Y)
            return FALSE;
        *x = (USHORT)rawX;
        *y = (USHORT)rawY;
    }
    *button = count != 0;
    return TRUE;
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

static VOID NTAPI PollThreadProc(PVOID context)
{
    PIST3038_EXT ext = context;
    LARGE_INTEGER interval;
    interval.QuadPart = -100000LL;
    UCHAR button = 0;
    USHORT x = 0, y = 0;
    while (KeWaitForSingleObject(&ext->StopEvent, Executive, KernelMode,
                                 FALSE, &interval) == STATUS_TIMEOUT) {
        if (!I2cReadPin(ext->TlmmBase, GPIO_TOUCH_INT))
            ReadContact(ext, &button, &x, &y);
        if (button == ext->LastButtons && x == ext->LastX && y == ext->LastY)
            continue;
        PIRP irp = IoCsqRemoveNextIrp(&ext->ReadQueue, NULL);
        if (!irp)
            continue;
        PUCHAR out = irp->UserBuffer;
        USHORT scanTime = TouchScanTime();
        out[0] = TOUCH_REPORT_ID;
        out[1] = button;
        out[2] = 0;
        out[3] = (UCHAR)x;
        out[4] = (UCHAR)(x >> 8);
        out[5] = (UCHAR)y;
        out[6] = (UCHAR)(y >> 8);
        out[7] = (UCHAR)scanTime;
        out[8] = (UCHAR)(scanTime >> 8);
        out[9] = 1; /* Include the contact record on the final lift report too. */
        ext->LastButtons = button;
        ext->LastX = x;
        ext->LastY = y;
        CompleteIrp(irp, STATUS_SUCCESS, TOUCH_REPORT_SIZE);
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
            attr->VersionNumber = 0x0102;
            info = sizeof(HID_DEVICE_ATTRIBUTES);
            status = STATUS_SUCCESS;
        } else {
            status = STATUS_BUFFER_TOO_SMALL;
        }
        break;
    case IOCTL_HID_GET_FEATURE: {
        PHID_XFER_PACKET packet = Irp->UserBuffer;
        if (!packet || sp->Parameters.DeviceIoControl.OutputBufferLength < sizeof(*packet) ||
            !packet->reportBuffer || packet->reportBufferLen < 2) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        if (packet->reportId != TOUCH_CAPS_ID)
            break;
        packet->reportBuffer[0] = TOUCH_CAPS_ID;
        packet->reportBuffer[1] = 1;
        info = 2;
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
        WRITE_REGISTER_ULONG(GPIO_IN_OUT(ext->TlmmBase, GPIO_TOUCH_PWR), ext->SavedPower);
        for (ULONG i = 0; i < RTL_NUMBER_OF(TouchPins); ++i)
            WRITE_REGISTER_ULONG(GPIO_CFG(ext->TlmmBase, TouchPins[i]), ext->SavedConfig[i]);
        MmUnmapIoSpace(ext->TlmmBase, TLMM_SPAN);
        ext->TlmmBase = NULL;
    }
}

static NTSTATUS StartTouch(PIST3038_EXT ext)
{
    PHYSICAL_ADDRESS address;
    address.QuadPart = TLMM_PHYS_BASE;
    PUCHAR tlmm = MmMapIoSpace(address, TLMM_SPAN, MmNonCached);
    if (!tlmm)
        return STATUS_INSUFFICIENT_RESOURCES;

    ext->TlmmBase = tlmm;
    for (ULONG i = 0; i < RTL_NUMBER_OF(TouchPins); ++i)
        ext->SavedConfig[i] = READ_REGISTER_ULONG(GPIO_CFG(tlmm, TouchPins[i]));
    ext->SavedPower = READ_REGISTER_ULONG(GPIO_IN_OUT(tlmm, GPIO_TOUCH_PWR));
    WRITE_REGISTER_ULONG(GPIO_IN_OUT(tlmm, GPIO_TOUCH_PWR), ext->SavedPower | 2);
    WRITE_REGISTER_ULONG(GPIO_CFG(tlmm, GPIO_TOUCH_PWR), 0x200);
    WRITE_REGISTER_ULONG(GPIO_CFG(tlmm, GPIO_TOUCH_INT), 3);
    WRITE_REGISTER_ULONG(GPIO_CFG(tlmm, GPIO_I2C_SDA), 3);
    WRITE_REGISTER_ULONG(GPIO_CFG(tlmm, GPIO_I2C_SCL), 3);

    LARGE_INTEGER delay;
    delay.QuadPart = -600000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &delay);

    ULONG chipId;
    if (!ReadWords(tlmm, IST30XX_CHIP_ID, &chipId, 1) ||
        (chipId & 0xFFFF) != IST3038H_ID || !StartScan(tlmm)) {
        StopTouch(ext);
        return STATUS_IO_DEVICE_ERROR;
    }

    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    KeClearEvent(&ext->StopEvent);
    ext->LastButtons = 0;
    ext->LastX = ext->LastY = 0;
    NTSTATUS status = PsCreateSystemThread(&ext->PollThread, SYNCHRONIZE, &attributes,
                                           NULL, NULL, PollThreadProc, ext);
    if (!NT_SUCCESS(status)) {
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
        if (NT_SUCCESS(status))
            status = StartTouch(ext);
        return CompleteIrp(irp, status, 0);
    }
    if (minor == IRP_MN_STOP_DEVICE || minor == IRP_MN_SURPRISE_REMOVAL ||
        minor == IRP_MN_REMOVE_DEVICE)
        StopTouch(ext);
    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(ext->LowerDevice, irp);
}

static NTSTATUS NTAPI ForwardPower(PDEVICE_OBJECT device, PIRP irp)
{
    PHID_DEVICE_EXTENSION hid = device->DeviceExtension;
    PoStartNextPowerIrp(irp);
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
