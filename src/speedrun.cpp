// Speedrun category options, ported from FDNYDeterministic.asi
// (RichardFranksComputer/fdny_info deterministic/, used with the owner's permission):
//   rescuebot 0|1      RescueBot off: TryStartRescue returns at once, and the
//                      constructor's enabled byte is 0 (no radio chatter).
//   spawns <map> <s,s,...>
//                      pin each victim's spawn spot on <map>, in spawn order:
//                      0 = the editor origin, 1..N = RCS_VictimAltSpot markers,
//                      -1 = leave it to the RNG. "spawns <map> off" clears it.
// Both are script commands (so a run states its category), applied before the
// level that uses them is constructed.
#include "fdnytas.hpp"
#include <map>
#include <sstream>
#include <algorithm>

namespace speedrun {

static const uintptr_t TryStartRescue = 0x455230;   // push -1 (6A FF) -> ret
static const uintptr_t RescueBotCtorEnable = 0x4514f3; // mov byte [esi+0x18],1: the imm8
static const uintptr_t SpawnHook = 0x45d717;        // inside VictimRescueEnt::SpawnAtSpot, before SnapToFloor
static const uintptr_t SpawnBack = 0x45d71e;
static const uintptr_t SnapToFloor = 0x49da00;
static const uint8_t kSpawnOrig[7] = {0x8b, 0xcd, 0xe8, 0xe2, 0x02, 0x04, 0x00}; // mov ecx,ebp; call SnapToFloor

static std::map<std::string, std::vector<int>> s_spawns;
static bool s_hooked;
static unsigned s_lastFrame = ~0u;
static int s_ordinal;
static std::string s_map;

static void Write(uintptr_t at, const void* bytes, size_t n)
{
	DWORD old;
	VirtualProtect(reinterpret_cast<void*>(at), n, PAGE_EXECUTE_READWRITE, &old);
	memcpy(reinterpret_cast<void*>(at), bytes, n);
	VirtualProtect(reinterpret_cast<void*>(at), n, old, &old);
	FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), n);
}

bool SetRescueBot(bool enabled)
{
	auto* start = reinterpret_cast<uint8_t*>(TryStartRescue);
	auto* imm = reinterpret_cast<uint8_t*>(RescueBotCtorEnable);
	bool known = (start[0] == 0x6a || start[0] == 0xc3) && start[1] == 0xff && (*imm == 0 || *imm == 1)
		&& imm[-3] == 0xc6 && imm[-2] == 0x46 && imm[-1] == 0x18;
	if (!known) {
		Log("rescuebot: unexpected bytes at %08X/%08X, not patched", (unsigned)TryStartRescue, (unsigned)RescueBotCtorEnable);
		return false;
	}
	uint8_t first = enabled ? 0x6a : 0xc3, en = enabled ? 1 : 0;
	Write(TryStartRescue, &first, 1);
	Write(RescueBotCtorEnable, &en, 1);
	Log("rescuebot: %s", enabled ? "on (as shipped)" : "off");
	return true;
}

static std::string CurrentMap()
{
	auto session = *reinterpret_cast<uint8_t**>(addr::pSession);
	if (!session)
		return "";
	// GameSession+0x660: the map name RequestLevelChange (0x42a260) was given,
	// which is also right after loadmap; +0x688 is the menu's TLevelInfo.
	auto str = *reinterpret_cast<char**>(session + 0x660); // String -> chars at +0xc
	if (!str || str == reinterpret_cast<char*>(0x501908) || !str[0xc]) {
		auto tli = *reinterpret_cast<uint8_t**>(session + 0x688);
		str = tli ? *reinterpret_cast<char**>(tli) : nullptr;
	}
	if (!str)
		return "";
	std::string m = str + 0xc;
	auto dot = m.find('.');
	if (dot != std::string::npos)
		m.resize(dot);
	std::transform(m.begin(), m.end(), m.begin(), [](unsigned char c) { return (char)tolower(c); });
	return m;
}

extern "C" void __cdecl OnVictimSpawn(uint8_t* victim)
{
	// Victims spawn in one burst while a level loads: a new burst restarts the order.
	unsigned frame = game::FrameCount();
	std::string map = CurrentMap();
	if (frame - s_lastFrame > 2 || map != s_map) {
		s_ordinal = 0;
		s_map = map;
		Log("spawns: victims spawning on '%s' (%s)", s_map.c_str(), s_spawns.count(s_map) ? "pinned" : "not pinned");
	}
	s_lastFrame = frame;
	int ord = s_ordinal++;
	auto it = s_spawns.find(s_map);
	if (it == s_spawns.end() || ord >= (int)it->second.size())
		return;
	int want = it->second[ord];
	if (want < 0)
		return;
	int count = *reinterpret_cast<int*>(victim + 0x204);
	auto spots = *reinterpret_cast<float***>(victim + 0x200);
	if (!spots || want >= count || !spots[want]) {
		Log("spawns: %s victim %d: spot %d out of range (%d spots), left to the RNG", s_map.c_str(), ord, want, count);
		return;
	}
	memcpy(victim + 0x4c, spots[want], 12); // the game floor-snaps it next
	Log("spawns: %s victim %d -> spot %d", s_map.c_str(), ord, want);
}

static bool InstallSpawnHook()
{
	if (s_hooked)
		return true;
	if (memcmp(reinterpret_cast<void*>(SpawnHook), kSpawnOrig, sizeof(kSpawnOrig))) {
		Log("spawns: unexpected bytes at %08X, not hooked", (unsigned)SpawnHook);
		return false;
	}
	auto t = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
	if (!t)
		return false;
	unsigned k = 0;
	auto put1 = [&](uint8_t b) { t[k++] = b; };
	auto rel = [&](uintptr_t target) { uint32_t r = (uint32_t)(target - ((uintptr_t)t + k + 4)); memcpy(t + k, &r, 4); k += 4; };
	put1(0x9c); put1(0x60);                 // pushfd; pushad
	put1(0x55);                             // push ebp (the victim)
	put1(0xe8); rel((uintptr_t)&OnVictimSpawn);
	put1(0x83); put1(0xc4); put1(0x04);     // add esp, 4
	put1(0x61); put1(0x9d);                 // popad; popfd
	put1(0x8b); put1(0xcd);                 // mov ecx, ebp (displaced)
	put1(0xe8); rel(SnapToFloor);           // call SnapToFloor (displaced)
	put1(0xe9); rel(SpawnBack);             // jmp back
	uint8_t patch[7] = {0xe9, 0, 0, 0, 0, 0x90, 0x90};
	uint32_t r = (uint32_t)((uintptr_t)t - (SpawnHook + 5));
	memcpy(patch + 1, &r, 4);
	Write(SpawnHook, patch, sizeof(patch));
	s_hooked = true;
	Log("spawns: hook installed at %08X", (unsigned)SpawnHook);
	return true;
}

std::string SetSpawns(const std::string& map, const std::string& list)
{
	std::string m = map;
	std::transform(m.begin(), m.end(), m.begin(), [](unsigned char c) { return (char)tolower(c); });
	if (list == "off") {
		s_spawns.erase(m);
		return "";
	}
	std::vector<int> spots;
	std::stringstream ss(list);
	std::string item;
	while (std::getline(ss, item, ',')) {
		if (item.empty() || item == "x")
			spots.push_back(-1);
		else
			spots.push_back(atoi(item.c_str()));
	}
	if (spots.empty())
		return "spawns needs a comma-separated spot list";
	if (!InstallSpawnHook())
		return "spawns: the spawn hook could not be installed";
	s_spawns[m] = spots;
	Log("spawns: %s pinned (%u victims)", m.c_str(), (unsigned)spots.size());
	return "";
}

} // namespace speedrun
