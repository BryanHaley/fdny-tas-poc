// Recorder: captures what the game read each frame (GameControls answers, view
// turn, window messages) and writes it as an .fdnytas script with HLTAS::Input.
#include "fdnytas.hpp"
#include <hltas.hpp>
#include <map>
#include <sstream>
#include <cstdio>
#include <cstring>

namespace recorder {

static bool s_active;
static std::string s_path, s_frametime;
static HLTAS::Input s_out;
static HLTAS::Frame s_pending;      // framebulk being extended
static bool s_havePending;
static std::string s_pendingState; // state commands of the pending bulk
static size_t s_frames, s_bulks;
static FILE* s_file; // each framebulk is written when it is over, so little is lost whatever happens to the game
static std::string s_header;        // comments for the first framebulk

// Per-frame capture.
static std::map<std::string, bool> s_isDown, s_wasPressed, s_wasReleased;
static std::map<std::string, float> s_axes;
static bool s_yawSet, s_pitchSet;
static float s_yaw, s_pitch;
static std::vector<std::string> s_cmds;
static std::map<std::string, bool> s_prevHeld;

static unsigned BumpRerecords()
{
	auto ini = GameDirA() + "fdnytas.ini";
	unsigned n = GetPrivateProfileIntA("stats", "Rerecords", 0, ini.c_str()) + 1;
	WritePrivateProfileStringA("stats", "Rerecords", std::to_string(n).c_str(), ini.c_str());
	return n;
}

static void FlushPending()
{
	if (!s_havePending)
		return;
	s_havePending = false;
	s_out.ClearFrames();
	s_out.PushFrame(s_pending);
	static char text[1 << 16];
	auto e = s_out.ToString(text, sizeof(text));
	if (e.Code != HLTAS::ErrorCode::OK) {
		Log("Could not write a framebulk of the recording: %s", HLTAS::GetErrorMessage(e).c_str());
		return;
	}
	// The first has the properties before it
	const char* lines = text;
	if (s_bulks++) {
		lines = strstr(text, "\nframes\n");
		lines = lines ? lines + strlen("\nframes\n") : text;
	}
	if (s_file) {
		fputs(lines, s_file);
		fflush(s_file);
	}
}

void Start(const std::string& path, const std::string& frametime, unsigned seed, int64_t engineSeed)
{
	s_path = path;
	s_frametime = frametime;
	s_out.Clear();
	s_out.SetProperty("seed", std::to_string(seed) + " " + std::to_string(engineSeed));
	// Recordings start from boot: menu, or load <profile set> (newgame would need
	// the menu driver to run while recording, so it is recorded as menu).
	std::string load = g_cfg.recordLoad.compare(0, 5, "load ") == 0 ? std::string("load ") + profiles::kRecordedProfiles : "menu";
	if (load == "menu" && load != g_cfg.recordLoad)
		Log("RecordLoad '%s' is recorded as 'menu' (the menus are part of the recording)", g_cfg.recordLoad.c_str());
	s_out.SetProperty("load_command", load);
	auto demo = path.substr(path.find_last_of("\\/") + 1);
	demo = demo.substr(0, demo.find('.'));
	s_out.SetProperty("demo", demo);
	s_havePending = false;
	s_frames = s_bulks = 0;
	s_file = fopen(path.c_str(), "wb");
	if (s_file) {
		g_cfg.lastRecording = path;
		WritePrivateProfileStringA("stats", "LastRecording", path.c_str(), (GameDirA() + "fdnytas.ini").c_str());
	} else {
		Log("Could not write %s", path.c_str());
	}
	s_prevHeld.clear();

	char exe[MAX_PATH];
	GetModuleFileNameA(nullptr, exe, MAX_PATH);
	SYSTEMTIME st;
	GetLocalTime(&st);
	char date[64];
	sprintf(date, "%04d-%02d-%02d %02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
	s_header = std::string(" Recorded with fdnytas " FDNYTAS_VERSION " on ") + date
		+ "\n exe_sha1 " + FileSha1(exe)
		+ "\n genesis_sha1 " + FileSha1(GameDirA() + "Genesis.dll")
		+ "\n data_sha1 " + DataSha1()
		+ "\n rerecords " + std::to_string(BumpRerecords());
	s_active = true;
	// What this recording is made with, as commands on frame 0: the missions (always, so
	// that it plays the same with another thegame.lev), and the category settings.
	s_cmds = g_cfg.speedrun;
	speedrun::Run(s_cmds);
	if (!missions::List().empty())
		s_cmds.insert(s_cmds.begin(), "missions " + missions::List());
	BeginFrame();
}

bool Active() { return s_active; }
size_t Frames() { return s_frames; }

void BeginFrame()
{
	s_isDown.clear();
	s_wasPressed.clear();
	s_wasReleased.clear();
	s_axes.clear();
	s_yawSet = s_pitchSet = false;
	// Window messages arrive between frames, so s_cmds is not cleared here: they
	// belong to the frame that follows them.
}

void OnIsDown(const std::string& name, bool v)
{
	s_isDown[name] = s_isDown[name] || v;
}

void OnWasPressed(const std::string& name, bool v)
{
	s_wasPressed[name] = s_wasPressed[name] || v;
}

void OnWasReleased(const std::string& name, bool v)
{
	s_wasReleased[name] = s_wasReleased[name] || v;
}

// The turn that playback makes to get to an angle (h_GetAxis).
static float Turn(float target, float base)
{
	return game::Wrap180(target - base);
}

void OnAxis(const std::string& name, float v, float base, bool basePresent)
{
	// The view is written as the angle it gets, and the first query of the frame decides,
	// like playback.
	if ((name == "STEER_YAW" || name == "STEER_PITCH") && basePresent) {
		bool isYaw = name == "STEER_YAW";
		bool& set = isYaw ? s_yawSet : s_pitchSet;
		if (set || v == 0.f || s_axes.count(name))
			return;
		float angle = static_cast<float>(static_cast<double>(base) + v);
		// The turn that playback makes from it has to end at the same angle. It doesn't for
		// half a turn in one frame, nor always near 0: then the turn itself is written.
		if (static_cast<float>(static_cast<double>(base) + Turn(angle, base)) == angle) {
			set = true;
			(isYaw ? s_yaw : s_pitch) = angle;
			return;
		}
	}
	// With the fire truck there is no player to turn, so its aim is a turn too.
	if (!s_axes.count(name))
		s_axes[name] = v;
}

void OnMessage(UINT msg, WPARAM wp, LPARAM lp)
{
	// Only what reaches the game (h_WndProc): keys, without the repeats of a held one.
	if (!s_active)
		return;
	switch (msg) {
	case WM_KEYDOWN: s_cmds.push_back("kdown " + NameFromVK((int)wp)); return;
	case WM_KEYUP: s_cmds.push_back("kup " + NameFromVK((int)wp)); return;
	case WM_CHAR: s_cmds.push_back("char " + std::to_string((unsigned)wp)); return;
	default: return;
	}
}

static const char* ToolName(const std::string& control)
{
	if (control == "SELECT_AXE") return "axe";
	if (control == "SELECT_EXT") return "ext";
	if (control == "SELECT_HOSE") return "hose";
	if (control == "SELECT_GOGGLES") return "goggles";
	return nullptr;
}

// The fields FDNY uses (HLTAS::Frame::IsEqualToMovementFrame also compares
// HLStrafe fields the recorder never sets).
static bool SameMovement(const HLTAS::Frame& a, const HLTAS::Frame& b)
{
	return a.Forward == b.Forward && a.Left == b.Left && a.Right == b.Right && a.Back == b.Back
		&& a.Jump == b.Jump && a.Duck == b.Duck && a.Use == b.Use && a.Attack1 == b.Attack1
		&& a.Frametime == b.Frametime
		&& a.HasYaw() == b.HasYaw() && (!a.HasYaw() || a.GetYaw() == b.GetYaw())
		&& a.PitchPresent == b.PitchPresent && (!a.PitchPresent || a.GetPitch() == b.GetPitch());
}

void EndFrame()
{
	if (!s_active)
		return;

	HLTAS::Frame f;
	f.Frametime = s_frametime;
	f.SetRepeats(1);
	std::map<std::string, bool> held;
	std::vector<std::string> cmds, state; // event commands, state commands (hold/axis)
	for (auto& kv : s_isDown) {
		if (!kv.second)
			continue;
		held[kv.first] = true;
		auto& n = kv.first;
		if (n == "MOVE_FORWARD") f.Forward = true;
		else if (n == "MOVE_LEFT") f.Left = true;
		else if (n == "MOVE_RIGHT") f.Right = true;
		else if (n == "MOVE_BACKWARD") f.Back = true;
		else if (n == "JUMP") f.Jump = true;
		else if (n == "CROUCH") f.Duck = true;
		else if (n == "USE") f.Use = true;
		else if (n == "ACTION") f.Attack1 = true;
		else state.push_back("hold " + n);
	}
	// Playback derives a press from "held now, not held last frame"; write only
	// the presses that rule gets wrong.
	for (auto& kv : s_wasPressed) {
		bool derived = held.count(kv.first) && !s_prevHeld.count(kv.first);
		if (kv.second && !derived) {
			if (auto tool = ToolName(kv.first))
				cmds.push_back(std::string("tool ") + tool);
			else
				cmds.push_back("press " + kv.first);
		} else if (!kv.second && derived) {
			cmds.push_back("nopress " + kv.first);
		}
	}
	// Releases likewise: playback derives "held last frame, not held now".
	for (auto& kv : s_wasReleased) {
		bool derived = s_prevHeld.count(kv.first) && !held.count(kv.first);
		if (kv.second && !derived)
			cmds.push_back("release " + kv.first);
		else if (!kv.second && derived)
			cmds.push_back("norelease " + kv.first);
	}
	for (auto& kv : s_axes)
		if (kv.second != 0.f) {
			char buf[64];
			snprintf(buf, sizeof(buf), "axis %s %.9g", kv.first.c_str(), kv.second);
			state.push_back(buf);
		}
	cmds.insert(cmds.begin(), s_cmds.begin(), s_cmds.end());
	s_cmds.clear();
	s_prevHeld = held;

	if (s_yawSet)
		f.SetYaw(s_yaw);
	if (s_pitchSet) {
		f.PitchPresent = true;
		f.SetPitch(s_pitch);
	}
	std::string stateStr;
	for (size_t i = 0; i < state.size(); ++i)
		stateStr += (i ? ";" : "") + state[i];
	f.Commands = stateStr;
	for (auto& c : cmds)
		f.Commands += (f.Commands.empty() ? "" : ";") + c;

	if (s_frames == 0)
		f.Comments = s_header;

	// Merge into the current framebulk when this frame has no event commands and
	// is otherwise the same: event commands run on a bulk's first frame only,
	// and state commands (hold/axis) on every frame, so those must match.
	if (s_havePending && cmds.empty() && stateStr == s_pendingState) {
		if (SameMovement(f, s_pending)) {
			s_pending.SetRepeats(s_pending.GetRepeats() + 1);
			++s_frames;
			BeginFrame();
			return;
		}
	}
	FlushPending();
	s_pendingState = stateStr;
	s_pending = f;
	s_havePending = true;
	++s_frames;
	BeginFrame();
}

void Stop()
{
	if (!s_active)
		return;
	s_active = false;
	FlushPending();
	if (!s_file)
		return;
	fclose(s_file);
	s_file = nullptr;
	Log("Recording saved: %s (%u frames, %u framebulks)", s_path.c_str(), (unsigned)s_frames, (unsigned)s_bulks);
}

} // namespace recorder
