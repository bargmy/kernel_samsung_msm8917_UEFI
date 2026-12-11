// SPDX-License-Identifier: BSD-2-Clause-Patent
DefinitionBlock ("", "SSDT", 2, "SAMSNG", "J250KEYS", 1)
{
    Scope (\_SB)
    {
        Device (KEYS)
        {
            Name (_HID, "SAM2501")
            Name (_UID, Zero)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadOnly, 0xD8007004, 4)
            })
        }
    }
}
