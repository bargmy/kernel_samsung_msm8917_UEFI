/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <wdm.h>
#include "armddk.h"
#include "hidport.h"
#include <Protocol/J250fButtonState.h>

_Static_assert(sizeof(IO_STACK_LOCATION) == 0x28, "Windows RT ARM32 IRP stack ABI");

#define VOLUME_REPORT 1U
#define HOME_REPORT   2U
#define POWER_REPORT  3U
#define REPORT_SIZE   9U

typedef struct {
    PDEVICE_OBJECT LowerDevice;
    volatile ULONG *Mailbox;
    IO_CSQ ReadQueue;
    LIST_ENTRY Reads;
    KSPIN_LOCK Lock;
    KEVENT StopEvent;
    HANDLE Thread;
    BOOLEAN Started;
} KEYS_EXT, *PKEYS_EXT;

static const UCHAR ReportDescriptor[] = {
    /* Consumer Control: Volume Increment and Volume Decrement. */
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, VOLUME_REPORT,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x02,
    0x09, 0xE9, 0x09, 0xEA, 0x81, 0x02,
    0x95, 0x06, 0x81, 0x03, 0xC0,
    /* Keyboard: a standard modifier byte, reserved byte and six key slots. */
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, HOME_REPORT,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x95, 0x08, 0x81, 0x02,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x03,
    0x19, 0x00, 0x29, 0x65, 0x25, 0x65, 0x95, 0x06, 0x81, 0x00, 0xC0,
    /* System Control: send Power Down and let Windows apply its power policy. */
    0x05, 0x01, 0x09, 0x80, 0xA1, 0x01, 0x85, POWER_REPORT,
    0x09, 0x81, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
    0x95, 0x07, 0x81, 0x03, 0xC0
};

static const HID_DESCRIPTOR HidDescriptor = {
    sizeof(HID_DESCRIPTOR), HID_HID_DESCRIPTOR_TYPE, 0x0111, 0, 1,
    {{HID_REPORT_DESCRIPTOR_TYPE, sizeof(ReportDescriptor)}}
};

static NTSTATUS CompleteIrp(PIRP irp, NTSTATUS status, ULONG_PTR bytes)
{
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = bytes;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static PKEYS_EXT QueueExtension(PIO_CSQ queue)
{
    return CONTAINING_RECORD(queue, KEYS_EXT, ReadQueue);
}

static NTSTATUS NTAPI InsertRead(PIO_CSQ queue, PIRP irp, PVOID context)
{
    UNREFERENCED_PARAMETER(context);
    PKEYS_EXT ext = QueueExtension(queue);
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

static BOOLEAN ReportKeys(PKEYS_EXT ext, UCHAR id, UCHAR state)
{
    PIRP irp = IoCsqRemoveNextIrp(&ext->ReadQueue, NULL);
    if (!irp)
        return FALSE;
    PUCHAR report = irp->UserBuffer;
    RtlZeroMemory(report, REPORT_SIZE);
    report[0] = id;
    report[1] = state;
    CompleteIrp(irp, STATUS_SUCCESS, id == HOME_REPORT ? REPORT_SIZE : 2);
    return TRUE;
}

static VOID NTAPI PollKeys(PVOID context)
{
    PKEYS_EXT ext = context;
    LARGE_INTEGER delay;
    delay.QuadPart = -100000LL;
    UCHAR previous = 0, stable = 0, reported = 0;
    BOOLEAN armed = FALSE;
    while (KeWaitForSingleObject(&ext->StopEvent, Executive, KernelMode,
                                 FALSE, &delay) == STATUS_TIMEOUT) {
        ULONG word = *ext->Mailbox;
        if ((word & 0xFFFF0000U) != J250F_BUTTON_VALID)
            continue;
        UCHAR state = (UCHAR)(word & 0xF);
        if (!armed) {
            /* Ignore keys held across boot, especially the power button. */
            armed = state == 0;
            continue;
        }
        if (state == previous)
            stable = state;
        previous = state;

        UCHAR changed = stable ^ reported;
        UCHAR volume = J250F_BUTTON_UP | J250F_BUTTON_DOWN;
        if ((changed & volume) && ReportKeys(ext, VOLUME_REPORT, stable & volume))
            reported = (reported & ~volume) | (stable & volume);
        if ((changed & J250F_BUTTON_HOME) &&
            ReportKeys(ext, HOME_REPORT, (stable & J250F_BUTTON_HOME) ? 0x08 : 0))
            reported ^= J250F_BUTTON_HOME;
        if ((changed & J250F_BUTTON_POWER) &&
            ReportKeys(ext, POWER_REPORT, (stable & J250F_BUTTON_POWER) != 0))
            reported ^= J250F_BUTTON_POWER;
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS NTAPI HidRequest(PDEVICE_OBJECT device, PIRP irp)
{
    PHID_DEVICE_EXTENSION hid = device->DeviceExtension;
    PKEYS_EXT ext = hid->MiniDeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    ULONG length = stack->Parameters.DeviceIoControl.OutputBufferLength;
    const VOID *data;
    ULONG size;
    switch (stack->Parameters.DeviceIoControl.IoControlCode) {
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
        data = &HidDescriptor;
        size = sizeof(HidDescriptor);
        break;
    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        data = ReportDescriptor;
        size = sizeof(ReportDescriptor);
        break;
    case IOCTL_HID_GET_DEVICE_ATTRIBUTES: {
        static const HID_DEVICE_ATTRIBUTES attributes = {
            sizeof(HID_DEVICE_ATTRIBUTES), 0x04E8, 0x2501, 0x0100, {0}
        };
        data = &attributes;
        size = sizeof(attributes);
        break;
    }
    case IOCTL_HID_READ_REPORT: {
        if (!irp->UserBuffer || length < REPORT_SIZE)
            return CompleteIrp(irp, STATUS_BUFFER_TOO_SMALL, 0);
        NTSTATUS status = IoCsqInsertIrpEx(&ext->ReadQueue, irp, NULL, NULL);
        return NT_SUCCESS(status) ? STATUS_PENDING : CompleteIrp(irp, status, 0);
    }
    case IOCTL_HID_ACTIVATE_DEVICE:
    case IOCTL_HID_DEACTIVATE_DEVICE:
        return CompleteIrp(irp, STATUS_SUCCESS, 0);
    default:
        return CompleteIrp(irp, STATUS_NOT_SUPPORTED, 0);
    }
    if (!irp->UserBuffer || length < size)
        return CompleteIrp(irp, STATUS_BUFFER_TOO_SMALL, 0);
    RtlCopyMemory(irp->UserBuffer, data, size);
    return CompleteIrp(irp, STATUS_SUCCESS, size);
}

static VOID StopKeys(PKEYS_EXT ext)
{
    KIRQL irql;
    KeAcquireSpinLock(&ext->Lock, &irql);
    ext->Started = FALSE;
    KeReleaseSpinLock(&ext->Lock, irql);
    if (ext->Thread) {
        KeSetEvent(&ext->StopEvent, IO_NO_INCREMENT, FALSE);
        ZwWaitForSingleObject(ext->Thread, FALSE, NULL);
        ZwClose(ext->Thread);
        ext->Thread = NULL;
    }
    PIRP irp;
    while ((irp = IoCsqRemoveNextIrp(&ext->ReadQueue, NULL)) != NULL)
        CompleteIrp(irp, STATUS_DEVICE_NOT_READY, 0);
    if (ext->Mailbox) {
        MmUnmapIoSpace((PVOID)ext->Mailbox, sizeof(*ext->Mailbox));
        ext->Mailbox = NULL;
    }
}

static NTSTATUS StartKeys(PKEYS_EXT ext, PCM_RESOURCE_LIST resources)
{
    if (!resources)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    /* ACPI supplies one translated, read-only register in one resource group. */
    if (resources->Count != 1)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    PCM_PARTIAL_RESOURCE_LIST partial = &resources->List[0].PartialResourceList;
    for (ULONG i = 0; i < partial->Count; ++i) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR resource = &partial->PartialDescriptors[i];
        if (resource->Type == CmResourceTypeMemory &&
            resource->u.Memory.Start.QuadPart == J250F_BUTTON_ADDRESS &&
            resource->u.Memory.Length == sizeof(*ext->Mailbox)) {
            ext->Mailbox = MmMapIoSpace(resource->u.Memory.Start,
                                        sizeof(*ext->Mailbox), MmNonCached);
            break;
        }
    }
    if (!ext->Mailbox)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    KeClearEvent(&ext->StopEvent);
    NTSTATUS status = PsCreateSystemThread(&ext->Thread, SYNCHRONIZE, &attributes,
                                          NULL, NULL, PollKeys, ext);
    if (!NT_SUCCESS(status)) {
        StopKeys(ext);
        return status;
    }
    KIRQL irql;
    KeAcquireSpinLock(&ext->Lock, &irql);
    ext->Started = TRUE;
    KeReleaseSpinLock(&ext->Lock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI Pnp(PDEVICE_OBJECT device, PIRP irp)
{
    PHID_DEVICE_EXTENSION hid = device->DeviceExtension;
    PKEYS_EXT ext = hid->MiniDeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    if (stack->MinorFunction == IRP_MN_START_DEVICE) {
        if (!IoForwardIrpSynchronously(ext->LowerDevice, irp))
            return CompleteIrp(irp, STATUS_UNSUCCESSFUL, 0);
        NTSTATUS status = irp->IoStatus.Status;
        if (NT_SUCCESS(status))
            status = StartKeys(ext, stack->Parameters.StartDevice.AllocatedResourcesTranslated);
        return CompleteIrp(irp, status, 0);
    }
    if (stack->MinorFunction == IRP_MN_STOP_DEVICE ||
        stack->MinorFunction == IRP_MN_SURPRISE_REMOVAL ||
        stack->MinorFunction == IRP_MN_REMOVE_DEVICE)
        StopKeys(ext);
    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(ext->LowerDevice, irp);
}

static NTSTATUS NTAPI Power(PDEVICE_OBJECT device, PIRP irp)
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
    PKEYS_EXT ext = hid->MiniDeviceExtension;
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
    driver->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = HidRequest;
    driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = HidRequest;
    driver->MajorFunction[IRP_MJ_PNP] = Pnp;
    driver->MajorFunction[IRP_MJ_POWER] = Power;
    driver->DriverExtension->AddDevice = AddDevice;
    driver->DriverUnload = Unload;
    registration.Revision = HID_REVISION;
    registration.DriverObject = driver;
    registration.RegistryPath = registryPath;
    registration.DeviceExtensionSize = sizeof(KEYS_EXT);
    return HidRegisterMinidriver(&registration);
}
