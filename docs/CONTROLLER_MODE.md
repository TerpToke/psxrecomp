# Controller mode

Ordinary local play connects a DualShock in digital mode. The game can enable
analog mode through its controller commands. Press **F3** to toggle the Analog
button during play; supported gamepads can use their **Misc1** button. A game
that locks the mode prevents a manual toggle and displays a message.

A title that reads the sticks but never enables analog mode itself can set
`start_analog = true` under `[controller]` in its `game.toml`. Its DualShock then
powers on in analog mode, as if the Analog button had been pressed. F3, Misc1 and
the game's own mode commands still switch it. The default is `false`.

The left stick supplies D-pad directions while the controller is digital.
In analog mode, the sticks supply axes and the physical D-pad remains separate.
Startup Analog/D-Pad preferences no longer force the live mode in ordinary
local play. The launcher's **Type** list presents this controller as
**Auto (DualShock)**; with a steering wheel as the Input it is a JogCon.
**DualShock (Analog)** (`pN_mode = "analog_hold"`) holds one seat's DualShock
in analog mode the way an analog-locked title does: no Analog-button toggle.
Saved `"analog"` and `"digital"` still mean Auto. A
title that locks the mode shows the locked device instead: **DualShock
(Analog)** or **Digital Pad**.

Explicit title controller locks and special peripherals retain their declared
presentation. Self-check input and network sessions retain their synchronized
input contracts; the local Analog shortcut is disabled while those paths own
input.
