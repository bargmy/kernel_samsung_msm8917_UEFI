# Samsung J250F Windows display handoff

The Samsung bootloader initializes the 540x960, 60 Hz panel. The inherited MDP pipe reads packed BGR888 pixels at `0xA8001000`. The GOP exposes a separate linear BGRX8888 buffer at `0xA8500000` to Windows and mirrors it to the panel while UEFI boot services are active.

At `ExitBootServices`, the J250F GOP switches the identified video pipe to the Windows framebuffer. It preserves the panel timing and DSI configuration. The MDP reads Windows frames at the panel refresh rate without a software copy. If the inherited pipe does not match or register readback fails, CPU1 mirrors the Windows buffer to the original panel scanout instead.

The direct switch was tested on a running SM-J250F using CPU1MON. RGB0 used `0xA8500000` with a 2160-byte stride and the BGRX unpack format, and the owner confirmed Windows Setup appeared in normal colors. The live test changed RAM and display registers only.
