// Support for a "moved" FDNYFirefighter.exe (the decomp project's matching rebuild):
// the original .text (0x401000-0x4dc000) stays byte-for-byte in place, and every
// function is relinked into a new section. Relinked calls go to the new copies,
// while pointers in data (vtables, callbacks, the WNDPROC) still reach the old ones,
// so both copies may run, and every hook and patch is applied to both.
//
// FDNYTAS_MAP names a text map (relative paths from the game folder): one
// "old_hex new_hex [c]" line per label (function starts and branch targets inside
// them), sorted by old address; "c" marks a function whose new copy was compiled
// from C. Lines starting with '#' are comments. With no map, nothing here does
// anything and only the original addresses are used.
#include "fdnytas.hpp"
#include <algorithm>
#include <fstream>
#include <sstream>

namespace reloc {

struct Entry { uintptr_t from, to; bool c; };
static std::vector<Entry> s_map;
static const uintptr_t kTextStart = 0x401000, kTextEnd = 0x4dc000;

bool Load(const std::string& path, std::string& error)
{
	std::ifstream f(path);
	if (!f) {
		error = "can't open " + path;
		return false;
	}
	std::vector<Entry> map;
	std::string line;
	int n = 0;
	while (std::getline(f, line)) {
		++n;
		if (line.empty() || line[0] == '#' || line.find_first_not_of(" \t\r") == std::string::npos)
			continue;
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
		if (!map.empty() && e.from <= map.back().from) {
			error = path + " line " + std::to_string(n) + ": not sorted by old address";
			return false;
		}
		map.push_back(e);
	}
	if (map.empty()) {
		error = path + " has no entries";
		return false;
	}
	s_map.swap(map);
	return true;
}

bool Active() { return !s_map.empty(); }
size_t Count() { return s_map.size(); }

uintptr_t Reloc(uintptr_t old)
{
	if (s_map.empty() || old < kTextStart || old >= kTextEnd)
		return 0;
	auto it = std::upper_bound(s_map.begin(), s_map.end(), old, [](uintptr_t a, const Entry& e) { return a < e.from; });
	if (it == s_map.begin())
		return 0;
	--it;
	uintptr_t off = old - it->from;
	if (it->c && off != 0)
		return 0; // recompiled from C: no matching site inside it
	return it->to + off;
}

uintptr_t Moved(uintptr_t old, const char* what)
{
	if (s_map.empty())
		return 0;
	uintptr_t r = Reloc(old);
	if (!r) {
		Log("can't patch %s at %08X: no relocated site (compiled from C, or not in the map)", what, (unsigned)old);
		return 0;
	}
	return r == old ? 0 : r;
}

uintptr_t Fn(uintptr_t old)
{
	uintptr_t r = Reloc(old);
	return r ? r : old;
}

} // namespace reloc
