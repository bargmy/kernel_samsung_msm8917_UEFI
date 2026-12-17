/** Pre-OS handoff trace; with a DEBUG capture window before cold reset.
    SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Uefi.h>
#include <Guid/GlobalVariable.h>
#include <Protocol/DevicePath.h>
#include <Protocol/J250fDisplaySync.h>
#include <Protocol/LoadedImage.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/TimerLib.h>
#include <Library/ArmSmcLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Protocol/Rng.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <J250fRamLog.h>
#include <J250fRuntimeBreadcrumb.h>
#include "J250fWindowsBugCheck.h"
#include "J250fCpu1Mon.h"

STATIC EFI_IMAGE_LOAD mLoad;
STATIC EFI_IMAGE_START mStart;
STATIC EFI_EXIT_BOOT_SERVICES mExit;
STATIC EFI_RESET_SYSTEM mReset;
STATIC EFI_GET_MEMORY_MAP mGetMemMap;
STATIC EFI_LOCATE_PROTOCOL mLocateProto;
STATIC EFI_HANDLE_PROTOCOL mHandleProto;
STATIC EFI_WAIT_FOR_EVENT mWaitEvent;
STATIC EFI_ALLOCATE_PAGES mAllocPages;
STATIC EFI_STALL mStall;
STATIC EFI_TEXT_STRING mOutStr;
STATIC EFI_OPEN_PROTOCOL mOpenProto;
STATIC EFI_LOCATE_HANDLE_BUFFER mLocBuf;
STATIC EFI_LOCATE_DEVICE_PATH mLocatePath;
STATIC EFI_CONNECT_CONTROLLER mConnect;
STATIC UINT32 mConnectCalls;
STATIC UINT32 mMemMapCalls;
STATIC UINT32 mLocateCalls;
STATIC UINT32 mHandleCalls;
STATIC UINT32 mWaitCalls;
STATIC UINT32 mAllocCalls;
STATIC UINT32 mStallCalls;
STATIC UINT32 mOutCalls;
STATIC UINT32 mOpenCalls;
STATIC UINT32 mLocBufCalls;
STATIC UINT32 mLocatePathCalls;
STATIC BOOLEAN mInstalled;
STATIC BOOLEAN mLogging;
STATIC BOOLEAN mReadySeen;
STATIC UINT64 mWindowsMemoryMap[2048];
STATIC EFI_GUID mReadyGuid = {
  0xd7f18d20,0x49b1,0x4e41,{0x8d,0x1a,0x91,0x46,0x6c,0x7e,0x37,0xa2}
};
STATIC EFI_GUID mPyUsbPollGuid = {
  0x4a3b2c1d,0x9e8f,0x4765,{0xab,0xcd,0xef,0x01,0x23,0x45,0x67,0x89}
};
typedef VOID (EFIAPI *PYUSB_POLL_FN)(VOID);
STATIC PYUSB_POLL_FN mPyUsbPoll = NULL;
extern VOID EFIAPI J250fPyUsbRecordEbsAttempt(VOID);
extern VOID EFIAPI J250fIsoResetReadTrace(VOID);
extern BOOLEAN EFIAPI J250fLogSuppressPanel(BOOLEAN Suppress);
#if defined(J250F_ADB_RAM_EXECUTION)
extern BOOLEAN EFIAPI J250fLkRuntimePowerReady(VOID);
extern BOOLEAN EFIAPI J250fIsoIsOfflineSdccProbe(VOID);
extern VOID EFIAPI J250fCpu1MonArmSdccTrace(IN BOOLEAN ServicePower);
#endif

STATIC VOID PollUsbSafe(VOID) {
  if (mPyUsbPoll == NULL) {
    // Calling the hooked LocateProtocol here can recursively enter PollUsbSafe.
    (VOID)mLocateProto(&mPyUsbPollGuid, NULL, (VOID **)&mPyUsbPoll);
  }
  if (mPyUsbPoll != NULL) {
    mPyUsbPoll();
  }
}

#define HANDOFF_MESSAGE(...) do { \
  CHAR8 Text[256]; \
  UINTN Length = AsciiSPrint(Text, sizeof(Text), __VA_ARGS__); \
  J250fRamLogWrite(Text, Length); \
  SerialPortWrite((UINT8 *)Text, Length); \
} while (0)

STATIC BOOLEAN Active(VOID) {
  VOID *Marker = NULL;
  BOOLEAN Found;
  if (!mInstalled || mLogging) return FALSE;
  Found = !EFI_ERROR(mLocateProto(&mReadyGuid, NULL, &Marker)) && Marker != NULL;
  if (Found) mReadySeen = TRUE;
  return Found;
}

STATIC EFI_STATUS EFIAPI TraceLoad(BOOLEAN Policy, EFI_HANDLE Parent,
  EFI_DEVICE_PATH_PROTOCOL *Path, VOID *Source, UINTN Bytes, EFI_HANDLE *Image) {
  EFI_STATUS Status;
  BOOLEAN Trace = Active();
  if (Trace) {
    mLogging = TRUE;
    HANDOFF_MESSAGE("[WP81 HANDOFF] LoadImage ENTER policy=%u bytes=%u path=%p\r\n",
                    (UINT32)Policy, (UINT32)Bytes, Path);
    mLogging = FALSE;
  }
  Status = mLoad(Policy, Parent, Path, Source, Bytes, Image);
  if (Trace && mInstalled) {
    mLogging = TRUE;
    HANDOFF_MESSAGE("[WP81 HANDOFF] LoadImage RETURN %r image=%p\r\n",
                    Status, Image && (!EFI_ERROR(Status) || Status == EFI_SECURITY_VIOLATION) ? *Image : NULL);
    mLogging = FALSE;
  }
  return Status;
}

STATIC EFI_STATUS EFIAPI TraceStart(EFI_HANDLE Image, UINTN *ExitBytes, CHAR16 **ExitData) {
  EFI_STATUS Status;
  BOOLEAN Trace = Active();
  BOOLEAN PreviousPanelSuppression = FALSE;
  if (Trace) {
    EFI_LOADED_IMAGE_PROTOCOL *Info = NULL;
    EFI_STATUS InfoStatus;
    mLogging = TRUE;
    J250fIsoResetReadTrace();
    EFI_TIME Time = {0};
    UINT8 SecureBoot = 0xff, SetupMode = 0xff;
    UINTN SecureBootSize = sizeof(SecureBoot), SetupModeSize = sizeof(SetupMode);
    EFI_STATUS TimeStatus = gRT->GetTime(&Time, NULL);
    EFI_STATUS SecureBootStatus = gRT->GetVariable(
      L"SecureBoot", &gEfiGlobalVariableGuid, NULL, &SecureBootSize, &SecureBoot);
    EFI_STATUS SetupModeStatus = gRT->GetVariable(
      L"SetupMode", &gEfiGlobalVariableGuid, NULL, &SetupModeSize, &SetupMode);
    HANDOFF_MESSAGE("[WIN81 FIRMWARE] GetTime=%r %04u-%02u-%02u %02u:%02u:%02u SecureBoot=%r/%u SetupMode=%r/%u\r\n",
                    TimeStatus, Time.Year, Time.Month, Time.Day, Time.Hour, Time.Minute,
                    Time.Second, SecureBootStatus, SecureBoot, SetupModeStatus, SetupMode);
    InfoStatus = gBS->HandleProtocol(Image, &gEfiLoadedImageProtocolGuid, (VOID **)&Info);
    HANDOFF_MESSAGE("[WP81 HANDOFF] StartImage ENTER image=%p info=%r base=%p size=%Lu\r\n",
                    Image, InfoStatus, Info ? Info->ImageBase : NULL,
                    Info ? Info->ImageSize : 0ULL);
    mLogging = FALSE;
    PreviousPanelSuppression = J250fLogSuppressPanel(TRUE);
    if (!PreviousPanelSuppression) {
      J250F_DISPLAY_SYNC_PROTOCOL *Display = NULL;
      if (!EFI_ERROR(mLocateProto(&gJ250fDisplaySyncProtocolGuid, NULL, (VOID **)&Display))) {
        Display->BeginWindows();
      }
    }
  }
  Status = mStart(Image, ExitBytes, ExitData);
  /* A successful ExitBootServices invalidates boot-service logging. */
  if (Trace && mInstalled) {
    (VOID)J250fLogSuppressPanel(PreviousPanelSuppression);
    mLogging = TRUE;
    HANDOFF_MESSAGE("[WP81 HANDOFF] StartImage RETURN %r\r\n", Status);
    mLogging = FALSE;
  }
  return Status;
}

STATIC UINT32 FindWindowsKernel(VOID) {
  UINTN MapSize = sizeof(mWindowsMemoryMap);
  UINTN MapKey, DescriptorSize, Offset;
  UINT32 DescriptorVersion;
  UINT32 KernelBase = 0;

  if (mGetMemMap == NULL ||
      EFI_ERROR(mGetMemMap(&MapSize, (EFI_MEMORY_DESCRIPTOR *)mWindowsMemoryMap,
                          &MapKey, &DescriptorSize, &DescriptorVersion)) ||
      MapSize > sizeof(mWindowsMemoryMap) || DescriptorSize > MapSize ||
      DescriptorSize < sizeof(EFI_MEMORY_DESCRIPTOR) ||
      DescriptorSize % sizeof(UINT64) != 0) {
    HANDOFF_MESSAGE("[WINDOWS MAP] could not read final descriptors\r\n");
    return 0;
  }

  HANDOFF_MESSAGE("[WINDOWS MAP] key=%u version=%u entries=%u\r\n",
    (UINT32)MapKey, DescriptorVersion, (UINT32)(MapSize / DescriptorSize));
  for (Offset = 0; Offset + DescriptorSize <= MapSize; Offset += DescriptorSize) {
    CONST EFI_MEMORY_DESCRIPTOR *Entry = (CONST VOID *)((CONST UINT8 *)mWindowsMemoryMap + Offset);
    UINT64 Base, End;

    HANDOFF_MESSAGE("[WINDOWS MAP] type=%u base=%Lx pages=%Lx attr=%Lx\r\n",
      Entry->Type, Entry->PhysicalStart, Entry->NumberOfPages, Entry->Attribute);
    if (KernelBase != 0 || Entry->Type != EfiLoaderData || Entry->PhysicalStart > MAX_UINT32 ||
        Entry->NumberOfPages > (SIZE_4GB - Entry->PhysicalStart) / EFI_PAGE_SIZE)
      continue;
    End = Entry->PhysicalStart + Entry->NumberOfPages * EFI_PAGE_SIZE;
    for (Base = Entry->PhysicalStart; Base + J250F_WIN81_KERNEL_SPAN <= End; Base += EFI_PAGE_SIZE) {
      if (Base >= 0x90000000U && Base < 0x93000000U &&
          J250fPhoneKernelMatches((CONST VOID *)(UINTN)Base))
        return (UINT32)Base | 1U;
      if (J250fWindowsKernelAddress(Base) && J250fWindowsKernelMatches((CONST VOID *)(UINTN)Base)) {
        CONST UINT32 *BugCheck = (CONST VOID *)(UINTN)(Base + J250F_WIN81_BUGCHECK_RVA);

        if (BugCheck[0] == 0 && BugCheck[1] == 0 && BugCheck[2] == 0 &&
            BugCheck[3] == 0 && BugCheck[4] == 0) {
          KernelBase = (UINT32)Base;
          break;
        }
      }
    }
  }
  return KernelBase;
}

VOID EFIAPI J250fHandoffTraceStop(VOID);

STATIC EFI_STATUS EFIAPI TraceExit(EFI_HANDLE Image, UINTN MapKey) {
  EFI_STATUS Status;
  BOOLEAN Trace = Active();
#if defined(J250F_ADB_RAM_EXECUTION)
  BOOLEAN ArmSdccTrace = FALSE;
  BOOLEAN ServiceSdccPower = FALSE;
#endif
  J250fPyUsbRecordEbsAttempt();
  if (Trace) {
    volatile J250F_RUNTIME_BREADCRUMB *Record = (VOID *)(UINTN)J250F_BREADCRUMB_BASE;
    UINT32 KernelBase;

    J250fRamLogExitState(J250F_EXIT_ENTERED);
    mLogging = TRUE;
    KernelBase = FindWindowsKernel();
    if ((KernelBase & 1U) != 0) {
      HANDOFF_MESSAGE("[WP81 KERNEL] physical base=%08x, monitoring bugcheck data\r\n",
                      KernelBase & ~1U);

    }
    if (Record->Magic == J250F_BREADCRUMB_MAGIC) {
      Record->Flags &= ~J250F_BREADCRUMB_WINDOWS_KERNEL;
      Record->WindowsKernelBase = KernelBase;
      MemoryFence();
      if (KernelBase != 0)
        Record->Flags |= J250F_BREADCRUMB_WINDOWS_KERNEL;
      MemoryFence();
    }
    if ((KernelBase & 1U) != 0) {
      J250fCpu1MonSetKernelBase(KernelBase);
      // Restore tables while boot services are still legal. The exit event
      // must not invoke CalculateCrc32 after the loader relinquishes them.
      J250fHandoffTraceStop();
    } else if (KernelBase != 0) {
#if defined(J250F_ADB_RAM_EXECUTION)
#if defined(J250F_EMMC_QCOM) && J250F_EMMC_QCOM
      // QCOM2466 sdbus writes CORE_PWRCTL_CTL itself.
      ArmSdccTrace = J250fIsoIsOfflineSdccProbe();
      HANDOFF_MESSAGE("[SDCC] QCOM2466 profile, passive trace armed on success: %u\r\n", ArmSdccTrace);
#else
      ServiceSdccPower = J250fIsoIsOfflineSdccProbe() && J250fLkRuntimePowerReady();
      ArmSdccTrace = ServiceSdccPower;
      HANDOFF_MESSAGE("[SDCC] post-EBS power service armed on success: %u\r\n", ServiceSdccPower);
#endif
#endif
      J250fCpu1MonSetKernelBase(KernelBase);
#if defined(J250F_LEGACY_BUGCHECK_TRAP) && J250F_LEGACY_BUGCHECK_TRAP
      J250fCpu1MonPatchBugCheck(KernelBase);
#else
      HANDOFF_MESSAGE("[WINDOWS BUGCHECK] preserving native crash/display path\r\n");
#endif
      HANDOFF_MESSAGE("[WINDOWS BUGCHECK] kernel found at %08x\r\n", KernelBase);
      HANDOFF_MESSAGE("[WINDOWS KERNEL] before handoff loader=%08x cpus=%u ticks=%08x range=%08x process=%08x\r\n",
        J250F_WIN81_KERNEL_WORD(KernelBase, J250F_WIN81_KE_LOADER_BLOCK_RVA),
        (UINT32)*(CONST volatile UINT8 *)(UINTN)(KernelBase + J250F_WIN81_KE_NUMBER_PROCESSORS_RVA),
        J250F_WIN81_KERNEL_WORD(KernelBase, J250F_WIN81_KE_TICK_COUNT_RVA),
        J250F_WIN81_KERNEL_WORD(KernelBase, J250F_WIN81_MM_SYSTEM_RANGE_RVA),
        J250F_WIN81_KERNEL_WORD(KernelBase, J250F_WIN81_PS_INITIAL_PROCESS_RVA));
    } else {
      HANDOFF_MESSAGE("[WINDOWS BUGCHECK] matching mapped kernel was not found\r\n");
    }
    /* The existing logger flush uses no pool/page allocation. Never log after
       successful EBS; its callback restores these hooks before OS ownership. */
    HANDOFF_MESSAGE("[WP81 HANDOFF] ExitBootServices ENTER image=%p key=%u\r\n",
                    Image, (UINT32)MapKey);
    J250fCpu1MonSnapshot("EBS");
    mLogging = FALSE;
  }
  Status = mExit(Image, MapKey);
#if defined(J250F_ADB_RAM_EXECUTION)
  if (!EFI_ERROR(Status) && ArmSdccTrace)
    J250fCpu1MonArmSdccTrace(ServiceSdccPower);
#endif
  if (Trace) {
    J250fRamLogExitState(EFI_ERROR(Status) ? J250F_EXIT_FAILED : J250F_EXIT_RETURNED);
  }
  if (EFI_ERROR(Status) && Trace && mInstalled) {
    mLogging = TRUE;
    HANDOFF_MESSAGE("[WP81 HANDOFF] ExitBootServices RETURN %r\r\n", Status);
    mLogging = FALSE;
    PollUsbSafe();
  }
  return Status;
}

STATIC VOID EFIAPI TraceReset(EFI_RESET_TYPE Type, EFI_STATUS Status,
                              UINTN Bytes, VOID *Data) {
  /* ResetSystem permits high TPL/IRQ-masked callers. Unlike image services,
     do not call LocateProtocol here: use the marker observed during loading. */
  if (mInstalled && mReadySeen && !mLogging) {
    VOID *Caller = NULL;
#if defined(__GNUC__) || defined(__clang__)
    Caller = __builtin_extract_return_addr(__builtin_return_address(0));
#endif
    mLogging = TRUE;
    /* Do not dereference ResetData. Log the caller while it is available. */
    HANDOFF_MESSAGE("[WP81 HANDOFF] ResetSystem REQUEST type=%u status=%r caller=%p dataBytes=%u\r\n",
                    (UINT32)Type, Status, Caller, (UINT32)Bytes);
#if defined(J250F_ADB_RAM_EXECUTION)
    volatile J250F_RUNTIME_BREADCRUMB *Record = (VOID *)(UINTN)J250F_BREADCRUMB_BASE;
    if ((Record->Flags & J250F_BREADCRUMB_USB_DEBUG) &&
        (Type == EfiResetCold || Type == EfiResetWarm)) {
      HANDOFF_MESSAGE("[WP81] CPU0 stopped before reset. USB resume required.\r\n");
      // Capture only return addresses within this loader image, never variable data.
      UINTN Sp;
      __asm__ volatile ("mov %0, sp" : "=r"(Sp));
      for (UINTN I = Sp; I < Sp + 512 && (I >> 12) == (Sp >> 12); I += 4) {
        UINT32 Word = *(volatile UINT32 *)I;
        if ((Word & 1) && Word >= (UINTN)Caller - 0x2000 && Word < (UINTN)Caller + 0x85000)
          HANDOFF_MESSAGE("[WP81] reset stack +%x return=%08x\r\n", (UINT32)(I-Sp), Word);
      }
      Record->DebugHold = 2;
      MemoryFence();
      while (Record->DebugHold != 0) CpuPause();
    }
#endif
    mLogging = FALSE;
  }
  mReset(Type, Status, Bytes, Data);
}

STATIC EFI_STATUS EFIAPI TraceGetMemMap(
  IN OUT UINTN *MemoryMapSize,
  IN OUT EFI_MEMORY_DESCRIPTOR *MemoryMap,
  OUT UINTN *MapKey,
  OUT UINTN *DescriptorSize,
  OUT UINT32 *DescriptorVersion) {
  EFI_STATUS Status;
  if (mInstalled && mReadySeen && !mLogging) {
    PollUsbSafe();
  }
  Status = mGetMemMap(MemoryMapSize, MemoryMap, MapKey,
                      DescriptorSize, DescriptorVersion);
  if (mInstalled && mReadySeen && !mLogging && mMemMapCalls < 8) {
    mLogging = TRUE;
    mMemMapCalls++;
    HANDOFF_MESSAGE("[WP81 HANDOFF] GetMemoryMap #%u status=%r size=%u\r\n",
                    mMemMapCalls, Status, MemoryMapSize ? (UINT32)*MemoryMapSize : 0U);
    mLogging = FALSE;
  }
  return Status;
}

STATIC EFI_STATUS EFIAPI TraceLocateProto(
  IN EFI_GUID *Protocol, IN VOID *Registration, OUT VOID **Interface) {
  EFI_STATUS Status = mLocateProto(Protocol, Registration, Interface);
  if (mInstalled && mReadySeen && mMemMapCalls > 0 && !mLogging) {
    PollUsbSafe();
    if (mLocateCalls < 128) {
      mLogging = TRUE;
      mLocateCalls++;
      HANDOFF_MESSAGE("[WP81 HANDOFF] LocateProto #%u %g -> %r\r\n",
                      mLocateCalls, Protocol, Status);
      mLogging = FALSE;
    }
  }
  return Status;
}

STATIC EFI_STATUS EFIAPI TraceHandleProto(
  IN EFI_HANDLE Handle, IN EFI_GUID *Protocol, OUT VOID **Interface) {
  EFI_STATUS Status = mHandleProto(Handle, Protocol, Interface);
  if (mInstalled && mReadySeen && mMemMapCalls > 0 && !mLogging) {
    PollUsbSafe();
    if (mHandleCalls < 128) {
      mLogging = TRUE;
      mHandleCalls++;
      HANDOFF_MESSAGE("[WP81 HANDOFF] HandleProto #%u %g -> %r handle=%p\r\n",
                      mHandleCalls, Protocol, Status, Handle);
      mLogging = FALSE;
    }
  }
  return Status;
}

STATIC EFI_STATUS EFIAPI TraceWaitEvent(
  IN UINTN NumberOfEvents, IN EFI_EVENT *Event, OUT UINTN *Index) {
  if (mInstalled && mReadySeen && mMemMapCalls > 0 && !mLogging) {
    PollUsbSafe();
    if (mWaitCalls < 4) {
      mLogging = TRUE;
      mWaitCalls++;
      HANDOFF_MESSAGE("[WP81 HANDOFF] WaitForEvent #%u count=%u\r\n",
                      mWaitCalls, (UINT32)NumberOfEvents);
      mLogging = FALSE;
    }
  }
  return mWaitEvent(NumberOfEvents, Event, Index);
}

STATIC EFI_STATUS EFIAPI TraceAllocPages(
  IN EFI_ALLOCATE_TYPE Type, IN EFI_MEMORY_TYPE MemoryType,
  IN UINTN Pages, IN OUT EFI_PHYSICAL_ADDRESS *Memory) {
  EFI_STATUS Status = mAllocPages(Type, MemoryType, Pages, Memory);
  if (mInstalled && mReadySeen && mMemMapCalls > 0 && !mLogging &&
      (mAllocCalls < 4 || Pages >= 256 || EFI_ERROR(Status))) {
    mLogging = TRUE;
    mAllocCalls++;
    HANDOFF_MESSAGE("[WP81 HANDOFF] AllocPages #%u type=%u pages=%u address=%Lx -> %r\r\n",
                    mAllocCalls, (UINT32)Type, (UINT32)Pages,
                    !EFI_ERROR(Status) && Memory != NULL ? *Memory : 0ULL, Status);
    mLogging = FALSE;
  }
  return Status;
}

STATIC EFI_STATUS EFIAPI TraceStall(IN UINTN Microseconds) {
  if (mInstalled && mReadySeen && mMemMapCalls > 0 && !mLogging) {
    PollUsbSafe();
    if (mStallCalls < 8) {
      mLogging = TRUE;
      mStallCalls++;
      HANDOFF_MESSAGE("[WP81 HANDOFF] Stall #%u us=%u\r\n",
                      mStallCalls, (UINT32)Microseconds);
      mLogging = FALSE;
    }
  }
  return mStall(Microseconds);
}

STATIC EFI_STATUS EFIAPI TraceOpenProto(
  IN EFI_HANDLE Handle, IN EFI_GUID *Protocol, OUT VOID **Interface OPTIONAL,
  IN EFI_HANDLE AgentHandle, IN EFI_HANDLE ControllerHandle, IN UINT32 Attributes) {
  EFI_STATUS Status;
  UINT32 Call = 0;
  if (mInstalled && mReadySeen && mMemMapCalls > 0 && !mLogging && mOpenCalls < 128) {
    Call = ++mOpenCalls;
    mLogging = TRUE;
    HANDOFF_MESSAGE("[WP81 HANDOFF] OpenProto #%u ENTER handle=%p %g attrs=0x%x\r\n",
                    Call, Handle, Protocol, Attributes);
    mLogging = FALSE;
  }
  Status = mOpenProto(Handle, Protocol, Interface, AgentHandle, ControllerHandle, Attributes);
  if (Call != 0 && mInstalled) {
    if (!EFI_ERROR(Status) && CompareGuid(Protocol, &gEfiDevicePathProtocolGuid)) {
      J250fIsoResetReadTrace();
    }
    mLogging = TRUE;
    HANDOFF_MESSAGE("[WP81 HANDOFF] OpenProto #%u RETURN %r\r\n", Call, Status);
    mLogging = FALSE;
  }
  if (mInstalled && mReadySeen && mMemMapCalls >= 7 && !mLogging) {
    PollUsbSafe();
  }
  return Status;
}

STATIC EFI_STATUS EFIAPI TraceLocatePath(
  EFI_GUID *Protocol, EFI_DEVICE_PATH_PROTOCOL **Path, EFI_HANDLE *Handle) {
  EFI_STATUS Status;
  UINT32 Call = 0;
  if (mInstalled && mReadySeen && mOpenCalls != 0 && !mLogging && mLocatePathCalls < 12) {
    Call = ++mLocatePathCalls;
    mLogging = TRUE;
    HANDOFF_MESSAGE("[WP81 HANDOFF] LocateDevicePath #%u ENTER %g\r\n", Call, Protocol);
    mLogging = FALSE;
  }
  Status = mLocatePath(Protocol, Path, Handle);
  if (Call != 0 && mInstalled) {
    mLogging = TRUE;
    HANDOFF_MESSAGE("[WP81 HANDOFF] LocateDevicePath #%u RETURN %r handle=%p\r\n",
                    Call, Status, !EFI_ERROR(Status) && Handle != NULL ? *Handle : NULL);
    mLogging = FALSE;
  }
  return Status;
}

STATIC EFI_STATUS EFIAPI TraceLocBuf(
  IN EFI_LOCATE_SEARCH_TYPE SearchType, IN EFI_GUID *Protocol OPTIONAL,
  IN VOID *SearchKey OPTIONAL, IN OUT UINTN *NoHandles, OUT EFI_HANDLE **Buffer) {
  EFI_STATUS Status = mLocBuf(SearchType, Protocol, SearchKey, NoHandles, Buffer);
  if (mInstalled && mReadySeen && mMemMapCalls >= 7 && !mLogging) {
    PollUsbSafe();
    if (mLocBufCalls < 24) {
      mLogging = TRUE;
      mLocBufCalls++;
      HANDOFF_MESSAGE("[WP81 HANDOFF] LocBuf #%u %g n=%u -> %r\r\n",
                      mLocBufCalls, Protocol, NoHandles ? (UINT32)*NoHandles : 0U, Status);
      mLogging = FALSE;
    }
  }
  return Status;
}

STATIC EFI_STATUS EFIAPI TraceConnect(
  EFI_HANDLE Controller, EFI_HANDLE *Drivers, EFI_DEVICE_PATH_PROTOCOL *Path,
  BOOLEAN Recursive) {
  if (!mInstalled || mReadySeen || mConnectCalls >= 64)
    return mConnect(Controller, Drivers, Path, Recursive);
  UINT32 Id = ++mConnectCalls;
  CHAR8 Line[96];
  UINTN N = AsciiSPrint(Line, sizeof(Line), "[BDS] connect #%u handle=%p recursive=%u\r\n",
                        Id, Controller, Recursive);
  J250fRamLogWrite(Line, N);
  EFI_STATUS Status = mConnect(Controller, Drivers, Path, Recursive);
  N = AsciiSPrint(Line, sizeof(Line), "[BDS] connect #%u returned %r\r\n", Id, Status);
  J250fRamLogWrite(Line, N);
  return Status;
}

STATIC EFI_STATUS EFIAPI TraceOutStr(
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, IN CHAR16 *String) {
  if (mInstalled && mReadySeen && mMemMapCalls >= 6 && !mLogging && mOutCalls < 4) {
    mLogging = TRUE;
    mOutCalls++;
    HANDOFF_MESSAGE("[WP81 HANDOFF] ConOut #%u: %S\r\n",
                    mOutCalls, String ? String : L"(null)");
    mLogging = FALSE;
  }
  return mOutStr(This, String);
}

STATIC EFI_STATUS Crc(EFI_TABLE_HEADER *Header) {
  Header->CRC32 = 0;
  return gBS->CalculateCrc32(Header, Header->HeaderSize, &Header->CRC32);
}

#if defined(J250F_ADB_RAM_EXECUTION)
STATIC EFI_GUID mRngGuid = EFI_RNG_PROTOCOL_GUID;
STATIC EFI_RNG_ALGORITHM mRaw = EFI_RNG_ALGORITHM_RAW;
STATIC EFI_HANDLE mRandomHandle;
STATIC EFI_GET_VARIABLE mGetVar;
STATIC EFI_SET_VARIABLE mSetVar;
STATIC EFI_LOCATE_HANDLE mLocateHandle;

STATIC EFI_STATUS EFIAPI PhoneLocate(EFI_LOCATE_SEARCH_TYPE Type, EFI_GUID *Guid,
                                    VOID *Key, UINTN *Size, EFI_HANDLE *Handles) {
  EFI_STATUS Status = mLocateHandle(Type, Guid, Key, Size, Handles);
  if (Type == ByProtocol && Guid && mReadySeen && !mLogging &&
      (Status == EFI_NOT_FOUND || CompareGuid(Guid, &mRngGuid))) {
    mLogging = TRUE;
    HANDOFF_MESSAGE("[WP81] LocateHandle %g -> %r\r\n", Guid, Status);
    mLogging = FALSE;
  }
  return Status;
}

STATIC BOOLEAN IdentityName(CHAR16 *Name) {
  return Name && (!StrCmp(Name,L"DeviceID") || !StrCmp(Name,L"CopyOfDeviceID") ||
                  !StrCmp(Name,L"DeviceIDVersion"));
}

STATIC EFI_STATUS EFIAPI PhoneRead(CHAR16 *Name, EFI_GUID *Guid, UINT32 *Attrs,
                                  UINTN *Size, VOID *Data) {
  EFI_STATUS Status = mGetVar(Name, Guid, Attrs, Size, Data);
  if (IdentityName(Name) && !mLogging) {
    mLogging = TRUE;
    HANDOFF_MESSAGE("[WP81] GetVariable %s -> %r\r\n", Name, Status);
    mLogging = FALSE;
  }
  return Status;
}

STATIC EFI_STATUS EFIAPI PhoneWrite(CHAR16 *Name, EFI_GUID *Guid, UINT32 Attrs,
                                   UINTN Size, VOID *Data) {
  EFI_STATUS Status = mSetVar(Name, Guid, Attrs, Size, Data);
  if (IdentityName(Name) && !mLogging) {
    mLogging = TRUE;
    HANDOFF_MESSAGE("[WP81] SetVariable %s bytes=%u -> %r\r\n", Name, (UINT32)Size, Status);
    mLogging = FALSE;
  }
  return Status;
}

STATIC EFI_STATUS EFIAPI PhoneRngInfo(EFI_RNG_PROTOCOL *This, UINTN *Size, EFI_RNG_ALGORITHM *List) {
  if (!This || !Size) return EFI_INVALID_PARAMETER;
  if (*Size < sizeof(mRaw)) { *Size = sizeof(mRaw); return EFI_BUFFER_TOO_SMALL; }
  if (!List) return EFI_INVALID_PARAMETER;
  *Size = sizeof(mRaw);
  CopyMem(List, &mRaw, sizeof(mRaw));
  return EFI_SUCCESS;
}

// Qualcomm SCM32 TZ_PRNG_GETDATA_ID. Never substitute timer data on failure.
STATIC BOOLEAN PhoneScm(UINT32 Id, UINT32 Info, UINT32 First, UINT32 Second, UINT32 Expected) {
  ARM_SMC_ARGS Args;
  ZeroMem(&Args,sizeof(Args));
  Args.Arg0 = Id; Args.Arg1 = Info; Args.Arg2 = First; Args.Arg3 = Second;
  for (UINTN I = 0; I < 64; ++I) {
    ArmCallSmc(&Args);
    if (Args.Arg0 != 1) break;
  }
  return Args.Arg0 == 0 && Args.Arg1 == Expected;
}

STATIC EFI_STATUS EFIAPI PhoneRandom(EFI_RNG_PROTOCOL *This, EFI_RNG_ALGORITHM *Algorithm,
                                    UINTN Count, UINT8 *Output) {
  UINT8 Scratch[128];
  UINT8 *Block = (UINT8 *)(((UINTN)Scratch + 63) & ~(UINTN)63);
  EFI_STATUS Status = EFI_SUCCESS;
  if (!This || !Output || !Count) return EFI_INVALID_PARAMETER;
  if (Algorithm && !CompareGuid(Algorithm, &mRaw)) return EFI_UNSUPPORTED;
  while (Count) {
    UINTN Take = MIN(Count, 64);
    ZeroMem(Block, 64);
    WriteBackInvalidateDataCacheRange(Block, 64);
    BOOLEAN Ok = PhoneScm(0x02000A01U, 0x22, (UINT32)(UINTN)Block, 64, 0);
    InvalidateDataCacheRange(Block, 64);
    if (!Ok || IsZeroBuffer(Block, 64)) { Status = EFI_DEVICE_ERROR; break; }
    CopyMem(Output, Block, Take);
    Output += Take;
    Count -= Take;
  }
  ZeroMem(Block, 64);
  WriteBackInvalidateDataCacheRange(Block, 64);
  HANDOFF_MESSAGE("[WP81] GetRNG -> %r\r\n", Status);
  return Status;
}
STATIC EFI_RNG_PROTOCOL mRandom = {PhoneRngInfo, PhoneRandom};
STATIC VOID RegisterRandom(VOID) {
  VOID *Existing;
  EFI_STATUS Status = gBS->LocateProtocol(&mRngGuid, NULL, &Existing);
  if (Status == EFI_NOT_FOUND && PhoneScm(0x02000601, 1, 0x02000A01, 0, 1)) {
    UINT8 Sample[8];
    Status = PhoneRandom(&mRandom, NULL, sizeof(Sample), Sample);
    ZeroMem(Sample, sizeof(Sample));
    if (!EFI_ERROR(Status))
      Status = gBS->InstallProtocolInterface(&mRandomHandle, &mRngGuid, EFI_NATIVE_INTERFACE, &mRandom);
  }
  HANDOFF_MESSAGE("[WP81] RNG availability -> %r\r\n", Status);
}

STATIC EFI_GUID mBatteryGuid = {0x840cb643,0x8198,0x428a,{0xa8,0xb3,0xa0,0x72,0xce,0x57,0xcd,0xb9}};
STATIC EFI_HANDLE mBatteryHandle;
STATIC EFI_STATUS EFIAPI PhoneBatteryStatus(VOID *This, UINT32 *Soc, UINT32 *Capacity, INT32 *Current) {
  volatile UINT32 *Gauge = (volatile UINT32 *)(UINTN)0xD8007008U;
  UINT32 Before, State, Rate, Millivolts;
  if (!This || !Soc || !Capacity || !Current) return EFI_INVALID_PARAMETER;
  Before = Gauge[2];
  MemoryFence();
  State = Gauge[0];
  Rate = Gauge[1];
  MemoryFence();
  Millivolts = (State >> 10) & 0x1FFFU;
  if ((Before & 1) || Before != Gauge[2] || !(State & BIT31) ||
      Millivolts < 2500 || Millivolts > 4700 || (State & 1023) > 1000)
    return EFI_NOT_READY;
  *Soc = (State & 1023) / 10;
  *Capacity = 2600;
  *Current = Rate <= 20000 ? (INT32)(Rate * 1000 / Millivolts) : 0;
  if (State & BIT23) *Current = -*Current;
  HANDOFF_MESSAGE("[WP81] battery SOC=%u mV=%u\r\n", *Soc, Millivolts);
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI PhoneCharge(VOID *This, UINT32 Limit, UINT32 Target, VOID *Token) {
  (VOID)This; (VOID)Limit; (VOID)Target; (VOID)Token;
  // No software ownership of the charger or asynchronous completion.
  return EFI_UNSUPPORTED;
}
STATIC struct {
  EFI_STATUS (EFIAPI *Status)(VOID *, UINT32 *, UINT32 *, INT32 *);
  EFI_STATUS (EFIAPI *Charge)(VOID *, UINT32, UINT32, VOID *);
  UINT32 Revision;
} mBattery = {PhoneBatteryStatus, PhoneCharge, 0x10001};
#endif

EFI_STATUS EFIAPI J250fHandoffTraceInstall(VOID) {
  EFI_TPL Tpl;
  EFI_STATUS Status;
  UINT32 BsCrc, RtCrc;
  if (mInstalled) return EFI_ALREADY_STARTED;
  if (!gBS || !gRT || !gBS->LoadImage || !gBS->StartImage ||
      !gBS->ExitBootServices || !gRT->ResetSystem || !gBS->CalculateCrc32)
    return EFI_NOT_READY;

#if defined(J250F_ADB_RAM_EXECUTION)
  RegisterRandom();
  if (mBatteryHandle == NULL) {
    *(volatile UINT32 *)(UINTN)0xD8007014U = 0x42545459U;
    MemoryFence();
    (VOID)gBS->InstallProtocolInterface(&mBatteryHandle, &mBatteryGuid, EFI_NATIVE_INTERFACE, &mBattery);
  }
#endif
  Tpl = gBS->RaiseTPL(TPL_HIGH_LEVEL);
  mReadySeen = FALSE;
  BsCrc = gBS->Hdr.CRC32; RtCrc = gRT->Hdr.CRC32;
  mLoad = gBS->LoadImage; mStart = gBS->StartImage;
  mExit = gBS->ExitBootServices; mReset = gRT->ResetSystem;
  mGetMemMap = gBS->GetMemoryMap; mMemMapCalls = 0;
  mLocateProto = gBS->LocateProtocol; mLocateCalls = 0;
  mHandleProto = gBS->HandleProtocol; mHandleCalls = 0;
  mWaitEvent = gBS->WaitForEvent; mWaitCalls = 0;
  mAllocPages = gBS->AllocatePages; mAllocCalls = 0;
  mStall = gBS->Stall; mStallCalls = 0;
  mOpenProto = gBS->OpenProtocol; mOpenCalls = 0;
  mLocBuf = gBS->LocateHandleBuffer; mLocBufCalls = 0;
  mLocatePath = gBS->LocateDevicePath; mLocatePathCalls = 0;
  mConnect = gBS->ConnectController; mConnectCalls = 0;
  if (gST->ConOut != NULL && gST->ConOut->OutputString != NULL) {
    mOutStr = gST->ConOut->OutputString; mOutCalls = 0;
    gST->ConOut->OutputString = TraceOutStr;
  }
#if defined(J250F_ADB_RAM_EXECUTION)
  mLocateHandle = gBS->LocateHandle; gBS->LocateHandle = PhoneLocate;
  mGetVar = gRT->GetVariable; gRT->GetVariable = PhoneRead;
  mSetVar = gRT->SetVariable; gRT->SetVariable = PhoneWrite;
#endif
  gBS->LoadImage = TraceLoad; gBS->StartImage = TraceStart;
  gBS->ExitBootServices = TraceExit; gRT->ResetSystem = TraceReset;
  gBS->GetMemoryMap = TraceGetMemMap;
  gBS->LocateProtocol = TraceLocateProto;
  gBS->HandleProtocol = TraceHandleProto;
  gBS->WaitForEvent = TraceWaitEvent;
  gBS->AllocatePages = TraceAllocPages;
  gBS->Stall = TraceStall;
  gBS->OpenProtocol = TraceOpenProto;
  gBS->LocateHandleBuffer = TraceLocBuf;
  gBS->LocateDevicePath = TraceLocatePath;
  gBS->ConnectController = TraceConnect;
  Status = Crc(&gBS->Hdr);
  if (!EFI_ERROR(Status)) Status = Crc(&gRT->Hdr);
  if (EFI_ERROR(Status)) {
#if defined(J250F_ADB_RAM_EXECUTION)
    gBS->LocateHandle = mLocateHandle;
    gRT->GetVariable = mGetVar; gRT->SetVariable = mSetVar;
#endif
    gBS->LoadImage = mLoad; gBS->StartImage = mStart;
    gBS->ExitBootServices = mExit; gRT->ResetSystem = mReset;
    gBS->GetMemoryMap = mGetMemMap;
    gBS->LocateProtocol = mLocateProto;
    gBS->HandleProtocol = mHandleProto;
    gBS->WaitForEvent = mWaitEvent;
    gBS->AllocatePages = mAllocPages;
    gBS->Stall = mStall;
    gBS->OpenProtocol = mOpenProto;
    gBS->LocateHandleBuffer = mLocBuf;
    gBS->LocateDevicePath = mLocatePath;
    gBS->ConnectController = mConnect;
    gBS->Hdr.CRC32 = BsCrc; gRT->Hdr.CRC32 = RtCrc;
  } else {
    mInstalled = TRUE;
  }
  gBS->RestoreTPL(Tpl);
  return Status;
}

/* Resident until EBS, never a runtime hook. No allocation or disk I/O here. */
VOID EFIAPI J250fHandoffTraceStop(VOID) {
  BOOLEAN BsChanged = FALSE, RtChanged = FALSE;
  if (!mInstalled) return;
  mInstalled = FALSE;
  mReadySeen = FALSE;
#if defined(J250F_ADB_RAM_EXECUTION)
  if (gBS->LocateHandle == PhoneLocate) { gBS->LocateHandle = mLocateHandle; BsChanged = TRUE; }
  if (gRT->GetVariable == PhoneRead) { gRT->GetVariable = mGetVar; RtChanged = TRUE; }
  if (gRT->SetVariable == PhoneWrite) { gRT->SetVariable = mSetVar; RtChanged = TRUE; }
#endif
  if (gBS->LoadImage == TraceLoad) { gBS->LoadImage = mLoad; BsChanged = TRUE; }
  if (gBS->StartImage == TraceStart) { gBS->StartImage = mStart; BsChanged = TRUE; }
  if (gBS->ExitBootServices == TraceExit) { gBS->ExitBootServices = mExit; BsChanged = TRUE; }
  if (gBS->GetMemoryMap == TraceGetMemMap) { gBS->GetMemoryMap = mGetMemMap; BsChanged = TRUE; }
  if (gBS->LocateProtocol == TraceLocateProto) { gBS->LocateProtocol = mLocateProto; BsChanged = TRUE; }
  if (gBS->ConnectController == TraceConnect) { gBS->ConnectController = mConnect; BsChanged = TRUE; }
  if (gBS->HandleProtocol == TraceHandleProto) { gBS->HandleProtocol = mHandleProto; BsChanged = TRUE; }
  if (gBS->WaitForEvent == TraceWaitEvent) { gBS->WaitForEvent = mWaitEvent; BsChanged = TRUE; }
  if (gBS->AllocatePages == TraceAllocPages) { gBS->AllocatePages = mAllocPages; BsChanged = TRUE; }
  if (gBS->Stall == TraceStall) { gBS->Stall = mStall; BsChanged = TRUE; }
  if (gBS->OpenProtocol == TraceOpenProto) { gBS->OpenProtocol = mOpenProto; BsChanged = TRUE; }
  if (gBS->LocateHandleBuffer == TraceLocBuf) { gBS->LocateHandleBuffer = mLocBuf; BsChanged = TRUE; }
  if (gBS->LocateDevicePath == TraceLocatePath) { gBS->LocateDevicePath = mLocatePath; BsChanged = TRUE; }
  if (gST->ConOut != NULL && gST->ConOut->OutputString == TraceOutStr) {
    gST->ConOut->OutputString = mOutStr;
  }
  if (gRT->ResetSystem == TraceReset) { gRT->ResetSystem = mReset; RtChanged = TRUE; }
  if (BsChanged) (VOID)Crc(&gBS->Hdr);
  if (RtChanged) (VOID)Crc(&gRT->Hdr);
}
