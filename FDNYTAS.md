# FDNYTAS script format (`.fdnytas`)

FDNYTAS is the hltas format from Bunnymod XT, adapted to FDNY Firefighter. It copies hltas as closely as possible: the file layout, comments, properties, framebulk fields, letters and special frames all follow hltas. Every place where FDNY behaves differently is listed in [Deviations from hltas](#deviations-from-hltas).

Scripts are read and written by the hltas crate itself (`external/hltas`, taken from BXT), unchanged. Any file the tool accepts is valid hltas, and hltas tools can read it.

## Script layout

```
<properties>
frames
<frames>
```

- **Comments:** `//` starts a comment line.
- **Paths:** scripts live in the game folder, usually `D:\Games\FDNY\tas\`. Paths in `fdnytas.ini` are relative to the game folder.
- **When playback starts:** every session (playback or recording) starts from a fresh boot. Pressing Play (F9) restarts the game with the script queued; the first framebulk runs on the first engine frame, at the warning screen.

## Properties section

One `name value` pair per line.

| Property | Required | Meaning |
|---|---|---|
| `version 1` | yes, first line | Format revision. |
| `seed <game> <engine>` | no | **game:** seed for FDNY's Mersenne Twister (`MT_Seed 0x404b50`). **engine:** seed for Genesis.dll's CRT `rand()` (`holdrand`). Mirrors hltas `seed <shared> <nonshared>`. Default 0 0. |
| `load_command <mode>` | no | Start state, using the hltas property of the same name. See below. Default `menu`. |
| `demo <name>` | no | FDNY has no demos, so this names the per-frame state-hash log: `tas\<name>.log`. Without it the log is `tas\state.log`. |
| `frametime0ms`, `save`, `hlstrafe_version` | no | Accepted and ignored. |

The hltas parser silently drops other properties. Put extra information in `//` comments; the recorder writes the exe and Genesis.dll SHA-1s and the rerecord count that way.

### `load_command` modes

| Mode | Start state |
|---|---|
| `menu` | Boot with fresh profiles. The script's first frame is the warning screen; the script drives the menus itself with `mouse`/`click`. |
| `newgame <easy\|normal\|hard> [profile]` | Boot with fresh profiles, then the tool clicks through the warning screen, main menu ("game"), the career screen (sets the difficulty of firefighter `profile`, 1–6, default 1, and picks it) and the briefing ("GO!"). It then waits until the player exists, and the script's first framebulk runs on the first frame in the level. This menu sequence takes a fixed number of frames, so it is deterministic too. |
| `load <name>` | Boot with the profiles copied from `<name>\` beside the script, or else `tas\profiles\<name>\*.rb` (copy them from `Saves\` to keep a career state). Then as `menu`. |
| `map <name> [easy\|normal\|hard]` | As `newgame` into Training, then the game's `loadmap <name>`; the first framebulk runs on the first frame in `<name>`. A practice start: the game's `loadmap` keeps Training's level info, so the mission timer is not the level's (Bank showed ~45,000 s). `loadmap` from the menus crashes the game, so there is no shorter route. Map names are the `.bsp` names: `training`, `mbase`, `bar_r`, `gas_r`, `bank`, `boat_a`, `boat_b`, `subway_a`, `subway_b`, `oil_rig_a` … `oil_rig_d`. |

**Determinism.** Every session (playback and recording) runs on a virtual clock from the first engine frame, with seeded RNGs, and with every new heap block zeroed: the game reads some fields it never initialises (which fires spread depends on one), so leftover memory would otherwise change the run. Playback in fast-forward (F1/F2/F3 at 2x/5x/10x, F8 held for as fast as possible, or `FDNYTAS_FASTFORWARD=<N>|max`) gives the same result as real time. The game always runs at 1024×768 in a window (`Windowed=1`), whatever `FDNYFireFighter.cfg` says, so every run renders the same way on every machine (rendering draws from the game's randomness). The desktop's display mode is never changed.

**Rebuilt ("moved") exe and DLLs** from the decomp project are supported when `FDNYTAS_MAP` lists their address maps (old locations to new); see RE_NOTES.md for the format. An exe with none of the original's code in it works too.

**Unattended runs.** For comparing builds of the game, these environment variables change a session:

| Variable | Effect |
|---|---|
| `FDNYTAS_NOPRESENT=1` | Works without a visible desktop, keyboard, mouse or sound card. Fast-forward shows no frames, and the game's message boxes go to `fdnytas.log`. |
| `FDNYTAS_ENTDUMP=100-120,300-300` | Writes every entity of those frames to `tas\entdump.txt`, to find what differs between two runs. |
| `FDNYTAS_SHOTS=100,200,...` | Saves the picture of those frames as `tas\shot_<frame>.bmp`. The status text is left out of the picture. |

FDNY's saves are career profiles (`Saves\player%i.rb`), not mid-level saves, and the game rewrites them while playing. During a session the tool redirects `Saves\` to `tas\_session_saves\`, which is emptied (or filled from `tas\profiles\<name>\`) at boot. The real profiles are never touched by a TAS run.

## Frames section

### Framebulks

The fields are the same 8 as hltas:

```
autofuncs|movement|actions|frametime|yaw|pitch|count|commands
----------|f-----|j-----|0.017|90|-10|60|tool axe
```

Trailing fields can be left out, together with their separators, exactly as in hltas.

**Field 1: autofuncs (`sXXljdbcgw`).** Kept so lines stay aligned. FDNY has none of the Half-Life movement code these drive, so they are ignored (with a warning).

**Field 2: movement (`flrbud`).** The hltas parser needs the letters in this order.

| Letter | FDNY control |
|---|---|
| `f` | `MOVE_FORWARD` |
| `l` | `MOVE_LEFT` |
| `r` | `MOVE_RIGHT` |
| `b` | `MOVE_BACKWARD` |
| `u`, `d` | none; ignored with a warning |

**Field 3: actions (`jdu12r`).**

| Letter | FDNY control |
|---|---|
| `j` | `JUMP` |
| `d` | `CROUCH` |
| `u` | `USE` |
| `1` | `ACTION` (swing the axe, spray the hose or extinguisher) |
| `2`, `r` | none; ignored with a warning |

These letters are game controls, not keys. The tool answers the game's control queries (`GameControls_IsDown/WasPressed/GetAxis`) by control name, so scripts work whatever the user's key bindings are.

**Field 4: frametime.** Seconds per frame. The virtual clock advances by exactly this much; the millisecond timers use an accumulator, so fractional frametimes don't drift. The game itself clamps its frame delta, so values outside 0.017–0.1 give a warning. Recording uses `RecordFrametime` from the ini (default `0.017`).

**Fields 5 and 6: yaw and pitch.** Absolute view angles in degrees, in FDNY's convention:
- **yaw** is the player's `+0x3434` angle. Yaw 90 faces +X; yaw −90 (or 270) faces −X. Position is `(x, y, z)` with **y up**.
- **pitch** is `+0x3430`; positive looks **up**. It is wrapped to ±360 like yaw (a recording reached −70).

The tool turns the view through the game's `STEER_YAW`/`STEER_PITCH` axes, by the difference between the target and the current angle, so the game applies it the same way it applies the mouse. `-` leaves the angle as it is, and real mouse look is blocked during playback.

**Field 7: frame count.** Number of frames in the bulk, at least 1.

**Field 8: commands.** FDNY has no console, so this field holds tool commands separated by `;`. **State** commands apply on every frame of the bulk; **event** commands run once, on the bulk's first frame.

| Command | Kind | Effect |
|---|---|---|
| `tool axe\|ext\|hose\|goggles` | event | Presses `SELECT_AXE` / `SELECT_EXT` / `SELECT_HOSE` / `SELECT_GOGGLES`. The equivalent of HL's `slotN`. |
| `hold <CONTROL>` | state | Holds any game control by name, e.g. `hold MOVE_FORWARD`, or one with no letter. |
| `press <CONTROL>` | event | Makes `WasPressed(CONTROL)` true this frame. |
| `nopress <CONTROL>` | event | Makes `WasPressed(CONTROL)` false this frame, even if the control is held. |
| `release <CONTROL>` | event | Makes `WasReleased(CONTROL)` true this frame. Without it, a release is "held last frame, not held now" (the hose stops on the release of `ACTION`). |
| `norelease <CONTROL>` | event | Makes `WasReleased(CONTROL)` false this frame. |
| `axis <CONTROL> <value>` | state | Answers `GetAxis(CONTROL)` with a value, e.g. `axis MOUSE_WHEEL 120`. |
| `key <name>` | event | Sends a key press (WM_KEYDOWN, WM_CHAR, WM_KEYUP) to the game window. Names are Windows virtual keys: `A`, `1`, `RETURN`, `ESCAPE`, `F1`, `VK_SPACE`, `0x41`. |
| `kdown <name>` / `kup <name>` | event | Just the key-down or key-up message. |
| `char <code>` | event | A WM_CHAR with this character code (text entry). |
| `mouse <x> <y>` | event | Moves the menu cursor to (x, y) in screen pixels of the 1024×768 game window, through the `MOUSE_X`/`MOUSE_Y` axes. The menus are a 640×480 block centred on the screen, from (192, 144) to (832, 624). |
| `click <l\|r\|m>` | event | Holds `MOUSE_LB`/`MOUSE_RB`/`MOUSE_MB` for this frame (a click on the menus). |
| `mdown <button>` / `mup <button>` | event | Holds the mouse button from this frame until `mup`. |
| `wheel <notches>` | event | `MOUSE_WHEEL` axis of notches × 120 this frame. |
| `pause` | event | Pauses playback on this frame (frame-advance mode), like the `bxt_tas_` pause markers. |
| `rescuebot 0\|1` | event | Speedrun category: 0 turns the RescueBot off (it never claims victims, no radio chatter), 1 restores it. In the first framebulk it applies at session start, before the first level. |
| `spawns <map> <s,s,...>` | event | Speedrun category: pins each victim's spawn spot on `<map>`, in spawn order (0 = the editor origin, 1..N = alternate spots, `x` = leave it to the RNG); `spawns <map> off` clears it. Same timing as `rescuebot`. Ported from FDNYDeterministic. |
| `missions <map>,<map>,...` | event | The missions of the game, in order, by their first map. Only in the first framebulk: it's read before the game loads its list. The recorder always writes it, so a recording plays the same on a game with other missions (`Data\ResDefs\thegame.lev` isn't changed). Without it the game's own list is used. |
| any game console verb | event | `loadmap`, `difficulty`, `set`, `tell`, `print`, `runrescuebot`, … (the game's ScriptEngine verbs) run in the game's script engine, as hltas field-8 console commands do. One game line runs per frame, in order. |

Window messages from `key`, `kdown`, `kup` and `char` are delivered to the game's window procedure at the start of the frame. Mouse input goes through the controls, because that is how the game's menus read it.

### Special frames

Property lines inside the frames section, as in hltas.

| Line | Meaning |
|---|---|
| `seed <game>` | Reseeds the game RNG immediately. |
| `reset <engine>` | Restarts the game from boot (like hltas `reset` restarting the game), with `<engine>` as the new engine seed, then carries on with the next line. The start state (`load_command`) is rebuilt first. |
| `change yaw to <a> over <t> s`, `change pitch to <a> over <t> s` | Smooth angle change, as in hltas. Other `change` targets are ignored. |
| `save <name>` | Not supported, because FDNY has no mid-level saves (logged and skipped). |

`buttons`, `lgagstminspeed`, `strafing`, `target_yaw` and `frametime0ms` lines are accepted and have no effect.

## Recording

F11 restarts the game and records from boot, on the same zeroed heap as playback, (`load_command` from the ini's `RecordLoad`, default `menu`) at the fixed `RecordFrametime`. Each frame the recorder writes down what the game asked and what it was told:

- the controls held (as letters where one exists, otherwise `hold`);
- control presses (`press`, or `tool` for tool selection) and presses the game did not see (`nopress`), and likewise releases (`release`, `norelease`) where they differ from the held state;
- the view: yaw and pitch after the frame, as absolute angles, whenever they changed. A turn that playback couldn't repeat exactly from the angle (half a turn or more in one frame), and any turn while there is no walking player (aiming the fire engine's hose), is written as `axis STEER_YAW <value>` / `axis STEER_PITCH <value>` instead;
- other axes the game read (`axis`), including the menu cursor;
- keyboard and mouse window messages (`key`/`kdown`/`kup`/`char`, `mouse`, `mdown`/`mup`, `wheel`).

Frames with identical fields and no commands are merged into one framebulk. Each framebulk is written to the file when it is over, so a crash loses at most the last one. F11 again stops.

The file is `<RecordFolder>\<name>\<name>.fdnytas` (`RecordFolder` is `tas\recordings`), and the name is the date, the time and eight random hexadecimal digits: `20261003_134526_DEADBEEF`. Beside it are the state log (`<name>.log`), copies of `FDNYFirefighter.cfg` and `fdnytas.ini`, and, with `RecordLoad=load <set>`, the profiles in `Saves\`. The script then has `load_command load Saves`. The header holds `version`, `seed`, `load_command`, `demo`, and comment lines with the date, both SHA-1s and the rerecord count. The header also has a hash of the game's level lists and maps. The first framebulk carries the missions of the game (`missions`) and the ini's `[speedrun]` settings (`FixedVictims`, `RescueBot=0`, `Spawns_<map>=…`) as `spawns`/`rescuebot` commands.

## Example

```
version 1
seed 1234 5678
load_command newgame hard 2
demo newgame
frames
----------|f-----|------|0.017|-|-|120
----------|f-----|j-----|0.017|-90|-|1
----------|f-----|------|0.017|-90|-|100
----------|fl----|------|0.017|-|-|60
----------|------|------|0.017|-|-|1|tool axe
----------|------|---1--|0.017|-|10|30
```

## Deviations from hltas

1. **Autofuncs** (field 1), movement `u`/`d` and actions `2`/`r` have no FDNY meaning and are ignored with a warning.
2. **Field 8** holds tool commands (table above) as well as the game's console verbs, and only state commands (`hold`, `axis`) repeat on every frame of a bulk; event commands run on its first frame. In hltas, every command runs on every frame of the bulk.
3. **`load_command`** holds a start mode (`menu`, `newgame`, `load`, `map`), not console commands, and every session starts from a fresh boot.
4. **`load <name>`** loads a set of career profiles from `tas\profiles\<name>\`, not a save game.
5. **`save` frames** are not supported, because FDNY has no mid-level saves.
6. **`reset`** relaunches the game process and rebuilds the start state.
7. **`demo`** names the state-hash log, because FDNY has no demos.
8. **`seed`** seeds FDNY's Mersenne Twister and Genesis.dll's `rand()`, not HL's shared and non-shared RNG. A `seed` frame takes effect immediately.
9. **Yaw/pitch** are FDNY's angles (yaw 90 = +X, pitch positive up), applied through the game's steer axes.
10. **Frametime** is clamped by the game to about 0.017–0.1 s.
11. **Category settings** (`missions`, `rescuebot`, `spawns`) are field-8 commands; in the first framebulk they take effect at session start.
12. Sessions **zero new heap memory**, which the unmodified game does not do; it fixes values the game leaves uninitialised (see RE_NOTES.md).
13. The file extension is `.fdnytas`. The syntax is otherwise unchanged hltas.
