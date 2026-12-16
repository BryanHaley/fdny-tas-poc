# FDNYTAS script format (`.fdnytas`)

FDNYTAS is the hltas format from Bunnymod XT, adapted to FDNY Firefighter. It copies hltas as closely as possible: the file layout, comments, properties, framebulk fields, letters and special frames all follow hltas. Every place where FDNY behaves differently is listed in [Deviations from hltas](#deviations-from-hltas).

The hltas sources this follows are `hltas reference.pdf` and the reference parser in `BunnymodXT/hlstrafe/hltas`.

> **Status:** draft. Items marked **TBD** depend on reverse-engineering results (see ROADMAP.md).

## Script layout

```
<properties>
frames
<frames>
```

- **Comments:** `//` starts a comment that runs to the end of the line.
- **Whitespace:** leading and trailing whitespace and blank lines are ignored. Whitespace is not allowed inside a framebulk line.
- **Loading a script:** press the load hotkey, or put `script=<path>` in `fdnytas.ini` (an `autoload` option). Paths are relative to the game folder.
- **When playback starts:** on the first game frame after the start state from `load_command` has been reached.
- **Parsing:** scripts are parsed by the hltas crate itself (taken from BXT). Any file the tool accepts is valid hltas, and hltas tools can read it.

## Properties section

One `name value` pair per line.

| Property | Required | Meaning |
|---|---|---|
| `version 1` | yes, first line | Format revision. |
| `seed <game> <engine>` | no | **game:** seed for FDNY's own Mersenne-Twister-style RNG. **engine:** seed for Genesis.dll's CRT `rand()`. Mirrors hltas `seed <shared> <nonshared>`. If omitted, both are 0. |
| `load_command <mode> [args]` | yes | Where playback starts, using the hltas property of the same name (BXT runs it to load the start map). The tool runs it before frame 0. `load_command newgame <difficulty>` starts a new game from the main menu (`easy` / `normal` / `hard`). `load_command load <savename>` loads a save from `Saves\`. `load_command menu` boots to the main menu, and the script drives the menu itself. **TBD:** confirm which modes the game supports. |
| `frametime0ms <t>` | no | Kept for compatibility. Accepted and ignored, because FDNY has no 0 ms frame trick. |
| `demo <name>` | no | Different meaning: FDNY has no demos, so this writes a per-frame state-hash log to `tas\<name>.log` for desync checking. |
| `save <name>` | no | Saves the game to this name after the script finishes, if the game supports saving at that point. **TBD.** |
| `hlstrafe_version <n>` | no | Accepted and ignored. |

The hltas parser silently drops any other property. Put extra information (author, rerecords, binary hashes) in `//` comments at the top of the frames section.

## Frames section

### Framebulks

The fields are the same 8 as hltas:

```
autofuncs|movement|actions|frametime|yaw|pitch|count|commands
----------|flrbud|jdu12r|0.016666667|90|-10|60|tool axe
```

Trailing fields can be left out, together with their separators, exactly as in hltas.

**Field 1: autofuncs (`sXXljdbcgw`).** The field is kept so lines stay aligned, and it must be all dashes (`----------`). The hltas autofuncs (strafing, lgagst, jumpbug and so on) depend on the Half-Life movement code, which FDNY doesn't have. The field is reserved for FDNY-specific automation later.

**Field 2: movement (`flrbud`).**

| Letter | hltas | FDNY control |
|---|---|---|
| `f` | forward | `MOVE_FORWARD` |
| `l` | left | `MOVE_LEFT` |
| `r` | right | `MOVE_RIGHT` |
| `b` | back | `MOVE_BACKWARD` |
| `u` | up | none (must be `-`). **TBD:** does FDNY have climb or ladder movement? |
| `d` | down | none (must be `-`) |

**Field 3: actions (`jdu12r`).**

| Letter | hltas | FDNY control |
|---|---|---|
| `j` | jump | `JUMP` |
| `d` | duck | `CROUCH` |
| `u` | use | `USE` |
| `1` | attack1 | `ACTION` (use the current tool: swing the axe, spray the hose or extinguisher) |
| `2` | attack2 | none (must be `-`). **TBD:** does FDNY have a secondary action? |
| `r` | reload | none (must be `-`) |

These letters are game controls, not physical keys. The tool feeds the input through the key the game has bound to each control, so scripts keep working if the user changes their bindings. Mouse buttons work the same way.

**Field 4: frametime.** Seconds per frame, for example `0.016666667` for 60 FPS. The virtual clock adds exactly this much each frame. Millisecond timers (`timeGetTime`, `GetTickCount`) are driven by an accumulator that rounds the total time, not each frame, so 60 FPS produces a 16/17/17 ms pattern without drifting.

**Fields 5 and 6: yaw and pitch.** These are absolute view angles in degrees, in FDNY's own convention (**TBD:** 0° direction and sign, found with Ghidra). The tool writes them straight into the player's view angles before the game logic runs that frame. `-` leaves the angle unchanged. During playback, real mouse look is suppressed. Because there's no strafing, the yaw field never holds point coordinates.

**Field 7: frame count.** The number of frames the bulk lasts. Must be at least 1.

**Field 8: commands.** FDNY has no console, so this field holds tool commands separated by `;`. As in hltas, they run on every frame of the bulk.

| Command | Effect |
|---|---|
| `tool axe\|ext\|hose\|goggles` | Presses `SELECT_AXE` / `SELECT_EXT` / `SELECT_HOSE` / `SELECT_GOGGLES` for this frame. This is the equivalent of the HL weapon `slotN` commands. |
| `key <DIK_NAME>` | Holds a raw DirectInput key for this frame, for menus and anything that isn't bound to a control. Example: `key DIK_ESCAPE`. |
| `mouse <dx> <dy>` | Raw mouse movement this frame (menu cursor). This is ignored for view angles when yaw or pitch is set. |
| `click <l\|r\|m>` | Holds a mouse button this frame. |
| `wheel <n>` | Mouse wheel delta. |
| `pause` | Pauses playback here (frame-advance mode). Same as the `bxt_tas_` pause markers. |

### Special frames

These are property lines inside the frames section, as in hltas.

| Line | Meaning |
|---|---|
| `seed <game>` | Reseeds the game RNG at the next level load, like hltas `seed`. |
| `reset <engine>` | Reseeds the engine RNG immediately. The name is taken from hltas; FDNY doesn't restart the game here. |
| `save <name>` | Saves and immediately reloads, like hltas `save`. **TBD:** whether the game allows saving here. |
| `change yaw to <a> over <t> s` / `change pitch to <a> over <t> s` | Smooth angle change, same as hltas. |

The hltas properties `buttons`, `lgagstminspeed`, `strafing`, `target_yaw` and `frametime0ms` are accepted for compatibility and have no effect.

## Recording

While recording, the tool writes one framebulk per frame and merges a frame into the previous bulk if every field matches:

- the controls that are held (letters)
- the frametime (fixed while recording)
- the yaw and pitch (actual angles after the game applies the mouse, printed with enough precision to round-trip: 9 significant digits)
- the field-8 commands: tool selection, and raw keys or clicks that aren't bound to a control

Because yaw and pitch are stored as absolute angles, mouse look during play produces a new bulk on almost every frame. That's expected, and it can be edited down later. The recorder writes `version 1`, `seed` and `load_command`. It also adds comment lines with the SHA-1 of the exe and Genesis.dll and the rerecord count.

## Example

```
version 1
seed 12345 0
load_command newgame normal
demo run1
frames
// exe sha1 <...>  genesis sha1 <...>  rerecords 0
// skip intro
----------|------|------|0.016666667|-|-|30|key DIK_ESCAPE
----------|f-----|------|0.016666667|90|0|120|tool axe
----------|f-----|j-----|0.016666667|90|0|1
----------|f-r---|---1--|0.016666667|75.5|-5|40
```

## Deviations from hltas

1. Autofuncs (field 1) are reserved and must be all dashes.
2. `u` and `d` (movement), and `2` and `r` (actions), have no FDNY control and must be `-` until reverse engineering finds a use.
3. Field 8 holds tool commands, not console commands.
4. `load_command` is required and holds a tool start mode (newgame, load, menu), not console commands.
5. `demo` writes a state-hash log, because FDNY has no demos.
6. `seed` means the game RNG and engine RNG, not the shared and non-shared RNG.
7. The file extension is `.fdnytas`. The syntax is otherwise valid hltas, so hltas tools can read it.
