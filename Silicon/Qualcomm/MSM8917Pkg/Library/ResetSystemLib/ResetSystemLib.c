/** @file
  ResetSystemLib implementation using Pmic to Handle Resets and Shutdowns

  Copyright (c) 2017 - 2018, Linaro Ltd. All rights reserved.<BR>
  Copyright (c) 2019, Intel Corporation. All rights reserved.<BR>
  Copyright (c) 2022, Arm Limited. All rights reserved.<BR>
  Copyright (c) 2015-2016, The Linux Foundation. All rights reserved.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <PiDxe.h>

#include <Guid/EventGroup.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/IoLib.h>
#include <Library/ResetSystemLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeLib.h>

#define PS_HOLD                 0x004AB000U
#define SPMI_BASE               0x02000000U
#define SPMI_CHANNEL_MAP        0xF800U
#define PON_ENABLE              0x80U
#define PON_TYPE                0x5AU
#define PON_CONTROL             0x5BU
#define PS_HOLD_SHUTDOWN        0x04U
#define PS_HOLD_COLD_RESET      0x07U
#define PS_HOLD_WARM_RESET      0x01U

static VOID *mPsHold;
static VOID *mPonRead;
static VOID *mPonWrite;
static BOOLEAN mReady;

static EFI_STATUS
MapRuntimePage (UINTN Address)
{
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR Descriptor;
  EFI_STATUS Status = gDS->GetMemorySpaceDescriptor (Address, &Descriptor);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (Descriptor.GcdMemoryType == EfiGcdMemoryTypeNonExistent) {
    Status = gDS->AddMemorySpace (EfiGcdMemoryTypeMemoryMappedIo, Address,
                   EFI_PAGE_SIZE, EFI_MEMORY_UC | EFI_MEMORY_RUNTIME);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  } else if (Descriptor.GcdMemoryType != EfiGcdMemoryTypeMemoryMappedIo) {
    return EFI_UNSUPPORTED;
  }
  Status = gDS->GetMemorySpaceDescriptor (Address, &Descriptor);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (!(Descriptor.Capabilities & EFI_MEMORY_RUNTIME)) {
    Status = gDS->SetMemorySpaceCapabilities (Address, EFI_PAGE_SIZE,
                   Descriptor.Capabilities | EFI_MEMORY_RUNTIME);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }
  return gDS->SetMemorySpaceAttributes (Address, EFI_PAGE_SIZE,
                (Descriptor.Attributes & ~(EFI_MEMORY_UC | EFI_MEMORY_WC |
                   EFI_MEMORY_WT | EFI_MEMORY_WB | EFI_MEMORY_UCE)) |
                EFI_MEMORY_UC | EFI_MEMORY_RUNTIME);
}

static VOID EFIAPI
ConvertResetRegisters (EFI_EVENT Event, VOID *Context)
{
  EFI_STATUS HoldStatus = EfiConvertPointer (0, &mPsHold);
  EFI_STATUS ReadStatus = EfiConvertPointer (0, &mPonRead);
  EFI_STATUS WriteStatus = EfiConvertPointer (0, &mPonWrite);
  mReady = !EFI_ERROR (HoldStatus) && !EFI_ERROR (ReadStatus) && !EFI_ERROR (WriteStatus);
}

EFI_STATUS EFIAPI
InitializePlatformReset (EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_EVENT Event;
  if (MmioRead32 (SPMI_BASE + 0xF000U) < 0x20010000U) {
    return EFI_SUCCESS;
  }

  for (UINTN Channel = 0; Channel < 256; ++Channel) {
    if ((MmioRead32 (SPMI_BASE + SPMI_CHANNEL_MAP + Channel * 4U) & 0xFFF00U) != 0x800U) {
      continue;
    }
    UINTN Read = SPMI_BASE + 0xC00000U + Channel * 0x8000U;
    UINTN Write = SPMI_BASE + 0x400000U + Channel * 0x8000U;
    if (EFI_ERROR (MapRuntimePage (Read)) || EFI_ERROR (MapRuntimePage (Write)) ||
        EFI_ERROR (MapRuntimePage (PS_HOLD))) {
      return EFI_SUCCESS;
    }
    mPsHold = (VOID *)(UINTN)PS_HOLD;
    mPonRead = (VOID *)Read;
    mPonWrite = (VOID *)Write;
    EFI_STATUS Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY,
                         ConvertResetRegisters, NULL, &gEfiEventVirtualAddressChangeGuid,
                         &Event);
    mReady = !EFI_ERROR (Status);
    break;
  }
  return EFI_SUCCESS;
}

static BOOLEAN
TransferPon (UINT8 Register, UINT8 *Value, BOOLEAN Write)
{
  UINTN Base = (UINTN)(Write ? mPonWrite : mPonRead);
  if (Write) {
    MmioWrite32 (Base + 0x10U, *Value);
  }
  MmioWrite32 (Base + 4U, 0);
  MmioWrite32 (Base, (Write ? 0U : (1U << 27)) | (0x08U << 12) | ((UINT32)Register << 4));

  for (UINTN Attempt = 0; Attempt < 4096; ++Attempt) {
    UINT32 Status = MmioRead32 (Base + 8U);
    if (Status == 0) {
      continue;
    }
    if (Status != 1) {
      return FALSE;
    }
    if (!Write) {
      *Value = (UINT8)MmioRead32 (Base + 0x18U);
    }
    return TRUE;
  }
  return FALSE;
}

static VOID
ResetWithPon (UINT8 ResetType)
{
  UINT8 SavedControl;
  UINT8 SavedType;
  if (!mReady) {
    return;
  }
  // CPU1 polls the same PON channel every 20 ms. Give it one full
  // period to observe the runtime reset flag and finish its last read.
  if (EfiAtRuntime ()) {
    MicroSecondDelay (25000);
  }
  for (UINTN Attempt = 0; ; ++Attempt) {
    if (TransferPon (PON_CONTROL, &SavedControl, FALSE) &&
        TransferPon (PON_TYPE, &SavedType, FALSE)) {
      break;
    }
    if (Attempt == 2) {
      return;
    }
    MicroSecondDelay (100);
  }

  UINT8 Control = SavedControl & ~PON_ENABLE;
  if (!TransferPon (PON_CONTROL, &Control, TRUE)) {
    return;
  }
  MicroSecondDelay (500);

  UINT8 Type = (SavedType & ~0xFU) | ResetType;
  Control = SavedControl | PON_ENABLE;
  if (TransferPon (PON_TYPE, &Type, TRUE) &&
      TransferPon (PON_CONTROL, &Control, TRUE)) {
    MmioWrite32 ((UINTN)mPsHold, 0);
    MicroSecondDelay (100000);
  }

  /* Restore the PON configuration if the requested power transition failed. */
  Control = SavedControl & ~PON_ENABLE;
  if (TransferPon (PON_CONTROL, &Control, TRUE)) {
    MicroSecondDelay (500);
    TransferPon (PON_TYPE, &SavedType, TRUE);
    TransferPon (PON_CONTROL, &SavedControl, TRUE);
  }
}

VOID EFIAPI
ResetCold (VOID)
{
  ResetWithPon (PS_HOLD_COLD_RESET);
}

VOID EFIAPI
ResetWarm (VOID)
{
  ResetWithPon (PS_HOLD_WARM_RESET);
}

VOID EFIAPI
ResetShutdown (VOID)
{
  ResetWithPon (PS_HOLD_SHUTDOWN);
}

/**
  This function causes a systemwide reset. The exact type of the reset is
  defined by the EFI_GUID that follows the Null-terminated Unicode string passed
  into ResetData. If the platform does not recognize the EFI_GUID in ResetData
  the platform must pick a supported reset type to perform.The platform may
  optionally log the parameters from any non-normal reset that occurs.

  @param[in]  DataSize   The size, in bytes, of ResetData.
  @param[in]  ResetData  The data buffer starts with a Null-terminated string,
                         followed by the EFI_GUID.
**/
VOID
EFIAPI
ResetPlatformSpecific (
  IN UINTN  DataSize,
  IN VOID  *ResetData)
{
  // Map the platform specific reset as Cold reboot
  ResetCold ();
}

/**
  The ResetSystem function resets the entire platform.

  @param[in] ResetType      The type of reset to perform.
  @param[in] ResetStatus    The status code for the reset.
  @param[in] DataSize       The size, in bytes, of ResetData.
  @param[in] ResetData      For a ResetType of EfiResetCold, EfiResetWarm, or EfiResetShutdown
                            the data buffer starts with a Null-terminated string, optionally
                            followed by additional binary data. The string is a description
                            that the caller may use to further indicate the reason for the
                            system reset.
**/
VOID
EFIAPI
ResetSystem (
  IN EFI_RESET_TYPE ResetType,
  IN EFI_STATUS     ResetStatus,
  IN UINTN          DataSize,
  IN VOID          *ResetData OPTIONAL)
{
  switch (ResetType) {
    case EfiResetWarm:
      ResetWarm ();
      break;

    case EfiResetCold:
      ResetCold ();
      break;

    case EfiResetShutdown:
      ResetShutdown ();
      return;

    case EfiResetPlatformSpecific:
      ResetPlatformSpecific (DataSize, ResetData);
      return;

    default:
      return;
  }
}
