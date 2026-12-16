// Per-frame state log. One line per frame:
//   frame  elapsed_ms  dt  pos_x pos_y pos_z  yaw pitch  mt_left mt_hash  hash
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

void Open(const std::string& path)
{
	Close();
	CreateDirectoryA((GameDirA() + "tas").c_str(), nullptr);
	s_file = fopen(path.c_str(), "w");
	Log("State log %s: %s", path.c_str(), s_file ? "open" : "could not open");
	if (s_file)
		fprintf(s_file, "# frame elapsed_ms dt pos_x pos_y pos_z yaw pitch mt_left mt_hash | hash\n");
}

void Frame(uint32_t frame)
{
	if (!s_file)
		return;
	auto elapsed = *reinterpret_cast<int*>(addr::ClockElapsed);
	auto dt = *reinterpret_cast<float*>(addr::FrameDt);
	auto mtLeft = *reinterpret_cast<int*>(addr::MT_Left);
	auto mtHash = Fnv(reinterpret_cast<void*>(addr::MT_State), 624 * 4);
	float pos[3] = {}, yaw = 0, pitch = 0;
	if (auto p = reinterpret_cast<uint8_t*>(game::Player())) {
		memcpy(pos, p + addr::Player_Pos, sizeof(pos));
		yaw = *reinterpret_cast<float*>(p + addr::Player_Yaw);
		pitch = *reinterpret_cast<float*>(p + addr::Player_Pitch);
	}
	char line[256];
	int n = snprintf(line, sizeof(line), "%u %d %.9g %.9g %.9g %.9g %.9g %.9g %d %08x",
		frame, elapsed, dt, pos[0], pos[1], pos[2], yaw, pitch, mtLeft, mtHash);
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
