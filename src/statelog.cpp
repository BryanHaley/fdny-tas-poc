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

static FILE* s_file;

static uint32_t Fnv(const void* data, size_t n, uint32_t h = 2166136261u)
{
	auto p = static_cast<const uint8_t*>(data);
	for (size_t i = 0; i < n; ++i)
		h = (h ^ p[i]) * 16777619u;
	return h;
}

struct World { int count = 0; uint32_t hash = 2166136261u; };

static void WalkEntities(World& w)
{
	__try {
		auto session = *reinterpret_cast<uint8_t**>(addr::pSession);
		if (!session)
			return;
		auto node = *reinterpret_cast<uint8_t**>(session + 0x64);
		for (int guard = 0; node && guard < 4096; ++guard) {
			auto e = *reinterpret_cast<uint8_t**>(node);
			if (e) {
				int kind = *reinterpret_cast<int*>(e + 0x18);
				w.hash = Fnv(&kind, 4, w.hash);
				w.hash = Fnv(e + 0x4c, 12, w.hash);       // position
				if (kind == 2)
					w.hash = Fnv(e + 0x120, 4, w.hash);   // victim state
				else if (kind == 6) {
					w.hash = Fnv(e + 0x70, 4, w.hash);    // fire mode
					w.hash = Fnv(e + 0x128, 4, w.hash);   // fire intensity
				}
				++w.count;
			}
			node = *reinterpret_cast<uint8_t**>(node + 4);
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		w.count = -w.count - 1;
	}
}

static int GameState()
{
	auto session = *reinterpret_cast<uint8_t**>(addr::pSession);
	return session ? *reinterpret_cast<int*>(session + 0x6f0) : -1;
}

void Open(const std::string& path)
{
	Close();
	CreateDirectoryA((GameDirA() + "tas").c_str(), nullptr);
	s_file = fopen(path.c_str(), "w");
	Log("State log %s: %s", path.c_str(), s_file ? "open" : "could not open");
	if (s_file)
		fprintf(s_file, "# frame elapsed_ms dt pos_x pos_y pos_z yaw pitch mt_left mt_hash"
			" game_state vel_x vel_y vel_z time_left rescued entities world_hash | hash\n");
}

void Frame(uint32_t frame)
{
	if (!s_file)
		return;
	auto elapsed = *reinterpret_cast<int*>(addr::ClockElapsed);
	auto dt = *reinterpret_cast<float*>(addr::FrameDt);
	auto mtLeft = *reinterpret_cast<int*>(addr::MT_Left);
	auto mtHash = Fnv(reinterpret_cast<void*>(addr::MT_State), 624 * 4);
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
	if (GameState() == 1)
		WalkEntities(w);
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
