/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "j250_gpu_power.h"
struct item {uint32_t a,v;};
struct model {
    struct item regs[80],writes[200];unsigned count,nwrites,delays,votes,secure;
    uint32_t stuck,wrong,secure_transport,secure_service;
    int reservation,rpm_failure,hw_control;
};
static unsigned slot(struct model *m,uint32_t a)
{
    unsigned n;for(n=0;n<m->count;n++)if(m->regs[n].a==a)return n;
    assert(m->count<80);m->regs[m->count].a=a;return m->count++;
}
static uint32_t read32(void *c,uint32_t a)
{
    struct model *m=c;uint32_t v=m->regs[slot(m,a)].v;
    if(a==0x01812020U && (!(m->regs[slot(m,0x0185901cU)].v & 0x285000U) || a==m->stuck))return 0x80000000U;
    if(a==m->wrong)return 0xffffffffU;
    if(a==0x01821000U&&a!=m->stuck)v|=1U<<30;
    if(a==0x0185901cU){if(a!=m->stuck)v|=1U<<31;if(m->hw_control)v|=2;}
    if(a==0x01859000U){if(a!=m->stuck)v&=~1U;else v|=1;}
    if(a==0x01c0c204U&&a!=m->stuck)v|=7;
    if(a==0x01f00020U)v=0x40000002U;
    if(a==0x01f00024U)v=1;
    return v;
}
static void write32(void *c,uint32_t a,uint32_t v)
{
    struct model *m=c;assert(m->nwrites<200);
    m->writes[m->nwrites++]=(struct item){a,v};m->regs[slot(m,a)].v=v;
}
static void barrier(void *c){(void)c;}
static void delay(void *c,uint32_t us){struct model *m=c;m->delays+=us;assert(m->delays<100000);}
static int reserved(void *c,uint32_t a,uint32_t bytes)
{struct model *m=c;assert(a==0xd8800000U&&bytes==0x800000U);return m->reservation;}
static int vote(void *c,uint32_t set,uint32_t type,uint32_t id,const uint32_t *k,const uint32_t *v,size_t n)
{
    struct model *m=c;m->votes++;assert(id==2&&set==((m->votes-1U)&1U));
    if(m->votes<=2){assert(type==0x61706d73U&&n==2&&k[0]==0x6e657773U&&k[1]==0x6c766c76U&&v[0]==1&&v[1]==384);}
    else {assert(m->votes<=4&&type==0x326b6c63U&&n==1&&k[0]==0x7a484bU&&v[0]==400000);}
    return m->votes==(unsigned)m->rpm_failure;
}
static int restore(void *c,uint32_t *t,uint32_t *s)
{
    struct model *m=c;m->secure++;
    assert((read32(c,0x01c007d8U)&0x10000000U)!=0);
    assert((read32(c,0x01c0c200U)&7)==7&&(read32(c,0x01c0c204U)&7)==7);
    *t=m->secure_transport;*s=m->secure_service;return (*t||*s)?-1:0;
}
static struct j250_power_ops ops(struct model *m)
{
    struct j250_power_ops p={m,read32,write32,barrier,delay,reserved,vote,restore};return p;
}
static void init(struct model *m){memset(m,0,sizeof(*m));m->reservation=1;}
int main(void)
{
    struct model m;struct j250_power_ops p;J250_GPU_HANDOFF r={0};unsigned tests=0,i;
    assert(sizeof(r)==256);init(&m);p=ops(&m);
    /* Preserve other owners' vote bits, branch config and unrelated GDSC bits. */
    m.regs[slot(&m,0x01845000U)].v=0x80;
    m.regs[slot(&m,0x01845008U)].v=0x01800000U;
    m.regs[slot(&m,0x0184500cU)].v=0x40000;
    m.regs[slot(&m,0x01859004U)].v=0x80000000U;
    assert(j250_gpu_prepare_platform(&p,&r)==0);tests++;
    assert(r.Flags==0x1f&&r.Stage==12);
#if defined(J250F_GPU_400) && J250F_GPU_400
    assert(r.CoreClockHz==400000000U&&read32(&m,0x01859004U)==0x80000103U);
#else
    assert(r.CoreClockHz==200000000U&&read32(&m,0x01859004U)==0x80000107U);
#endif
    assert(!r.Reserved[0]&&!r.Reserved[1]);
    assert(m.votes==4&&m.secure==1);
    assert((read32(&m,0x01845000U)&0x81)==0x81);
    assert(read32(&m,0x01845008U)==0x01000000U);
    assert((read32(&m,0x0184500cU)&0x4300e)==0x4300e);
    for(i=0;i<m.nwrites;i++){
        uint32_t a=m.writes[i].a;
        assert((a>=0x01800000U&&a<0x01900000U)||(a>=0x01c00000U&&a<0x01c10000U));
        assert(!(a>=0x01f00000U&&a<0x02000000U)); /* TZ owns stream routing. */
    }
    for(i=0;i<2;i++){
        init(&m);p=ops(&m);memset(&r,0,sizeof r);
        if(i==0)m.reservation=0;else m.rpm_failure=1;
        assert(j250_gpu_prepare_platform(&p,&r)==(i?J250_POWER_RPM:J250_POWER_RESERVATION));
        assert(!m.nwrites&&!m.secure);tests++;
    }
    init(&m);p=ops(&m);memset(&r,0,sizeof r);m.rpm_failure=2;
    assert(j250_gpu_prepare_platform(&p,&r)==J250_POWER_RPM&&!m.nwrites);tests++;
    for(i=3;i<=4;i++){
        init(&m);p=ops(&m);memset(&r,0,sizeof r);m.rpm_failure=(int)i;
        assert(j250_gpu_prepare_platform(&p,&r)==J250_POWER_RPM&&!m.nwrites);tests++;
    }
    {const uint32_t stalled[]={0x01821000U,0x01859000U,0x0185901cU,0x01c0c204U};
     for(i=0;i<4;i++){
        init(&m);p=ops(&m);memset(&r,0,sizeof r);m.stuck=stalled[i];
        assert(j250_gpu_prepare_platform(&p,&r)==J250_POWER_TIMEOUT);
        assert(m.delays>=5000&&!m.secure&&!(r.Flags&J250_GPU_FLAG_EBS));tests++;
     }}
    init(&m);p=ops(&m);memset(&r,0,sizeof r);m.stuck=0x01812020U;
    assert(j250_gpu_prepare_platform(&p,&r)==J250_POWER_TIMEOUT && !m.secure);
    assert(r.Reserved[0]==m.stuck && r.Reserved[1]==0x80000000U);tests++;
    init(&m);p=ops(&m);memset(&r,0,sizeof r);m.hw_control=1;
    assert(j250_gpu_prepare_platform(&p,&r)==J250_POWER_BUSY&&!m.secure);tests++;
    for(i=0;i<2;i++){
        init(&m);p=ops(&m);memset(&r,0,sizeof r);
        if(i)m.secure_service=7;else m.secure_transport=(uint32_t)-2;
        assert(j250_gpu_prepare_platform(&p,&r)==J250_POWER_SECURE);
        assert(!(r.Flags&J250_GPU_FLAG_SECURE_RESTORED));tests++;
    }
    init(&m);p=ops(&m);memset(&r,0,sizeof r);m.wrong=0x01c007d8U;
    assert(j250_gpu_prepare_platform(&p,&r)==J250_POWER_READBACK&&!m.secure);tests++;
    init(&m);p=ops(&m);memset(&r,0,sizeof r);m.wrong=0x01859000U;
    assert(j250_gpu_prepare_platform(&p,&r)==J250_POWER_READBACK&&!m.secure);tests++;
    for(i=0;i<m.nwrites;i++)assert(m.writes[i].a!=0x01859000U);
    init(&m);p=ops(&m);memset(&r,0,sizeof r);r.Signature=J250_GPU_HANDOFF_SIGNATURE;r.Flags=J250_GPU_FLAG_EBS;
    assert(j250_gpu_prepare_platform(&p,&r)==J250_POWER_BUSY&&!m.nwrites&&!m.votes);tests++;
    p.read32=0;assert(j250_gpu_prepare_platform(&p,&r)==J250_POWER_ARGUMENT);tests++;
    printf("PASS: %u GPU platform preparation groups (modeled MMIO/RPM/SCM; no hardware)\n",tests);
    return 0;
}
