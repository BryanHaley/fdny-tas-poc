// Which missions the game has, in which order.
//
// Data\ResDefs\thegame.lev lists them. The next mission is the one after the last
// finished, so a run recorded with another list plays another level. The list in use
// can differ from the file: SkipHoseMissions=1 leaves out the missions with the fire
// truck, and a script's `missions` command names the ones it was made with. The game
// then reads tas\_missions.lev instead (it opens the list once, as it starts).
//
// A profile stores the number of its last finished mission in the file's list, so the
// number is converted as profiles are read and written: they fit any list.
#include "fdnytas.hpp"
#include <MinHook.h>
#include <algorithm>
#include <fstream>
#include <sstream>

namespace missions {

struct Mission {
	std::string name, text; // its lines in the file
	bool hose = false;
	int number = -1;        // in the file
};
static std::string s_start;            // what is before the first mission
static std::vector<Mission> s_all, s_used;
static std::string s_path;             // of the list the game gets instead, if any

static std::string Lower(std::string s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
	return s;
}

static bool ReadFile()
{
	std::ifstream f(GameDirA() + "Data\\ResDefs\\thegame.lev");
	if (!f)
		return false;
	std::string line;
	while (std::getline(f, line)) {
		while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
			line.pop_back();
		std::istringstream ss(line);
		std::string word, value;
		ss >> word >> value;
		if (line.empty() || line[0] == ';')
			continue;
		if (word == "level:") {
			s_all.emplace_back();
			s_all.back().name = value;
			s_all.back().number = (int)s_all.size() - 1;
		} else if (word == "rrf:" && !s_all.empty())
			s_all.back().hose = Lower(value).find("hose") != std::string::npos;
		(s_all.empty() ? s_start : s_all.back().text) += line + "\n";
	}
	return !s_all.empty();
}

// A mission by its map. A later part of a level (boat_b), which the file doesn't list,
// is like the part that it does (boat_a).
static bool Find(const std::string& name, Mission& out)
{
	auto stem = [](const std::string& n) { return Lower(n.substr(0, n.rfind('_'))); };
	for (auto& m : s_all)
		if (Lower(m.name) == Lower(name)) {
			out = m;
			return true;
		}
	for (auto& m : s_all)
		if (!m.hose && name.rfind('_') != std::string::npos && m.name.rfind('_') != std::string::npos && stem(m.name) == stem(name)) {
			out = m;
			out.name = name;
			out.text = "level: " + name + "\n" + m.text.substr(m.text.find('\n') + 1);
			return true;
		}
	return false;
}

int FromFile(int number)
{
	int n = 0;
	while (n < (int)s_used.size() && s_used[n].number <= number)
		++n;
	return n - 1;
}

int ToFile(int index)
{
	// The missions that are left out count as finished with the one before them.
	int count = (int)s_used.size();
	if (index >= count)
		return index;
	int next = index + 1 < count ? s_used[index + 1].number : (int)s_all.size();
	return std::max(index < 0 ? -1 : s_used[index].number, next - 1);
}

// TPlayerInfo::ReadBlock/WriteBlock(reader/writer); the last finished mission is at +4.
using Block_t = void(__fastcall*)(void* self, void* edx, void* stream);
static Block_t o_ReadBlock[2], o_WriteBlock[2];

template<int C>
static void __fastcall h_ReadBlock(void* self, void* edx, void* stream)
{
	o_ReadBlock[C](self, edx, stream);
	int& last = reinterpret_cast<int*>(self)[1];
	last = FromFile(last);
}

template<int C>
static void __fastcall h_WriteBlock(void* self, void* edx, void* stream)
{
	int& last = reinterpret_cast<int*>(self)[1];
	int kept = last;
	last = ToFile(kept);
	o_WriteBlock[C](self, edx, stream);
	last = kept;
}

static void HookBlock(uintptr_t at, const char* name, Block_t d0, Block_t d1, Block_t* orig)
{
	uintptr_t places[2] = {reloc::Kept(at), reloc::Moved(at, name)};
	Block_t detours[2] = {d0, d1};
	bool any = false;
	for (int c = 0; c < 2; ++c)
		if (places[c] && reloc::Live(places[c], 5))
			any |= MH_CreateHook((void*)places[c], (void*)detours[c], (void**)&orig[c]) == MH_OK && MH_EnableHook((void*)places[c]) == MH_OK;
	if (!any)
		Log("missions: %s could not be hooked; careers will be off by the missions left out", name);
}

static HANDLE WINAPI h_CreateFileA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl)
{
	if (name) {
		std::string n = Lower(name), file = "resdefs\\thegame.lev";
		std::replace(n.begin(), n.end(), '/', '\\');
		if (n.size() >= file.size() && n.compare(n.size() - file.size(), file.size(), file) == 0)
			name = s_path.c_str();
	}
	return CreateFileA(name, access, share, sa, disp, flags, tmpl);
}

std::string List()
{
	std::string list;
	for (auto& m : s_used)
		list += (list.empty() ? "" : ",") + m.name;
	return list;
}

std::string Check(const std::string& list)
{
	std::stringstream ss(list);
	std::string name;
	Mission m;
	while (std::getline(ss, name, ','))
		if (!Find(name, m))
			return "missions: the game has no mission '" + name + "'";
	return "";
}

void Prepare(const std::string& list, bool skipHose)
{
	if (!ReadFile()) {
		Log("missions: Data\\ResDefs\\thegame.lev could not be read");
		return;
	}
	if (list.empty()) {
		for (auto& m : s_all)
			if (!skipHose || !m.hose)
				s_used.push_back(m);
	} else {
		std::stringstream ss(list);
		std::string name;
		Mission m;
		while (std::getline(ss, name, ','))
			if (Find(name, m))
				s_used.push_back(m);
	}
	Log("missions: %s", List().c_str());
	bool same = s_used.size() == s_all.size();
	for (size_t i = 0; same && i < s_all.size(); ++i)
		same = s_used[i].name == s_all[i].name;
	if (same || s_used.empty())
		return;

	CreateDirectoryA((GameDirA() + "tas").c_str(), nullptr);
	s_path = GameDirA() + "tas\\_missions.lev";
	std::ofstream out(s_path);
	out << s_start;
	for (auto& m : s_used)
		out << m.text;
	out.close();
	if (!out) {
		Log("missions: could not write %s: the game uses its own list", s_path.c_str());
		s_used = s_all;
		return;
	}
	if (!PatchIAT(GetModuleHandleA(nullptr), "KERNEL32.dll", "CreateFileA", (void*)h_CreateFileA, nullptr)) {
		Log("missions: CreateFileA could not be hooked: the game uses its own list");
		s_used = s_all;
		return;
	}
	HookBlock(addr::PlayerInfo_ReadBlock, "TPlayerInfo::ReadBlock", h_ReadBlock<0>, h_ReadBlock<1>, o_ReadBlock);
	HookBlock(addr::PlayerInfo_WriteBlock, "TPlayerInfo::WriteBlock", h_WriteBlock<0>, h_WriteBlock<1>, o_WriteBlock);
}

} // namespace missions
