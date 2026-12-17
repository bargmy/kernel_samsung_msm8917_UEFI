// SPDX-License-Identifier: BSD-2-Clause-Patent
// Loaded only on the device-cable path. KEYS is the ACPI mailbox consumer.
DefinitionBlock ("", "SSDT", 2, "SAMSNG", "J250UFN", 4)
{
    External (\_SB.KEYS, DeviceObj)
    Scope (\_SB)
    {
        Device (UFN0)
        {
            Name (_HID, "QCOM01C0")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            // UsbFnClx requests IdleCanWakeFromS0 in D3. Describe D3hot
            // wake on the controller IRQ, not wake with power removed.
            Name (_S0W, 0x03)
            Name (OWND, Zero)
            // UsbFnChipIdea evaluates _UBF after link reset, before it
            // programs endpoints. MSM8917 uses PMIC VBUS and a manual
            // D+ pull-up. Restore only the session override, never RUN.
            OperationRegion (ULNK, SystemMemory, 0x078DB000, 0x01AC)
            Field (ULNK, DWordAcc, NoLock, Preserve)
            {
                Offset (0xA0),  , 7, SVEN, 1,
                Offset (0x140), RUNB, 1, RSTB, 1, , 23, SVAL, 1
            }
            Method (_UBF, 0, Serialized)
            {
                If (OWND)
                {
                    If (LAnd (LEqual (RUNB, Zero), LEqual (RSTB, Zero)))
                    {
                        Store (One, SVEN)
                        Store (One, SVAL)
                    }
                }
                Return (Zero)
            }
            Method (_STA, 0, Serialized)
            {
                If (OWND) { Return (0x0F) }
                Return (Zero)
            }
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x078DB000, 0x1000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, ExclusiveAndWake) { 166 }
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
        // Remove the failed devnode before letting CPU1 drive the bus again.
        // Notification is asynchronous; J250Keys also checks driver rundown.
        Method (UOFF, 0, Serialized)
        {
            Store (Zero, \_SB.UFN0.OWND)
            Notify (\_SB, Zero)
            Return (0x31464E55)
        }
    }
}
