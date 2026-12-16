# FDNY Firefighter reverse-engineering notes

These notes cover `FDNYFirefighter.exe` v2.03 (built Mar 8 2002, PDB path `g:\Everblaze2\Run\FDNYFirefighter.pdb`), `Genesis.dll`, `D3DDrv.dll` and `fmod.dll` 3.x.

The Ghidra project is `ghidra/fdny.gpr`. Functions named below are renamed in it, and the key ones have plate comments.

- **Exe:** image base `0x400000`, with no relocations, so the addresses are fixed.
  - `.text` 0x401000
  - `.rdata` 0x4dc000
  - `.data` 0x4ff000
- **Genesis.dll:** preferred base `0x10000000`. It has a `.reloc` section, so always use `module base + RVA`.

Status markers: ✅ = confirmed in code, 🔶 = inferred, to verify at runtime.

## Globals

| Address | What |
|---|---|
| `0x503a78` | `TGame*` singleton. `+0x08` is the sound system. `+0x30` is the **current player** (set in `Player_ctor`, cleared in `Player_dtor`) ✅. `FUN_00499cb0(game)` returns the GameControls object. |
| `0x503a70` | Engine/window object (`Engine_WndProc` uses it). `+0x38` is the "running" flag of the message loop, and `+0x40` is the app object. |
| `0x502ab8` | `GameClock`: two `Timer`s, at `+0x00` (game) and `+0x20` (`0x502ad8`, alternate). `+0x40` (`0x502af8`) selects the active one. |
| `0x502afc` | GameClock elapsed time in ms (int) ✅ |
| `0x502b04` | **Frame delta `dt`** (float, seconds). Read by almost all game logic ✅ |
| `0x502aac` | Pointer to EverGame (`+0x6e4` is the profile/difficulty object) 🔶 |
| `0x501a28` | MT19937 state, 624 dwords ✅ |
| `0x4ff370` | MT "words left" counter (int) ✅ |
| `0x5023ec` | MT next-word pointer ✅ |
| `0x502a78` | Developer flag (`ImADeveloper`): skips the intro movies, and F12 opens the debug UI 🔶 |

## Main loop and frame timing ✅

```
WinMain 0x42c800
  MT_Seed(timeGetTime())            // 0x404b50: RNG seeded from the clock at boot
  ... intro AVIs (MCI, blocking), Genesis splash (QPC loop inside geEngine_SetDriverAndMode)
  Engine_MessageLoop 0x499410       // PeekMessage loop
     no message pending:
       Engine_TickFrame 0x49a310    // one frame: child objects vt+0x74, then app vt+0x60
          -> 0x42bc60 thunk -> EverGame_Update 0x42aea0
               GameClock_Tick(0x502ab8)  // 0x42c080 -> Timer_Tick 0x42bf70
               input manager update, game logic, pending level load (EverGame_LoadLevel 0x42ab00)
       Engine_RenderFrame 0x499e60  // geEngine_BeginFrame/EndFrame happen in here
     WM_ACTIVATEAPP(wParam=0): pauses the GameClock and blocks in GetMessage until focus returns
```

**Timer_Tick 0x42bf70.** The struct layout:

| Offset | Field |
|---|---|
| `+0` | prev |
| `+4` | elapsed ms |
| `+8` | start offset |
| `+0xc` | pause start |
| `+0x10` | dt (float) |
| `+0x14` | fps |
| `+0x18` | avg fps |
| `+0x1c` | paused |

It computes `dt = (elapsed - prev) * 0.001`, in whole milliseconds from `timeGetTime`.

- **60 FPS cap:** it loops `Sleep(1)` + `timeGetTime()` while `dt <= 1/60`.
- **Clamp:** if `dt > 0.1`, dt is set to 0.1 and the timer is resynced.
- **TAS consequence:** the frametime must be a whole number of ms, from 17 to 100 (`0.017`–`0.1`). The virtual `timeGetTime` must advance once per frame *before* `Timer_Tick` runs, or the cap loop spins forever.

`GameClock_Reset 0x42c1a0` re-initializes both timers from `timeGetTime()`. `FUN_0042c110` switches the active timer, and `FUN_0042bf20`/`FUN_0042bf40` pause and resume it.

## Time sources ✅

| Function | Caller | Use |
|---|---|---|
| `timeGetTime` (WINMM) | Timer_* (0x42bf20–0x42c1a0), WinMain | Frame timing, RNG seed |
| `GetTickCount` | `0x404110` (UI text-cursor blink), CRT `__security_init_cookie` 0x4bf75c | Cosmetic / CRT |
| `QueryPerformanceCounter` | CRT cookie (exe). Genesis: `geEngine_BeginFrame`/`EndFrame` (FPS counter), splash `FUN_10026d70` | Not game logic |
| `QueryPerformanceFrequency` | Genesis `FUN_10023720` | |
| `GetSystemTimeAsFileTime` | CRT cookie, `_time` (log header) | Not game logic |
| `Sleep` | Timer_Tick cap loop, focus-loss loop, CD-check retry, splash | |

The Genesis splash (`FUN_10026d70`, logo.cpp) loops on real QPC time before the game loop starts. **The virtual clock must only switch on once the engine loop is running**, or the splash never finishes.

## RNG ✅

**Game RNG.** This is MT19937 with the 1998 `sgenrand` (multiplier 69069) seeding:
- `MT_Seed 0x404b50(seed)`: `seed = seed & 0x8ffffffd | 1`, fills the state, sets `left = 0`.
- `MT_Reload 0x404960`
- `MT_GenU32 0x404a70` (through `FUN_00404b30`, an int range)
- `MT_GenFloat01 0x404ac0`, which returns `[0,1)` in ST0

The tempering masks look odd (`0xff3a58ad`, `0xffffdf8c`) because they are the standard ones written as the "keep" masks of the shifted values. The only seeding is `MT_Seed(timeGetTime())` in WinMain, so **TAS seeding means calling `MT_Seed(seed)` when the script starts**.

**Engine RNG (Genesis.dll).** This is the static CRT `rand` at RVA `0x44d37` (`holdrand` at RVA `0xaabdc`; `srand` at RVA `0x44d2d`). It's only used by the splash-screen logo particles (logo.cpp), never by gameplay. We seed it anyway, to keep the hltas `seed` semantics.

The exe has no CRT `rand` of its own; there's no `0x343FD` in it.

## Audio / fmod ✅ (desync source found)

- `SoundSystem_Play 0x4a0be0` calls `MT_GenFloat01` (the call at **`0x4a0d21`**) to pick a random start offset whenever a looping sound starts.
- `Sound_PlayIfNotPlaying 0x4a11a0` and `FUN_004a11d0` (~60 call sites) only start the sound when `SoundChannel_IsPlaying 0x49f260` (`FSOUND_IsPlaying`) is false. That result depends on the real-time fmod mixer thread.
- So audio timing changes how much **game** RNG gets used, and causes desyncs.
- **Fix:** patch the call at `0x4a0d21` to a separate audio-only RNG.
- No other game logic reads fmod state. `GetCurrentSample` is only used to stop looping channels when the level changes (`0x4a03e0`/`0x4a0470`/`0x4a0500`).

## Input ✅

**DirectInput** (`main\IO\DirectInputProvider.cpp`). Both devices are read only with buffered **`GetDeviceData`** (vtable +0x28, `sizeof(DIDEVICEOBJECTDATA)=0x14`, up to 0x400 items). They are re-`Acquire`d (vt+0x1c) every poll. `GetDeviceState` is never used.

- **`DIProvider_PollMouse 0x437ab0`:**
  - `dwOfs` 0 (X) and 4 (Y) add up into `+8`/`+0xc`.
  - 0xC and 0xD are buttons 0/1 (`(data>>7)&1`).
  - The wheel isn't read here.
- **`DIProvider_PollKeyboard 0x437c80`:** a 256-entry table of `{changed, lastData, down}` (3 bytes per scancode) at `+0x16`. An event toggles `down`.
- Both are called from `0x4394a0` (the input manager update), once per frame.

**GameControls** (`main\IO\GameControls.cpp`). Controls are looked up by name (a refcounted string; the chars are at `+0xc`). Each control has a list of bindings to source objects. Their vtable: `+0` IsDown, `+4` WasPressed, `+0xc` GetAxis.
- `GameControls_IsDown 0x438480(this, &name)`
- `GameControls_WasPressed 0x438550(this, &name)` (an edge, used e.g. for `ESCAPE`-style menu toggles: `0x452570` asks `0x4e0af0`)
- `GameControls_GetAxis 0x4386f0(this, &name)`, which returns a float in ST0
- `GameControls_AddBinding 0x438bf0`
- The default binding table is built in `FUN_004395c0` / `FUN_00437f30`.

| Control | Notes |
|---|---|
| `MOVE_FORWARD`, `MOVE_BACKWARD`, `MOVE_LEFT`, `MOVE_RIGHT` | IsDown |
| `JUMP`, `CROUCH`, `USE`, `ACTION` | IsDown / WasPressed |
| `SELECT_AXE`, `SELECT_EXT`, `SELECT_HOSE`, `SELECT_GOGGLES` | WasPressed |
| `STEER_YAW`, `STEER_PITCH` | GetAxis (the mouse delta × MouseSens) |
| `MOUSE_LB`, `MOUSE_MB`, `MOUSE_WHEEL`, `ANY_KEY`, `ANY_MOUSE_BUTTON` | Raw-source names, which can also be queried by name |
| `DBG_*` | Debug only |

**Window messages** (`Engine_WndProc 0x4996c0`). The **menus/UI run on window messages, not DirectInput:**
- `WM_KEYDOWN` → `FUN_00498fc0` (UI `+0x70`, otherwise app vt+0x24)
- `WM_KEYUP` → `FUN_00499040`
- `WM_CHAR` → `FUN_00499070` (text entry; `GetAsyncKeyState(VK_LCONTROL/RCONTROL/MENU)` for modifiers)
- Mouse messages `0x200..0x208` (move, buttons, wheel) store the x/y in the engine (`+0x54..+0x60`) and call `FUN_004990d0`, the UI mouse handler, with **absolute client coordinates** (640×480).

`FUN_00439330` re-centers the cursor with `SetCursorPos(200,200)` (mouse capture).

**TAS consequences:**
- Gameplay controls are injected at the GameControls level (IsDown/WasPressed/GetAxis by name). That's independent of bindings.
- Raw DirectInput data and real window input messages are blocked during playback.
- Menu input is injected as window messages at the start of each frame (field-8 `key`, `mouse`, `click`).
- `WM_ACTIVATEAPP` has to be filtered, or the game pauses when it loses focus.

## Player ✅ / 🔶

- `Player_ctor 0x453d50` and `Player_dtor 0x453ae0`. The vtable is `0x4e1c48`, and the size is around 0x3580.
- Current player: `*(TPlayer**)(*(int*)0x503a78 + 0x30)`. It is NULL in menus.
- Player `+0x140` is a sub-object with vtable `0x4e1c40`. Its update is at `0x452570` (not defined as a function in Ghidra yet; it starts with an SEH prologue). It handles look and movement:
  - **yaw** = `float @ player+0x3434` (sub-object `+0x32f4`), with `+= GetAxis("STEER_YAW")` ✅
  - **pitch** = `float @ player+0x3430` (sub-object `+0x32f0`), with `+= GetAxis("STEER_PITCH")` ✅
  - Both are wrapped into `[-360, 360]` (constants at `0x4e1c20`/`0x4e1c24`), in **degrees**. 🔶 Which way 0° points, and the pitch sign/limits, are still to check at runtime.
  - `+0x18c` (sub-object `+0x4c`) is the player state (3 means a ladder/special state is set by `0x4e0af0` control; 6 is another).
- 🔶 **Position:** `vec3 @ player+0x4c` (copied from the spawn entity `+0x30` in the ctor). Still to confirm at runtime.
- `Hose_UpdateAim 0x466780`: when the hose is in use, the aim uses its own relative pitch/yaw at `player+0x230/+0x234` (clamped). Those come from the same STEER axes.

## Game flow and saves

- **Saves** are player *profiles*, not mid-level saves: `PlayerProfiles_Load 0x425090` reads `Saves\player%i.rb` for each built-in firefighter name (the table at `0x4ff460`, e.g. "Blade Jackson"). They hold career progress and difficulty (`DifficultyLevel`, `easy`/`normal`/`hard`).
  - So hltas `save`/`load` frames have no equivalent.
  - The start state is **boot + the profile files**.
- **Level loading:**
  - `EverGame_Update` checks the `+0x68c` pending flag and calls `EverGame_LoadLevel 0x42ab00(this, levelDesc)`.
  - That logs `TEverGame: Loading level "<name>"` and loads `Data\Maps\<name>.bsp`.
  - `FUN_0042f500` also calls it.
- Menus use the UI system driven by window messages. A deterministic run therefore starts at the first engine frame after boot (`load_command menu`), and the script drives the menus itself.

## Open items (check at runtime in Phase 2/3)
- Confirm position `player+0x4c`, and the yaw/pitch convention.
- Confirm `0x4394a0` runs exactly once per `Engine_TickFrame`.
- Confirm level loads don't depend on `Sleep` or real time (fmod stream preloading).
