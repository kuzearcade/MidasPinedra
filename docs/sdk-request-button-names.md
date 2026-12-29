# Request: a port's own button names in MiSTer's mapping screen

To: the Pinedra SDK developers
From: the MidasPinedra port (Project Midas on Pinedra, SDK 0.5.83)
Date: 2026-12-29

## Summary

When a player maps a controller ("Define joystick buttons" in MiSTer's OSD), MiSTer names the
buttons from the core's config string: A, B, X, Y, L, R, Select, Start, L2, R2, L3, R3, then the
sticks. Every program on the Pinedra core gets these names. We'd like a port to be able to give
its own names for the same buttons, so that a player mapping an N64 controller for an N64 game
sees "Z", "C-Up" and so on, rather than having to look up that C-Up goes on "Y".

## Why

Our port has an N64 profile. With a real N64 controller (a raphnet adapter, or a pad modified with
one inside), the player must map:

| N64 button | MiSTer button to press it for |
|---|---|
| A, B, Start, L, R | A, B, Start, L, R |
| Z | R2 |
| C-Up, C-Left, C-Down, C-Right | Y, X, L3, R3 |
| Stick, D-pad | left stick, d-pad |

It works, and a tester confirmed it, but the player has to follow a table. Also, the mapping asks
for the right stick, which an N64 pad doesn't have, and MiSTer can't put buttons on stick
directions. So the C buttons have to go on spare buttons, and the game has to read them there.

## What we're asking for

1. **Names per core name (setname).** For example a line in the port's `launcher.txt`, or a file
   next to it, that the daemon hands to the core before MiSTer reads its config string:

   ```
   buttons=A,B,C-Left,C-Up,L,R,-,Start,Z,-,C-Down,C-Right
   ```

   in the order of the core's own list (A, B, X, Y, L, R, Select, Start, L2, R2, L3, R3). A `-`
   would leave a button out of the mapping, so the player isn't asked for it.
2. **Leaving out a stick.** The same for the right stick (for example `right_stick=0`), so an N64
   or other one-stick layout isn't asked for it.
3. **If names can't change at run time:** a documented way for a port to ship preset map files
   for controllers it has tested (`config/inputs/<setname>_input_<vid>_<pid>_vN.map`), including
   which version suffix the current MiSTer main writes. We do this already for the raphnet adapter.
   It works only if the format and version stay stable.

We understand that MiSTer's main program reads the config string from the core when the core
loads, which may be before a port's program starts. If a per-setname name list must be in place
by then, the daemon (which knows the setname from the shortcut) could be the one to provide it.

## What changes for the game

Nothing in the driver interface: the program still sees "MiSTer gamepad" with the same buttons
and axes. Only the names in the mapping screen, and which steps it asks for, would follow the port.
