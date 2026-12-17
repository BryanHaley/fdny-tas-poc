// Recorder: captures what the game read each frame (GameControls answers, view
// turn, window messages) and writes it as an .fdnytas script with HLTAS::Input.
#include "fdnytas.hpp"
#include <hltas.hpp>
#include <wincrypt.h>
#include <map>
#include <sstream>
#include <cstdio>

namespace recorder {

static bool s_active;
static std::string s_path, s_frametime;
static HLTAS::Input s_out;
static HLTAS::Frame s_pending;      // framebulk being extended
static bool s_havePending;
static std::string s_pendingState; // state commands of the pending bulk
static size_t s_frames;
static std::string s_header;        // comments for the first framebulk

// Per-frame capture.
static std::map<std::string, bool> s_isDown, s_wasPressed, s_wasReleased;
static std::map<std::string, float> s_axes;
static bool s_yawSet, s_pitchSet;
static float s_yaw, s_pitch;
static std::vector<std::string> s_cmds;
static std::map<std::string, bool> s_prevHeld;

static std::string Sha1(const std::string& path)
{
	std::string out = "?";
	FILE* f = fopen(path.c_str(), "rb");
	if (!f)
		return out;
	HCRYPTPROV prov;
	HCRYPTHASH hash;
	if (CryptAcquireContextA(&prov, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
		if (CryptCreateHash(prov, CALG_SHA1, 0, 0, &hash)) {
			uint8_t buf[65536];
			size_t n;
			while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
				CryptHashData(hash, buf, (DWORD)n, 0);
			BYTE digest[20];
			DWORD len = sizeof(digest);
			if (CryptGetHashParam(hash, HP_HASHVAL, digest, &len, 0)) {
				out.clear();
				char hex[3];
				for (DWORD i = 0; i < len; ++i) {
					sprintf(hex, "%02x", digest[i]);
					out += hex;
				}
			}
			CryptDestroyHash(hash);
		}
		CryptReleaseContext(prov, 0);
	}
	fclose(f);
	return out;
}

static unsigned BumpRerecords()
{
	auto ini = GameDirA() + "fdnytas.ini";
	unsigned n = GetPrivateProfileIntA("stats", "Rerecords", 0, ini.c_str()) + 1;
	WritePrivateProfileStringA("stats", "Rerecords", std::to_string(n).c_str(), ini.c_str());
	return n;
}

static void FlushPending()
{
	if (s_havePending) {
		s_out.PushFrame(s_pending);
		s_havePending = false;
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
	std::string load = g_cfg.recordLoad.compare(0, 5, "load ") == 0 ? g_cfg.recordLoad : "menu";
	if (load != g_cfg.recordLoad)
		Log("RecordLoad '%s' is recorded as 'menu' (the menus are part of the recording)", g_cfg.recordLoad.c_str());
	s_out.SetProperty("load_command", load);
	auto demo = path.substr(path.find_last_of("\\/") + 1);
	demo = demo.substr(0, demo.find('.'));
	s_out.SetProperty("demo", demo);
	s_havePending = false;
	s_frames = 0;
	s_prevHeld.clear();

	char exe[MAX_PATH];
	GetModuleFileNameA(nullptr, exe, MAX_PATH);
	SYSTEMTIME st;
	GetLocalTime(&st);
	char date[64];
	sprintf(date, "%04d-%02d-%02d %02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
	s_header = std::string(" Recorded with fdnytas " FDNYTAS_VERSION " on ") + date
		+ "\n exe_sha1 " + Sha1(exe)
		+ "\n genesis_sha1 " + Sha1(GameDirA() + "Genesis.dll")
		+ "\n rerecords " + std::to_string(BumpRerecords());
	s_active = true;
	// The category settings this recording is made under, as commands on frame 0.
	s_cmds.clear();
	for (auto& c : g_cfg.recordStart) {
		s_cmds.push_back(c);
		std::istringstream ss(c);
		std::string op, a, b;
		ss >> op >> a >> b;
		if (op == "rescuebot") speedrun::SetRescueBot(a != "0");
		else if (op == "spawns") speedrun::SetSpawns(a, b);
	}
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

void OnAxis(const std::string& name, float v, float base, bool basePresent)
{
	if (name == "STEER_YAW" || name == "STEER_PITCH") {
		bool& set = name == "STEER_YAW" ? s_yawSet : s_pitchSet;
		float& out = name == "STEER_YAW" ? s_yaw : s_pitch;
		// First query of the frame decides, like playback.
		if (!set && basePresent && v != 0.f) {
			set = true;
			out = static_cast<float>(static_cast<double>(base) + v);
		}
		return;
	}
	if (!s_axes.count(name))
		s_axes[name] = v;
}

void OnMessage(UINT msg, WPARAM wp, LPARAM lp)
{
	// The game reads the mouse, and its controls, through DirectInput; those are
	// recorded from the control answers. Window messages only matter for keys
	// (text entry), and auto-repeats are left out: they are not the player's input.
	if (!s_active || (lp & (1 << 30)) && (msg == WM_KEYDOWN || msg == WM_CHAR))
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
	CreateDirectoryA((GameDirA() + "tas").c_str(), nullptr);
	auto e = s_out.Save(s_path);
	if (e.Code == HLTAS::ErrorCode::OK)
		Log("Recording saved: %s (%u frames, %u framebulks)", s_path.c_str(), (unsigned)s_frames, (unsigned)s_out.GetFrames().size());
	else
		Log("Could not save the recording to %s: %s", s_path.c_str(), HLTAS::GetErrorMessage(e).c_str());
}

} // namespace recorder
