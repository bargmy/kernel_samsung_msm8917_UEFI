/* SPDX-License-Identifier: BSD-2-Clause */
#include "wcnss_image.h"
static uint32_t u16(const uint8_t *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8);}
static uint32_t u32(const uint8_t *p){return u16(p)|(u16(p+2)<<16);}
int wcnss_plan_image(const uint8_t *m,size_t n,struct wcnss_plan *p)
{
    uint32_t ph,count,j,k,entry,min=UINT32_MAX,limit=0,mode=2,loaded=0,base;
    int entry_ok=0;
    if(!p||!m||n<52||n>WCNSS_MAX_METADATA)return -1;
    p->count=0;
    if(u32(m)!=0x464c457fu||m[4]!=1||m[5]!=1||m[6]!=1||u16(m+40)!=52||u16(m+42)!=32)return -1;
    entry=u32(m+24);ph=u32(m+28);count=u16(m+44);
    if(!count||count>WCNSS_MAX_SEGMENTS||ph<52||ph>n||count*32u>n-ph)return -1;
    for(j=0;j<count;j++){
        const uint8_t *h=m+ph+j*32;uint32_t f=u32(h+24),a=u32(h+12),fs=u32(h+16),ms=u32(h+20),al=u32(h+28),r=(f>>27)&1;
        if(u32(h)!=1||((f>>24)&7)==2||(!fs&&!ms))continue;
        if(!ms||fs>ms||ms>UINT32_MAX-a||(al&&(al&(al-1))))return -1;
        if(mode!=2&&mode!=r)return -2;
        mode=r;if(a<min)min=a;if(a+ms>limit)limit=a+ms;
        if(entry>=a&&entry<a+ms)entry_ok=1;
        p->seg[loaded].index=j;p->seg[loaded].address=a;p->seg[loaded].filesz=fs;p->seg[loaded].memsz=ms;loaded++;
    }
    if(!loaded||!entry_ok||limit<=min||(min&4095u))return -1;
    base=mode?WCNSS_FW_BASE:min;
    if(base<WCNSS_FW_BASE||base>=WCNSS_FW_BASE+WCNSS_FW_SIZE||limit-min>WCNSS_FW_BASE+WCNSS_FW_SIZE-base)return -1;
    p->base=base;p->size=(limit-min+4095u)&~4095u;p->entry=base+entry-min;
    if(!p->size||p->size>WCNSS_FW_BASE+WCNSS_FW_SIZE-base)return -1;
    for(j=0;j<loaded;j++){
        struct wcnss_segment *s=&p->seg[j];uint32_t al=u32(m+ph+s->index*32+28),dest=base+s->address-min;
        if(al&&((dest^s->address)&(al-1u)))return -1;
        s->address=dest;
        for(k=0;k<j;k++){
            const struct wcnss_segment *t=&p->seg[k];
            if(dest<t->address+t->memsz&&t->address<dest+s->memsz)return -1;
        }
    }
    p->count=loaded;return 0;
}
int wcnss_parse_package(const uint8_t *p,size_t n,struct wcnss_image *out)
{
    uint32_t m,b,s,e;int r;
    if(!out||!p||n<20||u32(p)!=0x324e574au)return -1;
    out->metadata=0;out->payload=0;out->metadata_size=0;
    m=u32(p+4);b=u32(p+8);s=u32(p+12);e=u32(p+16);
    if(m>WCNSS_MAX_METADATA||m>n-20||s!=n-20-m)return -1;
    r=wcnss_plan_image(p+20,m,&out->plan);if(r)return r;
    if(b!=out->plan.base||s!=out->plan.size||e!=out->plan.entry)return -1;
    /* The packer zero-fills all non-file ranges. Verify those ranges too,
     * including BSS and intersegment holes, before the secure loader sees data. */
    for(uint32_t pos=0;pos<s;){
        uint32_t next=s;int in_file=0;
        for(uint32_t j=0;j<out->plan.count;j++){
            const struct wcnss_segment *seg=&out->plan.seg[j];uint32_t off=seg->address-b;
            if(pos>=off&&pos<off+seg->filesz){next=off+seg->filesz;in_file=1;break;}
            if(seg->filesz&&off>pos&&off<next)next=off;
        }
        if(!in_file)for(uint32_t i=pos;i<next;i++)if(p[20+m+i])return -1;
        pos=next;
    }
    out->metadata=p+20;out->payload=p+20+m;out->metadata_size=m;return 0;
}
int wcnss_boot_run(const uint8_t *p,size_t n,const struct wcnss_boot_ops *o,struct wcnss_boot_report *r)
{
    struct wcnss_image im;int rc;
    if(!r)return -1;
    r->stage=WBOOT_VALIDATED;r->error=0;r->rollback_error=0;
    if(!o||!o->prepare||!o->pas_init||!o->pas_mem||!o->copy||!o->pas_start||!o->ready||!o->abort){r->error=-1;return -1;}
    rc=wcnss_parse_package(p,n,&im);if(rc){r->error=rc;return rc;}
    r->stage=WBOOT_PREPARE;rc=o->prepare(o->ctx,&im.plan);if(rc){r->error=rc;return rc;}
    /* prepare is transactional: on failure it must release any partial votes. */
    r->stage=WBOOT_INIT;rc=o->pas_init(o->ctx,im.metadata,im.metadata_size);if(rc)goto failed;
    r->stage=WBOOT_MEM;rc=o->pas_mem(o->ctx,im.plan.base,im.plan.size);if(rc)goto failed;
    r->stage=WBOOT_COPY;rc=o->copy(o->ctx,im.plan.base,im.payload,im.plan.size);if(rc)goto failed;
    r->stage=WBOOT_AUTH;rc=o->pas_start(o->ctx);if(rc)goto failed;
    r->stage=WBOOT_READY;rc=o->ready(o->ctx);if(rc)goto failed;
    r->stage=WBOOT_DONE;return 0;
failed:
    r->error=rc;r->rollback_error=o->abort(o->ctx,r->stage);return rc;
}
