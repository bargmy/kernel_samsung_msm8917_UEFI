// J250F inherited framebuffer adapter with optional GPU presentation.
// SPDX-License-Identifier: BSD-2-Clause-Patent
// HNBD is a development identifier. No Qualcomm or Microsoft ID is spoofed.
DefinitionBlock ("", "SSDT", 2, "SAMSNG", "J25DISP", 6)
{
    Scope (\_SB)
    {
        Device (JDIS)
        {
            Name (_HID, "HNBD0001")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0xD800C000, 0x00001000)
                Memory32Fixed (ReadWrite, 0xA8000000, 0x00300000)
                Memory32Fixed (ReadWrite, 0xA8500000, 0x00200000)
                Memory32Fixed (ReadWrite, 0x01C00000, 0x00010000)
                // MDSS SPI 72 + 32. Adreno uses polled fences and keeps its IRQ masked.
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 104 }
                Memory32Fixed (ReadWrite, 0x01F00000, 0x00010000)
                Memory32Fixed (ReadWrite, 0xD8800000, 0x00800000)
                // MDP interrupt enable, status and clear.
                Memory32Fixed (ReadWrite, 0x01A01010, 0x0000000C)
                // MDSS INTF1 timing and scan counters only. No pipe or CTL writes.
                Memory32Fixed (ReadOnly, 0x01A6B800, 0x000000B4)
                // DSI0 host command FIFO for the EA8061S; exclude PHY/PLL.
                Memory32Fixed (ReadWrite, 0x01A94000, 0x00000200)
            })
            OperationRegion (DHRG, SystemMemory, 0xD800C000, 0x80)
            Field (DHRG, DWordAcc, NoLock, Preserve)
            {
                DSIG, 32,
                DVER, 32,
                DSIZ, 32,
                DFLG, 32
            }
            Method (_STA, 0, NotSerialized)
            {
                // CPU1 presence is checked by the miniport handshake. ACPI
                // may enumerate before its first loop after EBS publication.
                If (LAnd (LEqual (DSIG, 0x3144484A),
                    LAnd (LEqual (DVER, One),
                    LAnd (LEqual (DSIZ, 0x80),
                          LEqual (And (DFLG, 0x13), 0x13)))))
                {
                    Return (0x0F)
                }
                Return (Zero)
            }
        }
    }
}
