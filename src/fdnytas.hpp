#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#include <cstdint>
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>

#define FDNYTAS_VERSION "0.6.0"

// ---------------------------------------------------------------------------
// Game addresses (FDNYFirefighter.exe v2.03, fixed image base 0x400000).
// See RE_NOTES.md for how each was found.
// ---------------------------------------------------------------------------
namespace addr {
	constexpr uintptr_t Engine_TickFrame      = 0x49a310; // thiscall(engine)
	constexpr uintptr_t Engine_RenderFrame    = 0x499e60; // thiscall(engine)
	constexpr uintptr_t Engine_WndProc        = 0x4996c0; // stdcall WNDPROC
	constexpr uintptr_t MainWindow_Init       = 0x4998b0; // fastcall(this): creates the window, picks the video mode
	constexpr uintptr_t AutoPickDefaultMode   = 0x48f0e0; // fastcall(DisplayModeList*) -> ModeEntry*
	constexpr uintptr_t VideoModeName         = 0x502a8c; // String*: [VIDEO] Mode cvar ("640x480")
	constexpr uintptr_t String_AssignCStr     = 0x401d80; // thiscall(String** slot, const char*)
	constexpr uintptr_t GameControls_IsDown   = 0x438480; // thiscall(ctrls, String*) -> bool
	constexpr uintptr_t GameControls_WasPressed = 0x438550; // thiscall(ctrls, String*) -> bool
	constexpr uintptr_t GameControls_WasReleased = 0x438620; // thiscall(ctrls, String*) -> bool; the hose/tools (ACTION)
	constexpr uintptr_t GameControls_GetAxis  = 0x4386f0; // thiscall(ctrls, String*) -> float (ST0)
	constexpr uintptr_t MT_Seed               = 0x404b50; // cdecl(uint)
	constexpr uintptr_t GameClock_Reset       = 0x42c1a0; // thiscall(clock)
	constexpr uintptr_t SoundPlay_RandCall    = 0x4a0d21; // call MT_GenFloat01 inside SoundSystem_Play
	constexpr uintptr_t MT_GenFloat01         = 0x404ac0;

	constexpr uintptr_t MoviesDisabled = 0x5030c4; // byte: PlayMovie 0x485650 returns at once
	constexpr uintptr_t pUI = 0x502b18;          // menu/UI object: +0x288/+0x28c cursor x/y, +0x290/+0x294 previous
	constexpr uintptr_t pSession = 0x502aac;     // GameSession*: +0x64 entity list head, +0x6f0 game state (FDNYCore)
	constexpr uintptr_t ScriptEngine = 0x502fb0;  // static ScriptEngine (FDNYCore console.cpp)
	constexpr uintptr_t ScriptEngine_ExecLine = 0x470f10; // thiscall(engine, String by value), RET 4
	constexpr uintptr_t String_FromCStr = 0x402790;       // thiscall(String* slot, const char*), RET 4
	constexpr uintptr_t PlayerInfo_ReadBlock = 0x425d50;  // thiscall(TPlayerInfo*, reader&)
	constexpr uintptr_t PlayerInfo_WriteBlock = 0x424dc0; // thiscall(TPlayerInfo*, writer&)
	constexpr uintptr_t CRT_malloc = 0x4b7dd1;            // called by operator new 0x4a5a84
	constexpr uintptr_t Player_Vel = 0xfc, Player_TimeLeft = 0x343c, Player_Rescued = 0x352c;
	constexpr uintptr_t pGame        = 0x503a78; // TGame*; +0x30 = current player
	constexpr uintptr_t GameClock    = 0x502ab8;
	constexpr uintptr_t ClockElapsed = 0x502afc; // int ms
	constexpr uintptr_t FrameDt      = 0x502b04; // float s
	constexpr uintptr_t MT_State     = 0x501a28; // uint32[624]
	constexpr uintptr_t MT_Left      = 0x4ff370; // int

	constexpr uint32_t  Player_vtable = 0x4e1c48;
	constexpr uintptr_t Player_Pos   = 0x4c;     // vec3 (to be confirmed)
	constexpr uintptr_t Player_Pitch = 0x3430;   // float degrees
	constexpr uintptr_t Player_Yaw   = 0x3434;   // float degrees

	constexpr uintptr_t Genesis_holdrand_rva = 0xaabdc;
}

// ---------------------------------------------------------------------------
// util.cpp: log, config, IAT patching, paths
// ---------------------------------------------------------------------------
void Log(const char* fmt, ...);
std::wstring GameDir();                 // folder of the exe, with trailing backslash
std::string  GameDirA();
std::string  ResolvePath(const std::string& p); // relative -> game dir
std::string  NewRecording();                    // the file for a recording that starts now, in a folder of its own
std::string  ScriptToPlay();                    // the ini's, or the last recording if that isn't there
bool PatchIAT(HMODULE module, const char* dll, const char* func, void* hook, void** orig);
void WriteCall(uintptr_t at, void* target);

struct Config {
	std::string script = "tas\\run.fdnytas";
	std::string recordFolder = "tas\\recordings"; // each recording gets a folder in it
	std::string lastRecording;                       // played while there is no script
	std::string recordFrametime = "0.017";
	unsigned recordSeed = 0;      // 0 = derive from the clock
	bool overlay = true;
	bool stateLog = true;
	bool titleStatus = true;
	std::string recordLoad = "menu"; // load_command for recordings: menu, or load <profile set>
	std::vector<std::string> speedrun; // [speedrun] as script commands: for normal play, and a recording's first framebulk
	bool skipHose = true;    // leave out the missions with the fire truck
	bool zeroHeap = true;   // sessions zero new heap blocks (uninitialised game fields)
	bool skipIntro = true;
	bool windowed = false;        // turn the game's full-desktop popup into a normal window (with dgVoodoo windowed)
	int vkPause = VK_F5, vkAdvance = VK_F6, vkResume = VK_F7, vkFastForward = VK_F8;
	int vkPlay = VK_F9, vkRecord = VK_F11;
	int vkFF2 = VK_F1, vkFF5 = VK_F2, vkFF10 = VK_F3; // fast-forward 2x/5x/10x toggles
};
extern Config g_cfg;
void LoadConfig();

// ---------------------------------------------------------------------------
// clock.cpp: virtual clock
// ---------------------------------------------------------------------------
namespace vclock {
	void InstallIATHooks();               // exe, Genesis.dll, D3DDrv.dll
	void Activate(uint32_t startMs);      // switch game modules to virtual time
	void Deactivate();
	bool Active();
	void Advance(double seconds);         // with ms rounding accumulator
	uint32_t NowMs();
	void SetFastForward(bool ff);
}

// ---------------------------------------------------------------------------
// game.cpp: game hooks, input injection, overlay, hotkeys
// ---------------------------------------------------------------------------
enum class Mode { NONE, PLAYBACK, RECORDING };

// Everything the TAS supplies to the game for one frame.
struct FrameInput {
	std::unordered_set<std::string> held;     // GameControls_IsDown names
	std::unordered_set<std::string> pressed;  // GameControls_WasPressed names (explicit)
	std::unordered_set<std::string> released; // GameControls_WasReleased names (explicit; "!name" = not released)
	std::unordered_map<std::string, float> axes; // GameControls_GetAxis answers; STEER_* only without an angle or a player to turn
	bool mousePresent = false;                // menu cursor target (UI coordinates)
	int mouseX = 0, mouseY = 0;
	bool yawPresent = false, pitchPresent = false;
	float yaw = 0, pitch = 0;
	struct Msg { UINT msg; WPARAM wp; LPARAM lp; };
	std::vector<Msg> messages;                // window messages injected before the frame
};

namespace game {
	void InstallHooks();
	void OnDirectInputCreated(void* di);
	void* Player();
	bool UICursor(int& x, int& y);
	int GameState();                         // GameSession+0x6f0: 1 in level, 2/3 loading, 0 menu; -1 no session
	void ExecGameLine(const std::string& line); // queue a line for the game's script engine (console verbs); one runs per frame           // previous-frame menu cursor (false if no UI)                          // nullptr in menus
	HWND Window();
	uint32_t FrameCount();
	uint32_t TickCount();                    // like FrameCount, but also counts outside of sessions
	Mode CurrentMode();
	void SeedRNG(unsigned gameSeed, int64_t engineSeed);
	void ResetGameClock();
	void Relaunch(Mode mode, const std::string& file);
	void SetStatus(const std::string& s);   // extra overlay line
	float Wrap180(float angle);             // the short way round
}

// ---------------------------------------------------------------------------
// tas.cpp: playback (ported from BunnymodXT HwDLL), recorder.cpp, statelog.cpp
// ---------------------------------------------------------------------------
namespace tas {
	bool Load(const std::string& path, std::string& err);
	void SetStartFramebulk(size_t n); // resume after a reset frame
	void Start();                // called at the first engine frame of the session
	std::string ScriptPath();
	bool Running();
	bool NextFrame(FrameInput& out, double& frametime); // false = script finished
	size_t CurrentFramebulk();
	size_t TotalFramebulks();
	unsigned CurrentRepeat();
	bool PauseRequested();       // a `pause` command was hit this frame
	std::string DemoName();
	unsigned GameSeed();
	int64_t EngineSeed();
	std::string Frametime0();
	std::string ReadStartCommand(const std::string& path, const std::string& name); // from the first framebulk's commands, before Load
}

namespace recorder {
	void Start(const std::string& path, const std::string& frametime, unsigned seed, int64_t engineSeed);
	bool Active();
	void BeginFrame();                         // clear the per-frame capture
	void OnIsDown(const std::string& name, bool v);
	void OnWasPressed(const std::string& name, bool v);
	void OnWasReleased(const std::string& name, bool v);
	void OnAxis(const std::string& name, float v, float base, bool basePresent);
	void OnMessage(UINT msg, WPARAM wp, LPARAM lp);
	void EndFrame();
	void Stop();                               // write the file
	size_t Frames();
}

// reloc.cpp: address maps for the decomp project's moved exe and DLLs (FDNYTAS_MAP).
// Without a map every function returns the original address (or 0 for "no second copy").
namespace reloc {
	bool Load(const std::string& list, std::string& error);
	bool Active();
	bool HasExe();                                    // the map covers the exe
	void DropExe();                                   // the exe is the retail one: ignore its section
	size_t Count();
	uintptr_t Reloc(uintptr_t old);                   // exe: the old address's new place, or 0
	uintptr_t RelocRva(HMODULE m, uintptr_t rva);     // a DLL's retail RVA -> its new address (as loaded), or 0
	uintptr_t Moved(uintptr_t old, const char* what); // exe: a second copy to patch, or 0 (logs why it can't)
	uintptr_t MovedRva(HMODULE m, uintptr_t rva, const char* what); // the same for a DLL
	uintptr_t At(uintptr_t old);                      // exe code or data: where it is now (the original if unmapped)
	uintptr_t Kept(uintptr_t old);                    // exe: the original copy, or 0 when the map says it is replaced
	bool Live(uintptr_t at, size_t n = 1);            // code is there to patch (always true without a map)
}

namespace speedrun {
	bool SetRescueBot(bool enabled);
	std::string SetSpawns(const std::string& map, const std::string& list); // error message or ""
	void Run(const std::vector<std::string>& commands);
	extern const std::vector<std::pair<std::string, std::string>> fixedVictims; // map, spots
}

namespace missions {
	// Decides which missions the game gets: those of a list ("a,b,c"), or all, perhaps
	// without those with the fire truck. Call before the game reads anything.
	void Prepare(const std::string& list, bool skipHose);
	std::string List();                         // the ones in use
	std::string Check(const std::string& list); // error message or ""
}

namespace siminput {
	bool Load(const std::string& path);
	bool Active();
	bool EndRequested();
	void BeginFrame(unsigned frame);
	HRESULT Fill(bool keyboard, DWORD cb, void* data, DWORD* inOut);
}

namespace profiles {
	// Redirect Saves\ to a fresh per-session folder (filled for `load_command load <name>`
	// from <name>\ beside the script or tas\profiles\<name>\). Call before the game reads
	// its profiles and settings. For a recording it also puts copies of them into its folder.
	constexpr const char* kRecordedProfiles = "Saves"; // of a recording, beside its script
	bool Prepare(Mode mode, const std::string& file, std::string& loadName);
}

namespace statelog {
	void Open(const std::string& path);
	void Frame(uint32_t frame);
	void Close();
}

// Key name <-> virtual-key mapping (used by ini hotkeys and the `key` commands).
int VKFromName(const std::string& name);
std::string NameFromVK(int vk);

// SHA-1 of a file, and of the game data that decides how a run goes: everything in
// Data\ResDefs, and the names and sizes of the levels.
std::string FileSha1(const std::string& path);
std::string DataSha1();
