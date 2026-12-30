# fdny_tas roadmap

This roadmap covers a TAS-enabling `dinput8.dll` proxy for FDNY Firefighter (2002, Genesis3D engine). The script format is described in [FDNYTAS.md](FDNYTAS.md).

## Phase 0: Tooling ✅
- [x] Ghidra 12.2 (`C:\Apps\ghidra_12.2_PUBLIC`) with JDK 25.
- [x] pyghidra-mcp (`C:\Apps\pyghidra-mcp-venv`), registered with Claude Code at user scope as `pyghidra-mcp`.
- [x] Genesis3D engine source unpacked to `reference/Genesis3D`.
- [x] Ghidra project `ghidra/fdny.gpr` with `FDNYFirefighter.exe`, `Genesis.dll`, `D3DDrv.dll` and `fmod.dll` analyzed. There are no PDBs, so there are no symbols beyond imports and exports.

## Phase 1: Reverse engineering
- [x] **Main loop:** where the frame delta (`dt`) is computed; the order of input, logic, then `geEngine_BeginFrame`/`EndFrame`.
- [x] **Time sources:** every caller of `timeGetTime`, `GetTickCount`, QPC/QPF and `GetSystemTimeAsFileTime` in the exe and Genesis.dll, and what each one drives.
- [x] **RNG:** the game's MT-style generator (seeded with 69069, near exe file offset 0x4952): its seed function, seed source and state location. Also Genesis.dll's CRT `rand`/holdrand and who calls it.
- [x] **Input:** `DirectInputProvider.cpp` and `GameControls.cpp`: how controls are bound and read (`GetDeviceState` or buffered `GetDeviceData`), how mouse look feeds `STEER_YAW`/`STEER_PITCH`, and where `GetAsyncKeyState` and window messages are used (menus?).
- [x] **Player state** (position still to confirm at runtime, see RE_NOTES open items): position and view yaw/pitch addresses, and the angle convention, for absolute yaw/pitch and the state hash.
- [x] **Game flow:** menu, then new game / difficulty, then level load. The save/load path (`Saves\`), and level-load points for `seed` special frames.
- [x] **Audio:** does game logic wait on fmod (`FSOUND_IsPlaying`, stream position)?
- [x] **Other non-determinism:** threads, uninitialized memory, file timestamps.

Findings are in [RE_NOTES.md](RE_NOTES.md). The main design consequences:
- **Frametime:** whole ms, from 0.017 to 0.1.
- **Virtual clock:** switch on at the first engine frame, not at boot.
- **Gameplay controls:** injected at the GameControls level.
- **Menus:** driven by window messages.
- **Sound:** the RNG call at `0x4a0d21` must be redirected to its own RNG.
- **Saves:** they're profiles, not savestates.

## Phase 2: Proxy skeleton ✅
- [x] Build the same way BXT does: CMake, VS 2022 (Win32), and Rust `i686-pc-windows-msvc` for hltas, plus a `build.bat` that deploys to `D:\Games\FDNY`.
- [x] Vendor from BXT: `SPTLib` (MinHook) and `hlstrafe/hltas` (with CMakeCargo).
- [x] Forward `DirectInput8Create` to the system `dinput8.dll`.
- [x] A log file (`fdnytas.log`) and an ini (`fdnytas.ini`, written with defaults).
- [x] Frame hook on `Engine_TickFrame` (once per engine frame), overlay through `geEngine_EndFrame`/`geEngine_Printf`, status in the window title.
- [x] Runtime checks: boots and plays normally with no TAS; player position `+0x4c` (y up) and the yaw/pitch convention confirmed.
- [x] Windowed mode (dgVoodoo2 + `Windowed=1`) and `SkipIntro=1`, so the desktop resolution is never changed.

## Phase 3: Determinism ✅
- [x] Virtual clock on the game modules' `timeGetTime`/`GetTickCount`/QPC/`GetSystemTimeAsFileTime`, ms accumulator, `Sleep` advances it; on from the first engine frame.
- [x] Every session starts from a fresh boot (relaunch).
- [x] RNG seeding for the game (MT) and the engine (`holdrand`); the sound RNG call at `0x4a0d21` redirected.
- [x] Real-time pacing and fast-forward (fast-forward gives identical results).
- [x] Zero-filled heap in sessions (uninitialised `FireRescueEnt+0xB8`, found by FDNYCore).
- [x] State-hash log for each frame: player, clock, RNG, mission state and a hash over the level's entities.
- [x] **Gate:** identical hash logs across 3 runs (Training via the menus; Bank with fire spread).

## Phase 4: Input injection and frame control ✅
- [x] GameControls `IsDown`/`WasPressed`/`GetAxis` answered by control name (independent of bindings).
- [x] Absolute yaw/pitch through the `STEER_YAW`/`STEER_PITCH` axes.
- [x] DirectInput `GetDeviceData`, `GetAsyncKeyState` and real window input blocked during playback; `WM_ACTIVATEAPP` filtered.
- [x] Menu input: keys as window messages, the menu mouse through the `MOUSE_*` controls.
- [x] Hotkeys (checked at runtime): pause F5, frame advance F6, resume F7, fast-forward F1/F2/F3 (2x/5x/10x) and F8 (held, unlimited), play/restart F9, record F11.

## Phase 5: Script playback (mostly lifted from BXT) ✅
- [x] **Parser:** the hltas crate and its C++ wrapper, unchanged.
- [x] **Executor:** BXT's framebulk walker (`currentFramebulk`/`currentRepeat`), special frames `seed`, `reset` (relaunch and resume), `change yaw/pitch`; `save` frames are unsupported (FDNY saves are profiles), documented.
- [x] **Field 8:** `tool`, `hold`, `press`, `nopress`, `axis`, `key`, `kdown`, `kup`, `char`, `mouse`, `mdown`, `mup`, `click`, `wheel`, `pause`, plus the game's console verbs and the `rescuebot`/`spawns` category commands.
- [x] **`load_command` modes:** `menu`, `newgame <difficulty> [profile]`, `load <profile set>`, `map <name> [difficulty]`.
- [x] **Gate:** a hand-written script goes from the menus into Training and moves the player, the same way 3 times (`tas/gate3.fdnytas`, `tas/newgame.fdnytas`).

## Phase 6: Recording ✅
- [x] Capture control answers, view turns, tool presses, raw/unbound controls and key messages at a fixed frametime; merge identical frames; save with `HLTAS::Input`.
- [x] Header: version, seed, `load_command`, demo, and comments with the exe/Genesis SHA-1s and the rerecord count; the ini's speedrun settings in the first framebulk.
- [x] **Gate:** a 2 min 23 s human-style run (simulated keyboard and mouse fed through DirectInput, `tools/make_siminput.py`) recorded and played back 3 times (real time and fast-forward) with state logs identical to the recording's.

## Code lifted from BXT
Everything listed here is MIT licensed (BXT, SPTLib and hltas, © Ivan Molodetskikh and contributors). Keep the original LICENSE files next to the vendored code, and add a credits line to the README.

| What | From | Used for |
|---|---|---|
| hltas crate + `cpp/` wrapper + `cmake/` (CMakeCargo) | `BunnymodXT/hlstrafe/hltas` | Parsing and writing `.fdnytas` |
| SPTLib (MemUtils, Hooks, DetoursUtils, MinHook) | `BunnymodXT/SPTLib` | Pattern scans, IAT and inline hooks |
| Framebulk executor | `BunnymodXT/BunnymodXT/modules/HwDLL.cpp` | Playback loop and special frames |
| CMake layout | `BunnymodXT/CMakeLists.txt` | Build |

## Phase 7: TAS quality of life (later)
- [ ] Optionally port BXT's TAS editor ideas (`input_editor.cpp`, `bxt_tas_split`).
- [ ] Savestates, or a fast replay-to-frame (fast-forward to frame N, then pause).
- [x] The speedrunners' rules as defaults: fixed victims, no hose missions; recordings carry the list of missions (0.6.0).
- [x] The fire engine's hose, and turns of more than half a circle in a frame, are recorded exactly (0.6.0).
- [x] A state log that is the same in every build of the game (0.6.0).
- [x] Each recording in a folder of its own with all it needs, written while it is made, and a sign on the screen (0.6.0).
- [ ] FDNY-specific autofuncs (field 1).
- [ ] Rerecord counter, and a timer that ignores load times for submissions.
- [x] README with usage and hotkeys.
