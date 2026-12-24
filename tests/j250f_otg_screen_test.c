#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define STATIC static
#define CONST const
#define VOID void
#define BOOLEAN int
#define UINTN size_t
#define CHAR8 char
#define UINT8 uint8_t
#define UINT32 uint32_t
#define SetMem(p,n,v) memset(p,v,n)
#define CompareMem memcmp
#include "J250fOtgFault.h"

int main(void)
{
    const char log[] = "[OTG] HOST START\r\n[OTG] before boost route=1\r\n"
                       "[WP81 HANDOFF] ExitBootServices ENTER image=1\r\n";
    assert(!OtgPrevious(log, strlen(log), 2));
    assert(!strcmp(OtgPrevious(log, strlen(log), 0x2000), "AFTER OS HANDOFF"));
    assert(!strcmp(OtgPrevious(log, strlen(log)-1, 0), "5V BOOST ENABLE"));
    assert(!strcmp(OtgReason(0x2000), "UNDER VOLTAGE"));
    const char shown[] = "[OTG] HOST START\n[OTG] REPORT failed\n";
    assert(!OtgPrevious(shown, strlen(shown), 0));
    const char normal[] = "[OTG] MUIC read=1 DEVT1=00\n";
    assert(!OtgPrevious(normal, strlen(normal), 0x2000));
    static unsigned char panel[540 * 960 * 3 + 2];
    OtgRender(panel+1, 0, "EHCI RESET", "TIMEOUT 100 MS",
              "USBCMD 00000002", "ON 41 WARM 0000 OFF 0002");
    assert(!panel[0] && !panel[sizeof(panel)-1]);
    FILE *f = fopen("Build/otg-example.rgb", "wb");
    assert(f && fwrite(panel+1,1,sizeof(panel)-2,f) == sizeof(panel)-2);
    fclose(f);
    puts("PASS: OTG stage, missing marker, acknowledged fault, normal reboot, PMIC, framebuffer guards");
}
