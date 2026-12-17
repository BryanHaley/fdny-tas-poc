# fdny_tas

A tool-assisted speedrun (TAS) tool for **FDNY Firefighter: American Hero** (2002, Genesis3D). It is a `dinput8.dll` proxy that makes the game deterministic, and plays and records scripts in the [hltas](https://github.com/HLTAS/hltas) format used by Bunnymod XT. The script format is in [FDNYTAS.md](FDNYTAS.md), the game internals in [RE_NOTES.md](RE_NOTES.md), and progress in [ROADMAP.md](ROADMAP.md).

What it does:
- **Deterministic sessions.** Each session starts from a fresh boot of the game, on a virtual clock (a fixed frametime), with seeded random number generators, and with zeroed heap memory. The same script gives the same run, frame for frame, in real time or in fast-forward.
- **Playback** of hltas scripts: movement keys, absolute view angles, tools, raw controls, menu keys and mouse, the game's console verbs, and start states (`menu`, `newgame`, `load`, `map`).
- **Recording** of a human run (keyboard and mouse) into a script that plays back the same.
- **Frame control:** pause, frame advance, resume, fast-forward.
- **A state log** for every frame (player, clock, RNG, mission and level state, hashed), for checking that runs match.
- **Speedrun categories:** RescueBot off and fixed victim spawns (`rescuebot`, `spawns`).

## Requirements

- FDNY Firefighter v2.03 (`FDNYFirefighter.exe` SHA-1 `d237deae85353e50aed592a958ca9ece1beb5064`), installed and running. Other builds are untested: the tool patches fixed addresses.
- On current Windows the game's Direct3D driver needs a wrapper: [dgVoodoo2](https://dege.freeweb.hu/dgVoodoo2/) (`DDraw.dll`, `D3DImm.dll` and `dgVoodoo.conf` in the game folder). Set `FullScreenMode = false` in `dgVoodoo.conf`: with `Windowed=1` (the default) the game always runs in a 1024×768 window, so runs render the same everywhere, and the desktop resolution is never changed.
- To build: Visual Studio 2022 (Desktop C++, Win32), CMake 3.15+, and Rust with the `i686-pc-windows-msvc` target (`rustup target add i686-pc-windows-msvc`).

## Build and install

```powershell
.\build.bat D:\Games\FDNY
```

This builds `build\Release\dinput8.dll` and copies it into the game folder, with a `tas\` folder for scripts. The first start writes `fdnytas.ini` with default settings. To uninstall, delete `dinput8.dll`.

With no script running, the game plays normally (the window title shows `fdnytas idle`).

## Hotkeys

Default keys; change them in `fdnytas.ini` under `[hotkeys]`. They only act while the game window has focus.

| Key | Action |
|---|---|
| F5 | Pause |
| F6 | Frame advance (pauses, then steps one frame) |
| F7 | Resume |
| F1 / F2 / F3 | Fast-forward at 2x / 5x / 10x (press the same key again for normal speed) |
| F8 (hold) | Fast-forward as fast as possible |
| F9 | Restart the game and play `Script` (default `tas\run.fdnytas`) |
| F11 | Restart the game and record to `RecordFile` (default `tas\recording.fdnytas`); press again to stop and save |

## Playing a script

Put the script in the game's `tas\` folder and press F9 (it plays `Script` from the ini), or start the game from a command line:

```powershell
$env:FDNYTAS_MODE='play'; $env:FDNYTAS_FILE='tas\gate3.fdnytas'; Start-Process D:\Games\FDNY\FDNYFirefighter.exe -WorkingDirectory D:\Games\FDNY
```

To start in fast-forward, also set `FDNYTAS_FASTFORWARD` to a speed (`2`, `5`, `10`, any whole number) or to `max`; the F-keys still change it while the game runs, and the speed carries over when F9/F11 restart the game.

Fast-forward runs every frame but shows only about 60 of them a second, so the speed is not held back by the display's refresh rate (about 1,100 frames a second at `max` on a recent PC). The run is the same at every speed.

`tools\run.ps1` does this and waits: `tools\run.ps1 -Script tas\gate3.fdnytas [-Fast] [-Copy out.log]`. It closes the game when the script ends and prints the last state-log line.

A small script, from boot into Training on hard, walking forward for two seconds:

```
version 1
seed 1234 5678
load_command newgame hard
frames
----------|------|------|0.017|-|-|60
----------|f-----|------|0.017|90|0|120
```

See [FDNYTAS.md](FDNYTAS.md) for every field, the field-8 commands and the start states. Example scripts are in [`tas/`](tas).

## Recording

Press F11. The game restarts and records from boot at `RecordFrametime`, starting from `RecordLoad` (`menu`, or `load <name>` for a saved set of careers in `tas\profiles\<name>\`), with the category settings in `[speedrun]`. Play normally; press F11 again to save. The recording plays back the same as it was played: recordings run on the same deterministic setup as playback.

Recordings are normal hltas files, so they can be edited by hand, and then played back with F9.

## The state log

With `StateLog=1`, each session writes `tas\<demo>.log` (or `.record.log` while recording): one line per frame with the frame, the clock, the player's position and view, the RNG state, game state, velocity, mission time, victims rescued, the entity count, a hash over the level's entities, and a hash of the whole line. Two runs of the same script should give identical files; the first different line shows where they split.

## Repository layout

| Path | What |
|---|---|
| `src/` | The proxy: hooks and virtual clock (`game.cpp`), script executor (`tas.cpp`), recorder, state log, profile redirect, speedrun options, test input driver |
| `external/` | SPTLib (with MinHook) and the hltas crate, from Bunnymod XT |
| `tas/` | Example and test scripts |
| `tools/` | `run.ps1` (run a script and wait), `capture.ps1` (window screenshot), `hotkeys_test.ps1`, `make_siminput.py` (simulated human input for recording tests) |
| `ghidra/` | The Ghidra project (`fdny.gpr`) and scripts |

## Credits

- **[Bunnymod XT](https://github.com/YaLTeR/BunnymodXT)** by YaLTeR and contributors: the design of the tool, the framebulk executor and recorder this one follows.
- **[hltas](https://github.com/HLTAS/hltas)** (MIT / Apache-2.0): the script format and its parser, used unchanged.
- **[SPTLib](https://github.com/YaLTeR/SPTLib)** (zlib): hooking helpers.
- **[MinHook](https://github.com/TsudaKageyu/minhook)** by Tsuda Kageyu (BSD 2-clause): function hooks.
- **[FDNYCore / fdny-tas](https://github.com/RichardFranksComputer/fdny-tas)** and **[fdny_info](https://github.com/RichardFranksComputer/fdny_info)** by RichardFranksComputer, used with permission: the decompilation and research that found the uninitialised fire field and much of the game layout in RE_NOTES, the Ghidra labels, and the RescueBot and victim spawn patches (FDNYDeterministic).
- **Genesis3D** engine source, used as a reference for `Genesis.dll`.

The licenses of the bundled libraries are in their folders under `external/`.
