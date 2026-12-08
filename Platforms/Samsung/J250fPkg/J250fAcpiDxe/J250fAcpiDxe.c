/** @file
  Minimal MSM8917 (Snapdragon 425) ACPI tables for J250F.
  Hardware coordinates from msm8917.dtsi:
    GICD = 0x0B000000, GICC = 0x0B002000
    ArchTimer = 19.2MHz, CntControlBase = 0x0B120000,
    PPIs Sec=2(18), NonSec=3(19), Virt=4(20), Hyp=1(17)
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <PiDxe.h>
#include <IndustryStandard/Acpi.h>
#include <Protocol/AcpiTable.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>

#pragma pack(1)
typedef struct {
  EFI_ACPI_DESCRIPTION_HEADER Header;
  UINT32 FirmwareCtrl;
  UINT32 Dsdt;
  UINT8  Reserved0;
  UINT8  PreferredPmProfile;
  UINT16 SciInt;
  UINT32 SmiCmd;
  UINT8  AcpiEnable;
  UINT8  AcpiDisable;
  UINT8  S4BiosReq;
  UINT8  PstateCnt;
  UINT32 Pm1aEvtBlk;
  UINT32 Pm1bEvtBlk;
  UINT32 Pm1aCntBlk;
  UINT32 Pm1bCntBlk;
  UINT32 Pm2CntBlk;
  UINT32 PmTmrBlk;
  UINT32 Gpe0Blk;
  UINT32 Gpe1Blk;
  UINT8  Pm1EvtLen;
  UINT8  Pm1CntLen;
  UINT8  Pm2CntLen;
  UINT8  PmTmrLen;
  UINT8  Gpe0BlkLen;
  UINT8  Gpe1BlkLen;
  UINT8  Gpe1Base;
  UINT8  CstCnt;
  UINT16 PLvl2Lat;
  UINT16 PLvl3Lat;
  UINT16 FlushSize;
  UINT16 FlushStride;
  UINT8  DutyOffset;
  UINT8  DutyWidth;
  UINT8  DayAlrm;
  UINT8  MonAlrm;
  UINT8  Century;
  UINT16 IaPcBootArch;
  UINT8  Reserved1;
  UINT32 Flags;
  UINT8  ResetReg[12];
  UINT8  ResetValue;
  UINT16 ArmBootArch;
  UINT8  MinorVersion;
  UINT64 XFirmwareCtrl;
  UINT64 XDsdt;
  UINT8  XPm1aEvtBlk[12];
  UINT8  XPm1bEvtBlk[12];
  UINT8  XPm1aCntBlk[12];
  UINT8  XPm1bCntBlk[12];
  UINT8  XPm2CntBlk[12];
  UINT8  XPmTmrBlk[12];
  UINT8  XGpe0Blk[12];
  UINT8  XGpe1Blk[12];
  UINT8  SleepControlReg[12];
  UINT8  SleepStatusReg[12];
} J250F_FADT;

typedef struct {
  UINT8  Type;
  UINT8  Length;
  UINT16 Reserved;
  UINT32 CpuInterfaceNumber;
  UINT32 AcpiProcessorUid;
  UINT32 Flags;
  UINT32 ParkingProtocolVersion;
  UINT32 PerformanceInterruptGsiv;
  UINT64 ParkedAddress;
  UINT64 PhysicalBaseAddress;
  UINT64 GicV;
  UINT64 GicH;
  UINT32 VgicMaintenanceInterrupt;
  UINT64 GicRBaseAddress;
  UINT64 Mpidr;
} J250F_GICC;

typedef struct {
  UINT8  Type;
  UINT8  Length;
  UINT16 Reserved1;
  UINT32 GicId;
  UINT64 PhysicalBaseAddress;
  UINT32 SystemVectorBase;
  UINT32 Reserved2;
} J250F_GICD;

typedef struct {
  EFI_ACPI_DESCRIPTION_HEADER Header;
  UINT32                      LocalApicAddress;
  UINT32                      Flags;
  J250F_GICC                  Gicc[4];
  J250F_GICD                  Gicd;
} J250F_MADT;

typedef struct {
  EFI_ACPI_DESCRIPTION_HEADER Header;
  UINT64 CntControlBasePhysicalAddress;
  UINT32 Reserved;
  UINT32 SecurePL1TimerGSIV;
  UINT32 SecurePL1TimerFlags;
  UINT32 NonSecurePL1TimerGSIV;
  UINT32 NonSecurePL1TimerFlags;
  UINT32 VirtualTimerGSIV;
  UINT32 VirtualTimerFlags;
  UINT32 NonSecurePL2TimerGSIV;
  UINT32 NonSecurePL2TimerFlags;
  UINT64 CntReadBasePhysicalAddress;
  UINT32 PlatformTimerCount;
  UINT32 PlatformTimerOffset;
} J250F_GTDT;
#pragma pack()

/* Minimal valid DSDT AML: DefinitionBlock(..., "DSDT", 2, ...) { Scope(\_SB_) {} } */
STATIC CONST UINT8 mMinimalDsdt[] = {
  'D','S','D','T',
  0x2B, 0x00, 0x00, 0x00, /* Length = 43 */
  0x02,                   /* Revision = 2 */
  0x00,                   /* Checksum */
  'S','A','M','S','N','G',
  'J','2','5','0','F',' ',' ',' ',
  0x01, 0x00, 0x00, 0x00,
  'J','2','5','0',
  0x01, 0x00, 0x00, 0x00,
  0x10, 0x06, '\\', '_', 'S', 'B', '_'
};

STATIC J250F_FADT mFadt;
STATIC J250F_MADT mMadt;
STATIC J250F_GTDT mGtdt;

STATIC VOID InitHeader(
  EFI_ACPI_DESCRIPTION_HEADER *H, UINT32 Sig, UINT32 Len, UINT8 Rev)
{
  ZeroMem(H, Len);
  H->Signature = Sig;
  H->Length = Len;
  H->Revision = Rev;
  CopyMem(H->OemId, "SAMSNG", 6);
  H->OemTableId = SIGNATURE_64('J','2','5','0','F',' ',' ',' ');
  H->OemRevision = 1;
  H->CreatorId = SIGNATURE_32('J','2','5','0');
  H->CreatorRevision = 1;
}

EFI_STATUS EFIAPI J250fAcpiEntry(
  IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_ACPI_TABLE_PROTOCOL *Acpi = NULL;
  EFI_STATUS Status;
  UINTN Key = 0;
  UINT32 I;
  (VOID)ImageHandle;
  (VOID)SystemTable;

  Status = gBS->LocateProtocol(&gEfiAcpiTableProtocolGuid, NULL, (VOID **)&Acpi);
  if (EFI_ERROR(Status) || Acpi == NULL) return Status;

  Status = Acpi->InstallAcpiTable(Acpi, (VOID *)mMinimalDsdt, sizeof(mMinimalDsdt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] DSDT install: %r\n", Status));

  InitHeader(&mFadt.Header, SIGNATURE_32('F','A','C','P'), sizeof(mFadt), 5);
  mFadt.PreferredPmProfile = 8; /* Tablet/Slate */
  mFadt.Flags = (1U << 0) | (1U << 4) | (1U << 5) | (1U << 20) | (1U << 21);
  mFadt.ArmBootArch = 0x0001; /* PSCI compliant */
  mFadt.MinorVersion = 1;
  Status = Acpi->InstallAcpiTable(Acpi, &mFadt, sizeof(mFadt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] FADT install: %r\n", Status));

  InitHeader(&mMadt.Header, SIGNATURE_32('A','P','I','C'), sizeof(mMadt), 3);
  for (I = 0; I < 4; I++) {
    mMadt.Gicc[I].Type = 0x0B;
    mMadt.Gicc[I].Length = sizeof(J250F_GICC);
    mMadt.Gicc[I].CpuInterfaceNumber = I;
    mMadt.Gicc[I].AcpiProcessorUid = I;
    mMadt.Gicc[I].Flags = 1;
    mMadt.Gicc[I].PhysicalBaseAddress = 0x0B002000ULL;
    mMadt.Gicc[I].Mpidr = I;
  }
  mMadt.Gicd.Type = 0x0C;
  mMadt.Gicd.Length = sizeof(J250F_GICD);
  mMadt.Gicd.PhysicalBaseAddress = 0x0B000000ULL;
  Status = Acpi->InstallAcpiTable(Acpi, &mMadt, sizeof(mMadt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] MADT install: %r\n", Status));

  InitHeader(&mGtdt.Header, SIGNATURE_32('G','T','D','T'), sizeof(mGtdt), 2);
  mGtdt.CntControlBasePhysicalAddress = 0x0B120000ULL;
  mGtdt.SecurePL1TimerGSIV = 18;
  mGtdt.SecurePL1TimerFlags = 0x02;
  mGtdt.NonSecurePL1TimerGSIV = 19;
  mGtdt.NonSecurePL1TimerFlags = 0x02;
  mGtdt.VirtualTimerGSIV = 20;
  mGtdt.VirtualTimerFlags = 0x02;
  mGtdt.NonSecurePL2TimerGSIV = 17;
  mGtdt.NonSecurePL2TimerFlags = 0x02;
  mGtdt.CntReadBasePhysicalAddress = 0x0B121000ULL;
  Status = Acpi->InstallAcpiTable(Acpi, &mGtdt, sizeof(mGtdt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] GTDT install: %r\n", Status));

  return EFI_SUCCESS;
}
