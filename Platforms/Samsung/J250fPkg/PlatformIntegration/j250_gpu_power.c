/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Original bounded firmware preparation state machine for the supplied J250F
 * board. Numeric hardware facts are traced in PLATFORM-SOURCES.md. This code
 * does not contain KGSL/clock-regulator implementation bodies.
 */
#include "j250_gpu_power.h"
#define GCC 0x01800000U
#define GPLL0_MODE (GCC+0x21000U)
#define PLL_VOTE (GCC+0x45000U)
#define PLL_SLEEP_VOTE (GCC+0x45008U)
#define SMMU_VOTE (GCC+0x4500CU)
#define GFX_CMD (GCC+0x59000U)
#define GFX_CFG (GCC+0x59004U)
/* MSM8917 both speed bins: GPLL0 / 2 at CX LOW and bus level 4
 * (384 MHz). The acknowledged CX 384 and BIMC 400 MHz votes cover it. */
#if defined(J250F_GPU_400) && J250F_GPU_400
#define GFX_ROOT 0x103U
#define GFX_HZ 400000000U
#else
#define GFX_ROOT 0x107U
#define GFX_HZ 200000000U
#endif
#define GDSC (GCC+0x5901CU)
#define GFX_BRANCH (GCC+0x59020U)
#define AHB_BRANCH (GCC+0x59028U)
#define BIMC_GPU_BRANCH (GCC+0x59030U)
#define BIMC_GFX_BRANCH (GCC+0x59034U)
#define GPU (J250_GPU_CSR_BASE)
#define ME_CONTROL (GPU+0x7D8U)
#define IRQ_MASK (GPU+0x18CU)
#define VBIF_HALT (GPU+0xC200U)
#define VBIF_ACK (GPU+0xC204U)
#define SMMU_BITS 0x300EU /* APSS TCU dependency, GFX TCU/TBU, CFG, GTCU AHB */
#define POLL_LIMIT 5000U
static uint32_t rd(const struct j250_power_ops *p,uint32_t a)
{ return p->read32(p->context,a); }
static void wr(const struct j250_power_ops *p,uint32_t a,uint32_t v)
{ p->write32(p->context,a,v);p->barrier(p->context); }
static int bits(const struct j250_power_ops *p,uint32_t a,uint32_t clear,uint32_t set)
{
    uint32_t v=rd(p,a),want=(v&~clear)|set;
    if(v==0xffffffffU)return J250_POWER_READBACK;
    wr(p,a,want);
    return (rd(p,a)&(clear|set))==(want&(clear|set))?0:J250_POWER_READBACK;
}
static int wait_bits(const struct j250_power_ops *p,uint32_t a,uint32_t mask,uint32_t value)
{
    uint32_t n;
    for(n=0;n<POLL_LIMIT;n++){
        uint32_t v=rd(p,a);
        if(v==0xffffffffU)return J250_POWER_READBACK;
        if((v&mask)==value)return 0;
        p->delay_us(p->context,1);
    }
    return J250_POWER_TIMEOUT;
}
static int branch(const struct j250_power_ops *p,J250_GPU_HANDOFF *r,uint32_t a,int vote_only)
{
    uint32_t n;int rc;
    /* On failure preserve the branch address and last observed status.
       Successful handoffs must have zeroed reserved words. */
    r->Reserved[0]=a;
    if(!vote_only&&(rc=bits(p,a,0,1)))return rc;
    for(n=0;n<POLL_LIMIT;n++){
        uint32_t v=rd(p,a),state=v&0xf0000000U;
        if(v==0xffffffffU)return J250_POWER_READBACK;
        if(state==0||state==0x20000000U){
            r->Reserved[0]=r->Reserved[1]=0;
            return 0;
        }
        r->Reserved[1]=v;
        p->delay_us(p->context,1);
    }
    return J250_POWER_TIMEOUT;
}
static int fail(J250_GPU_HANDOFF *r,int status)
{r->LastStatus=(unsigned int)status;return status;}
int j250_gpu_prepare_platform(const struct j250_power_ops *p,J250_GPU_HANDOFF *r)
{
    static const uint32_t vote_branches[]={GCC+0x12018U,GCC+0x12020U,
        GCC+0x12010U,GCC+0x12038U,GCC+0x12044U};
    static const uint32_t keys[]={0x6E657773U,0x6C766C76U}; /* swen,vlvl */
    static const uint32_t values[]={1U,384U}; /* stock maximum CX level */
    const uint32_t rate_key=0x007A484BU,rate=400000U; /* KHz, clk2 ID2 */
    unsigned int *words;size_t i;uint32_t v;int rc;
    if(!p||!r||!p->read32||!p->write32||!p->barrier||!p->delay_us||
       !p->reserved||!p->rpm_vote||!p->secure_restore)return J250_POWER_ARGUMENT;
    if(r->Signature==J250_GPU_HANDOFF_SIGNATURE&&(r->Flags&J250_GPU_FLAG_EBS))
        return J250_POWER_BUSY;
    words=(unsigned int *)r;
    for(i=0;i<sizeof(*r)/sizeof(*words);i++)words[i]=0;
    r->Signature=J250_GPU_HANDOFF_SIGNATURE;r->Version=J250_GPU_HANDOFF_VERSION;
    r->Size=sizeof(*r);r->Build=J250_GPU_BUILD;r->ChipId=J250_GPU_PROFILE_CHIP_ID;
    r->CsrBase=J250_GPU_CSR_BASE;r->CsrBytes=J250_GPU_CSR_BYTES;
    r->SmmuBase=J250_GPU_SMMU_BASE;r->SmmuBytes=J250_GPU_SMMU_BYTES;
    r->ArenaBase=J250_GPU_ARENA_BASE;r->ArenaBytes=J250_GPU_ARENA_BYTES;
    r->TableOffset=J250_GPU_TABLE_OFFSET;r->TableBytes=J250_GPU_TABLE_BYTES;
    r->RingOffset=J250_GPU_RING_OFFSET;r->RingBytes=J250_GPU_RING_BYTES;
    r->ControlOffset=J250_GPU_CONTROL_OFFSET;r->ControlBytes=J250_GPU_CONTROL_BYTES;
    r->ShaderOffset=J250_GPU_SHADER_OFFSET;r->ShaderBytes=J250_GPU_SHADER_STORAGE_BYTES;
    r->PrivateOffset=J250_GPU_PRIVATE_OFFSET;r->PrivateBytes=J250_GPU_PRIVATE_STORAGE_BYTES;
    r->UploadOffset=J250_GPU_UPLOAD_OFFSET;r->UploadBytes=J250_GPU_UPLOAD_BYTES;
    r->BackingOffset=J250_GPU_BACKING_OFFSET;r->BackingBytes=J250_GPU_BACKING_BYTES;
    r->ScratchOffset=J250_GPU_SCRATCH_OFFSET;r->ScratchBytes=J250_GPU_SCRATCH_BYTES;
    r->SmmuContextOffset=J250_GPU_SMMU_CONTEXT_OFFSET;
    r->GpuSmmuAliasOffset=J250_GPU_SMMU_GPU_ALIAS_OFFSET;r->SecureId=J250_GPU_SECURE_ID;
    r->Stage=1;
    if(!p->reserved(p->context,J250_GPU_ARENA_BASE,J250_GPU_ARENA_BYTES))
        return fail(r,J250_POWER_RESERVATION);
    r->Flags|=J250_GPU_FLAG_RESERVED;
    r->Stage=2;
    /* Same upper stock level as existing WCNSS preparation: never reduce its
       shared S2 APPS vote. RPM acknowledged votes are retained until reboot. */
    if(p->rpm_vote(p->context,0U,0x61706D73U,2U,keys,values,2)||
       p->rpm_vote(p->context,1U,0x61706D73U,2U,keys,values,2))return fail(r,J250_POWER_RPM);
    r->CxLevel=384U;r->Stage=3;
    if(p->rpm_vote(p->context,0U,0x326B6C63U,2U,&rate_key,&rate,1)||
       p->rpm_vote(p->context,1U,0x326B6C63U,2U,&rate_key,&rate,1))return fail(r,J250_POWER_RPM);
    r->RpmBimcGpuKHz=rate;r->Flags|=J250_GPU_FLAG_RPM;
    r->Stage=4;
    /* GPLL0 is the board's fixed800MHz shared PLL. Vote it on without
       reprogramming its rate; change only the GPU root divider. */
    /* A peripheral GPLL0 user clears APPS' sleep-permit bit; otherwise the
       shared PLL can disappear when the CPU enters power collapse. */
    if((rc=bits(p,PLL_SLEEP_VOTE,1U<<23,0))||
       (rc=bits(p,PLL_VOTE,0,1U))||
       (rc=wait_bits(p,GPLL0_MODE,1U<<30,1U<<30)))return fail(r,rc);
    r->Stage=5;
    if((rc=bits(p,GFX_CFG,0x371FU,GFX_ROOT)))return fail(r,rc);
    v=rd(p,GFX_CMD);
    if(v==0xffffffffU)return fail(r,J250_POWER_READBACK);
    wr(p,GFX_CMD,v|3U);
    if((rc=wait_bits(p,GFX_CMD,1U,0))||
       (rc=wait_bits(p,GFX_CMD,1U<<31,0)))return fail(r,rc);
    if((rd(p,GFX_CFG)&0x371FU)!=GFX_ROOT)return fail(r,J250_POWER_READBACK);
    r->CoreClockHz=GFX_HZ;r->Stage=6;
    /* MSM8917 enables the root before GDSC, but the GPU and SMMU
       branches depend on the powered domain (KGSL rail -> clocks). */
    v=rd(p,GDSC);
    /* Refuse a hardware-controlled domain instead of overriding its owner. */
    if(v==0xffffffffU)return fail(r,J250_POWER_READBACK);
    if(v&2U)return fail(r,J250_POWER_BUSY);
    wr(p,GDSC,(v&~0xFFF007U)|0x285000U);
    p->delay_us(p->context,1);
    if((rc=wait_bits(p,GDSC,1U<<31,1U<<31)))return fail(r,rc);
    r->GdscValue=rd(p,GDSC);r->Flags|=J250_GPU_FLAG_POWER;r->Stage=7;
    /* Retain both peripheral and memory state, then enable the core branch. */
    if((rc=bits(p,GFX_BRANCH,0,0x6000U)))return fail(r,rc);
    p->delay_us(p->context,2);
    r->Stage=8;
    if((rc=bits(p,SMMU_VOTE,0,SMMU_BITS)))return fail(r,rc);
    for(i=0;i<sizeof(vote_branches)/sizeof(vote_branches[0]);i++)
        if((rc=branch(p,r,vote_branches[i],1)))return fail(r,rc);
    if((rc=branch(p,r,AHB_BRANCH,0))||(rc=branch(p,r,BIMC_GPU_BRANCH,0))||
       (rc=branch(p,r,BIMC_GFX_BRANCH,0)))return fail(r,rc);
    if((rc=branch(p,r,GFX_BRANCH,0)))return fail(r,rc);
    r->ClockVoteValue=rd(p,SMMU_VOTE);r->Flags|=J250_GPU_FLAG_CLOCKS;
    r->Stage=9;
    /* No command execution in UEFI. Drain outstanding AXI requests before
       TZ changes routing and before Windows clears its reserved arena. */
    wr(p,IRQ_MASK,0);
    if((rc=bits(p,ME_CONTROL,0,0x10000000U))||
       (rc=bits(p,VBIF_HALT,0,7U))||
       (rc=wait_bits(p,VBIF_ACK,7U,7U)))return fail(r,rc);
    r->CpMeControl=rd(p,ME_CONTROL);r->RbbmStatus=rd(p,GPU+0xC0U);
    if(r->RbbmStatus==0xffffffffU)return fail(r,J250_POWER_READBACK);
    r->Stage=10;
    if(p->secure_restore(p->context,&r->ScmTransport,&r->ScmResult)||
       r->ScmTransport||r->ScmResult)return fail(r,J250_POWER_SECURE);
    r->Flags|=J250_GPU_FLAG_SECURE_RESTORED;r->Stage=11;
    r->SmmuIdr0=rd(p,J250_GPU_SMMU_BASE+0x20U);
    r->SmmuIdr1=rd(p,J250_GPU_SMMU_BASE+0x24U);
    if(!r->SmmuIdr0||r->SmmuIdr0==0xffffffffU||r->SmmuIdr1==0xffffffffU)
        return fail(r,J250_POWER_LAYOUT);
    /* Windows validates layout and TZ stream routing again before attach. */
    r->Stage=12;r->LastStatus=0;p->barrier(p->context);return J250_POWER_OK;
}
