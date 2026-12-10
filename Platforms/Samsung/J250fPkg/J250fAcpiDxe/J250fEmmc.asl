// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// MSM8917 SDCC1 eMMC controller for Windows RT 8.1 sdbus.sys.
DefinitionBlock ("", "SSDT", 2, "SAMSNG", "J250EMMC", 1)
{
    Scope (\_SB)
    {
        Device (SDC1)
        {
#ifdef J250F_EMMC_QCOM
            Name (_HID, "QCOM2466")
            Name (_CID, "ACPIQCOM2466")
#else
            Name (_HID, EisaId ("PNP0D40"))
#endif
            Name (_STA, 0x0F)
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
