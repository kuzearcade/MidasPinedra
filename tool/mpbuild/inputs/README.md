# Preset controller maps

MiSTer's own button maps (`/media/fat/config/inputs/<setname>_input_<vid>_<pid>_vN.map`) for
controllers we've tested with MidasPinedra, so a player doesn't have to map them in MiSTer's
menu. The package carries them in `midaspinedra/inputs/`. The setup script and `run.sh` copy a
map only when the player has none for that controller, so a player's own mapping always stays.

| File | Controller | Mapping (MiSTer's button → N64) |
|---|---|---|
| `MidasPinedra_input_1740_057f_v*.map` | raphnet GC/N64 to USB v2 (also inside modified N64 pads) | A → A, B → B, Start → Start, L → L, R → R, R2 → Z, Y → C-up, X → C-left, L3 → C-down, R3 → C-right, left stick → stick, d-pad → d-pad |

They're kept here as hex text (`.map.hex`), because the repository guard refuses binary files;
the packager writes each one out as the `.map` file MiSTer reads. These are maps a player made on a
real board, not generated files. Each one is for the
`run.ini` profile it was made with (`PAD_PROFILE=n64` for the raphnet one).
