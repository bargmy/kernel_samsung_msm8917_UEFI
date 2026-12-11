// SPDX-License-Identifier: BSD-2-Clause-Patent
DefinitionBlock ("", "SSDT", 2, "SAMSNG", "J250BATT", 1)
{
    Scope (\_SB)
    {
        OperationRegion (BTRG, SystemMemory, 0xD8007008, 12)
        Field (BTRG, DWordAcc, NoLock, Preserve)
        {
            BVAL, 32,
            BRAT, 32,
            BSEQ, 32
        }

        Device (BAT0)
        {
            Name (_HID, EisaId ("PNP0C0A"))
            Name (_UID, Zero)
            // Stock 2600 mAh pack, nominal 3.85 V. No learned capacity yet.
            Name (DCAP, 10010)

            Method (_STA, 0, NotSerialized)
            {
                If (BVAL & 0x80000000) { Return (0x1F) }
                Return (0x0F)
            }

            Method (_BIX, 0, Serialized)
            {
                Local0 = Package (20)
                {
                    0, 0, 0, 0, 1, 3850, 500, 200,
                    0xFFFFFFFF, 0xFFFFFFFF,
                    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF,
                    10, 10, "Galaxy J2 Pro Battery", "", "LION", "Samsung"
                }
                Local0[2] = DCAP
                Local0[3] = DCAP
                Return (Local0)
            }

            Method (_BIF, 0, Serialized)
            {
                Local0 = Package (13)
                {
                    0, 0, 0, 1, 3850, 500, 200, 10, 10,
                    "Galaxy J2 Pro Battery", "", "LION", "Samsung"
                }
                Local0[1] = DCAP
                Local0[2] = DCAP
                Return (Local0)
            }

            Method (_BST, 0, Serialized)
            {
                Local2 = BSEQ
                Local0 = BVAL
                Local3 = BRAT
                Local1 = Package (4) { 0, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF }
                If (Local0 & 0x80000000)
                {
                    Local1[0] = (Local0 >> 23) & 3
                    If (!(Local2 & One) && Local2 == BSEQ)
                    {
                        Local1[1] = Local3
                    }
                    Local1[2] = ((Local0 & 0x3FF) * DCAP) / 1000
                    Local1[3] = (Local0 >> 10) & 0x1FFF
                }
                Return (Local1)
            }
        }

        Device (ACAD)
        {
            Name (_HID, "ACPI0003")
            Name (_UID, Zero)

            Method (_PSR, 0, NotSerialized)
            {
                Return ((BVAL >> 29) & One)
            }
        }
    }
}
