// SPDX-License-Identifier: BSD-2-Clause-Patent
DefinitionBlock ("", "SSDT", 2, "SAMSNG", "J250AUD", 1)
{
    Scope (\_SB)
    {
        Device (ADSP)
        {
            Name (_HID, "SAM2502")
            Name (_UID, Zero)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x86300000, 0x00100000)
                Memory32Fixed (ReadWrite, 0x0B011008, 4)
            })
        }
    }
}
