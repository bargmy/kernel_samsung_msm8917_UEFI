// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// MSM8917 TLMM GPIO, QUP I2C3, and Imagis IST3038H touchscreen (0x50).
DefinitionBlock ("", "SSDT", 2, "SAMSNG", "J250TOCH", 1)
{
    Scope (\_SB)
    {
        Device (GIO0)
        {
            Name (_HID, "QCOM2408")
            Name (_UID, Zero)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x01000000, 0x00300000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Shared) { 240 }
            })
        }

        Device (I2C3)
        {
            Name (_HID, "QCOM240E")
            Name (_UID, 3)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x078B7000, 0x00000600)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 129 }
            })
        }

        Device (TS00)
        {
            Name (_HID, "IST3038")
            Name (_UID, Zero)
            Name (_CRS, ResourceTemplate ()
            {
                I2cSerialBus (0x0050, ControllerInitiated, 400000,
                              AddressingMode7Bit, "\\_SB.I2C3", 0x00,
                              ResourceConsumer, , )
                GpioInt (Edge, ActiveLow, Exclusive, PullUp, 0x0000,
                         "\\_SB.GIO0", 0x00, ResourceConsumer, , ) { 65 }
                GpioIo (Exclusive, PullDefault, 0x0000, 0x0000,
                        IoRestrictionOutputOnly, "\\_SB.GIO0", 0x00,
                        ResourceConsumer, , ) { 91 }
            })
        }
    }
}
