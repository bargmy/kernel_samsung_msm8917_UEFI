// SPDX-License-Identifier: BSD-2-Clause-Patent
// Test only: never install this SSDT on hardware.
DefinitionBlock ("", "SSDT", 2, "TEST", "J25DSTST", 1)
{
    External (\_SB.JDIS.DSIG, FieldUnitObj)
    External (\_SB.JDIS.DVER, FieldUnitObj)
    External (\_SB.JDIS.DSIZ, FieldUnitObj)
    External (\_SB.JDIS.DFLG, FieldUnitObj)
    Method (TSTD, 4, Serialized)
    {
        Store (Arg0, \_SB.JDIS.DSIG)
        Store (Arg1, \_SB.JDIS.DVER)
        Store (Arg2, \_SB.JDIS.DSIZ)
        Store (Arg3, \_SB.JDIS.DFLG)
        Return (Zero)
    }
}
