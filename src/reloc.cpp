// Address maps for rebuilt ("moved") copies of FDNYFirefighter.exe and its DLLs.
//
// The decomp project rebuilds the game's binaries with code (and possibly data)
// at new places. A map says where each old location now is; with it, every hook,
// patch and call the DLL makes, and every game address it reads, follows the map.
// Without a map, or for a location the map does not cover, the original address is
// used, so the retail game behaves exactly as before.
//
// Old addresses are always the retail files' (exe at 0x400000, the DLLs at their
// ImageBase 0x10000000). New addresses are at the rebuilt file's own ImageBase;
// DLLs are converted to where they are loaded.
//
// FDNYTAS_MAP lists map files, separated by ';' (relative paths from the game
// folder). An entry "Module.dll=path" says the whole file is for that module.
// In a file, "[Module.dll]" starts that module's section; lines before any section
// are for the exe. Each line is "old_hex new_hex [c]": one per label (function
// starts, branch targets, and any data labels), sorted by old address. An address
// maps through the greatest label at or below it in the same retail section, at
// the same offset; "c" marks a function compiled from C, inside which (offset > 0)
// nothing maps. Lines starting with '#' are comments.
//
// The moved exe so far keeps its original code in place as well, reached through
// pointers in data, so code hooks and patches go to both copies. The moved DLLs
// blank their original code (int3); a copy that is not there is skipped.
#include "fdnytas.hpp"
#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>

namespace reloc {

struct Entry { uintptr_t from, to; bool c; };
struct Section { uintptr_t start, end; };

struct ModuleMap {
	std::vector<Entry> entries;
	uintptr_t retailBase = 0;            // old addresses are at this base
	std::vector<Section> retail;         // the retail file's sections (old addresses)
};

static std::map<std::string, ModuleMap> s_maps; // lower-case module file name ("" = the exe)
static size_t s_count;
static bool s_replaced;                      // the exe has no original copy: a line "replaced" in its map
static const ModuleMap* s_exe;               // fast path for the exe

static std::string Lower(std::string s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
	return s;
}

// The retail files' sections: old addresses are only mapped within one of these.
static void SetRetailLayout(const std::string& key, ModuleMap& m)
{
	struct Layout { const char* key; uintptr_t base; Section secs[4]; };
	static const Layout layouts[] = {
		{"", 0x400000, {{0x401000, 0x4db98f}, {0x4dc000, 0x4fead4}, {0x4ff000, 0x505438}, {0x506000, 0x506bd0}}},
		{"d3ddrv.dll", 0x10000000, {{0x10001000, 0x10014a3c}, {0x10015000, 0x1001eed8}, {0x1001f000, 0x1052cd08}, {0, 0}}},
		{"genesis.dll", 0x10000000, {{0x10001000, 0x10050f50}, {0x10051000, 0x1005ecf8}, {0x1005f000, 0x1038bea4}, {0, 0}}},
	};
	for (auto& l : layouts)
		if (key == l.key) {
			m.retailBase = l.base;
			for (auto& s : l.secs)
				if (s.end)
					m.retail.push_back(s);
			return;
		}
	m.retailBase = 0x10000000; // another DLL: no known layout, so no section bounds
}

static bool LoadFile(const std::string& path, std::string module, std::string& error)
{
	std::ifstream f(path);
	if (!f) {
		error = "can't open " + path;
		return false;
	}
	std::string line;
	int n = 0;
	while (std::getline(f, line)) {
		++n;
		auto first = line.find_first_not_of(" \t\r");
		if (first == std::string::npos || line[first] == '#')
			continue;
		if (line.compare(first, 8, "replaced") == 0) {
			s_replaced = true;
			continue;
		}
		if (line[first] == '[') {
			auto close = line.find(']', first);
			if (close == std::string::npos) {
				error = path + " line " + std::to_string(n) + ": expected '[Module.dll]'";
				return false;
			}
			module = Lower(line.substr(first + 1, close - first - 1));
			continue;
		}
		std::istringstream ss(line);
		std::string a, b, c;
		ss >> a >> b >> c;
		char* end1 = nullptr;
		char* end2 = nullptr;
		Entry e;
		e.from = strtoul(a.c_str(), &end1, 16);
		e.to = strtoul(b.c_str(), &end2, 16);
		e.c = c == "c";
		if (a.empty() || b.empty() || *end1 || *end2 || (!c.empty() && !e.c)) {
			error = path + " line " + std::to_string(n) + ": expected 'old_hex new_hex [c]'";
			return false;
		}
		auto& map = s_maps[module].entries;
		if (!map.empty() && e.from <= map.back().from) {
			error = path + " line " + std::to_string(n) + ": not sorted by old address";
			return false;
		}
		map.push_back(e);
		++s_count;
	}
	return true;
}

bool Load(const std::string& list, std::string& error)
{
	std::stringstream ss(list);
	std::string item;
	while (std::getline(ss, item, ';')) {
		if (item.empty())
			continue;
		std::string module;
		auto eq = item.find('=');
		if (eq != std::string::npos) {
			module = Lower(item.substr(0, eq));
			item = item.substr(eq + 1);
		}
		auto path = ResolvePath(item);
		if (!LoadFile(path, module, error))
			return false;
		Log("Address map %s read", path.c_str());
	}
	for (auto it = s_maps.begin(); it != s_maps.end();)
		it = it->second.entries.empty() ? s_maps.erase(it) : std::next(it);
	if (s_maps.empty()) {
		error = "no entries in " + list;
		return false;
	}
	for (auto& m : s_maps) {
		SetRetailLayout(m.first, m.second);
		Log("Address map for %s: %u entries", m.first.empty() ? "the exe" : m.first.c_str(), (unsigned)m.second.entries.size());
	}
	auto exe = s_maps.find("");
	s_exe = exe == s_maps.end() ? nullptr : &exe->second;
	return true;
}

bool Active() { return !s_maps.empty(); }
bool HasExe() { return s_exe != nullptr; }
size_t Count() { return s_count; }

void DropExe()
{
	if (s_maps.erase("")) {
		s_exe = nullptr;
		Log("Address map: the exe is the original, so its map section is not used");
	}
}

// The new address (at the rebuilt file's ImageBase) of an old one, or 0.
static uintptr_t Lookup(const ModuleMap& m, uintptr_t old)
{
	const Section* sec = nullptr;
	for (auto& s : m.retail)
		if (old >= s.start && old < s.end)
			sec = &s;
	if (!m.retail.empty() && !sec)
		return 0;
	auto& map = m.entries;
	auto it = std::upper_bound(map.begin(), map.end(), old, [](uintptr_t a, const Entry& e) { return a < e.from; });
	if (it == map.begin())
		return 0;
	--it;
	if (sec && it->from < sec->start)
		return 0; // no label in this section
	uintptr_t off = old - it->from;
	if (it->c && off != 0)
		return 0; // compiled from C: no matching site inside it
	return it->to + off;
}

uintptr_t Reloc(uintptr_t old)
{
	return s_exe ? Lookup(*s_exe, old) : 0;
}

static const ModuleMap* MapOf(HMODULE m)
{
	if (s_maps.empty() || !m)
		return nullptr;
	char name[MAX_PATH];
	GetModuleFileNameA(m, name, MAX_PATH);
	const char* slash = strrchr(name, '\\');
	auto it = s_maps.find(Lower(slash ? slash + 1 : name));
	return it == s_maps.end() ? nullptr : &it->second;
}

uintptr_t RelocRva(HMODULE m, uintptr_t rva)
{
	auto map = MapOf(m);
	if (!map)
		return 0;
	uintptr_t to = Lookup(*map, map->retailBase + rva);
	if (!to)
		return 0;
	auto base = reinterpret_cast<uint8_t*>(m);
	auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
	return to - nt->OptionalHeader.ImageBase + reinterpret_cast<uintptr_t>(m);
}

uintptr_t Moved(uintptr_t old, const char* what)
{
	if (!s_exe)
		return 0;
	uintptr_t r = Reloc(old);
	if (!r) {
		Log("can't patch %s at %08X: no relocated site (compiled from C, or not in the map)", what, (unsigned)old);
		return 0;
	}
	return r == old && !s_replaced ? 0 : r;
}

uintptr_t MovedRva(HMODULE m, uintptr_t rva, const char* what)
{
	if (!MapOf(m))
		return 0;
	uintptr_t r = RelocRva(m, rva);
	if (!r) {
		Log("can't patch %s at RVA %X: no relocated site (compiled from C, or not in the map)", what, (unsigned)rva);
		return 0;
	}
	return r == reinterpret_cast<uintptr_t>(m) + rva ? 0 : r;
}

uintptr_t At(uintptr_t old)
{
	if (!s_exe)
		return old;
	uintptr_t r = Lookup(*s_exe, old);
	return r ? r : old;
}

uintptr_t Kept(uintptr_t old) { return s_exe && s_replaced ? 0 : old; }

bool Live(uintptr_t at, size_t n)
{
	if (!at)
		return false;
	if (s_maps.empty())
		return true; // the retail game: as before
	MEMORY_BASIC_INFORMATION mbi;
	if (!VirtualQuery(reinterpret_cast<void*>(at), &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT
			|| !(mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
		return false;
	if (reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize < at + n)
		return false;
	return *reinterpret_cast<const uint8_t*>(at) != 0xCC; // blanked
}

} // namespace reloc
