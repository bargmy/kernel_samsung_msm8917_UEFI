/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Original bounded SCM32 transaction. ABI facts: supplied scm.h/scm.c;
 * function IDs and status values are documented in PLATFORM-SOURCES.md.
 */
#include "j250_gpu_scm.h"
#define SCM_QUERY 0x02000601U
#define SCM_PROBE 0x82000601U /* atomic availability self-query selects SCM32 */
#define SCM_RESTORE 0x02000C02U
#define SCM_INTERRUPTED 1U
#define SCM_BUSY 0xFFFFFFF4U /* signed -12 */
static int transaction(const struct j250_gpu_scm_ops *p,uint32_t fn,
                        uint32_t info,uint32_t a,uint32_t b,
                        uint32_t *transport,uint32_t *service)
{
    unsigned int busy,interrupted;uint32_t r[8];
    for(busy=0;busy<68;busy++){
        /* Busy is a new transaction; interrupted resumes returned state. */
        r[0]=fn;r[1]=info;r[2]=a;r[3]=b;
        r[4]=r[5]=r[6]=r[7]=0;
        for(interrupted=0;interrupted<64;interrupted++){
            p->invoke(p->context,r);
            if(r[0]!=SCM_INTERRUPTED)break;
        }
        *transport=r[0];*service=r[1];
        if(r[0]!=SCM_BUSY)return r[0]==0?0:-1;
        if(busy!=67)p->delay_us(p->context,30000U);
    }
    return -1;
}
int j250_gpu_secure_restore(const struct j250_gpu_scm_ops *p,
                            uint32_t *transport,uint32_t *service)
{
    if(!p||!p->invoke||!p->delay_us||!transport||!service)return -1;
    *transport=*service=0xFFFFFFFFU;
    if(transaction(p,SCM_PROBE,1,SCM_PROBE,0,transport,service)||*service!=1)
        return -1;
    if(transaction(p,SCM_QUERY,1,SCM_RESTORE,0,transport,service)||*service!=1)
        return -1;
    if(transaction(p,SCM_RESTORE,2,J250_GPU_SECURE_ID,0,transport,service))
        return -1;
    return *service==0?0:-1;
}
