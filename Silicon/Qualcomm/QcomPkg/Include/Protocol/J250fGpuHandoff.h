/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Build 235 firmware-to-Windows GPU preparation record. All fields are LE32.
 * This records platform preparation, not successful GPU execution. Immutable
 * after EBS; Windows diagnostics must use a separate record at page+0x400.
 */
#ifndef J250F_GPU_HANDOFF_H
#define J250F_GPU_HANDOFF_H
#define J250_GPU_HANDOFF_ADDRESS 0xD800C200U
#define J250_GPU_HANDOFF_SIGNATURE 0x5550474AU /* JGPU */
#define J250_GPU_HANDOFF_VERSION 1U
#define J250_GPU_HANDOFF_SIZE 256U
#define J250_GPU_BUILD 235U
#define J250_GPU_PROFILE_CHIP_ID 0x03000620U /* board DTS, not a live ID read */
#define J250_GPU_FLAG_POWER 0x01U
#define J250_GPU_FLAG_CLOCKS 0x02U
#define J250_GPU_FLAG_RPM 0x04U
#define J250_GPU_FLAG_SECURE_RESTORED 0x08U
#define J250_GPU_FLAG_RESERVED 0x10U
#define J250_GPU_FLAG_EBS 0x20U
#define J250_GPU_READY_MASK 0x3FU
#define J250_GPU_CSR_BASE 0x01C00000U
#define J250_GPU_CSR_BYTES 0x00010000U
#define J250_GPU_SMMU_BASE 0x01F00000U
#define J250_GPU_SMMU_BYTES 0x00010000U
#define J250_GPU_SMMU_CONTEXT_OFFSET 0x00008000U
#define J250_GPU_SMMU_GPU_ALIAS_OFFSET 0x0000A000U
#define J250_GPU_ARENA_BASE 0xD8800000U
#define J250_GPU_ARENA_BYTES 0x00800000U
#define J250_GPU_TABLE_OFFSET 0x00000000U
#define J250_GPU_TABLE_BYTES 0x00010000U
#define J250_GPU_RING_OFFSET 0x00010000U
#define J250_GPU_RING_BYTES 0x00008000U
#define J250_GPU_CONTROL_OFFSET 0x00018000U
#define J250_GPU_CONTROL_BYTES 0x00001000U
#define J250_GPU_SHADER_OFFSET 0x00019000U
#define J250_GPU_SHADER_STORAGE_BYTES 0x00007000U
#define J250_GPU_PRIVATE_OFFSET 0x00020000U
#define J250_GPU_PRIVATE_STORAGE_BYTES 0x00102000U
#define J250_GPU_UPLOAD_OFFSET 0x00200000U
#define J250_GPU_UPLOAD_BYTES 0x00200000U
#define J250_GPU_BACKING_OFFSET 0x00400000U
#define J250_GPU_BACKING_BYTES 0x00200000U
#define J250_GPU_SCRATCH_OFFSET 0x00600000U
#define J250_GPU_SCRATCH_BYTES 0x00200000U
#define J250_GPU_SECURE_ID 18U
typedef struct J250_GPU_HANDOFF {
    unsigned int Signature, Version, Size, Flags;
    unsigned int Build, Stage, LastStatus, ChipId;
    unsigned int CsrBase, CsrBytes, SmmuBase, SmmuBytes;
    unsigned int ArenaBase, ArenaBytes, TableOffset, TableBytes;
    unsigned int RingOffset, RingBytes, ControlOffset, ControlBytes;
    unsigned int ShaderOffset, ShaderBytes, PrivateOffset, PrivateBytes;
    unsigned int UploadOffset, UploadBytes, BackingOffset, BackingBytes;
    unsigned int ScratchOffset, ScratchBytes, SmmuContextOffset, GpuSmmuAliasOffset;
    unsigned int CoreClockHz, RpmBimcGpuKHz, CxLevel, SecureId;
    unsigned int ScmTransport, ScmResult, GdscValue, ClockVoteValue;
    unsigned int SmmuIdr0, SmmuIdr1, RbbmStatus, CpMeControl;
    unsigned int FramebufferAddress, FramebufferBytes, FramebufferPitch, PixelFormat;
    unsigned int Reserved[16];
} J250_GPU_HANDOFF;
typedef char J250_GPU_HANDOFF_SIZE_CHECK[
    sizeof(J250_GPU_HANDOFF)==J250_GPU_HANDOFF_SIZE?1:-1];
#endif
