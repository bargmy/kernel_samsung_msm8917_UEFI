/** @file
  Read-only virtual CD-ROM (2048-byte BlockIo) backed by /media/0/win81rt.iso
  via private userdata ext4 backing. Conceals all 49 physical eMMC BlockIo
  handles so Windows Boot Manager only sees the ISO + El Torito FAT ESP.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/J250fIsoBoot.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <J250fRamLog.h>

#define ISO_BLOCK_BYTES 2048U
#define ISO_TRACE_INTERVAL_BYTES SIZE_4MB
#define WIN81_BOOTMGR_BYTES 759656U

extern EFI_STATUS EFIAPI J250fWpPrivateStageIso(UINT64 *IsoSize);
extern EFI_STATUS EFIAPI J250fWpPrivateRead(UINT32 Index, UINT64 Offset, UINTN Size, VOID *Out);
extern EFI_STATUS EFIAPI J250fWpPrivateConceal(VOID);

typedef struct {
  VENDOR_DEVICE_PATH Vendor;
  EFI_DEVICE_PATH_PROTOCOL End;
} ISO_DEVICE_PATH;

STATIC EFI_HANDLE mIsoHandle = NULL;
STATIC BOOLEAN mIsoActive = FALSE;
STATIC BOOLEAN mIsoMounted = FALSE;
STATIC UINT32 mIsoReadTrace = 0;
STATIC UINT64 mIsoReadBytes;
STATIC UINT64 mIsoNextProgress = ISO_TRACE_INTERVAL_BYTES;
STATIC EFI_BLOCK_IO_MEDIA mIsoMedia;
STATIC ISO_DEVICE_PATH mIsoPath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof(VENDOR_DEVICE_PATH), 0 } },
    { 0x3c91a4d2, 0x7e11, 0x4b92, {0x9a, 0x3f, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66} }
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof(EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

/* ISO 9660 stores both endian forms of each extent field. Parse only the
   primary root directory and the stock ISO's single-extent boot manager. */
STATIC BOOLEAN IsoExtent(CONST UINT8 *Record, UINT32 *Lba, UINT32 *Size)
{
  UINT32 Blocks;
  *Lba = ReadUnaligned32((CONST UINT32 *)(Record + 2));
  *Size = ReadUnaligned32((CONST UINT32 *)(Record + 10));
  if (*Lba != SwapBytes32(ReadUnaligned32((CONST UINT32 *)(Record + 6))) ||
      *Size != SwapBytes32(ReadUnaligned32((CONST UINT32 *)(Record + 14))) ||
      Record[1] != 0 || Record[26] != 0 || Record[27] != 0 || *Size == 0) {
    return FALSE;
  }
  Blocks = (*Size - 1) / ISO_BLOCK_BYTES + 1;
  return *Lba <= mIsoMedia.LastBlock && Blocks - 1 <= mIsoMedia.LastBlock - *Lba;
}

STATIC EFI_STATUS EFIAPI IsoReadBootManager(
  OUT EFI_HANDLE *Device, OUT VOID **ImageBuffer, OUT UINTN *ImageSize)
{
  STATIC CONST CHAR8 Name[] = "BOOTMGR.EFI;1";
  UINT8 Block[ISO_BLOCK_BYTES];
  EFI_STATUS Status;
  UINT32 Lba, Size, Remaining, Offset;
  VOID *Buffer;

  if (Device == NULL || ImageBuffer == NULL || ImageSize == NULL) return EFI_INVALID_PARAMETER;
  *Device = NULL;
  *ImageBuffer = NULL;
  *ImageSize = 0;
  if (!mIsoMounted) return EFI_NOT_READY;
  Status = J250fWpPrivateRead(0, 16 * ISO_BLOCK_BYTES, sizeof(Block), Block);
  if (EFI_ERROR(Status)) return Status;
  if (Block[0] != 1 || CompareMem(Block + 1, "CD001", 5) != 0 || Block[6] != 1) {
    return EFI_UNSUPPORTED;
  }
  if (Block[156] != 34 || (Block[181] & 0x82) != 2 ||
      !IsoExtent(Block + 156, &Lba, &Remaining) || Remaining > SIZE_128KB) {
    return EFI_VOLUME_CORRUPTED;
  }
  while (Remaining != 0) {
    UINT32 Bytes = MIN(Remaining, sizeof(Block));
    Status = J250fWpPrivateRead(0, (UINT64)Lba * ISO_BLOCK_BYTES, Bytes, Block);
    if (EFI_ERROR(Status)) return Status;
    for (Offset = 0; Offset < Bytes && Block[Offset] != 0; Offset += Block[Offset]) {
      CONST UINT8 *Record = Block + Offset;
      if (Record[0] < 34 || Record[0] > Bytes - Offset || Record[32] > Record[0] - 33) {
        return EFI_VOLUME_CORRUPTED;
      }
      if (Record[32] != sizeof(Name) - 1 || CompareMem(Record + 33, Name, sizeof(Name) - 1) != 0) {
        continue;
      }
      if ((Record[25] & 0x82) != 0 ||
          !IsoExtent(Record, &Lba, &Size) || Size != WIN81_BOOTMGR_BYTES) {
        return EFI_UNSUPPORTED;
      }
      Status = gBS->AllocatePool(EfiBootServicesData, Size, &Buffer);
      if (EFI_ERROR(Status)) return Status;
      Status = J250fWpPrivateRead(0, (UINT64)Lba * ISO_BLOCK_BYTES, Size, Buffer);
      if (EFI_ERROR(Status)) {
        gBS->FreePool(Buffer);
        return Status;
      }
      *Device = mIsoHandle;
      *ImageBuffer = Buffer;
      *ImageSize = Size;
      return EFI_SUCCESS;
    }
    Remaining -= Bytes;
    ++Lba;
  }
  return EFI_NOT_FOUND;
}

STATIC J250F_ISO_BOOT_PROTOCOL mIsoBoot = { IsoReadBootManager };

VOID EFIAPI J250fIsoResetReadTrace(VOID)
{
  mIsoReadTrace = 0;
  mIsoReadBytes = 0;
  mIsoNextProgress = ISO_TRACE_INTERVAL_BYTES;
}

STATIC EFI_STATUS EFIAPI IsoReset(
  IN EFI_BLOCK_IO_PROTOCOL *This, IN BOOLEAN ExtendedVerification)
{
  (VOID)This;
  (VOID)ExtendedVerification;
  return mIsoActive ? EFI_SUCCESS : EFI_NO_MEDIA;
}

STATIC EFI_STATUS EFIAPI IsoReadBlocks(
  IN EFI_BLOCK_IO_PROTOCOL *This, IN UINT32 MediaId, IN EFI_LBA Lba,
  IN UINTN BufferSize, OUT VOID *Buffer)
{
  EFI_STATUS Status;
  BOOLEAN Trace;
  UINT64 ReadStart;
  if (!mIsoActive || This == NULL || This->Media == NULL ||
      MediaId != This->Media->MediaId)
    return EFI_INVALID_PARAMETER;
  if (BufferSize == 0) return EFI_SUCCESS;
  if (Buffer == NULL || (BufferSize % ISO_BLOCK_BYTES) != 0)
    return EFI_BAD_BUFFER_SIZE;
  if (Lba > This->Media->LastBlock ||
      (BufferSize / ISO_BLOCK_BYTES) - 1 > This->Media->LastBlock - Lba)
    return EFI_INVALID_PARAMETER;

  Trace = mIsoMounted && mIsoReadTrace < 32;
  if (Trace) {
    CHAR8 Msg[96];
    UINTN Len = AsciiSPrint(Msg, sizeof(Msg), "[ISO] Read ENTER LBA=%Lu bytes=%u\r\n",
                            (UINT64)Lba, (UINT32)BufferSize);
    mIsoReadTrace++;
    J250fRamLogWrite(Msg, Len);
    SerialPortWrite((UINT8 *)Msg, Len);
  }
  ReadStart = GetPerformanceCounter();
  Status = J250fWpPrivateRead(0, (UINT64)Lba * ISO_BLOCK_BYTES, BufferSize, Buffer);
  if (Trace || (mIsoMounted && EFI_ERROR(Status))) {
    CHAR8 Msg[112];
    UINT64 ElapsedUs = GetTimeInNanoSecond(GetPerformanceCounter() - ReadStart) / 1000;
    UINTN Len = AsciiSPrint(Msg, sizeof(Msg), "[ISO] Read RETURN LBA=%Lu us=%Lu status=%r\r\n",
                            (UINT64)Lba, ElapsedUs, Status);
    J250fRamLogWrite(Msg, Len);
    SerialPortWrite((UINT8 *)Msg, Len);
  }
  if (mIsoMounted && !EFI_ERROR(Status)) {
    mIsoReadBytes += BufferSize;
    if (mIsoReadBytes >= mIsoNextProgress) {
      CHAR8 Msg[112];
      UINTN Len = AsciiSPrint(Msg, sizeof(Msg), "[ISO] Read progress bytes=%Lu last LBA=%Lu\r\n",
                              mIsoReadBytes, (UINT64)Lba);
      mIsoNextProgress = mIsoReadBytes + ISO_TRACE_INTERVAL_BYTES;
      J250fRamLogWrite(Msg, Len);
      SerialPortWrite((UINT8 *)Msg, Len);
    }
  }
  return Status;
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
  UINT64 IsoSize = 0;
  EFI_STATUS Status;

  if (mIsoHandle != NULL) return EFI_ALREADY_STARTED;

  Status = J250fWpPrivateStageIso(&IsoSize);
  if (EFI_ERROR(Status) || IsoSize < ISO_BLOCK_BYTES) {
    return EFI_ERROR(Status) ? Status : EFI_BAD_BUFFER_SIZE;
  }

  Status = J250fWpPrivateConceal();
  if (EFI_ERROR(Status)) {
    return Status;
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
  mIsoMedia.LastBlock = (EFI_LBA)(IsoSize / ISO_BLOCK_BYTES) - 1;
  mIsoActive = TRUE;

  Status = gBS->InstallMultipleProtocolInterfaces(
    &mIsoHandle,
    &gEfiBlockIoProtocolGuid, &mIsoBlockIo,
    &gEfiDevicePathProtocolGuid, &mIsoPath,
    &gJ250fIsoBootProtocolGuid, &mIsoBoot,
    NULL);
  if (EFI_ERROR(Status)) {
    mIsoActive = FALSE;
    mIsoHandle = NULL;
    return Status;
  }

  (VOID)gBS->ConnectController(mIsoHandle, NULL, NULL, TRUE);
  J250fIsoResetReadTrace();
  mIsoMounted = TRUE;
  return EFI_SUCCESS;
}
