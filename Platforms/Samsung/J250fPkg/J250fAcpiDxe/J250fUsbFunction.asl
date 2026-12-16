// SPDX-License-Identifier: BSD-2-Clause-Patent
// Loaded only on the device-cable path. KEYS is the ACPI mailbox consumer.
DefinitionBlock ("", "SSDT", 2, "SAMSNG", "J250UFN", 1)
{
    External (\_SB.KEYS, DeviceObj)
    Scope (\_SB)
    {
        Device (UFN0)
        {
            Name (_HID, "QCOM01C0")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Name (OWND, Zero)
            Method (_STA, 0, Serialized)
            {
                If (OWND) { Return (0x0F) }
                Return (Zero)
            }
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x078DB000, 0x1000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 166 }
            })
        }
    }
    Scope (\_SB.KEYS)
    {
        Method (UCHK, 0, Serialized) { Return (0x31464E55) }
        Method (UGO0, 0, Serialized)
        {
            Store (One, \_SB.UFN0.OWND)
            Notify (\_SB, Zero) // Bus Check: enumerate newly present controller
            Return (0x31464E55)
        }
    }
}
