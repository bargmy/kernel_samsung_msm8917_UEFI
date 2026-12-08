/** @file
  Read-only virtual CD-ROM (2048-byte BlockIo) backed by /sdcard/win81rt.iso
  on userdata ext4. Allows EDK2 PartitionDxe + FatDxe to mount the El Torito
  FAT ESP and Windows bootarm.efi to natively read ISO9660 (CDFS) without
  formatting any partition.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Guid/FileInfo.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/SimpleFileSystem.h>
#include <Library/BaseMemoryLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootServicesTableLib.h>

#define ISO_BLOCK_BYTES 2048U

typedef struct {
  VENDOR_DEVICE_PATH Vendor;
  EFI_DEVICE_PATH_PROTOCOL End;
} ISO_DEVICE_PATH;

STATIC EFI_GUID mIsoPathGuid = {
  0x3c91a4d2, 0x7e11, 0x4b92, {0x9a, 0x3f, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66}
};

STATIC EFI_FILE_PROTOCOL *mIsoFile = NULL;
STATIC EFI_HANDLE mIsoHandle = NULL;
STATIC UINT32 mIsoReadTrace = 0;
STATIC EFI_BLOCK_IO_MEDIA mIsoMedia;
STATIC ISO_DEVICE_PATH mIsoPath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof(VENDOR_DEVICE_PATH), 0 } },
    { 0x3c91a4d2, 0x7e11, 0x4b92, {0x9a, 0x3f, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66} }
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof(EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

STATIC EFI_STATUS EFIAPI IsoReset(
  IN EFI_BLOCK_IO_PROTOCOL *This, IN BOOLEAN ExtendedVerification)
{
  (VOID)This;
  (VOID)ExtendedVerification;
  return (mIsoFile != NULL) ? EFI_SUCCESS : EFI_NO_MEDIA;
}

STATIC EFI_STATUS EFIAPI IsoReadBlocks(
  IN EFI_BLOCK_IO_PROTOCOL *This, IN UINT32 MediaId, IN EFI_LBA Lba,
  IN UINTN BufferSize, OUT VOID *Buffer)
{
  EFI_STATUS Status;
  UINTN ReadSize;
  if (mIsoFile == NULL || This == NULL || This->Media == NULL ||
      MediaId != This->Media->MediaId)
    return EFI_INVALID_PARAMETER;
  if (BufferSize == 0) return EFI_SUCCESS;
  if (Buffer == NULL || (BufferSize % ISO_BLOCK_BYTES) != 0)
    return EFI_BAD_BUFFER_SIZE;
  if (Lba > This->Media->LastBlock ||
      (BufferSize / ISO_BLOCK_BYTES) - 1 > This->Media->LastBlock - Lba)
    return EFI_INVALID_PARAMETER;

  Status = mIsoFile->SetPosition(mIsoFile, (UINT64)Lba * ISO_BLOCK_BYTES);
  if (EFI_ERROR(Status)) return Status;
  ReadSize = BufferSize;
  Status = mIsoFile->Read(mIsoFile, &ReadSize, Buffer);
  if (mIsoReadTrace < 6) {
    CHAR8 Msg[96];
    UINTN Len = AsciiSPrint(Msg, sizeof(Msg), "[ISO] Read LBA=%Lu bytes=%u -> %r\r\n",
                            (UINT64)Lba, (UINT32)BufferSize, Status);
    SerialPortWrite((UINT8 *)Msg, Len);
    mIsoReadTrace++;
  }
  if (EFI_ERROR(Status)) return Status;
  if (ReadSize < BufferSize) {
    ZeroMem((UINT8 *)Buffer + ReadSize, BufferSize - ReadSize);
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI IsoWriteBlocks(
  IN EFI_BLOCK_IO_PROTOCOL *This, IN UINT32 MediaId, IN EFI_LBA Lba,
  IN UINTN BufferSize, IN VOID *Buffer)
{
  (VOID)This; (VOID)MediaId; (VOID)Lba; (VOID)BufferSize; (VOID)Buffer;
  return EFI_WRITE_PROTECTED;
}

STATIC EFI_STATUS EFIAPI IsoFlushBlocks(IN EFI_BLOCK_IO_PROTOCOL *This)
{
  (VOID)This;
  return EFI_SUCCESS;
}

STATIC EFI_BLOCK_IO_PROTOCOL mIsoBlockIo = {
  EFI_BLOCK_IO_PROTOCOL_REVISION,
  &mIsoMedia,
  IsoReset,
  IsoReadBlocks,
  IsoWriteBlocks,
  IsoFlushBlocks
};

EFI_STATUS EFIAPI J250fIsoMount(VOID)
{
  STATIC CONST CHAR16 * CONST Candidates[] = {
    L"\\media\\0\\win81rt.iso",
    L"\\win81rt.iso"
  };
  EFI_HANDLE *Handles = NULL;
  UINTN Count = 0, I, J;
  EFI_STATUS Status;

  if (mIsoHandle != NULL) return EFI_ALREADY_STARTED;

  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiSimpleFileSystemProtocolGuid,
                                   NULL, &Count, &Handles);
  if (EFI_ERROR(Status) || Count == 0) return EFI_NOT_FOUND;

  for (I = 0; I < Count && mIsoFile == NULL; I++) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
    EFI_FILE_PROTOCOL *Root = NULL;
    if (EFI_ERROR(gBS->HandleProtocol(Handles[I], &gEfiSimpleFileSystemProtocolGuid,
                                    (VOID **)&Fs)) || Fs == NULL)
      continue;
    if (EFI_ERROR(Fs->OpenVolume(Fs, &Root)) || Root == NULL)
      continue;
    for (J = 0; J < sizeof(Candidates) / sizeof(Candidates[0]); J++) {
      EFI_FILE_PROTOCOL *File = NULL;
      if (!EFI_ERROR(Root->Open(Root, &File, (CHAR16 *)Candidates[J],
                                EFI_FILE_MODE_READ, 0)) && File != NULL) {
        mIsoFile = File;
        break;
      }
    }
    Root->Close(Root);
  }
  gBS->FreePool(Handles);
  if (mIsoFile == NULL) return EFI_NOT_FOUND;

  {
    UINT8 InfoBuf[512];
    EFI_FILE_INFO *Info = (EFI_FILE_INFO *)InfoBuf;
    UINTN InfoSize = sizeof(InfoBuf);
    Status = mIsoFile->GetInfo(mIsoFile, &gEfiFileInfoGuid, &InfoSize, Info);
    if (EFI_ERROR(Status) || Info->FileSize < ISO_BLOCK_BYTES) {
      mIsoFile->Close(mIsoFile);
      mIsoFile = NULL;
      return EFI_ERROR(Status) ? Status : EFI_BAD_BUFFER_SIZE;
    }
    ZeroMem(&mIsoMedia, sizeof(mIsoMedia));
    mIsoMedia.MediaId = 1;
    mIsoMedia.RemovableMedia = TRUE;
    mIsoMedia.MediaPresent = TRUE;
    mIsoMedia.LogicalPartition = FALSE;
    mIsoMedia.ReadOnly = TRUE;
    mIsoMedia.WriteCaching = FALSE;
    mIsoMedia.BlockSize = ISO_BLOCK_BYTES;
    mIsoMedia.IoAlign = 1;
    mIsoMedia.LastBlock = (EFI_LBA)(Info->FileSize / ISO_BLOCK_BYTES) - 1;
  }

  (VOID)mIsoPathGuid;
  Status = gBS->InstallMultipleProtocolInterfaces(
    &mIsoHandle,
    &gEfiBlockIoProtocolGuid, &mIsoBlockIo,
    &gEfiDevicePathProtocolGuid, &mIsoPath,
    NULL);
  if (EFI_ERROR(Status)) {
    mIsoFile->Close(mIsoFile);
    mIsoFile = NULL;
    mIsoHandle = NULL;
    return Status;
  }

  (VOID)gBS->ConnectController(mIsoHandle, NULL, NULL, TRUE);
  return EFI_SUCCESS;
}
