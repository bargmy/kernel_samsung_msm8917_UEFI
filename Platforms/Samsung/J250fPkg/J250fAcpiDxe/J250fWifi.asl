// SPDX-License-Identifier: BSD-2-Clause-Patent
// Experimental board-specific Native Wi-Fi device. HNBW is a development
// identifier, not a claim of a registered vendor ID or Qualcomm certification.
DefinitionBlock ("", "SSDT", 2, "HIENOB", "J250WIFI", 0x00000233)
{
    Scope (\_SB)
    {
        Device (WIFI)
        {
            Name (_HID, "HNBW0001")
            Name (_UID, Zero)
            Name (_DDN, "J250F WCN3610 Native Wi-Fi")
            Name (_CCA, Zero)
            Name (_CRS, ResourceTemplate ()
            {
                // Private WLAN/DXE aperture and reserved handoff/report page.
                Memory32Fixed (ReadWrite, 0x0A000000, 0x00280000)
                Memory32Fixed (ReadWrite, 0xD9000000, 0x00001000)
            })

            // Shared firmware transport is already reserved UC by the board
            // memory map and advertised by ADSP. Do not claim it a second time
            // in _CRS. The driver validates every WRSC byte and uses only its
            // two SMD channels plus the write-one WCNSS notification mask.
            Method (WRSC, 0, NotSerialized)
            {
                Return (Buffer (40)
                {
                    0x57,0x52,0x53,0x43, // magic WRSC
                    0x01,0x00,0x00,0x00, // version
                    0x28,0x00,0x00,0x00, // byte count
                    0x00,0x00,0x30,0x86, // SMEM base
                    0x00,0x00,0x10,0x00, // SMEM length
                    0x08,0x10,0x01,0x0B, // shared doorbell
                    0x04,0x00,0x00,0x00, // doorbell length
                    0x00,0x00,0x02,0x00, // WCNSS write-one mask
                    0x06,0x00,0x00,0x00, // APPS/WCNSS edge
                    0x07,0x00,0x00,0x00  // handoff revision
                })
            }
            OperationRegion (WREP, SystemMemory, 0xD9000000, 0x20)
            Field (WREP, DWordAcc, NoLock, Preserve)
            {
                WMAG, 32,
                WREV, 32,
                WCNT, 32,
                WSTG, 32,
                WVAL, 32,
                WSMC, 32,
                WSEC, 32,
                WCTL, 32
            }
            Method (_STA, 0, NotSerialized)
            {
                // Remains present after the driver consumes the handoff.
                // No reads/writes to radio hardware are performed by AML.
                If ((WMAG == 0x33574E4A) && (WREV == 7) &&
                    (WCNT > 0) && (WCNT <= 60) && (WSTG == 56) &&
                    (WVAL == 0x4556494C) && (WSMC == 0) && (WSEC == 0))
                {
                    Return (0x0F)
                }
                Return (Zero)
            }
        }
    }
}
