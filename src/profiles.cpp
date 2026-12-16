// Player profiles (Saves\player%i.rb) are the game's only saved state, and the
// game rewrites them while playing. During a TAS session every access to Saves\
// goes to tas\_session_saves\ instead, which is reset when the session's process
// starts:
//   load_command menu / newgame ... -> empty (the game creates default profiles)
//   load_command load <name>        -> a copy of tas\profiles\<name>\
// so every run starts from the same profiles and the real ones are left alone.
#include "fdnytas.hpp"
#include <MinHook.h>
#include <fstream>
#include <algorithm>

namespace profiles {

static bool s_active;
static std::string s_dir;       // "<game>\tas\_session_saves\"
static std::string s_savesAbs;  // "<game>\saves\" lower-case

static decltype(&::CreateFileA) o_CreateFileA;
static decltype(&::CreateDirectoryA) o_CreateDirectoryA;
static decltype(&::GetFileAttributesA) o_GetFileAttributesA;
static decltype(&::DeleteFileA) o_DeleteFileA;
static decltype(&::FindFirstFileA) o_FindFirstFileA;

// Returns the redirected path, or "" if the path is not under Saves\.
static std::string Redirect(const char* path)
{
	if (!s_active || !path)
		return "";
	std::string p = path, lower = path;
	std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return (char)tolower(c); });
	std::replace(lower.begin(), lower.end(), '/', '\\');
	size_t skip;
	if (lower.compare(0, 2, ".\\") == 0)
		lower = lower.substr(2), p = p.substr(2);
	if (lower.compare(0, 6, "saves\\") == 0 || lower == "saves")
		skip = 5;
	else if (lower.compare(0, s_savesAbs.size(), s_savesAbs) == 0)
		skip = s_savesAbs.size() - 1;
	else
		return "";
	std::string rest = p.size() > skip ? p.substr(skip + 1) : "";
	return s_dir + rest;
}

static HANDLE WINAPI h_CreateFileA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl)
{
	auto r = Redirect(name);
	return o_CreateFileA(r.empty() ? name : r.c_str(), access, share, sa, disp, flags, tmpl);
}

static BOOL WINAPI h_CreateDirectoryA(LPCSTR name, LPSECURITY_ATTRIBUTES sa)
{
	auto r = Redirect(name);
	return o_CreateDirectoryA(r.empty() ? name : r.c_str(), sa);
}

static DWORD WINAPI h_GetFileAttributesA(LPCSTR name)
{
	auto r = Redirect(name);
	return o_GetFileAttributesA(r.empty() ? name : r.c_str());
}

static BOOL WINAPI h_DeleteFileA(LPCSTR name)
{
	auto r = Redirect(name);
	return o_DeleteFileA(r.empty() ? name : r.c_str());
}

static HANDLE WINAPI h_FindFirstFileA(LPCSTR name, LPWIN32_FIND_DATAA data)
{
	auto r = Redirect(name);
	return o_FindFirstFileA(r.empty() ? name : r.c_str(), data);
}

// The script's load_command, read with a plain text scan (the full parse happens
// later, at the first frame; profiles are read before that).
static std::string ReadLoadCommand(const std::string& script)
{
	std::ifstream f(script);
	std::string line;
	while (std::getline(f, line)) {
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		if (line == "frames")
			break;
		if (line.compare(0, 13, "load_command ") == 0)
			return line.substr(13);
	}
	return "";
}

static void Hook(const char* name, void* detour, void** orig)
{
	auto target = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("kernel32.dll"), name));
	if (MH_CreateHook(target, detour, orig) == MH_OK)
		MH_EnableHook(target);
}

bool Prepare(Mode mode, const std::string& file, std::string& loadName)
{
	auto game = GameDirA();
	s_dir = game + "tas\\_session_saves\\";
	s_savesAbs = game + "saves\\";
	std::transform(s_savesAbs.begin(), s_savesAbs.end(), s_savesAbs.begin(), [](unsigned char c) { return (char)tolower(c); });

	CreateDirectoryA((game + "tas").c_str(), nullptr);
	CreateDirectoryA(s_dir.c_str(), nullptr);
	WIN32_FIND_DATAA fd;
	HANDLE h = FindFirstFileA((s_dir + "*").c_str(), &fd);
	if (h != INVALID_HANDLE_VALUE) {
		do {
			if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
				DeleteFileA((s_dir + fd.cFileName).c_str());
		} while (FindNextFileA(h, &fd));
		FindClose(h);
	}

	std::string cmd = mode == Mode::PLAYBACK ? ReadLoadCommand(ResolvePath(file)) : g_cfg.recordLoad;
	loadName.clear();
	if (cmd.compare(0, 5, "load ") == 0) {
		loadName = cmd.substr(5);
		auto src = game + "tas\\profiles\\" + loadName + "\\";
		int n = 0;
		h = FindFirstFileA((src + "*.rb").c_str(), &fd);
		if (h != INVALID_HANDLE_VALUE) {
			do {
				n += CopyFileA((src + fd.cFileName).c_str(), (s_dir + fd.cFileName).c_str(), FALSE) ? 1 : 0;
			} while (FindNextFileA(h, &fd));
			FindClose(h);
		}
		Log("profiles: copied %d profile files from %s", n, src.c_str());
		if (!n)
			return false;
	}

	Hook("CreateFileA", (void*)h_CreateFileA, (void**)&o_CreateFileA);
	Hook("CreateDirectoryA", (void*)h_CreateDirectoryA, (void**)&o_CreateDirectoryA);
	Hook("GetFileAttributesA", (void*)h_GetFileAttributesA, (void**)&o_GetFileAttributesA);
	Hook("DeleteFileA", (void*)h_DeleteFileA, (void**)&o_DeleteFileA);
	Hook("FindFirstFileA", (void*)h_FindFirstFileA, (void**)&o_FindFirstFileA);
	s_active = true;
	Log("profiles: Saves\\ redirected to %s (%s)", s_dir.c_str(), loadName.empty() ? "fresh profiles" : loadName.c_str());
	return true;
}

} // namespace profiles
