#include "fdnytas.hpp"
#include <random>
#include <wincrypt.h>
#include <cstdio>
#include <cstdarg>
#include <mutex>
#include <algorithm>

Config g_cfg;

static std::mutex g_logMutex;
static FILE* g_log;

std::wstring GameDir()
{
	wchar_t buf[MAX_PATH];
	GetModuleFileNameW(nullptr, buf, MAX_PATH);
	std::wstring s(buf);
	return s.substr(0, s.find_last_of(L"\\/") + 1);
}

std::string GameDirA()
{
	char buf[MAX_PATH];
	GetModuleFileNameA(nullptr, buf, MAX_PATH);
	std::string s(buf);
	return s.substr(0, s.find_last_of("\\/") + 1);
}

std::string ResolvePath(const std::string& p)
{
	if (p.size() > 1 && (p[1] == ':' || p[0] == '\\' || p[0] == '/'))
		return p;
	return GameDirA() + p;
}

void Log(const char* fmt, ...)
{
	std::lock_guard<std::mutex> lock(g_logMutex);
	if (!g_log) {
		g_log = _wfopen((GameDir() + L"fdnytas.log").c_str(), L"w");
		if (!g_log)
			return;
	}
	SYSTEMTIME st;
	GetLocalTime(&st);
	fprintf(g_log, "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
	va_list args;
	va_start(args, fmt);
	vfprintf(g_log, fmt, args);
	va_end(args);
	fputc('\n', g_log);
	fflush(g_log);
}

// ---------------------------------------------------------------------------
// Keys
// ---------------------------------------------------------------------------
static const struct { const char* name; int vk; } kKeys[] = {
	{"ESCAPE", VK_ESCAPE}, {"RETURN", VK_RETURN}, {"ENTER", VK_RETURN}, {"SPACE", VK_SPACE},
	{"BACK", VK_BACK}, {"BACKSPACE", VK_BACK}, {"TAB", VK_TAB}, {"UP", VK_UP}, {"DOWN", VK_DOWN},
	{"LEFT", VK_LEFT}, {"RIGHT", VK_RIGHT}, {"HOME", VK_HOME}, {"END", VK_END},
	{"PRIOR", VK_PRIOR}, {"PAGEUP", VK_PRIOR}, {"NEXT", VK_NEXT}, {"PAGEDOWN", VK_NEXT},
	{"INSERT", VK_INSERT}, {"DELETE", VK_DELETE}, {"SHIFT", VK_SHIFT}, {"CONTROL", VK_CONTROL},
	{"MENU", VK_MENU}, {"ALT", VK_MENU}, {"PAUSE", VK_PAUSE}, {"CAPITAL", VK_CAPITAL},
	{"F1", VK_F1}, {"F2", VK_F2}, {"F3", VK_F3}, {"F4", VK_F4}, {"F5", VK_F5}, {"F6", VK_F6},
	{"F7", VK_F7}, {"F8", VK_F8}, {"F9", VK_F9}, {"F10", VK_F10}, {"F11", VK_F11}, {"F12", VK_F12},
	{"NUMPAD0", VK_NUMPAD0}, {"NUMPAD1", VK_NUMPAD1}, {"NUMPAD2", VK_NUMPAD2}, {"NUMPAD3", VK_NUMPAD3},
	{"NUMPAD4", VK_NUMPAD4}, {"NUMPAD5", VK_NUMPAD5}, {"NUMPAD6", VK_NUMPAD6}, {"NUMPAD7", VK_NUMPAD7},
	{"NUMPAD8", VK_NUMPAD8}, {"NUMPAD9", VK_NUMPAD9}, {"MINUS", VK_OEM_MINUS}, {"EQUALS", VK_OEM_PLUS},
	{"COMMA", VK_OEM_COMMA}, {"PERIOD", VK_OEM_PERIOD}, {"SLASH", VK_OEM_2}, {"GRAVE", VK_OEM_3},
	{"SEMICOLON", VK_OEM_1}, {"APOSTROPHE", VK_OEM_7}, {"LBRACKET", VK_OEM_4}, {"RBRACKET", VK_OEM_6},
	{"BACKSLASH", VK_OEM_5},
};

int VKFromName(const std::string& n)
{
	std::string name = n;
	std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return (char)toupper(c); });
	if (name.size() == 1 && (isalnum((unsigned char)name[0])))
		return name[0];
	if (name.size() > 3 && name.compare(0, 3, "VK_") == 0)
		name = name.substr(3);
	for (auto& k : kKeys)
		if (name == k.name)
			return k.vk;
	if (name.size() > 2 && name[0] == '0' && name[1] == 'X')
		return (int)strtoul(name.c_str() + 2, nullptr, 16);
	return 0;
}

std::string NameFromVK(int vk)
{
	if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'))
		return std::string(1, (char)vk);
	for (auto& k : kKeys)
		if (k.vk == vk)
			return k.name;
	char buf[16];
	sprintf(buf, "0x%02X", vk);
	return buf;
}

// ---------------------------------------------------------------------------
// Config (fdnytas.ini next to the exe)
// ---------------------------------------------------------------------------
static std::string IniStr(const char* sec, const char* key, const std::string& def, const std::string& path)
{
	char buf[1024];
	GetPrivateProfileStringA(sec, key, def.c_str(), buf, sizeof(buf), path.c_str());
	return buf;
}

static int IniKey(const char* key, int def, const std::string& path)
{
	auto s = IniStr("hotkeys", key, NameFromVK(def), path);
	int vk = VKFromName(s);
	if (!vk) {
		Log("ini: unknown key name '%s' for %s, using %s", s.c_str(), key, NameFromVK(def).c_str());
		return def;
	}
	return vk;
}

std::string NewRecording()
{
	SYSTEMTIME t;
	GetLocalTime(&t);
	char name[40];
	sprintf(name, "%04d%02d%02d_%02d%02d%02d_%08X", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, (unsigned)std::random_device()());
	return ResolvePath(g_cfg.recordFolder) + "\\" + name + "\\" + name + ".fdnytas";
}

std::string ScriptToPlay()
{
	auto exists = [](const std::string& path) { return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES; };
	return exists(ResolvePath(g_cfg.script)) || !exists(g_cfg.lastRecording) ? g_cfg.script : g_cfg.lastRecording;
}

static const char kDefaultIni[] =
	"; fdnytas settings. Paths are relative to the game folder.\r\n"
	"[fdnytas]\r\n"
	"; Script played by the Play hotkey. While it doesn't exist, that plays the last recording.\r\n"
	"Script=tas\\run.fdnytas\r\n"
	"; Where the Record hotkey puts recordings. Each gets a folder of its own, named after the time and a random number\r\n"
	"; (20261003_134526_DEADBEEF), with the script, its state log, the profiles it starts with and the settings: all that\r\n"
	"; another copy of the game needs to play it.\r\n"
	"RecordFolder=tas\\recordings\r\n"
	"; Frametime used while recording (whole milliseconds, 0.017 to 0.1).\r\n"
	"RecordFrametime=0.017\r\n"
	"; Start state for recordings: menu (fresh profiles), or load <name> (profiles from tas\\profiles\\<name>\\).\r\n"
	"RecordLoad=menu\r\n"
	"; Zero new heap memory during playback, so uninitialised game fields (fire spread) are the same every run.\r\n"
	"; Recordings always do. Only set 0 to experiment with desyncs.\r\n"
	"ZeroHeap=1\r\n"
	"; Game RNG seed used while recording (0 = pick one from the clock).\r\n"
	"RecordSeed=0\r\n"
	"; Draw the status text in the game, and show it in the window title.\r\n"
	"Overlay=1\r\n"
	"TitleStatus=1\r\n"
	"; Run the game at 1024x768 in a normal window, whatever FDNYFireFighter.cfg says, and never change the desktop's\r\n"
	"; display mode (needs a windowed renderer such as dgVoodoo2 with FullScreenMode=false).\r\n"
	"Windowed=1\r\n"
	"; Skip the intro movies (they switch the desktop resolution).\r\n"
	"SkipIntro=1\r\n"
	"; Write a per-frame state hash log (tas\\<demo>.log or tas\\state.log).\r\n"
	"StateLog=1\r\n"
	"\r\n"
	"[speedrun]\r\n"
	"; The rules of speedruns. They count for normal play and for recordings, which say so in their first frame.\r\n"
	"; A script that is played always gets the ones it was made with.\r\n"
	"; FixedVictims=1: every victim is always at the same place (those of Rescue% runs), instead of a random one.\r\n"
	"FixedVictims=1\r\n"
	"; SkipHoseMissions=1: leaves out the four missions with the fire truck.\r\n"
	"SkipHoseMissions=1\r\n"
	"; RescueBot=0 turns the RescueBot off. Spawns_<map>=s,s,... gives a map's victims other places than FixedVictims\r\n"
	"; (0 = where the level has them, 1..N = alternate spots, x = random), or off.\r\n"
	"RescueBot=1\r\n"
	"\r\n"
	"; Key names: A-Z, 0-9, F1-F12, ESCAPE, PAUSE, NUMPAD0-9, ... or 0x hex virtual-key codes.\r\n"
	"[hotkeys]\r\n"
	"Pause=F5\r\n"
	"FrameAdvance=F6\r\n"
	"Resume=F7\r\n"
	"; FastForward is held; the 2x/5x/10x keys toggle (press again for normal speed).\r\n"
	"FastForward=F8\r\n"
	"FastForward2x=F1\r\n"
	"FastForward5x=F2\r\n"
	"FastForward10x=F3\r\n"
	"PlayScript=F9\r\n"
	"Record=F11\r\n";

void LoadConfig()
{
	auto path = GameDirA() + "fdnytas.ini";
	if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
		if (FILE* f = fopen(path.c_str(), "wb")) {
			fwrite(kDefaultIni, 1, sizeof(kDefaultIni) - 1, f);
			fclose(f);
			Log("Wrote default %s", path.c_str());
		}
	}
	g_cfg.script = IniStr("fdnytas", "Script", g_cfg.script, path);
	g_cfg.recordFolder = IniStr("fdnytas", "RecordFolder", g_cfg.recordFolder, path);
	g_cfg.lastRecording = IniStr("stats", "LastRecording", "", path);
	g_cfg.recordFrametime = IniStr("fdnytas", "RecordFrametime", g_cfg.recordFrametime, path);
	// [speedrun]: Spawns_<map> replaces what FixedVictims has for that map.
	g_cfg.speedrun.clear();
	g_cfg.skipHose = GetPrivateProfileIntA("speedrun", "SkipHoseMissions", 1, path.c_str()) != 0;
	if (GetPrivateProfileIntA("speedrun", "FixedVictims", 1, path.c_str()) != 0)
		for (auto& map : speedrun::fixedVictims)
			if (IniStr("speedrun", ("Spawns_" + map.first).c_str(), "", path).empty())
				g_cfg.speedrun.push_back("spawns " + map.first + " " + map.second);
	if (GetPrivateProfileIntA("speedrun", "RescueBot", 1, path.c_str()) == 0)
		g_cfg.speedrun.push_back("rescuebot 0");
	{
		char keys[4096] = {};
		GetPrivateProfileStringA("speedrun", nullptr, "", keys, sizeof(keys), path.c_str());
		for (const char* k = keys; *k; k += strlen(k) + 1) {
			if (_strnicmp(k, "Spawns_", 7))
				continue;
			char v[256] = {};
			GetPrivateProfileStringA("speedrun", k, "", v, sizeof(v), path.c_str());
			std::string list = v;
			list.erase(std::remove(list.begin(), list.end(), ' '), list.end());
			if (!list.empty())
				g_cfg.speedrun.push_back(std::string("spawns ") + (k + 7) + " " + list);
		}
	}
	g_cfg.zeroHeap = GetPrivateProfileIntA("fdnytas", "ZeroHeap", 1, path.c_str()) != 0;
	g_cfg.recordLoad = IniStr("fdnytas", "RecordLoad", g_cfg.recordLoad, path);
	g_cfg.recordSeed = (unsigned)strtoul(IniStr("fdnytas", "RecordSeed", "0", path).c_str(), nullptr, 0);
	g_cfg.overlay = IniStr("fdnytas", "Overlay", "1", path) != "0";
	g_cfg.titleStatus = IniStr("fdnytas", "TitleStatus", "1", path) != "0";
	g_cfg.stateLog = IniStr("fdnytas", "StateLog", "1", path) != "0";
	g_cfg.skipIntro = IniStr("fdnytas", "SkipIntro", "1", path) != "0";
	g_cfg.windowed = IniStr("fdnytas", "Windowed", "0", path) != "0";
	g_cfg.vkPause = IniKey("Pause", g_cfg.vkPause, path);
	g_cfg.vkAdvance = IniKey("FrameAdvance", g_cfg.vkAdvance, path);
	g_cfg.vkResume = IniKey("Resume", g_cfg.vkResume, path);
	g_cfg.vkFastForward = IniKey("FastForward", g_cfg.vkFastForward, path);
	g_cfg.vkPlay = IniKey("PlayScript", g_cfg.vkPlay, path);
	g_cfg.vkRecord = IniKey("Record", g_cfg.vkRecord, path);
	g_cfg.vkFF2 = IniKey("FastForward2x", g_cfg.vkFF2, path);
	g_cfg.vkFF5 = IniKey("FastForward5x", g_cfg.vkFF5, path);
	g_cfg.vkFF10 = IniKey("FastForward10x", g_cfg.vkFF10, path);
	Log("Config: script=%s record=%s frametime=%s overlay=%d statelog=%d",
		g_cfg.script.c_str(), g_cfg.recordFolder.c_str(), g_cfg.recordFrametime.c_str(), g_cfg.overlay, g_cfg.stateLog);
}

// ---------------------------------------------------------------------------
// Patching
// ---------------------------------------------------------------------------
bool PatchIAT(HMODULE module, const char* dll, const char* func, void* hook, void** orig)
{
	if (!module)
		return false;
	auto base = reinterpret_cast<uint8_t*>(module);
	auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
	auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
	auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	if (!dir.VirtualAddress)
		return false;
	for (auto imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
		if (_stricmp(reinterpret_cast<char*>(base + imp->Name), dll) != 0)
			continue;
		auto thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
		auto name = reinterpret_cast<IMAGE_THUNK_DATA*>(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
		for (; name->u1.AddressOfData; ++thunk, ++name) {
			if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal))
				continue;
			auto ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + name->u1.AddressOfData);
			if (strcmp(reinterpret_cast<char*>(ibn->Name), func) != 0)
				continue;
			DWORD old;
			VirtualProtect(&thunk->u1.Function, sizeof(void*), PAGE_READWRITE, &old);
			if (orig && !*orig)
				*orig = reinterpret_cast<void*>(thunk->u1.Function);
			thunk->u1.Function = reinterpret_cast<uintptr_t>(hook);
			VirtualProtect(&thunk->u1.Function, sizeof(void*), old, &old);
			return true;
		}
	}
	return false;
}

void WriteCall(uintptr_t at, void* target)
{
	DWORD old;
	auto p = reinterpret_cast<uint8_t*>(at);
	VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old);
	p[0] = 0xE8;
	*reinterpret_cast<int32_t*>(p + 1) = static_cast<int32_t>(reinterpret_cast<uintptr_t>(target) - (at + 5));
	VirtualProtect(p, 5, old, &old);
	FlushInstructionCache(GetCurrentProcess(), p, 5);
}

// ---------------------------------------------------------------------------
// SHA-1
// ---------------------------------------------------------------------------
class Sha1 {
public:
	Sha1()
	{
		CryptAcquireContextA(&prov, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT);
		CryptCreateHash(prov, CALG_SHA1, 0, 0, &hash);
	}
	~Sha1()
	{
		CryptDestroyHash(hash);
		CryptReleaseContext(prov, 0);
	}
	void Add(const void* data, size_t n) { CryptHashData(hash, static_cast<const BYTE*>(data), (DWORD)n, 0); }
	bool AddFile(const std::string& path)
	{
		FILE* f = fopen(path.c_str(), "rb");
		if (!f)
			return false;
		uint8_t buf[65536];
		size_t n;
		while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
			Add(buf, n);
		fclose(f);
		return true;
	}
	std::string Text()
	{
		BYTE digest[20];
		DWORD len = sizeof(digest);
		if (!CryptGetHashParam(hash, HP_HASHVAL, digest, &len, 0))
			return "?";
		std::string out;
		char hex[3];
		for (DWORD i = 0; i < len; ++i) {
			sprintf(hex, "%02x", digest[i]);
			out += hex;
		}
		return out;
	}

private:
	HCRYPTPROV prov = 0;
	HCRYPTHASH hash = 0;
};

std::string FileSha1(const std::string& path)
{
	Sha1 sha;
	return sha.AddFile(path) ? sha.Text() : "?";
}

// The files of a folder in lower case and in order, with their sizes.
static std::vector<std::pair<std::string, DWORD>> ListFiles(const std::string& folder, const char* pattern)
{
	std::vector<std::pair<std::string, DWORD>> files;
	WIN32_FIND_DATAA fd;
	HANDLE h = FindFirstFileA((folder + pattern).c_str(), &fd);
	if (h == INVALID_HANDLE_VALUE)
		return files;
	do {
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			continue;
		std::string name = fd.cFileName;
		std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return (char)tolower(c); });
		files.push_back({name, fd.nFileSizeLow});
	} while (FindNextFileA(h, &fd));
	FindClose(h);
	std::sort(files.begin(), files.end());
	return files;
}

std::string DataSha1()
{
	Sha1 sha;
	std::string resdefs = GameDirA() + "Data\\ResDefs\\";
	for (auto& f : ListFiles(resdefs, "*")) {
		sha.Add(f.first.data(), f.first.size());
		sha.AddFile(resdefs + f.first);
	}
	for (auto& f : ListFiles(GameDirA() + "Data\\Maps\\", "*.bsp")) {
		auto line = f.first + " " + std::to_string(f.second) + "\n";
		sha.Add(line.data(), line.size());
	}
	return sha.Text();
}
