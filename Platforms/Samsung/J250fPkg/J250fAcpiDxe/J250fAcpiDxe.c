/** @file
  Minimal MSM8917 (Snapdragon 425) ACPI tables for J250F.
  Hardware coordinates from msm8917.dtsi:
    GICD = 0x0B000000, GICC = 0x0B002000
    ArchTimer = 19.2MHz, CntControlBase = 0x0B120000,
    PPIs Sec=2(18), NonSec=3(19), Virt=4(20), Hyp=1(17)
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <PiDxe.h>
#include <IndustryStandard/Acpi51.h>
#include <Protocol/AcpiTable.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>

#pragma pack(1)
typedef struct {
  EFI_ACPI_5_1_MULTIPLE_APIC_DESCRIPTION_TABLE_HEADER Header;
  EFI_ACPI_5_1_GIC_STRUCTURE                          Gicc[4];
  EFI_ACPI_5_1_GIC_DISTRIBUTOR_STRUCTURE              Gicd;
} J250F_MADT;
#pragma pack()

/* Minimal valid DSDT AML: DefinitionBlock("DSDT.aml", "DSDT", 2, "SAMSNG", "J250F   ", 1) { Scope(\_SB) {} } */
STATIC CONST UINT8 mMinimalDsdt[] = {
  'D','S','D','T',
  0x2D, 0x00, 0x00, 0x00, /* Length = 45 */
  0x02,                   /* Revision = 2 */
  0x00,                   /* Checksum (computed by AcpiTableDxe) */
  'S','A','M','S','N','G',
  'J','2','5','0','F',' ',' ',' ',
  0x01, 0x00, 0x00, 0x00, /* OEM Revision */
  'J','2','5','0',        /* Creator ID */
  0x01, 0x00, 0x00, 0x00, /* Creator Revision */
  0x10, 0x07, '\\', '_', 'S', 'B', '_', /* Scope(\_SB) {} */
};

STATIC EFI_ACPI_5_1_FIXED_ACPI_DESCRIPTION_TABLE mFadt;
STATIC J250F_MADT mMadt;
STATIC EFI_ACPI_5_1_GENERIC_TIMER_DESCRIPTION_TABLE mGtdt;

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

  /* 1. DSDT */
  Status = Acpi->InstallAcpiTable(Acpi, (VOID *)mMinimalDsdt, sizeof(mMinimalDsdt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] DSDT install: %r\n", Status));

  /* 2. FADT (ACPI 5.1 HW-reduced) */
  InitHeader(&mFadt.Header,
             EFI_ACPI_5_1_FIXED_ACPI_DESCRIPTION_TABLE_SIGNATURE,
             sizeof(mFadt),
             EFI_ACPI_5_1_FIXED_ACPI_DESCRIPTION_TABLE_REVISION);
  mFadt.PreferredPmProfile = EFI_ACPI_5_1_PM_PROFILE_SLATE;
  mFadt.Flags = EFI_ACPI_5_1_WBINVD |
                EFI_ACPI_5_1_PWR_BUTTON |
                EFI_ACPI_5_1_SLP_BUTTON |
                EFI_ACPI_5_1_HW_REDUCED_ACPI |
                EFI_ACPI_5_1_LOW_POWER_S0_IDLE_CAPABLE;
  mFadt.ArmBootArch = EFI_ACPI_5_1_ARM_PSCI_COMPLIANT;
  mFadt.MinorVersion = 1;
  Status = Acpi->InstallAcpiTable(Acpi, &mFadt, sizeof(mFadt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] FADT install: %r\n", Status));

  /* 3. MADT (4x Cortex-A53 GICC + GICD) */
  InitHeader(&mMadt.Header.Header,
             EFI_ACPI_5_1_MULTIPLE_APIC_DESCRIPTION_TABLE_SIGNATURE,
             sizeof(mMadt),
             EFI_ACPI_5_1_MULTIPLE_APIC_DESCRIPTION_TABLE_REVISION);
  mMadt.Header.LocalApicAddress = 0;
  mMadt.Header.Flags = 0;
  for (I = 0; I < 4; I++) {
    mMadt.Gicc[I].Type = EFI_ACPI_5_1_GIC;
    mMadt.Gicc[I].Length = sizeof(EFI_ACPI_5_1_GIC_STRUCTURE);
    mMadt.Gicc[I].CPUInterfaceNumber = I;
    mMadt.Gicc[I].AcpiProcessorUid = I;
    mMadt.Gicc[I].Flags = EFI_ACPI_5_1_GIC_ENABLED;
    mMadt.Gicc[I].PhysicalBaseAddress = 0x0B002000ULL;
    mMadt.Gicc[I].MPIDR = I;
  }
  mMadt.Gicd.Type = EFI_ACPI_5_1_GICD;
  mMadt.Gicd.Length = sizeof(EFI_ACPI_5_1_GIC_DISTRIBUTOR_STRUCTURE);
  mMadt.Gicd.PhysicalBaseAddress = 0x0B000000ULL;
  Status = Acpi->InstallAcpiTable(Acpi, &mMadt, sizeof(mMadt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] MADT install: %r\n", Status));

  /* 4. GTDT (ARM Generic Timer) */
  InitHeader(&mGtdt.Header,
             EFI_ACPI_5_1_GENERIC_TIMER_DESCRIPTION_TABLE_SIGNATURE,
             sizeof(mGtdt),
             EFI_ACPI_5_1_GENERIC_TIMER_DESCRIPTION_TABLE_REVISION);
  mGtdt.CntControlBasePhysicalAddress = 0x0B120000ULL;
  mGtdt.SecurePL1TimerGSIV = 18;
  mGtdt.SecurePL1TimerFlags = EFI_ACPI_5_1_GTDT_TIMER_FLAG_TIMER_INTERRUPT_POLARITY;
  mGtdt.NonSecurePL1TimerGSIV = 19;
  mGtdt.NonSecurePL1TimerFlags = EFI_ACPI_5_1_GTDT_TIMER_FLAG_TIMER_INTERRUPT_POLARITY;
  mGtdt.VirtualTimerGSIV = 20;
  mGtdt.VirtualTimerFlags = EFI_ACPI_5_1_GTDT_TIMER_FLAG_TIMER_INTERRUPT_POLARITY;
  mGtdt.NonSecurePL2TimerGSIV = 17;
  mGtdt.NonSecurePL2TimerFlags = EFI_ACPI_5_1_GTDT_TIMER_FLAG_TIMER_INTERRUPT_POLARITY;
  mGtdt.CntReadBasePhysicalAddress = 0x0B121000ULL;
  Status = Acpi->InstallAcpiTable(Acpi, &mGtdt, sizeof(mGtdt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] GTDT install: %r\n", Status));

  return EFI_SUCCESS;
}
