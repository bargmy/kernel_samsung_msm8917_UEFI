/** @file
  Bounded, read-only ADB listing of mounted ext4 SimpleFileSystem handles.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Protocol/SimpleFileSystem.h>
#include <Guid/FileInfo.h>
#include <Guid/GlobalVariable.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DevicePathLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

/* Matches the private ext4-volume marker installed by J250fExt4Dxe. */
STATIC EFI_GUID mExt4VolumeGuid = {
  0x7cd5d62a, 0x8f37, 0x4eb6, {0x9d,0x10,0x3d,0xeb,0xb3,0x85,0xaf,0x64}
};
STATIC BOOLEAN Prefix (CONST CHAR8 *Text, CONST CHAR8 *Start) {
  return AsciiStrnCmp(Text, Start, AsciiStrLen(Start)) == 0;
}
STATIC UINTN Append (CHAR8 *Out, UINTN Cap, UINTN Used,
                      CONST CHAR8 *Format, UINT32 Number,
                      CONST CHAR8 *Word) {
  if (Used < Cap)
    Used += AsciiSPrint(Out + Used, Cap - Used, Format, Number, Word);
  return Used;
}

BOOLEAN EFIAPI J250fExt4Command(CONST CHAR8 *Cmd, CHAR8 *Out,
                                UINTN Cap, UINTN *Used) {
  EFI_STATUS Status;
  EFI_HANDLE *Handles = NULL;
  UINTN Count = 0, I, Selected = 0, Pos;
  BOOLEAN Listing;
  CHAR16 Path[256];
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
  EFI_FILE_PROTOCOL *Root = NULL, *Opened = NULL;
  if (!Prefix(Cmd, "ext4 ") && AsciiStrCmp(Cmd, "ext4") != 0)
    return FALSE;
  if (!Out || !Used || !Cap) return TRUE;
  *Used = 0;
  Status = gBS->LocateHandleBuffer(ByProtocol, &mExt4VolumeGuid,
                                   NULL, &Count, &Handles);
  if (EFI_ERROR(Status)) {
    *Used = AsciiSPrint(Out, Cap, "ext4: no mounted volumes (%r)\r\n", Status);
    return TRUE;
  }
  if (AsciiStrCmp(Cmd, "ext4 volumes") == 0 || AsciiStrCmp(Cmd, "ext4") == 0) {
    *Used = AsciiSPrint(Out, Cap, "Mounted read-only ext4 volumes: %u\r\n",
                         (UINT32)Count);
    for (I = 0; I < Count; I++)
      *Used = Append(Out, Cap, *Used,
                     "ext4 volume %u (read-only) %a\r\n", (UINT32)I, "");
    gBS->FreePool(Handles);
    return TRUE;
  }
  Listing = Prefix(Cmd, "ext4 ls ");
  if (!Listing && !Prefix(Cmd, "ext4 cat ")) {
    *Used = AsciiSPrint(Out, Cap, "Usage: ext4 volumes | ls <index> <path> | cat <index> <path>\r\n");
    gBS->FreePool(Handles);
    return TRUE;
  }
  Pos = Listing ? 8 : 9;
  if (Cmd[Pos] < '0' || Cmd[Pos] > '9') {
    Status = EFI_INVALID_PARAMETER;
    goto Done;
  }
  while (Cmd[Pos] >= '0' && Cmd[Pos] <= '9') {
    Selected = Selected * 10 + (UINTN)(Cmd[Pos] - '0');
    if (Selected >= Count) { Status = EFI_NOT_FOUND; goto Done; }
    Pos++;
  }
  if (Cmd[Pos] == 0) {
    Path[0] = L'\\'; Path[1] = 0;
  } else {
    UINTN N = 0;
    if (Cmd[Pos++] != ' ') { Status = EFI_INVALID_PARAMETER; goto Done; }
    while (Cmd[Pos] && N < 255) {
      UINT8 Ch = (UINT8)Cmd[Pos++];
      if (Ch < 0x20 || Ch > 0x7e) { Status = EFI_UNSUPPORTED; goto Done; }
      Path[N++] = (CHAR16)Ch;
    }
    if (Cmd[Pos]) { Status = EFI_INVALID_PARAMETER; goto Done; }
    Path[N] = 0;
  }
  Status = gBS->HandleProtocol(Handles[Selected],
                  &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
  if (EFI_ERROR(Status)) goto Done;
  Status = Fs->OpenVolume(Fs, &Root);
  if (EFI_ERROR(Status)) goto Done;
  Status = Root->Open(Root, &Opened, Path, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR(Status)) goto Done;
  if (Listing) {
    UINT8 InfoBytes[768];
    EFI_FILE_INFO *Info = (EFI_FILE_INFO *)InfoBytes;
    UINTN Entries = 0;
    /* Never stream unbounded logs or directory data over ADB. */
    while (*Used + 90 < Cap && Entries++ < 100) {
      UINTN Size = sizeof(InfoBytes);
      CHAR8 Name[256];
      UINTN J;
      Status = Opened->Read(Opened, &Size, Info);
      if (EFI_ERROR(Status) || Size == 0) break;
      for (J = 0; J < 255 && Info->FileName[J]; J++) {
        UINT16 Ch = Info->FileName[J];
        Name[J] = (Ch >= 0x20 && Ch <= 0x7e) ? (CHAR8)Ch : '?';
      }
      Name[J] = 0;
      *Used = Append(Out, Cap, *Used,
                     "%u %a\r\n",
                     (UINT32)((Info->Attribute & EFI_FILE_DIRECTORY) != 0),
                     Name);
    }
    if (Status == EFI_SUCCESS)
      *Used = Append(Out, Cap, *Used, "%u %a\r\n", (UINT32)Entries,
                    "(max 100 entries, output may be truncated)");
  } else {
    UINT8 Bytes[1024];
    UINTN Size = sizeof(Bytes);
    UINTN J;
    Status = Opened->Read(Opened, &Size, Bytes);
    if (!EFI_ERROR(Status)) {
      for (J = 0; J < Size && *Used + 4 < Cap; J++) {
        UINT8 Ch = Bytes[J];
        if (Ch == '\n') {
          Out[(*Used)++] = '\r'; Out[(*Used)++] = '\n';
        } else if (Ch == '\r' || Ch == '\t' ||
                   (Ch >= 0x20 && Ch <= 0x7e)) {
          Out[(*Used)++] = (CHAR8)Ch;
        } else {
          Out[(*Used)++] = '.';
        }
      }
      Out[*Used] = 0;
      *Used = Append(Out, Cap, *Used,
                     "\r\n[displayed %u bytes; %a]\r\n", (UINT32)Size,
                     "text preview only");
    }
  }
Done:
  if (Opened) Opened->Close(Opened);
  if (Root) Root->Close(Root);
  if (Handles) gBS->FreePool(Handles);
  if (EFI_ERROR(Status))
    *Used = Append(Out, Cap, *Used,
                   "ext4: operation failed: %u %a\r\n", (UINT32)Status,
                   "(see firmware status)");
  return TRUE;
}

BOOLEAN EFIAPI J250fFsBootCommand(CONST CHAR8 *Cmd, CHAR8 *Out,
                                  UINTN Cap, UINTN *Used) {
  EFI_STATUS Status;
  EFI_HANDLE *Handles = NULL;
  UINTN Count = 0, I;
  CHAR16 Path16[256];
  if (!Out || !Cap || !Used) return FALSE;
  if (AsciiStrCmp(Cmd, "fs") == 0) {
    Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiSimpleFileSystemProtocolGuid,
                                     NULL, &Count, &Handles);
    if (EFI_ERROR(Status)) {
      *Used = AsciiSPrint(Out, Cap, "fs: LocateHandleBuffer=%r\r\n", Status);
      return TRUE;
    }
    *Used = AsciiSPrint(Out, Cap, "SimpleFileSystem handles: %u\r\n", (UINT32)Count);
    for (I = 0; I < Count && *Used + 64 < Cap; I++) {
      *Used += AsciiSPrint(Out + *Used, Cap - *Used, "  [%u] handle=%p\r\n",
                           (UINT32)I, Handles[I]);
    }
    gBS->FreePool(Handles);
    return TRUE;
  }
  if (!Prefix(Cmd, "boot ")) return FALSE;
  {
    CONST CHAR8 *Arg = Cmd + 5;
    UINTN N = 0;
    while (Arg[N] && N < 255) {
      Path16[N] = (CHAR16)(UINT8)Arg[N];
      N++;
    }
    Path16[N] = 0;
  }
  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiSimpleFileSystemProtocolGuid,
                                   NULL, &Count, &Handles);
  if (EFI_ERROR(Status) || Count == 0) {
    *Used = AsciiSPrint(Out, Cap, "boot: no SimpleFileSystem (%r)\r\n", Status);
    return TRUE;
  }
  *Used = 0;
  for (I = 0; I < Count; I++) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
    EFI_FILE_PROTOCOL *Root = NULL, *File = NULL;
    EFI_DEVICE_PATH_PROTOCOL *Dp = NULL;
    EFI_HANDLE Img = NULL;
    if (EFI_ERROR(gBS->HandleProtocol(Handles[I], &gEfiSimpleFileSystemProtocolGuid,
                                    (VOID **)&Fs)) || Fs == NULL)
      continue;
    if (EFI_ERROR(Fs->OpenVolume(Fs, &Root)) || Root == NULL)
      continue;
    Status = Root->Open(Root, &File, Path16, EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(Status) || File == NULL) {
      Root->Close(Root);
      continue;
    }
    File->Close(File);
    Root->Close(Root);
    Dp = FileDevicePath(Handles[I], Path16);
    if (Dp == NULL) {
      *Used += AsciiSPrint(Out + *Used, Cap - *Used, "[%u] FileDevicePath failed\r\n", (UINT32)I);
      continue;
    }
    Status = gBS->LoadImage(FALSE, gImageHandle, Dp, NULL, 0, &Img);
    gBS->FreePool(Dp);
    *Used += AsciiSPrint(Out + *Used, Cap - *Used, "[%u] LoadImage=%r img=%p\r\n",
                         (UINT32)I, Status, Img);
    if (!EFI_ERROR(Status) && Img != NULL) {
      Status = gBS->StartImage(Img, NULL, NULL);
      *Used += AsciiSPrint(Out + *Used, Cap - *Used, "[%u] StartImage=%r\r\n",
                           (UINT32)I, Status);
    }
    break;
  }
  if (*Used == 0) {
    *Used = AsciiSPrint(Out, Cap, "boot: file not found on %u volumes\r\n", (UINT32)Count);
  }
  gBS->FreePool(Handles);
  return TRUE;
}

STATIC EFI_GUID mWin81ReadyGuid = {
  0xd7f18d20, 0x49b1, 0x4e41, {0x8d,0x1a,0x91,0x46,0x6c,0x7e,0x37,0xa2}
};

/**
  Locate extracted Windows 8.1 RT recovery bootarm.efi on mounted filesystems
  (such as /sdcard/win81rt_recovery on userdata ext4) and register BootFF10 so
  BDS boots directly from it without modifying or formatting partitions.
**/
EFI_STATUS EFIAPI J250fExt4PrepareWin81Boot (VOID) {
  STATIC CONST CHAR16 * CONST Candidates[] = {
    L"\\efi\\boot\\bootarm.efi",
    L"\\media\\0\\win81rt_recovery\\efi\\boot\\bootarm.efi",
    L"\\win81rt_recovery\\efi\\boot\\bootarm.efi"
  };
  STATIC CONST CHAR16 Description[] = L"Windows 8.1 RT Recovery";
  EFI_HANDLE *Handles = NULL;
  EFI_HANDLE FoundFs = NULL;
  CONST CHAR16 *FoundPath = NULL;
  UINTN Count = 0, I, J;
  EFI_STATUS Status;
  EFI_DEVICE_PATH_PROTOCOL *Path = NULL;
  UINTN PathSize, DescSize, OptSize;
  UINT8 *Option = NULL;
  UINT32 Attributes = 1U;
  UINT16 FilePathLength, BootOrder = 0xff10;
  UINT32 VarAttrs = EFI_VARIABLE_NON_VOLATILE |
                    EFI_VARIABLE_BOOTSERVICE_ACCESS |
                    EFI_VARIABLE_RUNTIME_ACCESS;
  STATIC UINT32 mReadyMarker = 0x57383152U;

  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiSimpleFileSystemProtocolGuid,
                                   NULL, &Count, &Handles);
  if (EFI_ERROR(Status) || Count == 0) return EFI_NOT_FOUND;

  for (J = 0; J < sizeof(Candidates) / sizeof(Candidates[0]) && FoundFs == NULL; J++) {
    for (I = 0; I < Count && FoundFs == NULL; I++) {
      EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
      EFI_FILE_PROTOCOL *Root = NULL;
      EFI_FILE_PROTOCOL *File = NULL;
      if (EFI_ERROR(gBS->HandleProtocol(Handles[I],
                                      &gEfiSimpleFileSystemProtocolGuid,
                                      (VOID **)&Fs)) || Fs == NULL)
        continue;
      if (EFI_ERROR(Fs->OpenVolume(Fs, &Root)) || Root == NULL)
        continue;
      if (!EFI_ERROR(Root->Open(Root, &File, (CHAR16 *)Candidates[J],
                                EFI_FILE_MODE_READ, 0)) && File != NULL) {
        File->Close(File);
        FoundFs = Handles[I];
        FoundPath = Candidates[J];
      }
      Root->Close(Root);
    }
  }
  gBS->FreePool(Handles);
  if (FoundFs == NULL || FoundPath == NULL) return EFI_NOT_FOUND;

  Path = FileDevicePath(FoundFs, (CHAR16 *)FoundPath);
  if (Path == NULL) return EFI_OUT_OF_RESOURCES;
  PathSize = GetDevicePathSize(Path);
  DescSize = StrSize(Description);
  if (PathSize > MAX_UINT16 || PathSize > MAX_UINTN - DescSize - 6) {
    gBS->FreePool(Path);
    return EFI_INVALID_PARAMETER;
  }
  FilePathLength = (UINT16)PathSize;
  OptSize = 6 + DescSize + PathSize;
  Status = gBS->AllocatePool(EfiBootServicesData, OptSize, (VOID **)&Option);
  if (EFI_ERROR(Status)) {
    gBS->FreePool(Path);
    return Status;
  }
  CopyMem(Option, &Attributes, sizeof(Attributes));
  CopyMem(Option + 4, &FilePathLength, sizeof(FilePathLength));
  CopyMem(Option + 6, Description, DescSize);
  CopyMem(Option + 6 + DescSize, Path, PathSize);
  gBS->FreePool(Path);

  Status = gRT->SetVariable(L"BootFF10", &gEfiGlobalVariableGuid,
                            VarAttrs, OptSize, Option);
  gBS->FreePool(Option);
  if (EFI_ERROR(Status)) return Status;

  Status = gRT->SetVariable(L"BootOrder", &gEfiGlobalVariableGuid,
                            VarAttrs, sizeof(BootOrder), &BootOrder);
  if (EFI_ERROR(Status)) return Status;

  return gBS->InstallProtocolInterface(&FoundFs, &mWin81ReadyGuid,
                                       EFI_NATIVE_INTERFACE, &mReadyMarker);
}
