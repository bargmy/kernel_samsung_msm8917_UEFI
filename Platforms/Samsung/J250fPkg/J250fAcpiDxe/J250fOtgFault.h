/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Self-contained RGB888 renderer: console input and fonts need not be online. */
#ifndef J250F_OTG_FAULT_H
#define J250F_OTG_FAULT_H

STATIC CONST UINT8 OtgGlyphs[][5] = {
  {62,81,73,69,62},{0,66,127,64,0},{66,97,81,73,70},{33,65,69,75,49},
  {24,20,18,127,16},{39,69,69,69,57},{60,74,73,73,48},{1,113,9,5,3},
  {54,73,73,73,54},{6,73,73,41,30},
  {126,9,9,9,126},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,34,28},
  {127,73,73,73,65},{127,9,9,9,1},{62,65,73,73,122},{127,8,8,8,127},
  {0,65,127,65,0},{32,64,65,63,1},{127,8,20,34,65},{127,64,64,64,64},
  {127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},{127,9,9,9,6},
  {62,65,81,33,94},{127,9,25,41,70},{38,73,73,73,50},{1,1,127,1,1},
  {63,64,64,64,63},{31,32,64,32,31},{63,64,56,64,63},{99,20,8,20,99},
  {7,8,112,8,7},{97,81,73,69,67},{8,8,8,8,8},{0,54,54,0,0}
};

STATIC VOID OtgText(UINT8 *Fb, UINTN Y, UINTN Scale, CONST CHAR8 *Text)
{
  UINTN N = 0;
  while (Text[N] && N < 540 / (6 * Scale)) ++N;
  UINTN Left = (540 - N * 6 * Scale + Scale) / 2;
  for (UINTN I = 0; I < N; I++) {
    UINT8 C = Text[I];
    if (C >= 'a' && C <= 'z') C -= 32;
    UINTN G = C >= '0' && C <= '9' ? C - '0' :
              C >= 'A' && C <= 'Z' ? C - 'A' + 10 :
              C == '-' ? 36 : C == ':' ? 37 : 38;
    if (G >= 38) continue;
    for (UINTN X = 0; X < Scale * 5; X++)
      for (UINTN Row = 0; Row < Scale * 7 && Y + Row < 960; Row++)
        if (OtgGlyphs[G][X / Scale] & (1U << (Row / Scale))) {
          UINT8 *P = Fb + ((Y + Row) * 540 + Left + I * 6 * Scale + X) * 3;
          P[0] = P[1] = P[2] = 0;
        }
  }
}

STATIC CONST CHAR8 *OtgReason(UINT32 Off)
{
  if (Off & 0x2000) return "UNDER VOLTAGE";
  if (Off & 0x5000) return "THERMAL FAULT";
  if (Off & 0x0004) return "PMIC WATCHDOG";
  if (Off & 0x0800) return "CHARGER RESET";
  if (Off & 0x8000) return "STAGE 3 RESET";
  return NULL;
}

/* Recognize only the most recent, contiguous boot's own OTG markers.
   Never interpret a normal post-handoff restart as a USB failure. */
STATIC CONST CHAR8 *OtgPrevious(CONST CHAR8 *Log, UINTN Size, UINT32 Off)
{
  CONST CHAR8 *Stage = NULL;
  for (UINTN I = 0; I < Size; ) {
    UINTN Start = I;
    while (I < Size && Log[I] != '\n') ++I;
    if (I == Size) break;
    UINTN Len = I++ - Start;
#define OTG_LINE(S) (Len >= sizeof(S)-1 && CompareMem(Log+Start, S, sizeof(S)-1) == 0)
    if (OTG_LINE("[OTG] HOST START")) Stage = "MUIC ROUTING";
    if (!Stage) continue;
    if (OTG_LINE("[OTG] before boost")) Stage = "5V BOOST ENABLE";
    if (OTG_LINE("[OTG] boost readback")) Stage = "EHCI RESET";
    if (OTG_LINE("[OTG] EHCI reset complete")) Stage = "USB PHY SETUP";
    if (OTG_LINE("[OTG] PHY=")) Stage = "ACPI USB TABLE";
    if (OTG_LINE("[OTG] EHCI SSDT=")) Stage = "UEFI BEFORE WINDOWS";
    if (OTG_LINE("[WIN81] StartImage ENTER")) Stage = "WINDOWS BOOT MANAGER";
    if (OTG_LINE("[WP81 HANDOFF] ExitBootServices ENTER"))
      return OtgReason(Off) ? "AFTER OS HANDOFF" : NULL;
    if (OTG_LINE("[OTG] REPORT") || OTG_LINE("[WP81 HANDOFF] ResetSystem REQUEST"))
      return NULL;
#undef OTG_LINE
  }
  return Stage;
}

STATIC VOID OtgRender(UINT8 *Fb, BOOLEAN Previous, CONST CHAR8 *Stage,
                      CONST CHAR8 *Error, CONST CHAR8 *Detail, CONST CHAR8 *Power)
{
  SetMem(Fb, 540 * 960 * 3, 255);
  OtgText(Fb, 50, 3, "J250F - UEFI DIAGNOSTICS");
  OtgText(Fb, 124, 9, "USB FAULT");
  OtgText(Fb, 224, 4, Previous ? "PREVIOUS BOOT" : "CURRENT BOOT");
  SetMem(Fb + 540 * 284 * 3, 540 * 4 * 3, 0);
  OtgText(Fb, 335, 3, Previous ? "LAST RECORDED STAGE" : "FAILED STAGE");
  OtgText(Fb, 387, 4, Stage);
  OtgText(Fb, 475, 3, Previous ? "RESET EVIDENCE" : "ERROR");
  OtgText(Fb, 526, 4, Error);
  OtgText(Fb, 619, 3, Detail);
  OtgText(Fb, 667, 3, Power);
  SetMem(Fb + 540 * 756 * 3, 540 * 4 * 3, 0);
  OtgText(Fb, 797, 3, "UNPLUG OTG");
  OtgText(Fb, 860, 4, "PRESS ANY BUTTON");
  OtgText(Fb, 902, 4, "TO REBOOT");
}
#endif
