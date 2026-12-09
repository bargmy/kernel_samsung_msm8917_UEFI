// SPDX-License-Identifier: BSD-2-Clause-Patent
DefinitionBlock ("", "SSDT", 2, "SAMSNG", "J250INPT", 1)
{
    Scope (\_SB)
    {
        Device (RIN0)
        {
            Name (_HID, EisaId ("PNP0C14"))
            Name (_UID, "J250F Remote Input")

            // 6a31c9b2-15d7-4438-a050-b23edef447cf, block "IN",
            // one instance, standard data block.
            Name (_WDG, Buffer ()
            {
                0xB2, 0xC9, 0x31, 0x6A, 0xD7, 0x15, 0x38, 0x44,
                0xA0, 0x50, 0xB2, 0x3E, 0xDE, 0xF4, 0x47, 0xCF,
                0x49, 0x4E, 0x01, 0x00
            })

            // One aligned word in the platform's Upper RAM Reserved range.
            OperationRegion (RMBX, SystemMemory, 0xD8007000, 4)
            Field (RMBX, DWordAcc, NoLock, Preserve)
            {
                EVNT, 32
            }

            Method (WQIN, 1, Serialized)
            {
                Local0 = Buffer (4) {}
                CreateDWordField (Local0, Zero, DATA)
                If (Arg0 == Zero)
                {
                    DATA = EVNT
                }
                Return (Local0)
            }
        }
    }
}
