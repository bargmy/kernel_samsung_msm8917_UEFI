/** @file
  Minimal MSM8917 (Snapdragon 425) ACPI tables for J250F.
  Hardware coordinates from msm8917.dtsi:
    GICD = 0x0B000000, GICC = 0x0B002000
    Architected per-CPU timer = 19.2MHz,
    PPIs Sec=2(18), NonSec=3(19), Virt=4(20), Hyp=1(17)
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <PiDxe.h>
#include <Library/ArmSmcLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/TimerLib.h>
#include <IndustryStandard/Acpi.h>
#include <Protocol/AcpiTable.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>
#if defined(J250F_EMMC_QCOM) && J250F_EMMC_QCOM
#include "J250fEmmcQcomAml.h"
#else
#include "J250fEmmcAml.h"
#endif
#include "J250fTouchAml.h"
#include "J250fButtonsAml.h"
#include "J250fBatteryAml.h"
#include "J250fAudioAml.h"
#include "J250fDisplayAml.h"

#if defined(J250F_WCNSS_TRIAL) && J250F_WCNSS_TRIAL
#include "J250fWifiAml.h"
#endif

#if defined(J250F_REMOTE_INPUT) && J250F_REMOTE_INPUT
#include "J250fRemoteInputAml.h"
#define J250F_INPUT_MAILBOX 0xD8007000U
#endif

#if defined(J250F_USB_HOST) && J250F_USB_HOST
#include <Library/IoLib.h>
#include <Library/UefiLib.h>
#include "J250fUsbHostAml.h"
#include <Library/PrintLib.h>
#include <J250fRamLog.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/J250fFrameBuffer.h>
#include "J250fOtgFault.h"

#define OTG_TRACE(...) do { \
  CHAR8 Msg[160]; \
  UINTN Len = AsciiSPrint (Msg, sizeof (Msg), "[OTG] " __VA_ARGS__); \
  J250fRamLogWrite (Msg, Len); \
} while (0)

#define J250F_CPU1_USB_HANDOFF 0xD8001024U

#define J250F_TLMM_BASE      0x01000000U
#define J250F_GPIO_CFG(p)    (J250F_TLMM_BASE + (UINTN)(p) * 0x1000U)
#define J250F_GPIO_IN_OUT(p) (J250F_TLMM_BASE + (UINTN)(p) * 0x1000U + 4U)
#define J250F_USB_BASE       0x078DB000U

STATIC UINT32 mOtgOff;
STATIC CHAR8 mOtgPower[40] = "PMIC DATA UNAVAILABLE";
STATIC BOOLEAN mBoostChanged;
STATIC UINT8 mOriginalMode;
STATIC BOOLEAN Sm5703ChgModifyReg(UINT8 Reg, UINT8 Mask, UINT8 Value, UINT8 *Readback);

STATIC VOID OtgStop(CONST CHAR8 *Stage, CONST CHAR8 *Error, CONST CHAR8 *Detail, BOOLEAN Previous)
{
  UINT8 *Fb = (UINT8 *)(UINTN)J250F_PANEL_BASE;
  volatile UINT32 *Request = (volatile UINT32 *)(UINTN)0xD800701CU;
  BOOLEAN Armed = FALSE;
  UINTN Held = 0;
  if (mBoostChanged) {
    UINT8 Readback = 0;
    BOOLEAN Restored = Sm5703ChgModifyReg(0x0C, 7, mOriginalMode, &Readback);
    OTG_TRACE ("restore mode=%u read=%02x\r\n", Restored, Readback);
  }
  OTG_TRACE ("REPORT %a %a %a %a\r\n", Stage, Error, Detail, mOtgPower);
  WriteBackInvalidateDataCacheRange((VOID *)(UINTN)J250F_RAMLOG_BASE, J250F_RAMLOG_HALF);
  gBS->SetWatchdogTimer(0, 0, 0, NULL);
  OtgRender(Fb, Previous, Stage, Error, Detail, mOtgPower);
  WriteBackInvalidateDataCacheRange(Fb, 540 * 960 * 3);
  *Request = 0x4647544FU;
  WriteBackInvalidateDataCacheRange((VOID *)Request, sizeof(*Request));
  for (;;) {
    MicroSecondDelay(20000);
    InvalidateDataCacheRange((VOID *)(UINTN)0xD8007004U, sizeof(UINT32));
    UINT32 Keys = *(volatile UINT32 *)(UINTN)0xD8007004U;
    UINT32 Mask = ((Keys & 0xFFFF0000U) == 0x4A320000U) ? Keys & 15 : 0;
    /* Home and volume up are direct GPIOs even if the monitor is down. */
    if (!(MmioRead32(J250F_GPIO_IN_OUT(127)) & 1)) Mask |= 1;
    if (!(MmioRead32(J250F_GPIO_IN_OUT(128)) & 1)) Mask |= 4;
    if (!Mask) {
      Armed = TRUE;
      Held = 0;
    } else if (Armed && ++Held >= 2) {
      *Request = 0;
      WriteBackInvalidateDataCacheRange((VOID *)Request, sizeof(*Request));
      MicroSecondDelay(50000);
      gRT->ResetSystem(EfiResetCold, EFI_SUCCESS, 0, NULL);
      Armed = FALSE;
    }
  }
}

STATIC VOID OtgCheckPrevious(VOID)
{
  volatile UINT32 *Log = (volatile UINT32 *)(UINTN)0xD8002000U;
  CONST UINT32 *Prev = (CONST UINT32 *)(UINTN)(J250F_RAMLOG_BASE + J250F_RAMLOG_HALF);
  InvalidateDataCacheRange((VOID *)Log, 128);
  if (Log[0] == 0x43314C47U && Log[1] >= 2 && Log[11] == 0x314E4F50U) {
    mOtgOff = Log[15];
    AsciiSPrint(mOtgPower, sizeof(mOtgPower), "ON %02x WARM %04x OFF %04x",
                Log[13], Log[14], mOtgOff);
    OTG_TRACE ("PMIC %a\r\n", mOtgPower);
  }
  if (Prev[0] != J250F_RAMLOG_MAGIC || Prev[2] + 1U != *(volatile UINT32 *)(UINTN)(J250F_RAMLOG_BASE+8) ||
      Prev[1] > J250F_RAMLOG_HALF - SIZE_4KB - J250F_RAMLOG_HDR) return;
  CONST CHAR8 *Stage = OtgPrevious((CONST CHAR8 *)(Prev + 4), Prev[1], mOtgOff);
  if (Stage) {
    CHAR8 Detail[40];
    AsciiSPrint(Detail, sizeof(Detail), "OTG BOOT %u  EXIT %u", Prev[2], Prev[3]);
    OtgStop(Stage, OtgReason(mOtgOff) ? OtgReason(mOtgOff) : "CAUSE UNKNOWN", Detail, TRUE);
  }
}

STATIC VOID
GpioI2cSetLine (
  IN UINT32   Pin,
  IN BOOLEAN  High
  )
{
  UINTN CfgAddr = J250F_GPIO_CFG (Pin);
  if (High) {
    /* Release line (input with pull-up) */
    MmioAnd32 (CfgAddr, ~(UINT32)(1U << 9));
  } else {
    /* Drive low (output=0, OE=1) */
    MmioAnd32 (J250F_GPIO_IN_OUT (Pin), ~(UINT32)2U);
    MmioOr32 (CfgAddr, (UINT32)(1U << 9));
  }
}

STATIC BOOLEAN
GpioI2cReadSda (
  IN UINT32  Pin
  )
{
  return (MmioRead32 (J250F_GPIO_IN_OUT (Pin)) & 1U) != 0U;
}

STATIC VOID
GpioI2cStart (
  IN UINT32  Sda,
  IN UINT32  Scl
  )
{
  GpioI2cSetLine (Sda, TRUE);
  GpioI2cSetLine (Scl, TRUE);
  MicroSecondDelay (10);
  GpioI2cSetLine (Sda, FALSE);
  MicroSecondDelay (10);
  GpioI2cSetLine (Scl, FALSE);
  MicroSecondDelay (10);
}

STATIC VOID
GpioI2cStop (
  IN UINT32  Sda,
  IN UINT32  Scl
  )
{
  GpioI2cSetLine (Sda, FALSE);
  MicroSecondDelay (10);
  GpioI2cSetLine (Scl, TRUE);
  MicroSecondDelay (10);
  GpioI2cSetLine (Sda, TRUE);
  MicroSecondDelay (10);
}

STATIC BOOLEAN
GpioI2cWriteByte (
  IN UINT32  Sda,
  IN UINT32  Scl,
  IN UINT8   Data
  )
{
  BOOLEAN Ack;
  for (UINTN i = 0; i < 8; i++) {
    GpioI2cSetLine (Sda, (Data & (0x80U >> i)) != 0U);
    MicroSecondDelay (10);
    GpioI2cSetLine (Scl, TRUE);
    MicroSecondDelay (10);
    GpioI2cSetLine (Scl, FALSE);
    MicroSecondDelay (10);
  }
  GpioI2cSetLine (Sda, TRUE);
  MicroSecondDelay (10);
  GpioI2cSetLine (Scl, TRUE);
  MicroSecondDelay (10);
  Ack = !GpioI2cReadSda (Sda);
  GpioI2cSetLine (Scl, FALSE);
  MicroSecondDelay (10);
  return Ack;
}

STATIC UINT8
GpioI2cReadByte (
  IN UINT32   Sda,
  IN UINT32   Scl,
  IN BOOLEAN  SendAck
  )
{
  UINT8 Val = 0;
  GpioI2cSetLine (Sda, TRUE);
  for (UINTN i = 0; i < 8; i++) {
    MicroSecondDelay (10);
    GpioI2cSetLine (Scl, TRUE);
    MicroSecondDelay (10);
    if (GpioI2cReadSda (Sda)) {
      Val |= (UINT8)(0x80U >> i);
    }
    GpioI2cSetLine (Scl, FALSE);
  }
  GpioI2cSetLine (Sda, !SendAck);
  MicroSecondDelay (10);
  GpioI2cSetLine (Scl, TRUE);
  MicroSecondDelay (10);
  GpioI2cSetLine (Scl, FALSE);
  GpioI2cSetLine (Sda, TRUE);
  MicroSecondDelay (10);
  return Val;
}

STATIC BOOLEAN
GpioI2cWriteReg (
  IN UINT32  Sda,
  IN UINT32  Scl,
  IN UINT8   Addr7,
  IN UINT8   Reg,
  IN UINT8   Val
  )
{
  UINT32  SaveSda = MmioRead32 (J250F_GPIO_CFG (Sda));
  UINT32  SaveScl = MmioRead32 (J250F_GPIO_CFG (Scl));
  BOOLEAN Ok;

  /* Function 0 (GPIO), pull-up (3), input (OE=0) */
  MmioWrite32 (J250F_GPIO_CFG (Sda), (SaveSda & ~0x3FFU) | 0x3U);
  MmioWrite32 (J250F_GPIO_CFG (Scl), (SaveScl & ~0x3FFU) | 0x3U);
  GpioI2cStart (Sda, Scl);
  Ok  = GpioI2cWriteByte (Sda, Scl, (UINT8)(Addr7 << 1));
  Ok &= GpioI2cWriteByte (Sda, Scl, Reg);
  Ok &= GpioI2cWriteByte (Sda, Scl, Val);
  GpioI2cStop (Sda, Scl);

  MmioWrite32 (J250F_GPIO_CFG (Sda), SaveSda);
  MmioWrite32 (J250F_GPIO_CFG (Scl), SaveScl);
  return Ok;
}

STATIC BOOLEAN
GpioI2cReadReg (
  IN  UINT32  Sda,
  IN  UINT32  Scl,
  IN  UINT8   Addr7,
  IN  UINT8   Reg,
  OUT UINT8   *Val
  )
{
  UINT32  SaveSda = MmioRead32 (J250F_GPIO_CFG (Sda));
  UINT32  SaveScl = MmioRead32 (J250F_GPIO_CFG (Scl));
  BOOLEAN Ok;

  MmioWrite32 (J250F_GPIO_CFG (Sda), (SaveSda & ~0x3FFU) | 0x3U);
  MmioWrite32 (J250F_GPIO_CFG (Scl), (SaveScl & ~0x3FFU) | 0x3U);
  GpioI2cStart (Sda, Scl);
  Ok  = GpioI2cWriteByte (Sda, Scl, (UINT8)(Addr7 << 1));
  Ok &= GpioI2cWriteByte (Sda, Scl, Reg);
  if (Ok) {
    GpioI2cStart (Sda, Scl);
    Ok = GpioI2cWriteByte (Sda, Scl, (UINT8)((Addr7 << 1) | 1U));
    if (Ok) {
      *Val = GpioI2cReadByte (Sda, Scl, FALSE);
    }
  }
  GpioI2cStop (Sda, Scl);

  MmioWrite32 (J250F_GPIO_CFG (Sda), SaveSda);
  MmioWrite32 (J250F_GPIO_CFG (Scl), SaveScl);
  return Ok;
}

STATIC BOOLEAN
UsbUlpiWrite (
  IN UINT8  Reg,
  IN UINT8  Val
  )
{
  MmioWrite32 (J250F_USB_BASE + 0x170U, 0x60000000U | ((UINT32)Reg << 16) | (UINT32)Val);
  for (UINTN t = 0; t < 10000; t++) {
    if ((MmioRead32 (J250F_USB_BASE + 0x170U) & 0x40000000U) == 0U) {
      return TRUE;
    }
    MicroSecondDelay (1);
  }
  return FALSE;
}

STATIC BOOLEAN
Sm5703ChgModifyReg (
  IN  UINT8  Reg,
  IN  UINT8  Mask,
  IN  UINT8  Value,
  OUT UINT8  *Readback
  )
{
  UINT8 Orig = 0;
  if (!GpioI2cReadReg (18, 19, 0x49, Reg, &Orig)) {
    return FALSE;
  }
  if (!GpioI2cWriteReg (18, 19, 0x49, Reg, (UINT8)((Orig & ~Mask) | (Value & Mask)))) {
    return FALSE;
  }
  return GpioI2cReadReg (18, 19, 0x49, Reg, Readback);
}

STATIC VOID
J250fEnableUsbHostHardware (
  VOID
  )
{
  UINT8   RegVal = 0;
  UINT8   CtrlVal = 0;
  UINT8   Q3Val = 0, OtgCurVal = 0, Fled6Val = 0, CntlVal = 0;
  BOOLEAN MuicOk, CtrlRd, CtrlWr = FALSE;
  BOOLEAN Q3Ok, OtgCurOk, Fled6Ok, CntlOk;
  BOOLEAN ResetDone = FALSE, PhyFunc, PhyOtg;
  CHAR8 Detail[40];

  /* SM5703 MUIC (0x25 on GPIO16/17): COM_USB_AP (0x25: D+/D- to USB, Vbus to Charger) and close manual switch */
  MuicOk = GpioI2cWriteReg (16, 17, 0x25, 0x13, 0x25);
  CtrlRd = GpioI2cReadReg (16, 17, 0x25, 0x02, &RegVal);
  if (CtrlRd) {
    CtrlVal = (UINT8)((RegVal | (1U << 4)) & ~(1U << 2));
    CtrlWr = GpioI2cWriteReg (16, 17, 0x25, 0x02, CtrlVal);
  }
  if (!MuicOk || !CtrlRd || !CtrlWr) {
    AsciiSPrint(Detail, sizeof(Detail), "ROUTE %u READ %u WRITE %u", MuicOk, CtrlRd, CtrlWr);
    OtgStop("MUIC ROUTING", "I2C TRANSFER FAILED", Detail, FALSE);
  }

  /* SM5703 Charger (0x49 on GPIO18/19): 1x boost Q3 limit, 900mA OTG limit, 5.0V boost, USB OTG mode */
  Q3Ok     = Sm5703ChgModifyReg (0x66, 0x80U, 0x80U, &Q3Val);
  OtgCurOk = Sm5703ChgModifyReg (0x60, 0x03U, 0x02U, &OtgCurVal);
  Fled6Ok  = Sm5703ChgModifyReg (0x19, 0x0FU, 0x0AU, &Fled6Val);
  OTG_TRACE ("before boost route=%u/%u/%u q3=%u:%02x limit=%u:%02x voltage=%u:%02x\r\n",
             MuicOk, CtrlRd, CtrlWr, Q3Ok, Q3Val, OtgCurOk, OtgCurVal, Fled6Ok, Fled6Val);
  if (!Q3Ok || !OtgCurOk || !Fled6Ok || !(Q3Val & 0x80) ||
      (OtgCurVal & 3) != 2 || (Fled6Val & 15) != 10) {
    AsciiSPrint(Detail, sizeof(Detail), "Q3 %02x LIMIT %02x V %02x", Q3Val, OtgCurVal, Fled6Val);
    OtgStop("SM5703 SETUP", "READBACK FAILED", Detail, FALSE);
  }
  if (!GpioI2cReadReg(18, 19, 0x49, 0x0C, &mOriginalMode) || mOriginalMode == 0xff)
    OtgStop("5V BOOST ENABLE", "I2C READ FAILED", "SM5703 CNTL 0C", FALSE);
  mOriginalMode &= 7;
  mBoostChanged = mOriginalMode != 7;
  CntlOk   = Sm5703ChgModifyReg (0x0C, 0x07U, 0x07U, &CntlVal);
  OTG_TRACE ("boost readback=%u:%02x before EHCI reset\r\n", CntlOk, CntlVal);
  if (!CntlOk || (CntlVal & 7) != 7) {
    AsciiSPrint(Detail, sizeof(Detail), "CNTL %02x EXPECT MODE 7", CntlVal);
    OtgStop("5V BOOST ENABLE", "READBACK FAILED", Detail, FALSE);
  }

  /* ChipIdea EHCI host init (0x078DB000) */
  MmioOr32 (J250F_USB_BASE + 0x140U, 2U);
  for (UINTN t = 0; t < 10000; t++) {
    if ((MmioRead32 (J250F_USB_BASE + 0x140U) & 2U) == 0U) {
      ResetDone = TRUE;
      break;
    }
    MicroSecondDelay (10);
  }
  if (!ResetDone) {
    AsciiSPrint(Detail, sizeof(Detail), "USBCMD %08x", MmioRead32(J250F_USB_BASE + 0x140U));
    OtgStop("EHCI RESET", "TIMEOUT 100 MS", Detail, FALSE);
  }
  MmioWrite32 (J250F_USB_BASE + 0x090U, 0U);
  MmioWrite32 (J250F_USB_BASE + 0x098U, 8U);
  MmioWrite32 (J250F_USB_BASE + 0x1A8U, 0x13U);
  MmioWrite32 (
    J250F_USB_BASE + 0x184U,
    (MmioRead32 (J250F_USB_BASE + 0x184U) & 0x3FFFFFFFU) | 0x80001000U
    );
  OTG_TRACE ("EHCI reset complete=%u before PHY\r\n", ResetDone);
  PhyFunc = UsbUlpiWrite (0x04U, 0x45U);
  PhyOtg = UsbUlpiWrite (0x0AU, 0x66U);
  if (!PhyFunc || !PhyOtg || (MmioRead32(J250F_USB_BASE + 0x1A8U) & 3) != 3) {
    AsciiSPrint(Detail, sizeof(Detail), "FUNC %u OTG %u MODE %02x", PhyFunc, PhyOtg,
                MmioRead32(J250F_USB_BASE + 0x1A8U));
    OtgStop("USB PHY SETUP", !PhyFunc || !PhyOtg ? "ULPI TIMEOUT" : "HOST MODE FAILED", Detail, FALSE);
  }
  OTG_TRACE ("PHY=%u/%u mode=%x port=%x\r\n", PhyFunc, PhyOtg,
             MmioRead32 (J250F_USB_BASE + 0x1A8U), MmioRead32 (J250F_USB_BASE + 0x184U));

  DEBUG ((
    DEBUG_WARN,
    "[USB] M=%d C=%d/%d(%02x) Q3=%d(%02x) OTG=%d(%02x) V=%d(%02x) CNTL=%d(%02x) MODE=%x PORTSC=%x\n",
    MuicOk, CtrlRd, CtrlWr, CtrlVal,
    Q3Ok, Q3Val, OtgCurOk, OtgCurVal, Fled6Ok, Fled6Val, CntlOk, CntlVal,
    MmioRead32 (J250F_USB_BASE + 0x1A8U), MmioRead32 (J250F_USB_BASE + 0x184U)
    ));
}
#endif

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
  EFI_ACPI_DESCRIPTION_HEADER            Header;
  UINT32                                 LocalApicAddress;
  UINT32                                 Flags;
  EFI_ACPI_5_0_GIC_STRUCTURE             Gicc[3];
  EFI_ACPI_5_0_GIC_DISTRIBUTOR_STRUCTURE Gicd;
} J250F_MADT;

typedef struct {
  EFI_ACPI_DESCRIPTION_HEADER Header;
  UINT64 PhysicalAddress;
  UINT32 GlobalFlags;
  UINT32 SecurePL1TimerGSIV;
  UINT32 SecurePL1TimerFlags;
  UINT32 NonSecurePL1TimerGSIV;
  UINT32 NonSecurePL1TimerFlags;
  UINT32 VirtualTimerGSIV;
  UINT32 VirtualTimerFlags;
  UINT32 NonSecurePL2TimerGSIV;
  UINT32 NonSecurePL2TimerFlags;
} J250F_GTDT;
#pragma pack()
STATIC_ASSERT(sizeof(J250F_GTDT) == 80, "ACPI 5.0 GTDT must be 80 bytes");

/* AML for Device(CPUn) { Name(_HID, "ACPI0007") Name(_UID, n) }.
   The byte-length package includes its length byte, name and both objects. */
#define J250F_CPU_DEVICE(Digit, Uid) \
  0x5B, 0x82, 0x1B, 'C', 'P', 'U', Digit, \
  0x08, '_', 'H', 'I', 'D', 0x0D, 'A', 'C', 'P', 'I', '0', '0', '0', '7', 0x00, \
  0x08, '_', 'U', 'I', 'D', 0x0A, Uid

STATIC UINT8 mMinimalDsdt[] = {
  'D','S','D','T',
  0x83, 0x00, 0x00, 0x00, /* Trim to CPUs actually parked. */
  0x02,                   /* Revision = 2 */
  0x00,                   /* Checksum */
  'S','A','M','S','N','G',
  'J','2','5','0','F',' ',' ',' ',
  0x01, 0x00, 0x00, 0x00,
  'J','2','5','0',
  0x01, 0x00, 0x00, 0x00,
  0x10, 0x4E, 0x05, '\\', '_', 'S', 'B', '_', /* Scope length 94 */
  J250F_CPU_DEVICE('0', 0),
  J250F_CPU_DEVICE('2', 2),
  J250F_CPU_DEVICE('3', 3)
};
STATIC_ASSERT(sizeof(mMinimalDsdt) == 131, "DSDT CPU template size");

#define PARK_BASE 0xD8100000U
#define PARK_CODE 0x800U
#define PARK_READY 0xF00U
extern CONST UINT8 J250fParkStart[], J250fParkEnd[];

/* CPU1 stays online for the display, USB, power and input services. */
STATIC UINT32 ParkSecondaries(VOID)
{
  UINTN CodeBytes = (UINTN)J250fParkEnd - (UINTN)J250fParkStart;
  UINT32 Id;
  if (!CodeBytes || CodeBytes > PARK_READY - PARK_CODE) return 1;
  for (Id = 2; Id <= 3; ++Id) {
    ARM_SMC_ARGS Args;
    UINTN Page = PARK_BASE + Id * SIZE_4KB;
    volatile UINT32 *Ready = (volatile UINT32 *)(Page + PARK_READY);
    UINTN Attempt;
    ZeroMem((VOID *)Page, SIZE_4KB);
    *(volatile UINT32 *)Page = MAX_UINT32;
    CopyMem((VOID *)(Page + PARK_CODE), J250fParkStart, CodeBytes);
    WriteBackInvalidateDataCacheRange((VOID *)Page, SIZE_4KB);
    ZeroMem(&Args, sizeof(Args));
    Args.Arg0 = 0x84000003U; /* PSCI CPU_ON, SMC32 */
    Args.Arg1 = 0x100U + Id;
    Args.Arg2 = Page + PARK_CODE;
    Args.Arg3 = Page;
    ArmCallSmc(&Args);
    if (Args.Arg0 == 0) {
      for (Attempt = 0; Attempt < 1000; ++Attempt) {
        InvalidateDataCacheRange((VOID *)Ready, sizeof(*Ready));
        if (*Ready == 0x100U + Id) break;
        MicroSecondDelay(50);
      }
    }
    DEBUG((DEBUG_WARN, "[ACPI] CPU%u CPU_ON=%d parked=%x\n", Id, (INT32)Args.Arg0, *Ready));
    if (Args.Arg0 != 0 || *Ready != 0x100U + Id) break;
  }
  return Id - 1;
}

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
  UINT32 I, CpuCount, DsdtSize, MadtSize;
  EFI_ACPI_5_0_GIC_DISTRIBUTOR_STRUCTURE *Distributor;
  (VOID)ImageHandle;
  (VOID)SystemTable;

  Status = gBS->LocateProtocol(&gEfiAcpiTableProtocolGuid, NULL, (VOID **)&Acpi);
  if (EFI_ERROR(Status) || Acpi == NULL) return Status;

  CpuCount = ParkSecondaries();
  /* Each CPU device is 29 bytes. Encode the scope length in two bytes
     even for fallback boots with only the primary CPU. */
  DsdtSize = 44 + 29 * CpuCount;
  mMinimalDsdt[4] = (UINT8)DsdtSize;
  mMinimalDsdt[37] = (UINT8)(0x40 | ((DsdtSize - 37) & 15));
  mMinimalDsdt[38] = (UINT8)((DsdtSize - 37) >> 4);
  Status = Acpi->InstallAcpiTable(Acpi, mMinimalDsdt, DsdtSize, &Key);
  if (EFI_ERROR(Status)) return Status;
  DEBUG((DEBUG_WARN, "[ACPI] DSDT install: %r\n", Status));

  InitHeader(&mFadt.Header, SIGNATURE_32('F','A','C','P'), sizeof(mFadt), 5);
  mFadt.PreferredPmProfile = 8; /* Tablet/Slate */
  mFadt.Flags = (1U << 0) | (1U << 4) | (1U << 5) | EFI_ACPI_5_1_HW_REDUCED_ACPI;
  mFadt.ArmBootArch = 0;
  mFadt.MinorVersion = 0;
  Status = Acpi->InstallAcpiTable(Acpi, &mFadt, sizeof(mFadt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] FADT install: %r\n", Status));

  MadtSize = sizeof(mMadt) - (3 - CpuCount) * sizeof(mMadt.Gicc[0]);
  InitHeader(&mMadt.Header, SIGNATURE_32('A','P','I','C'), MadtSize,
             EFI_ACPI_5_0_MULTIPLE_APIC_DESCRIPTION_TABLE_REVISION);
  for (I = 0; I < CpuCount; I++) {
    UINT32 Id = I == 0 ? 0 : I + 1;
    EFI_ACPI_5_0_GIC_STRUCTURE *Cpu = &mMadt.Gicc[I];
    Cpu->Type = 0x0B;
    Cpu->Length = sizeof(*Cpu);
    Cpu->GicId = Id;
    Cpu->AcpiProcessorUid = Id;
    Cpu->Flags = EFI_ACPI_5_0_GIC_ENABLED;
    Cpu->PhysicalBaseAddress = 0x0B002000ULL;
    if (Id != 0) {
      Cpu->ParkingProtocolVersion = 1;
      Cpu->ParkedAddress = PARK_BASE + Id * SIZE_4KB;
    }
  }
  Distributor = (VOID *)((UINT8 *)&mMadt + MadtSize - sizeof(mMadt.Gicd));
  Distributor->Type = 0x0C;
  Distributor->Length = sizeof(*Distributor);
  Distributor->PhysicalBaseAddress = 0x0B000000ULL;
  Status = Acpi->InstallAcpiTable(Acpi, &mMadt, MadtSize, &Key);
  DEBUG((DEBUG_WARN, "[ACPI] MADT CPUs=%u install: %r\n", CpuCount, Status));
  if (EFI_ERROR(Status)) return Status;

  InitHeader(&mGtdt.Header, SIGNATURE_32('G','T','D','T'), sizeof(mGtdt), 1);
  /* Windows RT 8.1 expects ACPI 5.0 GTDT Revision 1 (80 bytes). */
  mGtdt.PhysicalAddress = 0;
  mGtdt.GlobalFlags = 0;
  mGtdt.SecurePL1TimerGSIV = 18;
  mGtdt.SecurePL1TimerFlags = 0x02;
  mGtdt.NonSecurePL1TimerGSIV = 19;
  mGtdt.NonSecurePL1TimerFlags = 0x02;
  mGtdt.VirtualTimerGSIV = 20;
  mGtdt.VirtualTimerFlags = 0x02;
  mGtdt.NonSecurePL2TimerGSIV = 17;
  mGtdt.NonSecurePL2TimerFlags = 0x02;
  Status = Acpi->InstallAcpiTable(Acpi, &mGtdt, sizeof(mGtdt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] GTDT install: %r\n", Status));

  Status = Acpi->InstallAcpiTable(Acpi, (VOID *)mEmmcSsdt, sizeof(mEmmcSsdt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] eMMC SSDT install: %r\n", Status));

  Status = Acpi->InstallAcpiTable(Acpi, (VOID *)mTouchSsdt, sizeof(mTouchSsdt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] Touch SSDT install: %r\n", Status));

  Status = Acpi->InstallAcpiTable(Acpi, (VOID *)mButtonsSsdt, sizeof(mButtonsSsdt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] Physical keys SSDT install: %r\n", Status));

  Status = Acpi->InstallAcpiTable(Acpi, (VOID *)mBatterySsdt, sizeof(mBatterySsdt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] Battery SSDT install: %r\n", Status));

  Status = Acpi->InstallAcpiTable(Acpi, (VOID *)mAudioSsdt, sizeof(mAudioSsdt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] Audio DSP SSDT install: %r\n", Status));

  Status = Acpi->InstallAcpiTable(Acpi, (VOID *)mDisplaySsdt, sizeof(mDisplaySsdt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] Display ownership SSDT install: %r\n", Status));

#if defined(J250F_WCNSS_TRIAL) && J250F_WCNSS_TRIAL
  Status = Acpi->InstallAcpiTable(Acpi, (VOID *)mWifiSsdt, sizeof(mWifiSsdt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] Wi-Fi SSDT install: %r\n", Status));
#endif

#if defined(J250F_REMOTE_INPUT) && J250F_REMOTE_INPUT
  *(volatile UINT32 *)(UINTN)J250F_INPUT_MAILBOX = 0;
  WriteBackInvalidateDataCacheRange((VOID *)(UINTN)J250F_INPUT_MAILBOX, sizeof(UINT32));
  Status = Acpi->InstallAcpiTable(Acpi, (VOID *)mRemoteInputSsdt, sizeof(mRemoteInputSsdt), &Key);
  DEBUG((DEBUG_WARN, "[ACPI] Remote input SSDT install: %r\n", Status));
#endif

#if defined(J250F_USB_HOST) && J250F_USB_HOST
  {
    UINT8 DevT1 = 0;
    OtgCheckPrevious();
    BOOLEAN Detected = GpioI2cReadReg (16, 17, 0x25, 0x0A, &DevT1);
    OTG_TRACE ("MUIC read=%u DEVT1=%02x\r\n", Detected, DevT1);
    if ((DevT1 & 0x80U) != 0U) {
      OTG_TRACE ("HOST START\r\n");
      J250fEnableUsbHostHardware();
      Status = Acpi->InstallAcpiTable(Acpi, (VOID *)mUsbHostSsdt, sizeof(mUsbHostSsdt), &Key);
      OTG_TRACE ("EHCI SSDT=%r\r\n", Status);
      if (EFI_ERROR(Status)) {
        CHAR8 Detail[40];
        AsciiSPrint(Detail, sizeof(Detail), "EFI STATUS %08x", (UINT32)Status);
        OtgStop("ACPI USB TABLE", "INSTALL FAILED", Detail, FALSE);
      }
      DEBUG((DEBUG_WARN, "[ACPI] USB host SSDT install (DEVT1=0x%02x): %r\n", DevT1, Status));
    } else {
      *(volatile UINT32 *)(UINTN)J250F_CPU1_USB_HANDOFF = 1U;
      WriteBackInvalidateDataCacheRange((VOID *)(UINTN)J250F_CPU1_USB_HANDOFF, sizeof(UINT32));
      DEBUG((DEBUG_WARN, "[ACPI] PyUSB handoff enabled (DEVT1=0x%02x)\n", DevT1));
    }
  }
#endif

  return EFI_SUCCESS;
}
