// Game hooks: frame boundary, window messages, GameControls, DirectInput, sound RNG,
// overlay, hotkeys and session control.
#include "fdnytas.hpp"
#include <MinHook.h>
#include <cmath>
#include <cstdio>

namespace {

// ---- originals ----
using TickFrame_t = void(__fastcall*)(void* self, void* edx);
using RenderFrame_t = void(__fastcall*)(void* self, void* edx);
using Control_t = bool(__fastcall*)(void* self, void* edx, void* name);
using Axis_t = float(__fastcall*)(void* self, void* edx, void* name);
using EndFrame_t = int(__cdecl*)(void* engine);
using Printf_t = int(__cdecl*)(void* engine, int x, int y, const char* fmt, ...);
using CreateDevice_t = HRESULT(__stdcall*)(void* self, const GUID& guid, void** out, void* outer);
using GetDeviceData_t = HRESULT(__stdcall*)(void* self, DWORD cb, void* data, DWORD* inOut, DWORD flags);

TickFrame_t o_TickFrame;
RenderFrame_t o_RenderFrame;
WNDPROC o_WndProc;
Control_t o_IsDown, o_WasPressed;
Axis_t o_GetAxis;
EndFrame_t o_EndFrame;
Printf_t p_Printf;
CreateDevice_t o_CreateDevice;
GetDeviceData_t o_GetDeviceData;
decltype(&::GetAsyncKeyState) o_GetAsyncKeyState;
decltype(&::GetForegroundWindow) o_GetForegroundWindow;

// ---- session state ----
Mode s_mode = Mode::NONE;
Mode s_pendingMode = Mode::NONE;
std::string s_pendingFile;
bool s_lateHooksDone;
HWND s_hwnd;
uint32_t s_frame;           // frames run in this session
bool s_paused;
bool s_advance;             // run one frame while paused
bool s_fastForward;
bool s_skipRender;
bool s_injecting;           // our own window messages are being delivered
double s_frametime = 0.017;
LARGE_INTEGER s_qpf, s_nextFrameQpc;
std::string s_status;
DWORD s_statusUntil;

FrameInput s_in;            // playback input for the current frame
std::unordered_set<std::string> s_prevHeld;
bool s_yawCached, s_pitchCached;
float s_yawDelta, s_pitchDelta;

bool s_keyWasDown[256];

// ---- helpers ----
const char* ControlName(void* name)
{
	auto buf = *reinterpret_cast<uintptr_t*>(name);
	return buf ? reinterpret_cast<const char*>(buf + 0xc) : "";
}

float Wrap180(float a)
{
	while (a > 180.f) a -= 360.f;
	while (a <= -180.f) a += 360.f;
	return a;
}

bool Playing() { return s_mode == Mode::PLAYBACK; }

uint32_t s_audioRng = 0x12345678;
float __cdecl AudioRandFloat()
{
	// Separate generator for the random start offset of looping sounds, so audio
	// timing (fmod's mixer thread) can no longer consume the game RNG.
	s_audioRng = s_audioRng * 1664525u + 1013904223u;
	return (s_audioRng >> 8) * (1.0f / 16777216.0f);
}

void EndSession(const char* why)
{
	if (s_mode == Mode::NONE)
		return;
	Log("Session ended after %u frames: %s", s_frame, why);
	if (s_mode == Mode::RECORDING)
		recorder::Stop();
	statelog::Close();
	vclock::Deactivate();
	s_mode = Mode::NONE;
	s_paused = false;
	game::SetStatus(why);
}

void StartSession(Mode mode, const std::string& file)
{
	unsigned seed = 0;
	int64_t engineSeed = 0;
	std::string log;
	if (mode == Mode::PLAYBACK) {
		std::string err;
		if (!tas::Load(file, err)) {
			Log("Could not load %s: %s", file.c_str(), err.c_str());
			game::SetStatus("Script error: " + err);
			return;
		}
		seed = tas::GameSeed();
		engineSeed = tas::EngineSeed();
		// Restarted by a reset frame: carry on after it, with its engine seed.
		char resume[64];
		if (GetEnvironmentVariableA("FDNYTAS_RESUME", resume, sizeof(resume))) {
			SetEnvironmentVariableA("FDNYTAS_RESUME", nullptr);
			unsigned long long bulk = 0;
			long long resumeSeed = 0;
			sscanf(resume, "%llu,%lld", &bulk, &resumeSeed);
			tas::SetStartFramebulk((size_t)bulk);
			engineSeed = resumeSeed;
			Log("Resuming at framebulk %llu after a reset frame", bulk + 1);
		}
		auto demo = tas::DemoName();
		log = "tas\\" + (demo.empty() ? std::string("state") : demo) + ".log";
	} else {
		seed = g_cfg.recordSeed ? g_cfg.recordSeed : (GetTickCount() ^ 0x5eed);
		engineSeed = seed;
		auto name = file.substr(file.find_last_of("\\/") + 1);
		log = "tas\\" + name.substr(0, name.find_last_of('.')) + ".record.log";
	}

	s_mode = mode;
	s_frame = 0;
	s_paused = false;
	s_prevHeld.clear();
	timeBeginPeriod(1);
	vclock::Activate(0x10000);
	game::ResetGameClock();
	game::SeedRNG(seed, engineSeed);
	s_audioRng = 0x12345678;
	if (g_cfg.stateLog)
		statelog::Open(ResolvePath(log));
	QueryPerformanceCounter(&s_nextFrameQpc);

	if (mode == Mode::PLAYBACK) {
		tas::Start();
		Log("Playback of %s started (seed %u %lld)", file.c_str(), seed, (long long)engineSeed);
	} else {
		recorder::Start(ResolvePath(file), g_cfg.recordFrametime, seed, engineSeed);
		s_frametime = atof(g_cfg.recordFrametime.c_str());
		Log("Recording to %s started (frametime %s, seed %u)", file.c_str(), g_cfg.recordFrametime.c_str(), seed);
	}
}

bool KeyPressed(int vk)
{
	bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
	bool edge = down && !s_keyWasDown[vk & 0xff];
	s_keyWasDown[vk & 0xff] = down;
	return edge;
}

bool IsHotkey(int vk)
{
	return vk == g_cfg.vkPause || vk == g_cfg.vkAdvance || vk == g_cfg.vkResume
		|| vk == g_cfg.vkFastForward || vk == g_cfg.vkPlay || vk == g_cfg.vkRecord;
}

void PollHotkeys()
{
	bool focused = s_hwnd && GetForegroundWindow() == s_hwnd;
	if (!focused) {
		s_fastForward = false;
		return;
	}
	bool pause = KeyPressed(g_cfg.vkPause), advance = KeyPressed(g_cfg.vkAdvance);
	bool resume = KeyPressed(g_cfg.vkResume), play = KeyPressed(g_cfg.vkPlay);
	bool record = KeyPressed(g_cfg.vkRecord);
	s_fastForward = (GetAsyncKeyState(g_cfg.vkFastForward) & 0x8000) != 0;

	if (play) {
		if (s_mode == Mode::RECORDING)
			recorder::Stop();
		game::Relaunch(Mode::PLAYBACK, g_cfg.script);
	}
	if (record) {
		if (s_mode == Mode::RECORDING)
			EndSession("Recording saved");
		else
			game::Relaunch(Mode::RECORDING, g_cfg.recordFile);
	}
	if (s_mode == Mode::NONE)
		return;
	if (pause)
		s_paused = true;
	if (resume)
		s_paused = false;
	if (advance) {
		s_paused = true;
		s_advance = true;
	}
}

void Pace()
{
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	if (s_fastForward) {
		s_nextFrameQpc = now;
		return;
	}
	auto step = static_cast<LONGLONG>(s_frametime * s_qpf.QuadPart);
	if (now.QuadPart - s_nextFrameQpc.QuadPart > s_qpf.QuadPart / 4)
		s_nextFrameQpc = now; // fell far behind (loading): don't rush to catch up
	while (now.QuadPart < s_nextFrameQpc.QuadPart) {
		auto msLeft = (s_nextFrameQpc.QuadPart - now.QuadPart) * 1000 / s_qpf.QuadPart;
		Sleep(msLeft > 1 ? 1 : 0);
		QueryPerformanceCounter(&now);
	}
	s_nextFrameQpc.QuadPart += step;
}

void InjectMessages()
{
	if (!s_hwnd)
		return;
	s_injecting = true;
	for (auto& m : s_in.messages)
		o_WndProc(s_hwnd, m.msg, m.wp, m.lp);
	s_injecting = false;
}

std::string StatusLine()
{
	char buf[256];
	const char* mode = s_mode == Mode::PLAYBACK ? "PLAY" : s_mode == Mode::RECORDING ? "REC" : "idle";
	if (s_mode == Mode::PLAYBACK)
		snprintf(buf, sizeof(buf), "fdnytas %s  frame %u  bulk %u/%u (%u)%s%s", mode, s_frame,
			(unsigned)tas::CurrentFramebulk() + 1, (unsigned)tas::TotalFramebulks(), tas::CurrentRepeat(),
			s_paused ? "  PAUSED" : "", s_fastForward ? "  >>" : "");
	else if (s_mode == Mode::RECORDING)
		snprintf(buf, sizeof(buf), "fdnytas %s  frame %u  ft %s%s", mode, s_frame,
			g_cfg.recordFrametime.c_str(), s_paused ? "  PAUSED" : "");
	else
		snprintf(buf, sizeof(buf), "fdnytas %s", mode);
	return buf;
}

void UpdateTitle()
{
	if (!g_cfg.titleStatus || !s_hwnd)
		return;
	static DWORD last;
	DWORD now = GetTickCount();
	if (now - last < 100 && !s_paused)
		return;
	last = now;
	auto t = "FDNY Firefighter - " + StatusLine();
	if (!s_status.empty() && GetTickCount() < s_statusUntil)
		t += "  | " + s_status;
	SetWindowTextA(s_hwnd, t.c_str());
}

SHORT WINAPI h_GetAsyncKeyState(int vk)
{
	// The UI reads Ctrl/Alt this way. Nothing is held during playback.
	if (s_mode == Mode::PLAYBACK)
		return 0;
	return GetAsyncKeyState(vk);
}

HWND WINAPI h_GetForegroundWindow()
{
	// Keep the game convinced it has focus during a session.
	if (s_mode != Mode::NONE && s_hwnd)
		return s_hwnd;
	return GetForegroundWindow();
}

void InstallLateHooks()
{
	s_lateHooksDone = true;
	vclock::InstallIATHooks();
	PatchIAT(GetModuleHandleA(nullptr), "USER32.dll", "GetAsyncKeyState", (void*)h_GetAsyncKeyState, (void**)&o_GetAsyncKeyState);
	PatchIAT(GetModuleHandleA(nullptr), "USER32.dll", "GetForegroundWindow", (void*)h_GetForegroundWindow, (void**)&o_GetForegroundWindow);

	if (auto genesis = GetModuleHandleA("Genesis.dll")) {
		auto endFrame = GetProcAddress(genesis, "geEngine_EndFrame");
		p_Printf = reinterpret_cast<Printf_t>(GetProcAddress(genesis, "geEngine_Printf"));
		if (endFrame && p_Printf) {
			MH_CreateHook(endFrame, (void*)+[](void* engine) -> int {
				if (g_cfg.overlay && p_Printf) {
					int y = 2;
					if (s_mode != Mode::NONE) {
						p_Printf(engine, 2, y, "%s", StatusLine().c_str());
						y += 15;
					}
					if (!s_status.empty() && GetTickCount() < s_statusUntil)
						p_Printf(engine, 2, y, "fdnytas: %s", s_status.c_str());
				}
				return o_EndFrame(engine);
			}, (void**)&o_EndFrame);
			MH_EnableHook(endFrame);
			Log("Overlay hooked (geEngine_EndFrame %p)", endFrame);
		}
	}
}

// ---- hooks ----
void __fastcall h_TickFrame(void* self, void* edx)
{
	if (!s_lateHooksDone) {
		InstallLateHooks();
		if (s_pendingMode != Mode::NONE) {
			StartSession(s_pendingMode, s_pendingFile);
			s_pendingMode = Mode::NONE;
		}
	}

	PollHotkeys();
	UpdateTitle();

	if (s_mode == Mode::NONE) {
		s_skipRender = false;
		o_TickFrame(self, edx);
		return;
	}

	if (s_paused && !s_advance) {
		s_skipRender = true;
		Sleep(5);
		return;
	}
	s_advance = false;
	s_skipRender = false;
	vclock::SetFastForward(s_fastForward);

	bool pauseAfter = false;
	if (s_mode == Mode::PLAYBACK) {
		s_in = FrameInput();
		double ft = s_frametime;
		if (!tas::NextFrame(s_in, ft)) {
			EndSession("Playback finished");
			o_TickFrame(self, edx);
			return;
		}
		s_frametime = ft;
		pauseAfter = tas::PauseRequested();
	} else {
		recorder::BeginFrame();
	}

	Pace();
	s_yawCached = s_pitchCached = false;
	vclock::Advance(s_frametime);
	if (s_mode == Mode::PLAYBACK)
		InjectMessages();

	o_TickFrame(self, edx);

	if (s_mode == Mode::PLAYBACK)
		s_prevHeld = s_in.held;
	else if (s_mode == Mode::RECORDING)
		recorder::EndFrame();
	statelog::Frame(s_frame);
	++s_frame;
	if (pauseAfter)
		s_paused = true;
}

void __fastcall h_RenderFrame(void* self, void* edx)
{
	if (s_skipRender)
		return;
	o_RenderFrame(self, edx);
}

LRESULT CALLBACK h_WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	if (!s_hwnd && hwnd)
		s_hwnd = hwnd;
	if (s_injecting || s_mode == Mode::NONE)
		return o_WndProc(hwnd, msg, wp, lp);

	// Losing focus would pause the game clock and block in GetMessage.
	if (msg == WM_ACTIVATEAPP && !wp)
		return 0;
	bool key = msg >= WM_KEYDOWN && msg <= WM_DEADCHAR;
	bool mouse = msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST;
	if ((msg == WM_KEYDOWN || msg == WM_KEYUP) && IsHotkey((int)wp))
		return 0;
	if (s_mode == Mode::PLAYBACK && (key || mouse))
		return 0;
	if (s_mode == Mode::RECORDING && (key || mouse))
		recorder::OnMessage(msg, wp, lp);
	return o_WndProc(hwnd, msg, wp, lp);
}

bool __fastcall h_IsDown(void* self, void* edx, void* name)
{
	if (s_mode == Mode::PLAYBACK)
		return s_in.held.count(ControlName(name)) != 0;
	bool v = o_IsDown(self, edx, name);
	if (s_mode == Mode::RECORDING)
		recorder::OnIsDown(ControlName(name), v);
	return v;
}

bool __fastcall h_WasPressed(void* self, void* edx, void* name)
{
	if (s_mode == Mode::PLAYBACK) {
		std::string n = ControlName(name);
		if (s_in.pressed.count(n))
			return true;
		if (s_in.pressed.count("!" + n))
			return false;
		return s_in.held.count(n) && !s_prevHeld.count(n);
	}
	bool v = o_WasPressed(self, edx, name);
	if (s_mode == Mode::RECORDING)
		recorder::OnWasPressed(ControlName(name), v);
	return v;
}

float ViewAngle(uintptr_t off, bool& present)
{
	auto p = reinterpret_cast<uint8_t*>(game::Player());
	present = p != nullptr;
	return p ? *reinterpret_cast<float*>(p + off) : 0.f;
}

float __fastcall h_GetAxis(void* self, void* edx, void* name)
{
	std::string n = ControlName(name);
	bool isYaw = n == "STEER_YAW", isPitch = n == "STEER_PITCH";
	if (s_mode == Mode::PLAYBACK) {
		// Absolute yaw/pitch: return whatever turn takes the view to the target.
		// Every query in a frame gets the same value, like a real mouse delta.
		if (isYaw || isPitch) {
			bool& cached = isYaw ? s_yawCached : s_pitchCached;
			float& delta = isYaw ? s_yawDelta : s_pitchDelta;
			if (!cached) {
				cached = true;
				bool present;
				float base = ViewAngle(isYaw ? addr::Player_Yaw : addr::Player_Pitch, present);
				bool want = isYaw ? s_in.yawPresent : s_in.pitchPresent;
				float target = isYaw ? s_in.yaw : s_in.pitch;
				delta = (want && present) ? Wrap180(target - base) : 0.f;
			}
			return delta;
		}
		auto it = s_in.axes.find(n);
		return it == s_in.axes.end() ? 0.f : it->second;
	}
	float v = o_GetAxis(self, edx, name);
	if (s_mode == Mode::RECORDING) {
		bool present = false;
		float base = 0;
		if (isYaw)
			base = ViewAngle(addr::Player_Yaw, present);
		else if (isPitch)
			base = ViewAngle(addr::Player_Pitch, present);
		recorder::OnAxis(n, v, base, present);
	}
	return v;
}

HRESULT __stdcall h_GetDeviceData(void* self, DWORD cb, void* data, DWORD* inOut, DWORD flags)
{
	HRESULT hr = o_GetDeviceData(self, cb, data, inOut, flags);
	if (s_mode == Mode::PLAYBACK) {
		// Real keyboard/mouse never reach the game during playback.
		if (inOut)
			*inOut = 0;
		return 0; // DI_OK
	}
	return hr;
}

HRESULT __stdcall h_CreateDevice(void* self, const GUID& guid, void** out, void* outer)
{
	HRESULT hr = o_CreateDevice(self, guid, out, outer);
	if (SUCCEEDED(hr) && out && *out && !o_GetDeviceData) {
		void** vt = *reinterpret_cast<void***>(*out);
		if (MH_CreateHook(vt[10], (void*)h_GetDeviceData, (void**)&o_GetDeviceData) == MH_OK) {
			MH_EnableHook(vt[10]);
			Log("DirectInput GetDeviceData hooked (%p)", vt[10]);
		}
	}
	return hr;
}

template<typename T>
void Hook(uintptr_t at, T detour, T* orig, const char* name)
{
	auto st = MH_CreateHook(reinterpret_cast<void*>(at), (void*)detour, reinterpret_cast<void**>(orig));
	if (st == MH_OK)
		st = MH_EnableHook(reinterpret_cast<void*>(at));
	Log("hook %-24s %08X: %s", name, (unsigned)at, MH_StatusToString(st));
}

} // namespace

// ---------------------------------------------------------------------------
namespace game {

void InstallHooks()
{
	QueryPerformanceFrequency(&s_qpf);
	MH_Initialize();
	Hook(addr::Engine_TickFrame, (TickFrame_t)h_TickFrame, &o_TickFrame, "Engine_TickFrame");
	Hook(addr::Engine_RenderFrame, (RenderFrame_t)h_RenderFrame, &o_RenderFrame, "Engine_RenderFrame");
	Hook(addr::Engine_WndProc, (WNDPROC)h_WndProc, &o_WndProc, "Engine_WndProc");
	Hook(addr::GameControls_IsDown, (Control_t)h_IsDown, &o_IsDown, "GameControls_IsDown");
	Hook(addr::GameControls_WasPressed, (Control_t)h_WasPressed, &o_WasPressed, "GameControls_WasPressed");
	Hook(addr::GameControls_GetAxis, (Axis_t)h_GetAxis, &o_GetAxis, "GameControls_GetAxis");
	WriteCall(addr::SoundPlay_RandCall, (void*)AudioRandFloat);
	Log("Sound RNG call at %08X redirected", (unsigned)addr::SoundPlay_RandCall);

	// A session requested by a relaunch (see Relaunch).
	char mode[16] = {}, file[MAX_PATH] = {};
	if (GetEnvironmentVariableA("FDNYTAS_MODE", mode, sizeof(mode))) {
		GetEnvironmentVariableA("FDNYTAS_FILE", file, sizeof(file));
		s_pendingMode = !strcmp(mode, "play") ? Mode::PLAYBACK : !strcmp(mode, "record") ? Mode::RECORDING : Mode::NONE;
		s_pendingFile = file;
		Log("Pending session: %s %s", mode, file);
		SetEnvironmentVariableA("FDNYTAS_MODE", nullptr);
		SetEnvironmentVariableA("FDNYTAS_FILE", nullptr);
	}
}

void OnDirectInputCreated(void* di)
{
	if (!di || o_CreateDevice)
		return;
	void** vt = *reinterpret_cast<void***>(di);
	if (MH_CreateHook(vt[3], (void*)h_CreateDevice, (void**)&o_CreateDevice) == MH_OK) {
		MH_EnableHook(vt[3]);
		Log("IDirectInput8::CreateDevice hooked (%p)", vt[3]);
	}
}

void* Player()
{
	auto g = *reinterpret_cast<uint8_t**>(addr::pGame);
	return g ? *reinterpret_cast<void**>(g + 0x30) : nullptr;
}

HWND Window() { return s_hwnd; }
uint32_t FrameCount() { return s_frame; }
Mode CurrentMode() { return s_mode; }

void SeedRNG(unsigned gameSeed, int64_t engineSeed)
{
	reinterpret_cast<void(__cdecl*)(unsigned)>(addr::MT_Seed)(gameSeed);
	if (auto genesis = reinterpret_cast<uint8_t*>(GetModuleHandleA("Genesis.dll")))
		*reinterpret_cast<uint32_t*>(genesis + addr::Genesis_holdrand_rva) = static_cast<uint32_t>(engineSeed);
}

void ResetGameClock()
{
	reinterpret_cast<void(__fastcall*)(void*, void*)>(addr::GameClock_Reset)(reinterpret_cast<void*>(addr::GameClock), nullptr);
}

void Relaunch(Mode mode, const std::string& file)
{
	char pid[16];
	sprintf(pid, "%lu", GetCurrentProcessId());
	SetEnvironmentVariableA("FDNYTAS_MODE", mode == Mode::PLAYBACK ? "play" : "record");
	SetEnvironmentVariableA("FDNYTAS_FILE", file.c_str());
	SetEnvironmentVariableA("FDNYTAS_PARENT", pid);
	wchar_t exe[MAX_PATH];
	GetModuleFileNameW(nullptr, exe, MAX_PATH);
	std::wstring cmd = GetCommandLineW();
	STARTUPINFOW si = {sizeof(si)};
	PROCESS_INFORMATION pi = {};
	Log("Relaunching for %s %s", mode == Mode::PLAYBACK ? "playback of" : "recording to", file.c_str());
	if (!CreateProcessW(exe, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, GameDir().c_str(), &si, &pi)) {
		Log("CreateProcess failed: %lu", GetLastError());
		SetStatus("Relaunch failed");
		return;
	}
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	TerminateProcess(GetCurrentProcess(), 0);
}

void SetStatus(const std::string& s)
{
	s_status = s;
	s_statusUntil = GetTickCount() + 5000;
	Log("Status: %s", s.c_str());
}

} // namespace game
