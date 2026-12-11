// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Install only after the firmware has released CPU1MON USB ownership,
// verified the OTG cable, and configured the PHY and port power for host mode.
DefinitionBlock ("", "SSDT", 2, "SAMSNG", "J250USB", 1)
{
    Scope (\_SB)
    {
        Device (EHC0)
        {
            // Match the Windows SoC EHCI driver. SAM2501 is reserved for physical keys.
            Name (_HID, EisaId ("PNP0D20"))
            Name (_UID, Zero)
            Name (_HRV, One)
            Name (_CCA, Zero)
            Name (_CRS, ResourceTemplate ()
            {
                // EHCI capability window at ChipIdea core base + 0x100.
                Memory32Fixed (ReadWrite, 0x078DB100, 0x300)
                // Stock DT core SPI 0x86, plus the 32 GIC private interrupts.
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 166 }
            })

            OperationRegion (UREG, SystemMemory, 0x078DB090, 0x11C)
            Field (UREG, DWordAcc, NoLock, Preserve)
            {
                ABST, 32,
                Offset (0x08),
                AHMD, 32,
                Offset (0xF4),
                PRTS, 32,
                Offset (0x118),
                MODE, 32
            }

            // Windows calls function 1 after the EHCI driver resets the core.
            Method (_DSM, 4, Serialized)
            {
                If ((Arg0 == ToUUID ("ce2ee385-00e6-48cb-9f05-2edb927c4899")) &&
                    (Arg1 == Zero))
                {
                    If (Arg2 == Zero)
                    {
                        Return (Buffer () { 0x03 })
                    }

                    If (Arg2 == One)
                    {
                        // Match the MSM EHCI driver's post-reset settings.
                        ABST = Zero
                        AHMD = 8
                        PRTS = ((PRTS & 0x3FFFFFFF) | 0x80000000)
                        MODE = 0x13
                        Return (Zero)
                    }
                }

                Return (Buffer () { Zero })
            }
        }
    }
}
