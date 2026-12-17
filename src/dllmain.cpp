// dinput8.dll proxy: forwards to the system DLL and sets up fdnytas.
#include "fdnytas.hpp"

static HMODULE s_real;

static FARPROC Real(const char* name)
{
	if (!s_real) {
		wchar_t path[MAX_PATH];
		GetSystemDirectoryW(path, MAX_PATH);
		wcscat_s(path, L"\\dinput8.dll");
		s_real = LoadLibraryW(path);
		if (!s_real) {
			Log("Could not load the system dinput8.dll (%lu)", GetLastError());
			return nullptr;
		}
	}
	return GetProcAddress(s_real, name);
}

static const GUID IID_IDirectInput8A = {0xBF798030, 0x483A, 0x4DA2, {0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00}};
static const GUID IID_IDirectInput8W = {0xBF798031, 0x483A, 0x4DA2, {0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00}};

extern "C" HRESULT WINAPI Proxy_DirectInput8Create(HINSTANCE inst, DWORD version, REFIID riid, LPVOID* out, void* outer)
{
	using Fn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, void*);
	auto fn = reinterpret_cast<Fn>(Real("DirectInput8Create"));
	if (!fn)
		return E_FAIL;
	HRESULT hr = fn(inst, version, riid, out, outer);
	Log("DirectInput8Create(version %08lX) = %08lX", version, hr);
	if (SUCCEEDED(hr) && out && (IsEqualGUID(riid, IID_IDirectInput8A) || IsEqualGUID(riid, IID_IDirectInput8W)))
		game::OnDirectInputCreated(*out);
	return hr;
}

extern "C" HRESULT WINAPI Proxy_DllCanUnloadNow()
{
	auto fn = reinterpret_cast<HRESULT(WINAPI*)()>(Real("DllCanUnloadNow"));
	return fn ? fn() : S_FALSE;
}

extern "C" HRESULT WINAPI Proxy_DllGetClassObject(REFCLSID clsid, REFIID riid, LPVOID* out)
{
	auto fn = reinterpret_cast<HRESULT(WINAPI*)(REFCLSID, REFIID, LPVOID*)>(Real("DllGetClassObject"));
	return fn ? fn(clsid, riid, out) : E_FAIL;
}

extern "C" HRESULT WINAPI Proxy_DllRegisterServer()
{
	auto fn = reinterpret_cast<HRESULT(WINAPI*)()>(Real("DllRegisterServer"));
	return fn ? fn() : E_FAIL;
}

extern "C" HRESULT WINAPI Proxy_DllUnregisterServer()
{
	auto fn = reinterpret_cast<HRESULT(WINAPI*)()>(Real("DllUnregisterServer"));
	return fn ? fn() : E_FAIL;
}

static bool IsFDNY()
{
	auto base = reinterpret_cast<uint8_t*>(GetModuleHandleA(nullptr));
	auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
	// FDNYFirefighter.exe v2.03 (TimeDateStamp of the retail build).
	char exe[MAX_PATH];
	GetModuleFileNameA(nullptr, exe, MAX_PATH);
	Log("Host %s, TimeDateStamp %08lX", exe, nt->FileHeader.TimeDateStamp);
	if (nt->FileHeader.TimeDateStamp != 0x3C88E972)
		return false;
	if (nt->OptionalHeader.SizeOfImage == 0x107000)
		return true;
	// The decomp project's moved exe: same build, functions relinked into a new
	// section. It needs the map of old to new addresses (reloc.cpp).
	char map[MAX_PATH] = {};
	if (!GetEnvironmentVariableA("FDNYTAS_MAP", map, sizeof(map)) || !map[0]) {
		Log("SizeOfImage %08lX is not the original's (00107000) and FDNYTAS_MAP is not set: can't find the moved functions",
			nt->OptionalHeader.SizeOfImage);
		return false;
	}
	std::string path = ResolvePath(map), error;
	if (!reloc::Load(path, error)) {
		Log("SizeOfImage %08lX: FDNYTAS_MAP %s", nt->OptionalHeader.SizeOfImage, error.c_str());
		return false;
	}
	Log("Moved exe (SizeOfImage %08lX): map %s, %u entries", nt->OptionalHeader.SizeOfImage, path.c_str(), (unsigned)reloc::Count());
	return true;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID)
{
	if (reason == DLL_PROCESS_DETACH) {
		// The game was closed mid-recording: keep what was recorded.
		if (recorder::Active())
			recorder::Stop();
		return TRUE;
	}
	if (reason != DLL_PROCESS_ATTACH)
		return TRUE;
	DisableThreadLibraryCalls(inst);
	Log("fdnytas " FDNYTAS_VERSION " loaded");

	// After a relaunch, wait for the old instance to exit: the game refuses to
	// start while another copy holds its single-instance mutex.
	char pid[16];
	if (GetEnvironmentVariableA("FDNYTAS_PARENT", pid, sizeof(pid))) {
		SetEnvironmentVariableA("FDNYTAS_PARENT", nullptr);
		if (HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, strtoul(pid, nullptr, 10))) {
			WaitForSingleObject(parent, 15000);
			CloseHandle(parent);
		}
	}

	LoadConfig();
	if (!IsFDNY()) {
		Log("Not FDNYFirefighter.exe v2.03: running as a plain dinput8 proxy");
		return TRUE;
	}
	game::InstallHooks();
	return TRUE;
}
