/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Build 235 firmware platform preparation. Uses the already-open RPM channel;
 * does not claim GPU execution or create an additional SMD client.
 */
#include <Uefi.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/IoLib.h>
#include <Library/BaseLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/TimerLib.h>
#include <Library/DebugLib.h>
#include "RpmSmd.h"
#include "j250_gpu_power.h"
#include "j250_gpu_scm.h"

VOID EFIAPI J250fGpuSmc32(UINT32 Registers[8]);

STATIC int Reserved(VOID *Context,uint32_t Base,uint32_t Bytes)
{
  EFI_MEMORY_DESCRIPTOR *Map,*Entry;
  UINTN Size=0,Key,Stride,Offset,Capacity;
  UINT32 Version;
  EFI_STATUS Status;
  int Found=0;
  (VOID)Context;
  if (!Bytes || Base > MAX_UINT32 - (Bytes-1U)) return 0;
  Status=gBS->GetMemoryMap(&Size,NULL,&Key,&Stride,&Version);
  if (Status!=EFI_BUFFER_TOO_SMALL || Stride<sizeof(*Map) ||
      Stride>0x1000U || Size>0x40000U) return 0;
  Capacity=Size+Stride*16U;
  Map=AllocatePool(Capacity);
  if (Map==NULL) return 0;
  Size=Capacity;
  Status=gBS->GetMemoryMap(&Size,Map,&Key,&Stride,&Version);
  if (!EFI_ERROR(Status) && Stride>=sizeof(*Map)) {
    for (Offset=0;Offset+Stride<=Size;Offset+=Stride) {
      UINT64 End;
      Entry=(EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Map+Offset);
      if (Entry->Type!=EfiReservedMemoryType ||
          Entry->NumberOfPages>(MAX_UINT64>>12)) continue;
      End=Entry->PhysicalStart+(Entry->NumberOfPages<<12);
      if (End<Entry->PhysicalStart) continue;
      if ((UINT64)Base>=Entry->PhysicalStart && (UINT64)Base<End &&
          Bytes<=End-Base) {Found=1;break;}
    }
  }
  FreePool(Map);
  return Found;
}
STATIC uint32_t Read32(VOID *Context,uint32_t Address)
{(VOID)Context;return MmioRead32(Address);}
STATIC VOID Write32(VOID *Context,uint32_t Address,uint32_t Value)
{(VOID)Context;MmioWrite32(Address,Value);}
STATIC VOID Barrier(VOID *Context)
{(VOID)Context;MemoryFence();}
STATIC VOID Delay(VOID *Context,uint32_t Us)
{(VOID)Context;MicroSecondDelay(Us);}
STATIC int Vote(VOID *Context,uint32_t Set,uint32_t Type,uint32_t Id,
                CONST uint32_t *Keys,CONST uint32_t *Values,size_t Count)
{
  EFI_STATUS Status;
  (VOID)Context;
  Status=J250fRpmVoteSet(Set,Type,Id,Keys,Values,Count);
  return EFI_ERROR(Status)?-1:0;
}
STATIC VOID Invoke(VOID *Context,uint32_t Registers[8])
{(VOID)Context;J250fGpuSmc32(Registers);}
STATIC int Secure(VOID *Context,uint32_t *Transport,uint32_t *Service)
{
  CONST struct j250_gpu_scm_ops Ops={NULL,Invoke,Delay};
  (VOID)Context;
  return j250_gpu_secure_restore(&Ops,Transport,Service);
}
VOID J250fGpuPrepare(VOID)
{
  CONST struct j250_power_ops Ops={NULL,Read32,Write32,Barrier,Delay,
                                  Reserved,Vote,Secure};
  J250_GPU_HANDOFF *Record=(VOID *)(UINTN)J250_GPU_HANDOFF_ADDRESS;
  int Result;
  /* The memory-map library maps this entire page and the GPU arena UC. */
  if (!Reserved(NULL,J250_GPU_HANDOFF_ADDRESS,J250_GPU_HANDOFF_SIZE)) {
    DEBUG((DEBUG_WARN,"[JGPU/235] handoff page is not reserved\n"));
    return;
  }
  Result=j250_gpu_prepare_platform(&Ops,Record);
  MemoryFence();
  DEBUG((DEBUG_WARN,"[JGPU/235] prepare=%d stage=%u flags=%08x scm=%08x/%08x\n",
         Result,Record->Stage,Record->Flags,Record->ScmTransport,Record->ScmResult));
  /* A failed GPU preparation leaves the display-only CPU path available.
     Do not fail the shared storage/WCNSS power provider or drop its votes. */
}
