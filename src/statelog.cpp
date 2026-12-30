// Per-frame state log. One line per frame:
//   frame elapsed_ms dt pos_x pos_y pos_z yaw pitch mt_left mt_hash
//   game_state vel_x vel_y vel_z time_left rescued entities world_hash | hash
// world_hash covers every entity in the level list, in list order: class name, layer,
// place, and the state of victims, fires and doors. It holds no addresses, so it is the
// same in every build of the game (up to 0.5.0 it had those of the method tables).
// The last column hashes the whole line, so two logs can be compared quickly.
#include "fdnytas.hpp"
#include <cstdio>

namespace statelog {

static FILE* s_file;

static uint32_t Fnv(const void* data, size_t n, uint32_t h = 2166136261u)
{
	auto p = static_cast<const uint8_t*>(data);
	for (size_t i = 0; i < n; ++i)
		h = (h ^ p[i]) * 16777619u;
	return h;
}

struct World { int count = 0; uint32_t hash = 2166136261u; };

// Debug: FDNYTAS_ENTDUMP=<first>-<last>[,<first>-<last>...] writes every entity (class, hash so far, kind, position,
// first 0x160 bytes) on those frames to tas\entdump.txt.
static FILE* s_dump;
static unsigned s_dumpFrame;
static char s_dumpRanges[512];

static bool IsDumped(unsigned frame)
{
	for (const char* at = s_dumpRanges; at && *at; at = strchr(at, ',')) {
		unsigned first = 0, last = 0;
		if (*at == ',') at++;
		if (sscanf(at, "%u-%u", &first, &last) == 2 && frame >= first && frame <= last) return true;
	}
	return false;
}

// What is hashed of each class of entity
static const struct { const char* name; int offset, size; } kFields[] = {
	{"RCS_BlinkLight", 0x4c, 12},
	{"RCS_BModel", 0xd0, 12},       // the place it has moved to
	{"RCS_BModel", 0x70, 4},        // its script's state: opening, closing
	{"RCS_BoundsTrigger", 0xc8, 12},
	{"RCS_EscapeArrow", 0x4c, 12},
	{"RCS_FireRescue", 0x154, 12},
	{"RCS_FireRescue", 0x70, 4},    // state
	{"RCS_FireRescue", 0x7c, 12},   // centre
	{"RCS_FireRescue", 0x108, 12},  // size
	{"RCS_FireRescue", 0x128, 4},   // strength
	{"RCS_PathPoint", 0x4c, 12},
	{"RCS_PlayerHose", 0x4c, 12},
	{"RCS_PlayerHose", 0x230, 8},   // aim: pitch and yaw
	{"RCS_PlayerRescue", 0x4c, 12},
	{"RCS_PropModel", 0x4c, 12},
	{"RCS_VictimRescue", 0x4c, 12},
	{"RCS_VictimRescue", 0x120, 4}, // state
	{"RCS_WindowFire", 0x4c, 12},
	{"RCS_WindowFire", 0x258, 4},   // strength
};

static void WalkEntities(World& w)
{
	__try {
		auto session = *reinterpret_cast<uint8_t**>(reloc::At(addr::pSession));
		if (!session)
			return;
		auto node = *reinterpret_cast<uint8_t**>(session + 0x64);
		for (int guard = 0; node && guard < 4096; ++guard) {
			auto e = *reinterpret_cast<uint8_t**>(node);
			if (e) {
				// Entity: +0xc its class (+8 the name), +0x18 the layer
				auto owner = *reinterpret_cast<uint8_t**>(e + 0xc);
				auto name = owner ? *reinterpret_cast<const char**>(owner + 8) : "";
				int kind = *reinterpret_cast<int*>(e + 0x18);
				w.hash = Fnv(name, strlen(name), w.hash);
				w.hash = Fnv(&kind, 4, w.hash);
				// Others have no place, or can't be relied on: cameras depend on the picture.
				for (auto& f : kFields)
					if (!strcmp(f.name, name))
						w.hash = Fnv(e + f.offset, f.size, w.hash);
				++w.count;
				if (s_dump) {
					auto f = reinterpret_cast<float*>(e + 0x4c);
					fprintf(s_dump, "%u #%d %s hash=%08x kind=%d pos=%.9g,%.9g,%.9g :", s_dumpFrame, w.count,
						name, w.hash, kind, f[0], f[1], f[2]);
					for (int i = 0; i < 0x160; i += 4)
						fprintf(s_dump, " %08x", *reinterpret_cast<uint32_t*>(e + i));
					// A door turns: the transform of its (first) geWorld_Model, at +0x44
					auto models = !strcmp(name, "RCS_BModel") ? *reinterpret_cast<uint8_t***>(e + 0x1c0) : nullptr;
					for (int i = 0x44; models && models[0] && i < 0x74; i += 4)
						fprintf(s_dump, " %08x", *reinterpret_cast<uint32_t*>(models[0] + i));
					fputc('\n', s_dump);
				}
			}
			node = *reinterpret_cast<uint8_t**>(node + 4);
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		w.count = -w.count - 1;
	}
}

static int GameState()
{
	auto session = *reinterpret_cast<uint8_t**>(reloc::At(addr::pSession));
	return session ? *reinterpret_cast<int*>(session + 0x6f0) : -1;
}

void Open(const std::string& path)
{
	Close();
	CreateDirectoryA((GameDirA() + "tas").c_str(), nullptr);
	s_file = fopen(path.c_str(), "w");
	if (GetEnvironmentVariableA("FDNYTAS_ENTDUMP", s_dumpRanges, sizeof(s_dumpRanges)))
		s_dump = fopen("tas\\entdump.txt", "w");
	Log("State log %s: %s", path.c_str(), s_file ? "open" : "could not open");
	if (s_file)
		fprintf(s_file, "# frame elapsed_ms dt pos_x pos_y pos_z yaw pitch mt_left mt_hash"
			" game_state vel_x vel_y vel_z time_left rescued entities world_hash | hash\n");
}

void Frame(uint32_t frame)
{
	if (!s_file)
		return;
	auto elapsed = *reinterpret_cast<int*>(reloc::At(addr::ClockElapsed));
	auto dt = *reinterpret_cast<float*>(reloc::At(addr::FrameDt));
	auto mtLeft = *reinterpret_cast<int*>(reloc::At(addr::MT_Left));
	auto mtHash = Fnv(reinterpret_cast<void*>(reloc::At(addr::MT_State)), 624 * 4);
	float pos[3] = {}, vel[3] = {}, yaw = 0, pitch = 0, timeLeft = 0;
	int rescued = 0;
	if (auto p = reinterpret_cast<uint8_t*>(game::Player())) {
		memcpy(pos, p + addr::Player_Pos, sizeof(pos));
		memcpy(vel, p + addr::Player_Vel, sizeof(vel));
		yaw = *reinterpret_cast<float*>(p + addr::Player_Yaw);
		pitch = *reinterpret_cast<float*>(p + addr::Player_Pitch);
		timeLeft = *reinterpret_cast<float*>(p + addr::Player_TimeLeft);
		rescued = *reinterpret_cast<int*>(p + addr::Player_Rescued);
	}
	// Entities are hashed only while a level runs (state 1): during a load the list
	// holds half-built entities whose fields are not set yet.
	World w;
	s_dumpFrame = frame;
	FILE* dumpWas = s_dump;
	if (!IsDumped(frame))
		s_dump = nullptr;
	if (GameState() == 1)
		WalkEntities(w);
	if (s_dump) fflush(s_dump);
	s_dump = dumpWas;
	char line[384];
	int n = snprintf(line, sizeof(line), "%u %d %.9g %.9g %.9g %.9g %.9g %.9g %d %08x %d %.9g %.9g %.9g %.9g %d %d %08x",
		frame, elapsed, dt, pos[0], pos[1], pos[2], yaw, pitch, mtLeft, mtHash,
		GameState(), vel[0], vel[1], vel[2], timeLeft, rescued, w.count, w.hash);
	fprintf(s_file, "%s | %08x\n", line, Fnv(line, n));
	if ((frame & 63) == 0)
		fflush(s_file);
}

void Close()
{
	if (s_file) {
		fclose(s_file);
		s_file = nullptr;
	}
}

} // namespace statelog
