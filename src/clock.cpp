// Virtual clock. While a TAS session is active, every time source the game's own
// modules (exe, Genesis.dll, D3DDrv.dll) import returns virtual time, which only
// moves when a frame starts (Advance) or when the game sleeps. fmod and DirectInput
// keep real time.
#include "fdnytas.hpp"
#include <cmath>

namespace vclock {

static bool s_active;
static bool s_fastForward;
static uint32_t s_ms;            // virtual milliseconds
static double s_remainder;       // sub-millisecond leftover from Advance
static DWORD s_thread;           // the game's: only its sleeping moves the clock
static LARGE_INTEGER s_freq;
static FILETIME s_fileTimeBase;

static decltype(&::timeGetTime) o_timeGetTime;
static decltype(&::GetTickCount) o_GetTickCount;
static decltype(&::Sleep) o_Sleep;
static decltype(&::QueryPerformanceCounter) o_QPC;
static decltype(&::GetSystemTimeAsFileTime) o_GetSystemTimeAsFileTime;

static DWORD WINAPI h_timeGetTime()
{
	return s_active ? s_ms : ::timeGetTime();
}

static DWORD WINAPI h_GetTickCount()
{
	return s_active ? s_ms : ::GetTickCount();
}

static void WINAPI h_Sleep(DWORD ms)
{
	if (!s_active || GetCurrentThreadId() != s_thread) {
		::Sleep(ms);
		return;
	}
	// The frame timer (Timer_Tick) busy-waits with Sleep(1) until more than 1/60 s
	// has passed. Let sleeping move virtual time, so a frametime under 17 ms
	// still ends, deterministically. Real pacing happens in the frame hook.
	s_ms += ms;
}

static BOOL WINAPI h_QPC(LARGE_INTEGER* out)
{
	if (!s_active)
		return ::QueryPerformanceCounter(out);
	out->QuadPart = static_cast<LONGLONG>(s_ms) * s_freq.QuadPart / 1000;
	return TRUE;
}

static void WINAPI h_GetSystemTimeAsFileTime(FILETIME* out)
{
	if (!s_active) {
		::GetSystemTimeAsFileTime(out);
		return;
	}
	ULARGE_INTEGER t;
	t.LowPart = s_fileTimeBase.dwLowDateTime;
	t.HighPart = s_fileTimeBase.dwHighDateTime;
	t.QuadPart += static_cast<ULONGLONG>(s_ms) * 10000;
	out->dwLowDateTime = t.LowPart;
	out->dwHighDateTime = t.HighPart;
}

static void PatchModule(HMODULE m, const char* name)
{
	if (!m) {
		Log("clock: %s not loaded, skipped", name);
		return;
	}
	int n = 0;
	n += PatchIAT(m, "WINMM.dll", "timeGetTime", (void*)h_timeGetTime, (void**)&o_timeGetTime);
	n += PatchIAT(m, "KERNEL32.dll", "GetTickCount", (void*)h_GetTickCount, (void**)&o_GetTickCount);
	n += PatchIAT(m, "KERNEL32.dll", "Sleep", (void*)h_Sleep, (void**)&o_Sleep);
	n += PatchIAT(m, "KERNEL32.dll", "QueryPerformanceCounter", (void*)h_QPC, (void**)&o_QPC);
	n += PatchIAT(m, "KERNEL32.dll", "GetSystemTimeAsFileTime", (void*)h_GetSystemTimeAsFileTime, (void**)&o_GetSystemTimeAsFileTime);
	Log("clock: patched %d time imports in %s", n, name);
}

void InstallIATHooks()
{
	QueryPerformanceFrequency(&s_freq);
	PatchModule(GetModuleHandleA(nullptr), "exe");
	PatchModule(GetModuleHandleA("Genesis.dll"), "Genesis.dll");
	PatchModule(GetModuleHandleA("D3DDrv.dll"), "D3DDrv.dll");
}

void Activate(uint32_t startMs)
{
	s_ms = startMs;
	s_thread = GetCurrentThreadId();
	s_remainder = 0;
	// A fixed date (2002-01-01 00:00 UTC) so nothing derived from the wall clock varies.
	SYSTEMTIME st = {2002, 1, 2, 1, 0, 0, 0, 0};
	SystemTimeToFileTime(&st, &s_fileTimeBase);
	s_active = true;
	Log("clock: virtual clock on at %u ms", startMs);
}

void Deactivate()
{
	if (s_active)
		Log("clock: virtual clock off at %u ms", s_ms);
	s_active = false;
}

bool Active() { return s_active; }
uint32_t NowMs() { return s_ms; }
void SetFastForward(bool ff) { s_fastForward = ff; }

void Advance(double seconds)
{
	double total = seconds * 1000.0 + s_remainder;
	double whole = std::floor(total + 1e-7);
	s_remainder = total - whole;
	if (s_remainder < 0)
		s_remainder = 0;
	s_ms += static_cast<uint32_t>(whole);
}

} // namespace vclock
