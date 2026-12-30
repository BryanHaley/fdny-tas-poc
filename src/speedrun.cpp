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
#include <MinHook.h>
#include <map>
#include <sstream>
#include <algorithm>

namespace speedrun {

static const uintptr_t TryStartRescue = 0x455230;   // push -1 (6A FF) -> ret
static const uintptr_t RescueBotCtorEnable = 0x4514f3; // mov byte [esi+0x18],1: the imm8
static const uintptr_t SpawnHook = 0x45d717;        // inside VictimRescueEnt::SpawnAtSpot, before SnapToFloor
static const uintptr_t SnapToFloor = 0x49da00;
// The functions that the middle two are in
static const uintptr_t RescueBotCtor = 0x451480;
static const uintptr_t SpawnAtSpot = 0x45d5b0;
// mov ecx,ebp; call SnapToFloor (rel32 checked separately: it differs in the moved exe's copy)
static const uint8_t kSpawnOrig[3] = {0x8b, 0xcd, 0xe8};

// An exe rebuilt from source has the same functions, but not the original's instructions inside
// them. There they are hooked as a whole.
static bool HookWhole(uintptr_t old, void* detour, void** original, const char* name)
{
	uintptr_t at = reloc::Reloc(old);
	bool ok = at && MH_CreateHook((void*)at, detour, original) == MH_OK && MH_EnableHook((void*)at) == MH_OK;
	Log("%s: %s at %08X", name, ok ? "hooked" : "can't be hooked", (unsigned)at);
	return ok;
}

static bool s_botEnabled = true;
static void (__fastcall* o_TryStartRescue)(void*, int);
static void* (__fastcall* o_RescueBotCtor)(uint8_t*, int);

static void __fastcall h_TryStartRescue(void* bot, int)
{
	if (s_botEnabled)
		o_TryStartRescue(bot, 0);
}

static void* __fastcall h_RescueBotCtor(uint8_t* bot, int)
{
	void* r = o_RescueBotCtor(bot, 0);
	bot[0x18] = s_botEnabled;
	return r;
}

// The site in the original copy, then in the moved exe's new copy (reloc.cpp), if any.
static int Sites(uintptr_t old, const char* what, uintptr_t out[2])
{
	out[0] = reloc::Kept(old);
	out[1] = reloc::Moved(old, what);
	return out[1] ? 2 : 1;
}

// Where the runners' FDNYDeterministic.ini puts the victims of Rescue% runs.
const std::vector<std::pair<std::string, std::string>> fixedVictims = {
	{"training", "2,1"},
	{"mbase", "0,0,0,0,0"},
	{"bar_r", "0,0,0,0,0,1"},
	{"gas_r", "0,0,0,0,0,0,0"},
	{"bank", "1,0,1,0,0,0"},
	{"boat_a", "0,0,1,0,0,1,1,0,0"},
	{"boat_b", "0,0,0,0,0"},
	{"subway_a", "1,0,0,0,0,0"},
	{"subway_b", "0,0,0,0,1,0,0,0,0,0"},
	{"oil_rig_a", "1,0,1"},
	{"oil_rig_b", "0,1,0"},
	{"oil_rig_c", "1,0,0,2,0,0"},
	{"oil_rig_d", "2,2,0"},
};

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

static bool SetRescueBotAt(uintptr_t startAt, uintptr_t immAt, bool enabled)
{
	auto* start = reinterpret_cast<uint8_t*>(startAt);
	auto* imm = reinterpret_cast<uint8_t*>(immAt);
	if (!reloc::Live(startAt, 2) || !reloc::Live(immAt - 3, 4)) {
		Log("rescuebot: can't patch %08X/%08X: not there in this exe", (unsigned)startAt, (unsigned)immAt);
		return false;
	}
	bool known = (start[0] == 0x6a || start[0] == 0xc3) && start[1] == 0xff && (*imm == 0 || *imm == 1)
		&& imm[-3] == 0xc6 && imm[-2] == 0x46 && imm[-1] == 0x18;
	if (!known) {
		Log("rescuebot: can't patch %08X/%08X: unexpected bytes", (unsigned)startAt, (unsigned)immAt);
		return false;
	}
	uint8_t first = enabled ? 0x6a : 0xc3, en = enabled ? 1 : 0;
	Write(startAt, &first, 1);
	Write(immAt, &en, 1);
	return true;
}

bool SetRescueBot(bool enabled)
{
	if (reloc::HasExe() && !reloc::Reloc(RescueBotCtorEnable)) {
		static const bool hooked = HookWhole(TryStartRescue, (void*)h_TryStartRescue, (void**)&o_TryStartRescue, "rescuebot TryStartRescue")
			& HookWhole(RescueBotCtor, (void*)h_RescueBotCtor, (void**)&o_RescueBotCtor, "rescuebot constructor");
		s_botEnabled = enabled;
		if (hooked)
			Log("rescuebot: %s", enabled ? "on (as shipped)" : "off");
		return hooked;
	}
	// Each copy that is there (reloc.cpp): the original, and a rebuilt exe's new one.
	bool any = SetRescueBotAt(reloc::Kept(TryStartRescue), reloc::Kept(RescueBotCtorEnable), enabled);
	auto start = reloc::Moved(TryStartRescue, "rescuebot TryStartRescue");
	auto imm = reloc::Moved(RescueBotCtorEnable, "rescuebot constructor byte");
	if (start && imm)
		any = SetRescueBotAt(start, imm, enabled) || any;
	if (!any)
		return false;
	Log("rescuebot: %s", enabled ? "on (as shipped)" : "off");
	return true;
}

static std::string CurrentMap()
{
	auto session = *reinterpret_cast<uint8_t**>(reloc::At(addr::pSession));
	if (!session)
		return "";
	// GameSession+0x688: the TLevelInfo of the level that is loaded, from the menus or a
	// level change (then it is the one at +0x660, which keeps the name of the last change).
	auto tli = *reinterpret_cast<uint8_t**>(session + 0x688);
	auto str = tli ? *reinterpret_cast<char**>(tli) : nullptr; // String -> chars at +0xc
	if (!str)
		return "";
	std::string m = str + 0xc;
	auto dot = m.find('.');
	if (dot != std::string::npos)
		m.resize(dot);
	std::transform(m.begin(), m.end(), m.begin(), [](unsigned char c) { return (char)tolower(c); });
	return m;
}

// Whether it moved the victim
extern "C" bool __cdecl OnVictimSpawn(uint8_t* victim)
{
	// Victims spawn in one burst while a level loads: a new burst restarts the order.
	unsigned frame = game::TickCount();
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
		return false;
	int want = it->second[ord];
	if (want < 0)
		return false;
	int count = *reinterpret_cast<int*>(victim + 0x204);
	auto spots = *reinterpret_cast<float***>(victim + 0x200);
	if (!spots || want >= count || !spots[want]) {
		Log("spawns: %s victim %d: spot %d out of range (%d spots), left to the RNG", s_map.c_str(), ord, want, count);
		return false;
	}
	memcpy(victim + 0x4c, spots[want], 12); // the game floor-snaps it next
	Log("spawns: %s victim %d -> spot %d", s_map.c_str(), ord, want);
	return true;
}

static void (__fastcall* o_SpawnAtSpot)(uint8_t*, int);

static void __fastcall h_SpawnAtSpot(uint8_t* victim, int)
{
	o_SpawnAtSpot(victim, 0);
	bool hasSpots = *reinterpret_cast<int*>(victim + 0x204) > 0;
	if (hasSpots && OnVictimSpawn(victim))
		reinterpret_cast<void(__fastcall*)(void*, int)>(reloc::At(SnapToFloor))(victim, 0);
}

static bool InstallSpawnHookAt(uintptr_t site)
{
	auto b = reinterpret_cast<uint8_t*>(site);
	if (!reloc::Live(site, 7)) {
		Log("spawns: can't hook %08X: not there in this exe", (unsigned)site);
		return false;
	}
	uintptr_t callee = site + 7 + *reinterpret_cast<int32_t*>(b + 3);
	if (memcmp(b, kSpawnOrig, sizeof(kSpawnOrig)) || (callee != SnapToFloor && callee != reloc::At(SnapToFloor))) {
		Log("spawns: can't hook %08X: unexpected bytes", (unsigned)site);
		return false;
	}
	uintptr_t back = site + 7;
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
	put1(0xe8); rel(callee);                // call SnapToFloor (displaced; this copy's)
	put1(0xe9); rel(back);                  // jmp back
	uint8_t patch[7] = {0xe9, 0, 0, 0, 0, 0x90, 0x90};
	uint32_t r = (uint32_t)((uintptr_t)t - (site + 5));
	memcpy(patch + 1, &r, 4);
	Write(site, patch, sizeof(patch));
	Log("spawns: hook installed at %08X", (unsigned)site);
	return true;
}

static bool InstallSpawnHook()
{
	if (s_hooked)
		return true;
	if (reloc::HasExe() && !reloc::Reloc(SpawnHook))
		return s_hooked = HookWhole(SpawnAtSpot, (void*)h_SpawnAtSpot, (void**)&o_SpawnAtSpot, "spawns");
	uintptr_t sites[2];
	int n = Sites(SpawnHook, "the spawns hook", sites);
	bool any = InstallSpawnHookAt(sites[0]);
	if (n > 1)
		any = InstallSpawnHookAt(sites[1]) || any;
	if (!any)
		return false;
	s_hooked = true;
	return true;
}

void Run(const std::vector<std::string>& commands)
{
	for (auto& c : commands) {
		std::istringstream ss(c);
		std::string op, a, b, error;
		ss >> op >> a >> b;
		if (op == "rescuebot")
			SetRescueBot(a != "0");
		else if (op == "spawns")
			error = SetSpawns(a, b);
		if (!error.empty())
			Log("%s", error.c_str());
	}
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
