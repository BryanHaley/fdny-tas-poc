// Per-frame state log. One line per frame:
//   frame elapsed_ms dt pos_x pos_y pos_z yaw pitch mt_left mt_hash
//   game_state vel_x vel_y vel_z time_left rescued entities world_hash | hash
// world_hash covers every entity in the level list, in list order: kind and
// position, plus state for victims and mode/intensity for fires (offsets from
// FDNYCore's address table), so fire spread and victim desyncs show up.
// The last column hashes the whole line, so two logs can be compared quickly.
#include "fdnytas.hpp"
#include <cstdio>

namespace statelog {

// The entity vtables' places now (reloc.cpp; the retail game's without a map).
// Set once before the first world hash (WorldHash uses __try, so no statics there).
static struct { uint32_t kProp, kPlayer, kVictim, kTrigger, kFire, kKind8; bool set; } s_vt;
static void ResolveVtables()
{
	if (s_vt.set)
		return;
	s_vt.kProp = reloc::At(0x4e1390);
	s_vt.kPlayer = reloc::At(0x4e1c48);
	s_vt.kVictim = reloc::At(0x4e25b8);
	s_vt.kTrigger = reloc::At(0x4e0df8);
	s_vt.kFire = reloc::At(0x4e1780);
	s_vt.kKind8 = reloc::At(0x4e1090);
	s_vt.set = true;
}


static FILE* s_file;

static uint32_t Fnv(const void* data, size_t n, uint32_t h = 2166136261u)
{
	auto p = static_cast<const uint8_t*>(data);
	for (size_t i = 0; i < n; ++i)
		h = (h ^ p[i]) * 16777619u;
	return h;
}

struct World { int count = 0; uint32_t hash = 2166136261u; };

// Debug: FDNYTAS_ENTDUMP=<first>-<last> writes every entity (vtable, kind, position,
// first 0x140 bytes) on those frames to tas\entdump.txt.
static FILE* s_dump;
static unsigned s_dumpFirst = 1, s_dumpLast = 0, s_dumpFrame;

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
				int kind = *reinterpret_cast<int*>(e + 0x18);
				w.hash = Fnv(&kind, 4, w.hash);
				// Only fields whose layout is known are hashed, by vtable: props (0x4e1390),
				// the player (0x4e1c48) and victims (0x4e25b8) have their position at +0x4c;
				// triggers (0x4e0df8), fires (0x4e1780) and kind 8 (0x4e1090) keep
				// {id, index, pointer} there (the id and index are hashed, the pointer is not).
				// Other entities may be smaller than 0x50 bytes: reading +0x4c there reads the
				// next heap block, which depends on the heap layout, not on the game.
				uint32_t vt = *reinterpret_cast<uint32_t*>(e);
				w.hash = Fnv(&vt, 4, w.hash);
				if (vt == s_vt.kProp || vt == s_vt.kPlayer || vt == s_vt.kVictim)
					w.hash = Fnv(e + 0x4c, 12, w.hash);
				else if (vt == s_vt.kTrigger || vt == s_vt.kFire || vt == s_vt.kKind8)
					w.hash = Fnv(e + 0x4c, 8, w.hash);
				if (vt == s_vt.kVictim)
					w.hash = Fnv(e + 0x120, 4, w.hash);   // victim state
				else if (vt == s_vt.kFire) {
					w.hash = Fnv(e + 0x7c, 12, w.hash);   // fire centre
					w.hash = Fnv(e + 0x70, 4, w.hash);    // fire mode
					w.hash = Fnv(e + 0x128, 4, w.hash);   // fire intensity
				}
				++w.count;
				if (s_dump) {
					auto f = reinterpret_cast<float*>(e + 0x4c);
					fprintf(s_dump, "%u #%d vt=%08x kind=%d pos=%.9g,%.9g,%.9g :", s_dumpFrame, w.count,
						*reinterpret_cast<uint32_t*>(e), kind, f[0], f[1], f[2]);
					for (int i = 0; i < 0x140; i += 4)
						fprintf(s_dump, " %08x", *reinterpret_cast<uint32_t*>(e + i));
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
	ResolveVtables();
	CreateDirectoryA((GameDirA() + "tas").c_str(), nullptr);
	s_file = fopen(path.c_str(), "w");
	char range[64] = {};
	if (GetEnvironmentVariableA("FDNYTAS_ENTDUMP", range, sizeof(range)) && sscanf(range, "%u-%u", &s_dumpFirst, &s_dumpLast) == 2)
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
	if (!(frame >= s_dumpFirst && frame <= s_dumpLast))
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
