// SPDX-License-Identifier: GPL-2.0-only
// PM8917 L8/L5 always-on votes from the J250F revision-04 device tree.
#include <PiDxe.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/SerialPortLib.h>
#include <Library/PrintLib.h>
#include <Library/FrameBufferSerialPortLib.h>
#include "J250fPowerProtocol.h"
#include "RpmSmd.h"
#include "SmemMap.h"
extern VOID J250fGpuPrepare(VOID);
#if defined(J250F_WCNSS_TRIAL) && J250F_WCNSS_TRIAL
#include <Library/DebugLib.h>
STATIC UINT32 mEmmcL5Load = 0;
STATIC BOOLEAN mWcnssL5Held = FALSE;
extern EFI_STATUS J250fWcnssTrialRegister(VOID);
EFI_STATUS J250fWcnssTrialSharedL5(VOID)
{
  STATIC CONST UINT32 Keys[] = {0x6e657773U, 0x00007675U, 0x0000616dU};
  UINT32 Values[] = {1, 1800000, mEmmcL5Load + 10};
  EFI_STATUS S = J250fRpmVote(0x616f646cU, 5, Keys, Values, 3);
  if (!EFI_ERROR(S)) mWcnssL5Held = TRUE;
  return S;
}
#endif

STATIC EFI_STATUS EFIAPI SetRails (J250F_EMMC_POWER_PROTOCOL *This,
  BOOLEAN Enable, UINT32 Vdd, UINT32 Vqmmc)
{
  STATIC CONST UINT32 Keys[] = {0x6e657773U, 0x00007675U, 0x0000616dU}; // swen, uv, ma
  UINT32 Values[3];
  EFI_STATUS S;
  if (Vdd != 2900000 || Vqmmc != 1800000) return EFI_INVALID_PARAMETER;
  // Both supplies are qcom,vdd[-io]-always-on with low-power support.
  // Logical BUS_OFF lowers load, never physically disables shared rails.
  Values[0] = 1; Values[1] = Vdd; Values[2] = Enable ? 570 : 0;
  S = J250fRpmVote (0x616f646cU, 8, Keys, Values, 3); // ldoa8
  if (EFI_ERROR (S)) return S;
  Values[1] = Vqmmc; Values[2] = Enable ? 325 : 0;
#if defined(J250F_WCNSS_TRIAL) && J250F_WCNSS_TRIAL
  if (mWcnssL5Held) Values[2] += 10;
  S = J250fRpmVote(0x616f646cU, 5, Keys, Values, 3);
  if (!EFI_ERROR(S)) mEmmcL5Load = Enable ? 325 : 0;
  return S;
#else
  return J250fRpmVote (0x616f646cU, 5, Keys, Values, 3); // ldoa5
#endif
}
STATIC EFI_STATUS EFIAPI GpllReady (J250F_EMMC_POWER_PROTOCOL *This)
{
  // The eMMC runs from the XO clock for identification and transfers.
  // No fake success for PLL/regulator voting that is not implemented.
  return EFI_UNSUPPORTED;
}
STATIC EFI_STATUS EFIAPI EnableAudioRail (J250F_EMMC_POWER_PROTOCOL *This)
{
  STATIC CONST UINT32 Keys[] = {0x6e657773U, 0x00007675U, 0x0000616dU};
  STATIC CONST UINT32 Values[] = {1, 2050000, 469};
  return J250fRpmVote (0x61706d73U, 4, Keys, Values, ARRAY_SIZE (Keys));
}

STATIC J250F_EMMC_POWER_PROTOCOL mPower = {SetRails, GpllReady, EnableAudioRail};
EFI_STATUS EFIAPI J250fPowerEntry (EFI_HANDLE Image, EFI_SYSTEM_TABLE *System)
{
  STATIC CONST UINT32 XoKey = 0x62616e45U, XoEnable = 1;
  EFI_STATUS S;
  CHAR8 Text[512];
  UINT32 Snapshot[6];
  UINTN Length, Second;
  SerialPortInitialize ();
  #if defined(J250F_ADB_RAM_EXECUTION)
  FbConStartScreen ();
  #endif
  Length = AsciiSPrint (Text, sizeof (Text), "J250F: opening RPM-SMD power service...\r\n");
  SerialPortWrite ((UINT8 *)Text, Length);
  (VOID)gDS->AddMemorySpace (EfiGcdMemoryTypeMemoryMappedIo, 0x00060000ULL,
                             0x00010000ULL, EFI_MEMORY_UC | EFI_MEMORY_XP);
  (VOID)gDS->SetMemorySpaceAttributes (0x00060000ULL, 0x00010000ULL,
                                       EFI_MEMORY_UC | EFI_MEMORY_XP);
  S = J250fMapRpmSmem ();
  if (!EFI_ERROR (S)) S = J250fRpmOpen ();
  if (!EFI_ERROR (S)) S = J250fRpmVote (0x306b6c63U, 0, &XoKey, &XoEnable, 1);
  if (!EFI_ERROR (S)) S = SetRails (&mPower, TRUE, 2900000, 1800000);
  if (!EFI_ERROR (S)) S = gBS->InstallMultipleProtocolInterfaces (&Image,
    &gJ250fEmmcPowerProtocolGuid, &mPower, NULL);
  if (!EFI_ERROR (S)) J250fGpuPrepare();
#if defined(J250F_WCNSS_TRIAL) && J250F_WCNSS_TRIAL
  if (!EFI_ERROR(S)) {
    EFI_STATUS WlanStatus = J250fWcnssTrialRegister();
    DEBUG((DEBUG_WARN, "[WCNSS/0.03] trial event: %r\n", WlanStatus));
  }
#endif
  if (EFI_ERROR (S)) {
    #if defined(J250F_ADB_RAM_EXECUTION)
    FbConStartScreen ();
    #endif
    Length = AsciiSPrint (Text, sizeof (Text),
      "J250F RPM power backend failed: %r\r\nSTAGE=%a\r\n"
      "No eMMC initialization attempted.\r\nHolding for 90 seconds.\r\n",
      S, J250fRpmStage ());
    SerialPortWrite ((UINT8 *)Text, Length);
    if (!EFI_ERROR (J250fRpmSnapshot (Snapshot))) {
      Length = AsciiSPrint (Text, sizeof (Text),
        "LOCAL_STATE=%u REMOTE_STATE=%u\r\nTX_HEAD=%u TX_TAIL=%u\r\nRX_HEAD=%u RX_TAIL=%u\r\n",
        Snapshot[0], Snapshot[1], Snapshot[2], Snapshot[3], Snapshot[4], Snapshot[5]);
      SerialPortWrite ((UINT8 *)Text, Length);
    }
    for (Second = 0; Second < 90; ++Second) gBS->Stall (1000000);
  }
  return S;
}
