// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// MSM8917 SDCC1 eMMC controller (PNP0D40) for Windows RT 8.1 sdbus.sys.
DefinitionBlock ("", "SSDT", 2, "SAMSNG", "J250EMMC", 1)
{
    Scope (\_SB)
    {
        Device (SDC1)
        {
            Name (_HID, "SAM2502")
            Name (_CID, EisaId ("PNP0D40"))
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x07824900, 0x200)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 155 }
            })

            Device (EMMC)
            {
                Name (_ADR, 0x00000008)
                Method (_RMV, 0, NotSerialized)
                {
                    Return (Zero)
                }
            }
        }
    }
}
