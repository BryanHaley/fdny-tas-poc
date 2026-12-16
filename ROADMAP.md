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

## Phase 2: Proxy skeleton
- [ ] Build the same way BXT does: CMake, VS 2022 (Win32), and Rust `i686-pc-windows-msvc` for hltas, plus a `build.bat` that deploys to `D:\Games\FDNY`. BXT's tree already builds this combination on this machine (`BunnymodXT\build`), and the Rust target is installed. MinGW and VS6 are dropped, because the hltas Rust library links against the MSVC runtime.
- [ ] Vendor from BXT: `SPTLib` (MemUtils, Hooks, MinHook through DetoursUtils) for IAT and inline hooks, and BXT's `hlstrafe/hltas` (with `cmake/` CMakeCargo) for parsing.
- [ ] Forward `DirectInput8Create` to the system `dinput8.dll`.
- [ ] A log file (`fdnytas.log`) and an ini (`fdnytas.ini`).
- [ ] A frame hook on `geEngine_BeginFrame`/`EndFrame` with a frame counter, plus an on-screen overlay (frame number, mode, script position) drawn with `geEngine_Printf` or GDI.

## Phase 3: Determinism
- [ ] Virtual clock driving all time sources, with a fixed per-frame step and a millisecond accumulator.
- [ ] `Sleep` and vsync handling for fast-forward.
- [ ] RNG seeding for the game and the engine.
- [ ] fmod neutralization, if Phase 1 shows it's needed.
- [ ] State-hash log for each frame (frame, position, angles, RNG state).
- [ ] **Gate:** the same inputs give identical hash logs across 3 runs.

## Phase 4: Input injection and frame control
- [ ] Wrap `IDirectInputDevice8` (keyboard and mouse): `GetDeviceState`, `GetDeviceData`, `Acquire` and so on.
- [ ] Hook `GetAsyncKeyState` and filter window input messages during playback.
- [ ] Write absolute yaw/pitch into the player state each frame.
- [ ] Hotkeys (read the real keyboard state): pause, frame advance, resume, fast-forward, load/restart script, start/stop recording.

## Phase 5: Script playback (mostly lifted from BXT)
- [ ] **Parser:** use the hltas crate and its C++ wrapper (`HLTAS::Input`, `HLTAS::Frame`) unchanged. That gives us the exact hltas grammar, error messages and test data for free. Unknown properties are dropped by the parser, so FDNY-specific settings must use existing hltas property names (see FDNYTAS.md).
- [ ] **Executor:** port the framebulk walker from BXT `HwDLL.cpp` (`StartTASPlayback`, `ResetTASPlaybackState`, `InsertCommands`, ~line 2535–2665 and 5989–6660):
  - the `currentFramebulk`/`currentRepeat` stepping
  - the special frames: saveload, seed, reset, `change` interpolation, `target_yaw`
  - field-8 commands
  - `load_command` handling
  
  Drop the HLStrafe, strafing, prediction and simulator-IPC parts.
- [ ] **Field 8:** a small command dispatcher (`tool`, `key`, `mouse`, `click`, `wheel`, `pause`), in place of BXT's `Cbuf_InsertText`.
- [ ] **`load_command` modes:** newgame, load and menu.
- [ ] **Gate:** a hand-written script plays as written.

## Phase 6: Recording
- [ ] Capture the controls held, the actual yaw/pitch, tool selection and raw keys each frame, at a fixed frametime.
- [ ] Merge matching frames into framebulks, and write the file with `HLTAS::Input::PushFrame`/`Save`. The header holds version, seed, `load_command`, and the binary hashes as comments. BXT has no recorder for human input (`bxt_record` records demos), so this part is new code; BXT's `bxt_tas_new` (which writes `load_command`) and its `exportResult` building are the closest models.
- [ ] **Gate:** record a human run of at least 2 minutes and play it back 3 times with identical hash logs and the same final position.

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
- [ ] FDNY-specific autofuncs (field 1).
- [ ] Rerecord counter, and a timer that ignores load times for submissions.
- [ ] README with usage and hotkeys.
