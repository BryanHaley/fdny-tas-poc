# FDNY Firefighter reverse-engineering notes

These notes cover `FDNYFirefighter.exe` v2.03 (built Mar 8 2002, PDB path `g:\Everblaze2\Run\FDNYFirefighter.pdb`), `Genesis.dll`, `D3DDrv.dll` and `fmod.dll` 3.x.

- **Installed exe:** SHA-1 `d237deae85353e50aed592a958ca9ece1beb5064` (SHA-256 `4b3b4dc1…fc3e`), the build FDNYCore calls "retail-1.1". The Ghidra project was imported from an earlier copy (SHA-1 `e9e643fc…`) with the same timestamp and size; only a few bytes differ, and every address here is valid for both.
- **Genesis.dll:** SHA-1 `eb24ab0c39f3e67a0c5d131e061173a8d850a822`.

The Ghidra project is `ghidra/fdny.gpr`. Functions named below are renamed in it, and the key ones have plate comments.

**FDNYCore.** RichardFranksComputer's [fdny-tas](https://github.com/RichardFranksComputer/fdny-tas) (FDNYCore, a practice/speedrun plugin) and [fdny_info](https://github.com/RichardFranksComputer/fdny_info) hold a much larger decompilation of the same build: ~3,500 named functions, `core/addresses.json` (188 verified addresses), `docs/game-research.md` and `docs/evidence/`. We use them with the owner's permission. `ghidra/scripts/merge_fdnycore_labels.py` merges their Ghidra XML exports into our project (our names win; theirs go in a plate comment). Their names for our functions: `Engine_TickFrame` = `EverGame::FrameUpdate`, `EverGame_Update` = `GameSession::RunFrame`, `EverGame_LoadLevel` = `GameSession::LoadLevel`, `GameControls_IsDown` = `GameControls::IsHeld`, `MT_GenFloat01` = `Rand_Float01`, `MT_GenU32` = `MT19937_NextU32`.

- **Exe:** image base `0x400000`, with no relocations, so the addresses are fixed.
  - `.text` 0x401000
  - `.rdata` 0x4dc000
  - `.data` 0x4ff000
- **Genesis.dll:** preferred base `0x10000000`. It has a `.reloc` section, so always use `module base + RVA`.

Status markers: ✅ = confirmed in code, 🔶 = inferred, to verify at runtime.

## Rebuilt ("moved") exe and DLLs: address maps (`FDNYTAS_MAP`)

The decomp project rebuilds FDNYFirefighter.exe, D3DDrv.dll and Genesis.dll with code at new places, and later builds may move more (data too). The DLL assumes nothing about a rebuild's layout beyond what a map says. See `src/reloc.cpp`.

- **Map format.** `FDNYTAS_MAP` is a `;`-separated list of files (relative to the game folder); `Module.dll=path` puts a whole file under that module. In a file, `[Module.dll]` starts a module's section; lines before any section are the exe's. Lines are `old_hex new_hex [c]`, one per label (function starts, branch targets, data labels if anything in data moves), sorted by old address; `#` lines are comments. Old addresses are the retail files' (exe at 0x400000, DLLs at 0x10000000); new ones are at the rebuild's own ImageBase, and DLLs are converted to where they load.
- **Lookup.** The greatest label at or below the address, in the same retail section (the retail section tables are built in), at the same offset; inside a function marked `c` (compiled from C) only its start maps. Unmapped addresses stay where they were.
- **What follows the map:** every hook and patch, every game function the DLL calls, and every game address it reads (globals, objects, vtables, strings, Genesis's RNG seed).
- **Both copies.** The moved exe keeps its original code in place (pointers in data still reach it), so code hooks and patches go to both copies, each detour calling its own copy's trampoline. The moved DLLs blank their original code with int3 and export the new copies: a copy that is missing or blank is skipped. Mid-function sites are byte-checked in each copy; a failure logs "can't patch X at Y" and goes on.
- **Nothing original left.** A line `replaced` in the exe's part of the map says the exe was linked from source alone, so whatever is at the old addresses is something else. Only the mapped places are then hooked and patched.
- **The exe needs its map** when its SizeOfImage isn't the retail 0x107000 (TimeDateStamp must still be 0x3C88E972); without one it stays a plain proxy and the log says why. With the retail exe, the exe's map section is ignored; DLL sections still apply.
- Genesis needs no map today: its hooks go through exports, and its data doesn't move.

## Presenting frames (D3DDrv.dll)

`Main_ShowBackBuffer` (D3DDrv RVA 0x4400, cdecl, no args, returns 1 on success) flips or blits the back buffer to the screen; the flip waits for the display's refresh, which capped fast-forward at the refresh rate (~60 fps) even with rendering skipped. fdnytas skips the call in fast-forward except about 60 times a second. It runs after the frame is drawn, so it cannot change game state. Signature check: `cmp eax, 0x887601c2` (DDERR_SURFACELOST) at +0x29.

## Globals

| Address | What |
|---|---|
| `0x503a78` | `TGame*` singleton. `+0x08` is the sound system. `+0x30` is the **current player** (set in `Player_ctor`, cleared in `Player_dtor`) ✅. `FUN_00499cb0(game)` returns the GameControls object. |
| `0x503a70` | Engine/window object (`Engine_WndProc` uses it). `+0x38` is the "running" flag of the message loop, and `+0x40` is the app object. |
| `0x502ab8` | `GameClock`: two `Timer`s, at `+0x00` (game) and `+0x20` (`0x502ad8`, alternate). `+0x40` (`0x502af8`) selects the active one. |
| `0x502afc` | GameClock elapsed time in ms (int) ✅ |
| `0x502b04` | **Frame delta `dt`** (float, seconds). Read by almost all game logic ✅ |
| `0x502aac` | `GameSession*` ✅. `+0x64` entity list head (node `+0` entity, `+4` next), `+0x3c8` MenuManager, `+0x3d8` current menu screen, `+0x660` map name given to `RequestLevelChange` (String), `+0x688` the menu's `TLevelInfo*` (`+0` name String, `+0x10` mission time), `+0x68c` level change pending, `+0x6e4` active `TPlayerInfo*` (profile; `+0x2c` difficulty 0/1/2), `+0x6f0` **game state** (1 in level, 2/3 loading, 0 menu) |
| `0x502fb0` | `ScriptEngine` (static object). `ScriptEngine::ExecLine 0x470f10` (thiscall, one `String` by value, consumed) runs one console/script line ✅ |
| `0x502a90` | Game console object (null until created; the `ImADeveloper` gate at `0x499370` decides) |
| `0x502b18` | Menu UI object: cursor at `+0x288/+0x28c` (absolute, after the frame), previous at `+0x290/+0x294`, clamp rect `+0x274..+0x280` ✅ |
| `0x5030c4` | Movies-disabled byte: `PlayMovie 0x485650` returns at once when set ✅ |
| `0x501908` | The empty `String` rep (refcounted strings: chars at `+0xc`) |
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

**Who draws from the game RNG** (FDNYCore `docs/evidence/demos`, ~860 draws per frame on Bank). `Rand_Float01` inlines its own draw; `MT19937_NextU32` only serves `Rand_Below 0x404b30`.
- Presentation: `ParticleSystem::Emit`, `WaterImpactFx::Draw`, `HoseGfx::RebuildGeometry`, `AshSim::*`, `Fire::EmitEmbers`, `FireFx::Init`, `MiscEmitterFXImpl::Update`, `Camera::UpdateShake`, `ROCSoundSystem::Play`, `TChatterSet::PlayRandom`, `StreamTube::BuildMesh`, `PlayerRescueEnt::DoFootstep`, menus.
- Gameplay: `FireRescueEnt::TrySpawnSpreadFire 0x447a90`, `Hotspot::AdvanceActiveFire`, victim roam/idle/spawn, `RescueBot::*`.
- So presentation code consumes gameplay randomness. That is deterministic for us because every session boots fresh on the virtual clock and renders exactly once per frame; FDNYCore, replaying inside a running game, had to split the stream instead.

## Heap contents ✅ (desync source found)

`FireRescueEnt+0xB8` is never initialised; its only writer is `inc [esi+0xB8]` (0x448533). The fire's heat handler (vtable `0x4e1780` slot 18, `0x4483a0`) only runs while it is 0..3, so **which fires take heat and spread depends on leftover heap bytes**, in the vanilla game too (found by FDNYCore). Leftover bytes differ from boot to boot: without a fix two Bank runs of the same script split at the first load frame (210 vs 209 entities after 38 s). Sessions therefore zero every new heap block (`RtlAllocateHeap`/`RtlReAllocateHeap` with `HEAP_ZERO_MEMORY`, plus `memset` after the exe's CRT `malloc 0x4b7dd1`, which `operator new 0x4a5a84` calls and whose small-block heap reuses memory). With it, three Bank runs are identical, entity list included. `ZeroHeap=1` in the ini.

## Entities and level flow

- **Entity list:** `[GameSession]+0x64`; nodes `{entity, next}`. Entity `+0x18` kind: 0 props/pickups (vtable `0x4e1390`; `0x4e4458` is a script/text holder), 1 player (`0x4e1c48`), 2 victim (`0x4e25b8`), 3 (`0x4e1620`), 4 trigger (`0x4e0df8`), 5 (`0x4e1558`), 6 fire (`0x4e1780`), 8 (`0x4e1090`). `+0x4c` is the position only for kinds 0–2; kinds 4, 6 and 8 keep `{id, index, pointer}` there (a trigger sets the pointer for ~20 frames when it fires). Heap addresses differ between runs and method tables between builds, so the state log hashes neither: it takes an entity's class name (`owner+0xc`, `+8`) and the fields that `kFields` in `statelog.cpp` lists. Victim `+0x120` state (4 idle, 5 carried, 6 bot-claimed/delivered, 7 roaming), `+0x200`/`+0x204` spawn spot array/count. Fire `+0x70` mode, `+0x7c` centre, `+0x128` intensity. The state log hashes all of this.
- **Fire spread** (`TrySpawnSpreadFire`): needs the fire's visual extents over a constant and `g_gameTimeMs >= fire+0x124`, then rolls against its strength. Fire strength is the Chebyshev distance from the player.
- **Level changes** all go through `GameSession::RequestLevelChange 0x42a260` (thiscall: map String, hose map String). The frame loop loads the BSP later (`LoadLevel`).
- **`loadmap <map>`** (a script verb) works in a level; from the menus it crashes (no active profile, null `TLevelInfo`). After `loadmap` the mission timer is not the level's (Bank showed ~45,000 s): the timer comes from the menu's `TLevelInfo`.
- **The missions** are in `Data\ResDefs\thegame.lev`, in order. A mission can have several parts (`boat_a`, then `boat_b`). A career's profile stores the number of the last finished mission in the list (`LevelIndex`, read at `0x425d50` and written at `0x424dc0`), so another list would move every career; `missions.cpp` converts the number between the game's own list and the one in use.
- **Mission rules** live in `PlayerRescueEnt`: timer `+0x343c` = level time × difficulty factor, O₂ `+0x3450`, burn `+0x3538`, rescued `+0x352c`, total `+0x3528`, RescueBot enabled `+0x3424`.
- **Victim spawns:** `VictimRescueEnt::SpawnAtSpot 0x45d5b0` picks a spot with the RNG; at `0x45d717` (`mov ecx,ebp; call SnapToFloor 0x49da00`) the position is set and not yet snapped. FDNYDeterministic hooks there to pin spots.
- **RescueBot:** `TryStartRescue 0x455230` is the only way a bot claims a victim; `RescueBot::Construct` sets `enabled` with `mov byte [esi+0x18],1` at `0x4514f0` (imm8 at `0x4514f3`).

## Menus ✅

- The menus read the mouse through GameControls (`MOUSE_X`/`MOUSE_Y` axes, `MOUSE_LB`/`MOUSE_RB`), not window messages: `0x42d900` stores `(int)GetAxis("MOUSE_X")` in the UI object's `+0x288`, then adds the previous position and clamps.
- The menus are a 640×480 block centred on the screen: `MenuManager::Init 0x42dec0` clamps the cursor to `[W/2−320, W/2+320] × [H/2−240, H/2+240]` from the screen metrics at `0x4ffad8`/`0x4ffadc`, then sets those to 640×480 for the menu sprites. Cursor positions are screen pixels: at 1024×768 add (192, 144) to the coordinates below.
- Screens (coordinates within the menu block): warning "Click to continue..." (495, 465); main menu "game" (97, 457), "scores", "options", "exit" along the bottom; career rows at y = 110 + 55·i for the six firefighters (name at x≈200, difficulty label at x≈437, delete at x≈508); briefing "GO!" (575, 450), "back", "options".
- Clicking a difficulty label cycles normal → hard → easy. Fresh profiles all start at Training, normal.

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
- `GameControls::WasReleased 0x438620(this, &name)` (vtable `+8`), called once: `PlayerRescueEnt::UpdateLocomotionAndTools` asks it for `ACTION` to stop the hose. Unhooked, a playback never saw the release and kept spraying (extra RNG draws from the release frame on).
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

**Default bindings** (`GameControls::Construct`): W/A/S/D and arrows move, C / Ctrl crouch, Shift / Space use, 1–3 select axe / extinguisher / goggles, **left mouse = ACTION**, **right mouse = JUMP** (codes 0x103/0x105: mouse buttons). DIK codes: W 0x11, A 0x1e, S 0x1f, D 0x20, C 0x2e, Space 0x39.

**Window messages** (`Engine_WndProc 0x4996c0`). Keys and text go to the UI as window messages; the mouse is also read from GameControls (see Menus):
- `WM_KEYDOWN` → `FUN_00498fc0` (UI `+0x70`, otherwise app vt+0x24)
- `WM_KEYUP` → `FUN_00499040`
- `WM_CHAR` → `FUN_00499070` (text entry; `GetAsyncKeyState(VK_LCONTROL/RCONTROL/MENU)` for modifiers)
- Mouse messages `0x200..0x208` (move, buttons, wheel) store the x/y in the engine (`+0x54..+0x60`) and call `FUN_004990d0`, the UI mouse handler, with **absolute client coordinates** (640×480).

`FUN_00439330` re-centers the cursor with `SetCursorPos(200,200)` (mouse capture).

**TAS consequences:**
- Gameplay controls are injected at the GameControls level (IsDown/WasPressed/GetAxis by name). That's independent of bindings.
- Raw DirectInput data and real window input messages are blocked during playback.
- Keys are injected as window messages at the start of each frame (field-8 `key`, `kdown`, `kup`, `char`); the menu mouse goes through the `MOUSE_*` controls (`mouse`, `click`, `mdown`, `mup`).
- `WM_ACTIVATEAPP` has to be filtered, or the game pauses when it loses focus.

## Player ✅

- `Player_ctor 0x453d50` and `Player_dtor 0x453ae0`. The vtable is `0x4e1c48`, and the size is around 0x3580.
- Current player: `*(TPlayer**)(*(int*)0x503a78 + 0x30)`. It is NULL in menus.
- Player `+0x140` is a sub-object with vtable `0x4e1c40`. Its update is at `0x452570` (not defined as a function in Ghidra yet; it starts with an SEH prologue). It handles look and movement:
  - **yaw** = `float @ player+0x3434` (sub-object `+0x32f4`), with `+= GetAxis("STEER_YAW")` ✅
  - **pitch** = `float @ player+0x3430` (sub-object `+0x32f0`), with `+= GetAxis("STEER_PITCH")` ✅
  - Both are wrapped into `[-360, 360]` (constants at `0x4e1c20`/`0x4e1c24`), in **degrees**. ✅ At runtime: yaw 90 faces +X and −90 faces −X; pitch positive looks up (a recording reached −70, so it is not clamped to ±45). Yaw grows to the left.
  - A turn of more than 360° leaves the angle outside the range by a whole turn, so an angle alone doesn't say how it was reached: the recorder checks that playback's turn gives the same bits.
  - `+0x18c` (sub-object `+0x4c`) is the player state (3 means a ladder/special state is set by `0x4e0af0` control; 6 is another).
- ✅ **Position:** `vec3 @ player+0x4c`, y up (a jump raises `+0x50`). Also (FDNYCore): velocity `+0xfc` (units/s), mins/maxs `+0x78`/`+0x84`, on-ground `+0x12c`, state `+0x18c`, safe/checkpoint `+0x3400`, mission time left `+0x343c`, O₂ `+0x3450`, burn `+0x3538`, tool slot `+0x357c`, hint UI `+0x5f4`.
- The player pointer at `game+0x30` is **not NULL in the menus** (it holds small values like `0x2F`), so check the vtable (`0x4e1c48`) before using it.
- `Hose_UpdateAim 0x466780`: when the hose is in use, the aim uses its own relative pitch/yaw at `player+0x230/+0x234` (clamped). Those come from the same STEER axes.

## Game flow and saves

- **Saves** are player *profiles*, not mid-level saves: `PlayerProfiles_Load 0x425090` reads `Saves\player%i.rb` for each built-in firefighter name (the table at `0x4ff460`, e.g. "Blade Jackson"). They hold career progress and difficulty (`DifficultyLevel`, `easy`/`normal`/`hard`).
  - So hltas `save`/`load` frames have no equivalent.
  - The start state is **boot + the profile files**.
- **Level loading:**
  - `EverGame_Update` checks the `+0x68c` pending flag and calls `EverGame_LoadLevel 0x42ab00(this, levelDesc)`.
  - That logs `TEverGame: Loading level "<name>"` and loads `Data\Maps\<name>.bsp`.
  - `FUN_0042f500` also calls it.
- A deterministic run starts at the first engine frame after boot (`load_command menu`), and the script drives the menus itself, or `newgame`/`map` drive them (FDNYTAS.md).
- Sessions redirect `Saves\` to `tas\_session_saves\` (fresh, or copied from a folder beside the script or in `tas\profiles\`), because the game rewrites the profiles while playing.

## Runtime notes

- **Display:** the D3D driver fails ("Failed to initialize main window") on current Windows without a wrapper; dgVoodoo2 (`DDraw.dll`, `D3DImm.dll`, `dgVoodoo.conf` with `FullScreenMode=false`) works.
- **Video mode:** `MainWindow::Init 0x4998b0` picks the mode by the names in the `[VIDEO]` cvars (`Mode` String* at `0x502a8c`, `Driver` at `0x502a88`, from `FDNYFireFighter.cfg`) with `DisplayModeList::FindModeByNames`. Sessions set `Mode` to `1024x768` first (`String::AssignCStr 0x401d80`, thiscall). `Drivers\D3DDrv.dll` is the only module that changes the display mode (DirectDraw `SetDisplayMode`), which dgVoodoo turns into a window; `ChangeDisplaySettings*` calls are blocked anyway.
- The driver still sizes its window to the desktop with `SetWindowPos`/`GetSystemMetrics`; `Windowed=1` keeps it at a 1024×768 client area (only calls from the game's main thread are changed: DXGI calls from other threads must pass, or the game deadlocks).
- **Intro movies** (`PlayMovie 0x485650`, DirectShow, full screen) change the desktop resolution; `SkipIntro=1` sets `0x5030c4`.
- **Focus:** `Engine_MessageLoop` handles `WM_ACTIVATEAPP(0)` itself (`0x49947e`, before dispatch) and blocks in `GetMessage`; sessions filter it at `PeekMessageA`.
- **Frame hook:** `Engine_TickFrame` runs once per engine frame; one `Engine_RenderFrame` follows each tick.

## Open items
- Confirm level loads don't depend on `Sleep` or real time (fmod stream preloading). Three-run checks on Training and Bank (menus, `loadmap`, fire spread) are identical so far.
- FDNYCore saw entities land in different list positions in some replays (suspected: `EntityHandleTable` slot reuse). Not seen from a fresh boot; the world hash would show it.
