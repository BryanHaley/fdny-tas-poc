// Game hooks: frame boundary, window messages, GameControls, DirectInput, sound RNG,
// overlay, hotkeys and session control.
#include "fdnytas.hpp"
#include <deque>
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

// [0]: the original copy; [1]: the moved exe's new copy (reloc.cpp). Each detour
// is instantiated per copy and calls its own copy's trampoline.
TickFrame_t o_TickFrame[2];
RenderFrame_t o_RenderFrame[2];
WNDPROC o_WndProc[2];
Control_t o_IsDown[2], o_WasPressed[2], o_WasReleased[2];
Axis_t o_GetAxis[2];
EndFrame_t o_EndFrame;
Printf_t p_Printf;
void(__cdecl* p_FillRect)(void* engine, const void* rect, const void* color);
int(__cdecl* o_SetDriverAndMode)(void* engine, void* driver, void* mode);
int s_screenWidth = 1024;
CreateDevice_t o_CreateDevice;
GetDeviceData_t o_GetDeviceData;
decltype(&::GetAsyncKeyState) o_GetAsyncKeyState;
decltype(&::GetForegroundWindow) o_GetForegroundWindow;

// ---- session state ----
Mode s_mode = Mode::NONE;
Mode s_pendingMode = Mode::NONE;
std::string s_pendingFile;
bool s_exitAtEnd;          // FDNYTAS_EXIT=1: quit when playback ends (test runs)
bool s_lateHooksDone;
HWND s_hwnd;
uint32_t s_frame;           // frames run in this session
uint32_t s_tick;            // and since the game started
bool s_paused;
bool s_advance;             // run one frame while paused
// Fast-forward. s_ffSpeed is the toggled level (F1/F2/F3 or FDNYTAS_FASTFORWARD=N);
// s_ffMax runs unpaced (F8 held, or FDNYTAS_FASTFORWARD=max). s_fastForward = either.
bool s_fastForward;
int s_ffSpeed = 1;
bool s_ffMax, s_ffMaxForced;
LARGE_INTEGER s_lastPresentQpc;
bool s_skipRender;
bool s_injecting;           // our own window messages are being delivered
double s_frametime = 0.017;
LARGE_INTEGER s_qpf, s_nextFrameQpc;
std::string s_status;
DWORD s_statusUntil;

FrameInput s_in;            // playback input for the current frame
HANDLE s_mainThread;
volatile DWORD s_lastFrameRealMs;
volatile bool s_watchdogReported;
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

// Debug aid: if a session frame takes over 3 s of real time, log where the main
// thread is (EIP and return addresses into the game) once.
DWORD WINAPI Watchdog(void*)
{
	for (;;) {
		Sleep(1000);
		auto request = GameDirA() + "fdnytas.dumpstack";
		bool requested = GetFileAttributesA(request.c_str()) != INVALID_FILE_ATTRIBUTES;
		if (requested)
			DeleteFileA(request.c_str());
		if (!requested) {
			if (s_mode == Mode::NONE || s_paused || s_watchdogReported || !s_mainThread)
				continue;
			if (GetTickCount() - s_lastFrameRealMs < 3000)
				continue;
			s_watchdogReported = true;
		}
		SuspendThread(s_mainThread);
		CONTEXT c = {};
		c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
		if (GetThreadContext(s_mainThread, &c)) {
			std::string trace;
			char buf[64];
			auto describe = [&](uint32_t v) {
				HMODULE m = nullptr;
				char name[MAX_PATH] = "?";
				if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)v, &m)) {
					GetModuleFileNameA(m, name, MAX_PATH);
					sprintf(buf, " %s+%X", strrchr(name, '\\') ? strrchr(name, '\\') + 1 : name, v - (uint32_t)m);
				} else
					sprintf(buf, " %08X", v);
				return std::string(buf);
			};
			trace = "EIP" + describe(c.Eip) + "; frames:";
			uint32_t ebp = c.Ebp;
			for (int i = 0; i < 24 && ebp; ++i) {
				uint32_t fr[2];
				if (!ReadProcessMemory(GetCurrentProcess(), (void*)ebp, fr, 8, nullptr))
					break;
				trace += describe(fr[1]);
				if (fr[0] <= ebp)
					break;
				ebp = fr[0];
			}
			trace += "; stack:";
			auto sp = reinterpret_cast<uint32_t*>(c.Esp);
			for (int i = 0; i < 256; ++i) {
				uint32_t v;
				if (!ReadProcessMemory(GetCurrentProcess(), sp + i, &v, 4, nullptr))
					break;
				HMODULE m;
				if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)v, &m))
					trace += describe(v);
				if (trace.size() > 900)
					break;
			}
			Log("WATCHDOG: frame %u stuck. %s", s_frame, trace.c_str());
		}
		ResumeThread(s_mainThread);
	}
}

void StartSession(Mode mode, const std::string& file)
{
	s_lastFrameRealMs = GetTickCount();
	unsigned seed = 0;
	int64_t engineSeed = 0;
	std::string log;
	if (mode == Mode::PLAYBACK) {
		std::string err;
		if (!tas::Load(file, err)) {
			Log("Could not load %s: %s", file.c_str(), err.c_str());
			game::SetStatus("Script error: " + err);
			if (s_exitAtEnd)
				TerminateProcess(GetCurrentProcess(), 2);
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
		log = file.substr(0, file.find_last_of('.')) + ".log"; // beside it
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
		|| vk == g_cfg.vkFastForward || vk == g_cfg.vkPlay || vk == g_cfg.vkRecord
		|| vk == g_cfg.vkFF2 || vk == g_cfg.vkFF5 || vk == g_cfg.vkFF10;
}

void PollHotkeys()
{
	bool focused = s_hwnd && GetForegroundWindow() == s_hwnd;
	if (!focused) {
		s_ffMax = s_ffMaxForced;
		s_fastForward = s_ffMax || s_ffSpeed > 1;
		return;
	}
	bool pause = KeyPressed(g_cfg.vkPause), advance = KeyPressed(g_cfg.vkAdvance);
	bool resume = KeyPressed(g_cfg.vkResume), play = KeyPressed(g_cfg.vkPlay);
	bool record = KeyPressed(g_cfg.vkRecord);
	s_ffMax = s_ffMaxForced || (GetAsyncKeyState(g_cfg.vkFastForward) & 0x8000) != 0;
	// F1/F2/F3: 2x/5x/10x; pressing the active level again returns to 1x.
	const int levels[3] = {2, 5, 10};
	const int keys[3] = {g_cfg.vkFF2, g_cfg.vkFF5, g_cfg.vkFF10};
	for (int i = 0; i < 3; ++i)
		if (KeyPressed(keys[i])) {
			s_ffSpeed = s_ffSpeed == levels[i] ? 1 : levels[i];
			game::SetStatus(s_ffSpeed > 1 ? "Fast-forward " + std::to_string(s_ffSpeed) + "x" : "Normal speed");
		}
	s_fastForward = s_ffMax || s_ffSpeed > 1;

	if (play) {
		if (s_mode == Mode::RECORDING)
			recorder::Stop();
		game::Relaunch(Mode::PLAYBACK, ScriptToPlay());
	}
	if (record) {
		if (s_mode == Mode::RECORDING)
			EndSession("Recording saved");
		else
			game::Relaunch(Mode::RECORDING, NewRecording());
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
	if (s_ffMax) {
		s_nextFrameQpc = now;
		return;
	}
	auto step = static_cast<LONGLONG>(s_frametime / s_ffSpeed * s_qpf.QuadPart);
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
		o_WndProc[o_WndProc[0] ? 0 : 1](s_hwnd, m.msg, m.wp, m.lp); // the copy the window class points at
	s_injecting = false;
}

std::string FastForwardLabel()
{
	if (s_ffMax)
		return "  >> max";
	if (s_ffSpeed > 1)
		return "  >> " + std::to_string(s_ffSpeed) + "x";
	return "";
}

std::string StatusLine()
{
	char buf[256];
	const char* mode = s_mode == Mode::PLAYBACK ? "PLAY" : s_mode == Mode::RECORDING ? "REC" : "idle";
	if (s_mode == Mode::PLAYBACK)
		snprintf(buf, sizeof(buf), "fdnytas %s  frame %u  bulk %u/%u (%u)%s%s", mode, s_frame,
			(unsigned)tas::CurrentFramebulk() + 1, (unsigned)tas::TotalFramebulks(), tas::CurrentRepeat(),
			s_paused ? "  PAUSED" : "", FastForwardLabel().c_str());
	else if (s_mode == Mode::RECORDING)
		snprintf(buf, sizeof(buf), "fdnytas %s  frame %u  ft %s%s%s", mode, s_frame,
			g_cfg.recordFrametime.c_str(), s_paused ? "  PAUSED" : "", FastForwardLabel().c_str());
	else
		snprintf(buf, sizeof(buf), "fdnytas %s", mode);
	return buf;
}

// A red dot and the number of frames so far, in the upper right corner
void DrawRecording(void* engine)
{
	const int kRadius = 7, kDigits = 7, kDigitWidth = 9, kRight = 10, kTop = 6;
	int left = s_screenWidth - kRight - kDigits * kDigitWidth, x = left - 2 * kRadius, y = kTop + kRadius;
	struct { float r, g, b, a; } red = {230, 20, 20, 255};
	for (int line = -kRadius; line <= kRadius && p_FillRect; ++line) {
		int half = (int)(sqrt((kRadius + 0.5) * (kRadius + 0.5) - line * line) + 0.5);
		int rect[4] = {x - half, x + half, y + line, y + line + 1}; // left, right, top, bottom
		p_FillRect(engine, rect, &red);
	}
	// The font's digits are not all as wide, so each has its place
	char text[16];
	snprintf(text, sizeof(text), "%0*u", kDigits, s_frame);
	for (int i = 0; text[i]; ++i)
		p_Printf(engine, left + i * kDigitWidth, kTop, "%c", text[i]);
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
	// The UI reads Ctrl/Alt this way as a key is typed. A script can't say so: nothing is held.
	if (s_mode != Mode::NONE)
		return 0;
	return GetAsyncKeyState(vk);
}

BOOL WINAPI h_PeekMessageA(MSG* msg, HWND wnd, UINT min, UINT max, UINT remove)
{
	BOOL r = PeekMessageA(msg, wnd, min, max, remove);
	// Engine_MessageLoop checks for WM_ACTIVATEAPP(FALSE) itself, before dispatching,
	// and then pauses the clock and blocks in GetMessage until focus returns.
	if (r && s_mode != Mode::NONE && msg->message == WM_ACTIVATEAPP && !msg->wParam)
		msg->message = WM_NULL;
	return r;
}

HWND WINAPI h_GetForegroundWindow()
{
	if (GetEnvironmentVariableA("FDNYTAS_NOPRESENT", nullptr, 0))
		return s_hwnd ? s_hwnd : GetForegroundWindow();
	// Keep the game convinced it has focus during a session.
	if (s_mode != Mode::NONE && s_hwnd)
		return s_hwnd;
	return GetForegroundWindow();
}

// D3DDrv's Main_ShowBackBuffer (RVA 0x4400) flips the back buffer to the screen and
// waits for the display's refresh, which held fast-forward to ~60 fps. In fast-forward
// every frame is still simulated and drawn, but only ~60 a second are presented. The
// flip comes after the game is done with the frame, so the game cannot depend on it.
using ShowBackBuffer_t = int(__cdecl*)();
ShowBackBuffer_t o_ShowBackBuffer[2]; // the retail copy, a rebuilt D3DDrv's new one

// FDNYTAS_SHOTS="100,200,...": saves the finished picture of those frames as tas\shot_<frame>.bmp,
// to compare what two builds of the game draw.
void* s_engine;
void TakeShot()
{
	static const std::string frames = [] {
		char list[8192];
		DWORD n = GetEnvironmentVariableA("FDNYTAS_SHOTS", list, sizeof(list));
		return n && n < sizeof(list) ? "," + std::string(list, n) + "," : std::string();
	}();
	static const auto shot = reinterpret_cast<int(__cdecl*)(void*, const char*)>(GetProcAddress(GetModuleHandleA("Genesis.dll"), "geEngine_ScreenShot"));
	if (s_mode == Mode::NONE || frames.empty() || !shot || !s_engine || frames.find("," + std::to_string(s_frame) + ",") == std::string::npos)
		return;
	char name[64];
	snprintf(name, sizeof(name), "tas\\shot_%05u.bmp", s_frame);
	if (!shot(s_engine, name))
		Log("No picture of frame %u", s_frame);
}

template<int C>
int __cdecl h_ShowBackBuffer()
{
	TakeShot();
	static const bool hidden = GetEnvironmentVariableA("FDNYTAS_NOPRESENT", nullptr, 0) != 0;
	if (s_mode != Mode::NONE && s_fastForward && hidden)
		return 1;
	if (s_mode != Mode::NONE && s_fastForward) {
		LARGE_INTEGER now;
		QueryPerformanceCounter(&now);
		if (now.QuadPart - s_lastPresentQpc.QuadPart < s_qpf.QuadPart / 60)
			return 1;
		s_lastPresentQpc = now;
	}
	return o_ShowBackBuffer[C]();
}

void InstallLateHooks()
{
	s_lateHooksDone = true;
	vclock::InstallIATHooks();
	PatchIAT(GetModuleHandleA(nullptr), "USER32.dll", "GetAsyncKeyState", (void*)h_GetAsyncKeyState, (void**)&o_GetAsyncKeyState);
	PatchIAT(GetModuleHandleA(nullptr), "USER32.dll", "PeekMessageA", (void*)h_PeekMessageA, nullptr);
	PatchIAT(GetModuleHandleA(nullptr), "USER32.dll", "GetForegroundWindow", (void*)h_GetForegroundWindow, (void**)&o_GetForegroundWindow);

	if (auto d3d = reinterpret_cast<uint8_t*>(GetModuleHandleA("D3DDrv.dll"))) {
		// Signature: the flip result check "cmp eax, DDERR_SURFACELOST" at +0x29. In each
		// copy that is there: the retail one, and a rebuilt D3DDrv's (FDNYTAS_MAP).
		static const uint8_t sig[] = {0x3d, 0xc2, 0x01, 0x76, 0x88};
		uintptr_t copies[2] = {reinterpret_cast<uintptr_t>(d3d) + 0x4400,
			reloc::MovedRva(reinterpret_cast<HMODULE>(d3d), 0x4400, "D3DDrv Main_ShowBackBuffer")};
		int hooked = 0;
		for (int c = 0; c < 2; ++c) {
			auto at = reinterpret_cast<uint8_t*>(copies[c]);
			if (!at || !reloc::Live(copies[c], 0x2e) || (!c && memcmp(at + 0x29, sig, sizeof(sig))))
				continue;
			if (MH_CreateHook(at, c ? (void*)h_ShowBackBuffer<1> : (void*)h_ShowBackBuffer<0>, (void**)&o_ShowBackBuffer[c]) == MH_OK
					&& MH_EnableHook(at) == MH_OK) {
				Log("Present hooked (D3DDrv Main_ShowBackBuffer %p)", at);
				++hooked;
			}
		}
		if (!hooked)
			Log("Warning: D3DDrv Main_ShowBackBuffer not recognised (a rebuilt D3DDrv needs its map in FDNYTAS_MAP); fast-forward is limited to the display rate");
	}
	if (auto genesis = GetModuleHandleA("Genesis.dll")) {
		auto endFrame = GetProcAddress(genesis, "geEngine_EndFrame");
		p_Printf = reinterpret_cast<Printf_t>(GetProcAddress(genesis, "geEngine_Printf"));
		p_FillRect = reinterpret_cast<decltype(p_FillRect)>(GetProcAddress(genesis, "geEngine_FillRect"));
		if (endFrame && p_Printf) {
			MH_CreateHook(endFrame, (void*)+[](void* engine) -> int {
				s_engine = engine;
				if (g_cfg.overlay && p_Printf && !GetEnvironmentVariableA("FDNYTAS_SHOTS", nullptr, 0)) {
					int y = 2;
					if (s_mode == Mode::RECORDING)
						DrawRecording(engine);
					if (s_mode == Mode::PLAYBACK || (s_mode == Mode::RECORDING && (s_paused || s_fastForward))) {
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

// ---- Zero-filled heap (TAS sessions) ----
// Some game objects read fields their constructors never set; FireRescueEnt+0xB8
// decides which fires take heat and spread (found by FDNYCore's demo research,
// docs/evidence/demos in RichardFranksComputer/fdny-tas). Leftover heap bytes
// differ between runs, so sessions zero every new block: the heap API, and the
// exe's own CRT malloc, whose small-block heap reuses freed memory.
using RtlAllocateHeap_t = void*(NTAPI*)(void* heap, ULONG flags, SIZE_T size);
using RtlReAllocateHeap_t = void*(NTAPI*)(void* heap, ULONG flags, void* ptr, SIZE_T size);
using malloc_t = void*(__cdecl*)(size_t);
RtlAllocateHeap_t o_RtlAllocateHeap;
RtlReAllocateHeap_t o_RtlReAllocateHeap;
malloc_t o_GameMalloc[2];

void* NTAPI h_RtlAllocateHeap(void* heap, ULONG flags, SIZE_T size)
{
	return o_RtlAllocateHeap(heap, flags | HEAP_ZERO_MEMORY, size);
}

void* NTAPI h_RtlReAllocateHeap(void* heap, ULONG flags, void* ptr, SIZE_T size)
{
	return o_RtlReAllocateHeap(heap, flags | HEAP_ZERO_MEMORY, ptr, size);
}

template<int C>
void* __cdecl h_GameMalloc(size_t size)
{
	void* p = o_GameMalloc[C](size);
	if (p)
		memset(p, 0, size);
	return p;
}

void ZeroHeap()
{
	auto ntdll = GetModuleHandleA("ntdll.dll");
	auto a = reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlAllocateHeap"));
	auto r = reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlReAllocateHeap"));
	bool ok = MH_CreateHook(a, (void*)h_RtlAllocateHeap, (void**)&o_RtlAllocateHeap) == MH_OK && MH_EnableHook(a) == MH_OK;
	ok = MH_CreateHook(r, (void*)h_RtlReAllocateHeap, (void**)&o_RtlReAllocateHeap) == MH_OK && MH_EnableHook(r) == MH_OK && ok;
	// The exe's malloc, in each copy that is there (reloc.cpp); at least one must hook.
	bool any = false, all = true;
	uintptr_t copies[2] = {reloc::Kept(addr::CRT_malloc), reloc::Moved(addr::CRT_malloc, "CRT_malloc")};
	for (int c = 0; c < 2; ++c) {
		if (!copies[c] || !reloc::Live(copies[c], 5))
			continue;
		bool hooked = MH_CreateHook((void*)copies[c], c ? (void*)h_GameMalloc<1> : (void*)h_GameMalloc<0>, (void**)&o_GameMalloc[c]) == MH_OK
			&& MH_EnableHook((void*)copies[c]) == MH_OK;
		any |= hooked;
		all &= hooked;
	}
	ok = ok && any && all;
	Log("Zero-filled heap for this session: %s", ok ? "on" : "FAILED");
}

// ---- Game script engine (console verbs) ----
std::deque<std::string> s_gameLines;

void ExecGameLineNow(const std::string& line)
{
	using FromCStr_t = void(__thiscall*)(uint32_t* slot, const char*);
	using ExecLine_t = void(__thiscall*)(void* engine, uint32_t str);
	uint32_t str = 0;
	reinterpret_cast<FromCStr_t>(reloc::At(addr::String_FromCStr))(&str, line.c_str());
	reinterpret_cast<ExecLine_t>(reloc::At(addr::ScriptEngine_ExecLine))(reinterpret_cast<void*>(reloc::At(addr::ScriptEngine)), str); // consumes str
	Log("frame %u: game line '%s'", s_frame, line.c_str());
}

// ---- hooks ----
template<int C>
void __fastcall h_TickFrame(void* self, void* edx)
{
	if (!s_lateHooksDone) {
		InstallLateHooks();
		if (s_pendingMode != Mode::NONE) {
			StartSession(s_pendingMode, s_pendingFile);
			s_pendingMode = Mode::NONE;
		}
	}

	++s_tick;
	PollHotkeys();
	UpdateTitle();

	if (s_mode == Mode::NONE) {
		s_skipRender = false;
		o_TickFrame[C](self, edx);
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
			if (s_exitAtEnd) {
				Log("FDNYTAS_EXIT set: exiting");
				TerminateProcess(GetCurrentProcess(), 0);
			}
			o_TickFrame[C](self, edx);
			return;
		}
		s_frametime = ft;
		pauseAfter = tas::PauseRequested();
	} else {
		if (siminput::EndRequested()) {
			EndSession("Recording finished (siminput end)");
			if (s_exitAtEnd) {
				Log("FDNYTAS_EXIT set: exiting");
				TerminateProcess(GetCurrentProcess(), 0);
			}
			o_TickFrame[C](self, edx);
			return;
		}
		siminput::BeginFrame(s_frame);
		recorder::BeginFrame();
	}

	Pace();
	s_yawCached = s_pitchCached = false;
	vclock::Advance(s_frametime);
	if (s_mode == Mode::PLAYBACK)
		InjectMessages();
	if (!s_gameLines.empty()) {
		// The script engine holds one pending line, so one per frame.
		ExecGameLineNow(s_gameLines.front());
		s_gameLines.pop_front();
	}

	o_TickFrame[C](self, edx);

	if (s_mode == Mode::PLAYBACK)
		s_prevHeld = s_in.held;
	else if (s_mode == Mode::RECORDING)
		recorder::EndFrame();
	statelog::Frame(s_frame);
	++s_frame;
	s_lastFrameRealMs = GetTickCount();
	if (pauseAfter)
		s_paused = true;
}

template<int C>
void __fastcall h_RenderFrame(void* self, void* edx)
{
	if (s_skipRender)
		return;
	o_RenderFrame[C](self, edx);
}

template<int C>
LRESULT CALLBACK h_WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	if (!s_hwnd && hwnd)
		s_hwnd = hwnd;
	if (s_injecting || s_mode == Mode::NONE)
		return o_WndProc[C](hwnd, msg, wp, lp);

	// Losing focus would pause the game clock and block in GetMessage.
	if (msg == WM_ACTIVATEAPP && !wp)
		return 0;
	bool key = msg >= WM_KEYDOWN && msg <= WM_DEADCHAR;
	bool mouse = msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST;
	if ((msg == WM_KEYDOWN || msg == WM_KEYUP) && IsHotkey((int)wp))
		return 0;
	if (s_mode == Mode::PLAYBACK && (key || mouse))
		return 0;
	// A recording only lets the game see what playback can repeat. The game reads the mouse
	// through DirectInput, so its messages do nothing, and a held key counts once.
	bool repeat = key && msg != WM_KEYUP && (lp & (1 << 30));
	if (mouse || repeat)
		return 0;
	if (key)
		recorder::OnMessage(msg, wp, lp);
	return o_WndProc[C](hwnd, msg, wp, lp);
}

void NoteControl(const char* kind, const char* name)
{
	// Log each control name the first time the game asks for it (discovery aid).
	static std::unordered_set<std::string> seen;
	std::string key = std::string(kind) + ":" + name;
	if (seen.insert(key).second)
		Log("control query %s (frame %u, mode %d)", key.c_str(), s_frame, (int)s_mode);
}

template<int C>
bool __fastcall h_IsDown(void* self, void* edx, void* name)
{
	NoteControl("IsDown", ControlName(name));
	if (s_mode == Mode::PLAYBACK)
		return s_in.held.count(ControlName(name)) != 0;
	bool v = o_IsDown[C](self, edx, name);
	if (s_mode == Mode::RECORDING)
		recorder::OnIsDown(ControlName(name), v);
	return v;
}

template<int C>
bool __fastcall h_WasPressed(void* self, void* edx, void* name)
{
	NoteControl("WasPressed", ControlName(name));
	if (s_mode == Mode::PLAYBACK) {
		std::string n = ControlName(name);
		if (s_in.pressed.count(n))
			return true;
		if (s_in.pressed.count("!" + n))
			return false;
		return s_in.held.count(n) && !s_prevHeld.count(n);
	}
	bool v = o_WasPressed[C](self, edx, name);
	if (s_mode == Mode::RECORDING)
		recorder::OnWasPressed(ControlName(name), v);
	return v;
}

// Releases: PlayerRescueEnt::UpdateLocomotionAndTools asks WasReleased("ACTION") to
// stop the hose. Derived like presses: held last frame, not held now.
template<int C>
bool __fastcall h_WasReleased(void* self, void* edx, void* name)
{
	NoteControl("WasReleased", ControlName(name));
	if (s_mode == Mode::PLAYBACK) {
		std::string n = ControlName(name);
		if (s_in.released.count(n))
			return true;
		if (s_in.released.count("!" + n))
			return false;
		return s_prevHeld.count(n) && !s_in.held.count(n);
	}
	bool v = o_WasReleased[C](self, edx, name);
	if (s_mode == Mode::RECORDING)
		recorder::OnWasReleased(ControlName(name), v);
	return v;
}

float ViewAngle(uintptr_t off, bool& present)
{
	auto p = reinterpret_cast<uint8_t*>(game::Player());
	present = p != nullptr;
	return p ? *reinterpret_cast<float*>(p + off) : 0.f;
}

template<int C>
float __fastcall h_GetAxis(void* self, void* edx, void* name)
{
	std::string n = ControlName(name);
	NoteControl("GetAxis", n.c_str());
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
				delta = (want && present) ? game::Wrap180(target - base) : 0.f;
				// Without an angle, or a player to turn (the fire truck), a turn is as written.
				auto turn = s_in.axes.find(n);
				if (!(want && present) && turn != s_in.axes.end())
					delta = turn->second;
			}
			return delta;
		}
		// Menu cursor: move it from where it was to the scripted position.
		if ((n == "MOUSE_X" || n == "MOUSE_Y") && s_in.mousePresent) {
			int px, py;
			if (game::UICursor(px, py))
				return static_cast<float>(n == "MOUSE_X" ? s_in.mouseX - px : s_in.mouseY - py);
		}
		auto it = s_in.axes.find(n);
		return it == s_in.axes.end() ? 0.f : it->second;
	}
	float v = o_GetAxis[C](self, edx, name);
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

void* s_keyboardDevice;

HRESULT __stdcall h_GetDeviceData(void* self, DWORD cb, void* data, DWORD* inOut, DWORD flags)
{
	if (s_mode == Mode::RECORDING && siminput::Active()) {
		DWORD none = 0;
		o_GetDeviceData(self, cb, nullptr, &none, 0); // keep the device state current; data dropped
		return siminput::Fill(self == s_keyboardDevice, cb, data, inOut);
	}
	HRESULT hr = o_GetDeviceData(self, cb, data, inOut, flags);
	if (s_mode == Mode::PLAYBACK) {
		// Real keyboard/mouse never reach the game during playback.
		if (inOut)
			*inOut = 0;
		return 0; // DI_OK
	}
	return hr;
}

// Tries on a desktop nobody uses (FDNYTAS_NOPRESENT): devices that can't be had there read as idle.
bool Unseen() { static const bool u = GetEnvironmentVariableA("FDNYTAS_NOPRESENT", nullptr, 0) != 0; return u; }
HRESULT(__stdcall* o_Acquire)(void*);
HRESULT(__stdcall* o_DeviceState)(void*, DWORD, void*);
HRESULT(__stdcall* o_CoopLevel)(void*, HWND, DWORD);
HRESULT __stdcall h_Acquire(void* d) { o_Acquire(d); return S_OK; }
HRESULT __stdcall h_DeviceState(void* d, DWORD n, void* p)
{
	if (FAILED(o_DeviceState(d, n, p)))
		memset(p, 0, n);
	return S_OK;
}
HRESULT __stdcall h_CoopLevel(void* d, HWND w, DWORD f) { o_CoopLevel(d, w, f); return S_OK; }
signed char(__stdcall* o_SoundInit)(int, int, unsigned);
signed char __stdcall h_SoundInit(int rate, int channels, unsigned flags)
{
	if (auto r = o_SoundInit(rate, channels, flags))
		return r;
	// No sound card for a desktop nobody uses: FMOD's silent output.
	auto set = reinterpret_cast<signed char(__stdcall*)(int)>(GetProcAddress(GetModuleHandleA("fmod.dll"), "_FSOUND_SetOutput@4"));
	Log("sound: silent output");
	if (set)
		set(0);
	return o_SoundInit(rate, channels, flags);
}
int WINAPI h_MessageBoxA(HWND, LPCSTR text, LPCSTR title, UINT)
{
	Log("MESSAGE %s: %s", title ? title : "", text ? text : "");
	return IDOK;
}

HRESULT __stdcall h_CreateDevice(void* self, const GUID& guid, void** out, void* outer)
{
	HRESULT hr = o_CreateDevice(self, guid, out, outer);
	// GUID_SysKeyboard is {6F1D2B61-D5A0-11CF-BFC7-444553540000}.
	if (SUCCEEDED(hr) && out && *out && guid.Data1 == 0x6F1D2B61)
		s_keyboardDevice = *out;
	if (SUCCEEDED(hr) && out && *out && !o_GetDeviceData) {
		void** vt = *reinterpret_cast<void***>(*out);
		if (Unseen()) {
			MH_CreateHook(vt[7], (void*)h_Acquire, (void**)&o_Acquire); MH_EnableHook(vt[7]);
			MH_CreateHook(vt[9], (void*)h_DeviceState, (void**)&o_DeviceState); MH_EnableHook(vt[9]);
			MH_CreateHook(vt[13], (void*)h_CoopLevel, (void**)&o_CoopLevel); MH_EnableHook(vt[13]);
		}
		if (MH_CreateHook(vt[10], (void*)h_GetDeviceData, (void**)&o_GetDeviceData) == MH_OK) {
			MH_EnableHook(vt[10]);
			Log("DirectInput GetDeviceData hooked (%p)", vt[10]);
		}
	}
	return hr;
}

// ---- Windowed=1: the game always runs at 1024x768 in a normal window ----
// The video mode is fixed so every run, on every machine, renders the same way
// (rendering draws from the game RNG). The desktop display mode is never changed.
const int kVideoW = 1024, kVideoH = 768;
const char kVideoMode[] = "1024x768";
decltype(&::CreateWindowExA) o_CreateWindowExA;
decltype(&::SetWindowPos) o_SetWindowPos;
HWND s_gameWindow;
const DWORD kWindowStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;

RECT GameWindowRect()
{
	RECT r = {0, 0, kVideoW, kVideoH};
	AdjustWindowRect(&r, kWindowStyle, FALSE);
	OffsetRect(&r, 100 - r.left, 100 - r.top);
	return r;
}

HWND WINAPI h_CreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style, int x, int y, int w, int h,
	HWND parent, HMENU menu, HINSTANCE inst, LPVOID param)
{
	bool topLevel = !parent && !(style & WS_CHILD);
	if (g_cfg.windowed && topLevel && !s_gameWindow) {
		RECT r = GameWindowRect();
		ex &= ~WS_EX_TOPMOST;
		style = kWindowStyle | (style & WS_VISIBLE);
		x = r.left; y = r.top; w = r.right - r.left; h = r.bottom - r.top;
	}
	HWND wnd = o_CreateWindowExA(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
	if (topLevel && !s_gameWindow) {
		s_gameWindow = wnd;
		if (GetEnvironmentVariableA("FDNYTAS_NOPRESENT", nullptr, 0)) {
			PostMessageA(wnd, WM_ACTIVATEAPP, TRUE, 0);
			PostMessageA(wnd, WM_ACTIVATE, WA_ACTIVE, 0);
			PostMessageA(wnd, WM_SETFOCUS, 0, 0);
		}
		Log("Game window created %p (%s)", wnd, g_cfg.windowed ? "windowed 1024x768" : "as the game asked");
	}
	return wnd;
}

BOOL WINAPI h_SetWindowPos(HWND wnd, HWND after, int x, int y, int w, int h, UINT flags)
{
	// Only the game's own resize of its window (the D3D driver stretching it over
	// the desktop) is changed. Calls from other threads (DXGI/dgVoodoo) pass through
	// untouched: touching the window from them can deadlock against the main thread.
	if (g_cfg.windowed && wnd && wnd == s_gameWindow && GetWindowThreadProcessId(wnd, nullptr) == GetCurrentThreadId()
			&& !(flags & SWP_NOSIZE)) {
		RECT r = GameWindowRect();
		if (w == r.right - r.left && h == r.bottom - r.top && !(flags & SWP_NOMOVE) && x == r.left && y == r.top)
			return o_SetWindowPos(wnd, after, x, y, w, h, flags);
		LONG style = GetWindowLongA(wnd, GWL_STYLE);
		LONG want = (style & WS_VISIBLE) | kWindowStyle;
		if (style != want)
			SetWindowLongA(wnd, GWL_STYLE, want);
		if (after == HWND_TOPMOST)
			after = HWND_NOTOPMOST;
		return o_SetWindowPos(wnd, after, r.left, r.top, r.right - r.left, r.bottom - r.top, (flags & ~SWP_NOMOVE) | SWP_FRAMECHANGED);
	}
	return o_SetWindowPos(wnd, after, x, y, w, h, flags);
}

// MainWindow::Init (0x4998b0) picks the display mode named by the [VIDEO] Mode cvar
// (FDNYFireFighter.cfg). Name 1024x768 before it looks.
using MainWindowInit_t = uint32_t(__fastcall*)(void* self);
MainWindowInit_t o_MainWindowInit[2];
// When the cfg names a driver that does not exist (a clean install says "Primary
// Display Driver"), DisplayModeList::AutoPickDefaultMode takes the first "d3d" driver
// and its first mode named like 640/480. Give it that driver's 1024x768 mode instead.
// This only needs the function's start, so it also works when it is compiled from C.
struct ModeEntry { struct DriverEntry* driver; void* mode; const char* name; }; // name: text at +0xc
struct DriverEntry { ModeEntry** items; int count; };
using AutoPick_t = ModeEntry*(__fastcall*)(void* self);
AutoPick_t o_AutoPick[2];
template<int C>
ModeEntry* __fastcall h_AutoPick(void* self)
{
	ModeEntry* picked = o_AutoPick[C](self);
	if (!picked || !picked->driver)
		return picked;
	for (int i = 0; i < picked->driver->count; ++i) {
		ModeEntry* m = picked->driver->items[i];
		if (m && m->name && strstr(m->name + 0xc, "1024") && strstr(m->name + 0xc, "768"))
			return m;
	}
	return picked;
}

template<int C>
uint32_t __fastcall h_MainWindowInit(void* self)
{
	using AssignCStr_t = void(__thiscall*)(void* slot, const char* s);
	reinterpret_cast<AssignCStr_t>(reloc::At(addr::String_AssignCStr))(reinterpret_cast<void*>(reloc::At(addr::VideoModeName)), kVideoMode);
	uint32_t ok = o_MainWindowInit[C](self);
	auto mode = *reinterpret_cast<const char**>(reloc::At(addr::VideoModeName));
	bool exact = mode && !strcmp(mode + 0xc, kVideoMode);
	Log("Video mode: %s%s", mode ? mode + 0xc : "?", exact ? "" : " (Warning: the driver has no 1024x768 mode; runs may not match other machines)");
	return ok;
}

// The desktop's display mode is never changed while Windowed=1.
decltype(&::ChangeDisplaySettingsExA) o_CDSExA;
decltype(&::ChangeDisplaySettingsExW) o_CDSExW;
decltype(&::ChangeDisplaySettingsA) o_CDSA;
decltype(&::ChangeDisplaySettingsW) o_CDSW;
void NoteModeChange(const char* fn, DWORD w, DWORD h)
{
	Log("Blocked %s (%lux%lu): the desktop display mode is left alone", fn, w, h);
}
LONG WINAPI h_CDSExA(LPCSTR dev, DEVMODEA* dm, HWND wnd, DWORD flags, LPVOID p)
{
	NoteModeChange("ChangeDisplaySettingsExA", dm ? dm->dmPelsWidth : 0, dm ? dm->dmPelsHeight : 0);
	return DISP_CHANGE_SUCCESSFUL;
}
LONG WINAPI h_CDSExW(LPCWSTR dev, DEVMODEW* dm, HWND wnd, DWORD flags, LPVOID p)
{
	NoteModeChange("ChangeDisplaySettingsExW", dm ? dm->dmPelsWidth : 0, dm ? dm->dmPelsHeight : 0);
	return DISP_CHANGE_SUCCESSFUL;
}
LONG WINAPI h_CDSA(DEVMODEA* dm, DWORD flags)
{
	NoteModeChange("ChangeDisplaySettingsA", dm ? dm->dmPelsWidth : 0, dm ? dm->dmPelsHeight : 0);
	return DISP_CHANGE_SUCCESSFUL;
}
LONG WINAPI h_CDSW(DEVMODEW* dm, DWORD flags)
{
	NoteModeChange("ChangeDisplaySettingsW", dm ? dm->dmPelsWidth : 0, dm ? dm->dmPelsHeight : 0);
	return DISP_CHANGE_SUCCESSFUL;
}
void HookApi(const char* dll, const char* fn, void* detour, void** orig)
{
	auto at = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA(dll), fn));
	if (at && MH_CreateHook(at, detour, orig) == MH_OK)
		MH_EnableHook(at);
}

template<typename T>
void Hook(uintptr_t at, T detour, T* orig, const char* name)
{
	auto st = MH_CreateHook(reinterpret_cast<void*>(at), (void*)detour, reinterpret_cast<void**>(orig));
	if (st == MH_OK)
		st = MH_EnableHook(reinterpret_cast<void*>(at));
	Log("hook %-24s %08X: %s", name, (unsigned)at, MH_StatusToString(st));
}

// Hooks a function in the original copy and, in the moved exe, its new copy.
template<typename T>
void HookBoth(uintptr_t at, T d0, T d1, T* orig, const char* name)
{
	if (reloc::Live(reloc::Kept(at), 5))
		Hook(at, d0, &orig[0], name);
	else if (reloc::Kept(at))
		Log("hook %-24s %08X: not there in this exe (blank or missing), skipped", name, (unsigned)at);
	if (auto moved = reloc::Moved(at, name))
		Hook(moved, d1, &orig[1], name);
}

// A call to `callee` at `at` (E8 rel32) now calls `target`; checked before writing.
void RedirectCall(uintptr_t at, uintptr_t callee, void* target, const char* what)
{
	auto p = reinterpret_cast<uint8_t*>(at);
	if (!reloc::Live(at, 5)) {
		Log("can't patch %s at %08X: not there in this exe", what, (unsigned)at);
		return;
	}
	uintptr_t was = at + 5 + *reinterpret_cast<int32_t*>(p + 1);
	if (p[0] != 0xE8 || (was != callee && was != reloc::At(callee))) {
		Log("can't patch %s at %08X: not a call to %08X", what, (unsigned)at, (unsigned)callee);
		return;
	}
	WriteCall(at, target);
	Log("%s at %08X redirected", what, (unsigned)at);
}

} // namespace

// ---------------------------------------------------------------------------
namespace game {

LONG CALLBACK ExceptionLogger(EXCEPTION_POINTERS* e)
{
	static int count;
	auto code = e->ExceptionRecord->ExceptionCode;
	if (code < 0xC0000000 || code == 0xC0000096 /*priv*/ || count >= 5)
		return EXCEPTION_CONTINUE_SEARCH;
	++count;
	auto c = e->ContextRecord;
	std::string trace;
	char buf[96];
	auto describe = [&](uint32_t v) {
		HMODULE m = nullptr;
		char name[MAX_PATH] = "?";
		if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)v, &m)) {
			GetModuleFileNameA(m, name, MAX_PATH);
			sprintf(buf, " %s+%X", strrchr(name, '\\') ? strrchr(name, '\\') + 1 : name, v - (uint32_t)m);
		} else
			sprintf(buf, " %08X", v);
		return std::string(buf);
	};
	uint32_t ebp = c->Ebp;
	for (int i = 0; i < 16 && ebp; ++i) {
		uint32_t fr[2];
		if (!ReadProcessMemory(GetCurrentProcess(), (void*)ebp, fr, 8, nullptr))
			break;
		trace += describe(fr[1]);
		if (fr[0] <= ebp)
			break;
		ebp = fr[0];
	}
	std::string stack;
	auto sp = reinterpret_cast<uint32_t*>(c->Esp);
	for (int i = 0; i < 64; ++i) {
		uint32_t v;
		if (!ReadProcessMemory(GetCurrentProcess(), sp + i, &v, 4, nullptr))
			break;
		HMODULE m;
		if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)v, &m))
			stack += describe(v);
	}
	Log("EXCEPTION %08lX at%s (frame %u) addr %08X eax=%08X ecx=%08X edx=%08X esi=%08X edi=%08X; frames:%s; stack:%s",
		code, describe(c->Eip).c_str(), s_frame,
		e->ExceptionRecord->NumberParameters > 1 ? (unsigned)e->ExceptionRecord->ExceptionInformation[1] : 0,
		c->Eax, c->Ecx, c->Edx, c->Esi, c->Edi, trace.c_str(), stack.c_str());
	return EXCEPTION_CONTINUE_SEARCH;
}

void InstallHooks()
{
	AddVectoredExceptionHandler(1, ExceptionLogger);
	// DllMain runs on the game's main thread.
	DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &s_mainThread, 0, FALSE, DUPLICATE_SAME_ACCESS);
	CloseHandle(CreateThread(nullptr, 0, Watchdog, nullptr, 0, nullptr));
	QueryPerformanceFrequency(&s_qpf);
	// Where the right edge of the screen is, for the overlay
	HookApi("Genesis.dll", "geEngine_SetDriverAndMode", (void*)+[](void* engine, void* driver, void* mode) -> int {
		auto getSize = reinterpret_cast<int(__cdecl*)(void*, long*, long*)>(GetProcAddress(GetModuleHandleA("Genesis.dll"), "geDriver_ModeGetWidthHeight"));
		long width = 0, height = 0;
		if (getSize && getSize(mode, &width, &height) && width > 0) // -1 for a window
			s_screenWidth = width;
		return o_SetDriverAndMode(engine, driver, mode);
	}, (void**)&o_SetDriverAndMode);
	MH_Initialize();
#define HOOK_BOTH(at, T, h, o, name) HookBoth(at, (T)h<0>, (T)h<1>, o, name)
	HOOK_BOTH(addr::Engine_TickFrame, TickFrame_t, h_TickFrame, o_TickFrame, "Engine_TickFrame");
	HOOK_BOTH(addr::Engine_RenderFrame, RenderFrame_t, h_RenderFrame, o_RenderFrame, "Engine_RenderFrame");
	HOOK_BOTH(addr::Engine_WndProc, WNDPROC, h_WndProc, o_WndProc, "Engine_WndProc");
	HOOK_BOTH(addr::GameControls_IsDown, Control_t, h_IsDown, o_IsDown, "GameControls_IsDown");
	HOOK_BOTH(addr::GameControls_WasPressed, Control_t, h_WasPressed, o_WasPressed, "GameControls_WasPressed");
	HOOK_BOTH(addr::GameControls_WasReleased, Control_t, h_WasReleased, o_WasReleased, "GameControls_WasReleased");
	HOOK_BOTH(addr::GameControls_GetAxis, Axis_t, h_GetAxis, o_GetAxis, "GameControls_GetAxis");
	if (auto kept = reloc::Kept(addr::SoundPlay_RandCall))
		RedirectCall(kept, addr::MT_GenFloat01, (void*)AudioRandFloat, "Sound RNG call");
	if (auto moved = reloc::Moved(addr::SoundPlay_RandCall, "Sound RNG call"))
		RedirectCall(moved, addr::MT_GenFloat01, (void*)AudioRandFloat, "Sound RNG call");
	if (g_cfg.skipIntro) {
		// PlayMovie (0x485650) returns at once when this flag is set: no intro AVIs
		// (their DirectShow full-screen playback changes the desktop resolution).
		*reinterpret_cast<uint8_t*>(reloc::At(addr::MoviesDisabled)) = 1;
		Log("Intro movies skipped");
	}
	if (Unseen())
		if (!PatchIAT(GetModuleHandleA(nullptr), "fmod.dll", "_FSOUND_Init@12", (void*)h_SoundInit, (void**)&o_SoundInit)) {
			// A build that loads FMOD when it needs it
			auto fmod = LoadLibraryA("fmod.dll");
			if (auto init = fmod ? GetProcAddress(fmod, "_FSOUND_Init@12") : nullptr)
				if (MH_CreateHook((void*)init, (void*)h_SoundInit, (void**)&o_SoundInit) == MH_OK)
					MH_EnableHook((void*)init);
		}
	if (Unseen())
		PatchIAT(GetModuleHandleA(nullptr), "USER32.dll", "MessageBoxA", (void*)h_MessageBoxA, nullptr);
	if (g_cfg.windowed) {
		// CreateWindowExA is called by the exe; SetWindowPos by Drivers\D3DDrv.dll, which is
		// loaded later, so hook the API itself.
		PatchIAT(GetModuleHandleA(nullptr), "USER32.dll", "CreateWindowExA", (void*)h_CreateWindowExA, (void**)&o_CreateWindowExA);
		if (!o_CreateWindowExA)
			o_CreateWindowExA = CreateWindowExA;
		auto swp = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("user32.dll"), "SetWindowPos"));
		if (MH_CreateHook(swp, (void*)h_SetWindowPos, (void**)&o_SetWindowPos) == MH_OK)
			MH_EnableHook(swp);
		HOOK_BOTH(addr::MainWindow_Init, MainWindowInit_t, h_MainWindowInit, o_MainWindowInit, "MainWindow_Init");
		HOOK_BOTH(addr::AutoPickDefaultMode, AutoPick_t, h_AutoPick, o_AutoPick, "AutoPickDefaultMode");
		HookApi("user32.dll", "ChangeDisplaySettingsExA", (void*)h_CDSExA, (void**)&o_CDSExA);
		HookApi("user32.dll", "ChangeDisplaySettingsExW", (void*)h_CDSExW, (void**)&o_CDSExW);
		HookApi("user32.dll", "ChangeDisplaySettingsA", (void*)h_CDSA, (void**)&o_CDSA);
		HookApi("user32.dll", "ChangeDisplaySettingsW", (void*)h_CDSW, (void**)&o_CDSW);
	}

	// A session requested by a relaunch (see Relaunch).
	char mode[16] = {}, file[MAX_PATH] = {};
	if (GetEnvironmentVariableA("FDNYTAS_MODE", mode, sizeof(mode))) {
		GetEnvironmentVariableA("FDNYTAS_FILE", file, sizeof(file));
		if (!file[0] && !strcmp(mode, "record"))
			strcpy(file, NewRecording().c_str());
		s_pendingMode = !strcmp(mode, "play") ? Mode::PLAYBACK : !strcmp(mode, "record") ? Mode::RECORDING : Mode::NONE;
		s_pendingFile = file;
		Log("Pending session: %s %s", mode, file);
		// Recordings always run on the zeroed heap, so they play back the same;
		// ZeroHeap=0 only affects playback (for desync experiments).
		if (s_pendingMode == Mode::RECORDING || (s_pendingMode == Mode::PLAYBACK && g_cfg.zeroHeap))
			ZeroHeap();
		else if (s_pendingMode == Mode::PLAYBACK)
			Log("Warning: ZeroHeap=0: this playback may not match recordings (uninitialised game memory)");
		std::string loadName;
		if (s_pendingMode != Mode::NONE && !profiles::Prepare(s_pendingMode, s_pendingFile, loadName)) {
			Log("Profile set '%s' not found in tas\\profiles\\: session cancelled", loadName.c_str());
			s_pendingMode = Mode::NONE;
		}
		char sim[MAX_PATH] = {};
		if (s_pendingMode == Mode::RECORDING && GetEnvironmentVariableA("FDNYTAS_SIMINPUT", sim, sizeof(sim)))
			siminput::Load(ResolvePath(sim));
		SetEnvironmentVariableA("FDNYTAS_SIMINPUT", nullptr);
		// FDNYTAS_FASTFORWARD=<N> plays at N times real time; =max as fast as possible.
		char ff[16] = {};
		if (GetEnvironmentVariableA("FDNYTAS_FASTFORWARD", ff, sizeof(ff))) {
			if (!_stricmp(ff, "max"))
				s_ffMaxForced = true;
			else if (atoi(ff) >= 1)
				s_ffSpeed = atoi(ff);
			s_ffMax = s_ffMaxForced;
			s_fastForward = s_ffMax || s_ffSpeed > 1;
			Log("Fast-forward from the start: %s (FDNYTAS_FASTFORWARD=%s)", FastForwardLabel().c_str(), ff);
		}
		SetEnvironmentVariableA("FDNYTAS_FASTFORWARD", nullptr);
		char ex[8] = {};
		s_exitAtEnd = GetEnvironmentVariableA("FDNYTAS_EXIT", ex, sizeof(ex)) && ex[0] == '1';
		SetEnvironmentVariableA("FDNYTAS_MODE", nullptr);
		SetEnvironmentVariableA("FDNYTAS_FILE", nullptr);
	}
	// A script says itself which missions it was made with; without that, all there are.
	if (s_pendingMode == Mode::PLAYBACK)
		missions::Prepare(tas::ReadStartCommand(s_pendingFile, "missions"), false);
	else
		missions::Prepare("", g_cfg.skipHose);
	if (s_pendingMode == Mode::NONE)
		speedrun::Run(g_cfg.speedrun);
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
	auto g = *reinterpret_cast<uint8_t**>(reloc::At(addr::pGame));
	if (!g)
		return nullptr;
	auto p = *reinterpret_cast<uint8_t**>(g + 0x30);
	// Outside a level this field holds other values: only trust a real TPlayer.
	if (reinterpret_cast<uintptr_t>(p) < 0x10000)
		return nullptr;
	MEMORY_BASIC_INFORMATION mbi;
	if (!VirtualQuery(p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
		return nullptr;
	return *reinterpret_cast<uint32_t*>(p) == reloc::At(addr::Player_vtable) ? p : nullptr;
}

int GameState()
{
	auto session = *reinterpret_cast<uint8_t**>(reloc::At(addr::pSession));
	return session ? *reinterpret_cast<int*>(session + 0x6f0) : -1;
}

void ExecGameLine(const std::string& line)
{
	s_gameLines.push_back(line);
}

bool UICursor(int& x, int& y)
{
	auto ui = *reinterpret_cast<uint8_t**>(reloc::At(addr::pUI));
	if (!ui)
		return false;
	x = *reinterpret_cast<int*>(ui + 0x290);
	y = *reinterpret_cast<int*>(ui + 0x294);
	return true;
}

HWND Window() { return s_hwnd; }
uint32_t FrameCount() { return s_frame; }
uint32_t TickCount() { return s_tick; }

float Wrap180(float a)
{
	while (a > 180.f) a -= 360.f;
	while (a <= -180.f) a += 360.f;
	return a;
}
Mode CurrentMode() { return s_mode; }

void SeedRNG(unsigned gameSeed, int64_t engineSeed)
{
	reinterpret_cast<void(__cdecl*)(unsigned)>(reloc::At(addr::MT_Seed))(gameSeed);
	if (auto genesis = reinterpret_cast<uint8_t*>(GetModuleHandleA("Genesis.dll")))
	{
		auto holdrand = reloc::RelocRva(reinterpret_cast<HMODULE>(genesis), addr::Genesis_holdrand_rva);
		*reinterpret_cast<uint32_t*>(holdrand ? holdrand : reinterpret_cast<uintptr_t>(genesis) + addr::Genesis_holdrand_rva) = static_cast<uint32_t>(engineSeed);
	}
}

void ResetGameClock()
{
	reinterpret_cast<void(__fastcall*)(void*, void*)>(reloc::At(addr::GameClock_Reset))(reinterpret_cast<void*>(reloc::At(addr::GameClock)), nullptr);
}

void Relaunch(Mode mode, const std::string& file)
{
	char pid[16];
	sprintf(pid, "%lu", GetCurrentProcessId());
	SetEnvironmentVariableA("FDNYTAS_MODE", mode == Mode::PLAYBACK ? "play" : "record");
	SetEnvironmentVariableA("FDNYTAS_FILE", file.c_str());
	SetEnvironmentVariableA("FDNYTAS_PARENT", pid);
	// Keep the fast-forward level across the restart.
	std::string ffv = s_ffMaxForced ? "max" : std::to_string(s_ffSpeed);
	SetEnvironmentVariableA("FDNYTAS_FASTFORWARD", s_ffMaxForced || s_ffSpeed > 1 ? ffv.c_str() : nullptr);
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
