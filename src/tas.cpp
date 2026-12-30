// Script playback. The framebulk executor is a port of BunnymodXT's
// HwDLL::StartTASPlayback / ResetTASPlaybackState / InsertCommands
// (BunnymodXT/modules/HwDLL.cpp, MIT, Ivan Molodetskikh): the same
// currentFramebulk / currentRepeat stepping and special-frame handling, with
// HLStrafe, strafing, prediction, demos and IPC removed. Instead of console
// commands, each movement frame becomes a FrameInput for the game hooks.
#include "fdnytas.hpp"
#include <hltas.hpp>
#include <fstream>
#include <sstream>
#include <cmath>
#include <algorithm>
#include <unordered_set>

namespace tas {

static void CheckData();

static HLTAS::Input input;
static std::string scriptPath;
static bool runningFrames;
static size_t currentFramebulk, totalFramebulks;
static unsigned currentRepeat;
static std::string demoName, saveName, frametime0ms, loadCommand;
static unsigned sharedSeed;
static int64_t nonSharedSeed;
static bool pauseRequested;
static size_t startFramebulk;

// "change" special frames (hlstrafe semantics: linear over the given time).
static float changeYawFinal, changeYawOver, changePitchFinal, changePitchOver;
static bool haveYaw, havePitch;  // last commanded view angles
static float lastYaw, lastPitch;
static std::unordered_set<std::string> heldButtons; // mdown/mup state

// load_command newgame: menu steps played before the script's frames, then
// frames wait until the player exists.
struct MenuStep { unsigned frames; std::string commands; };
static std::vector<MenuStep> menuSteps;
static size_t menuStep;
static unsigned menuRepeat;
static bool waitForPlayer;
static unsigned waitedFrames;
static int newgameDifficulty = -1, newgameProfile = 0;
static std::string mapName;      // load_command map: loadmap this after the newgame start
static int mapPhase;             // 0 none, 1 send loadmap, 2 wait for the old level to go, 3 wait for the new player

static double NormalizeDeg(double a)
{
	a = std::fmod(a, 360.0);
	if (a >= 180.0) a -= 360.0;
	else if (a < -180.0) a += 360.0;
	return a;
}

static void ResetTASPlaybackState()
{
	runningFrames = false;
	currentFramebulk = 0;
	currentRepeat = 0;
	demoName.clear();
	saveName.clear();
	frametime0ms.clear();
	loadCommand.clear();
	menuSteps.clear();
	menuStep = menuRepeat = waitedFrames = 0;
	waitForPlayer = false;
	newgameDifficulty = -1;
	newgameProfile = 0;
	mapName.clear();
	mapPhase = 0;
	sharedSeed = 0;
	nonSharedSeed = 0;
	pauseRequested = false;
	changeYawOver = changePitchOver = 0;
	haveYaw = havePitch = false;
	heldButtons.clear();
}

// ---------------------------------------------------------------------------
// Field 8 (commands): fdnytas's own command set, ';'-separated.
// ---------------------------------------------------------------------------
static const char* ToolControl(const std::string& t)
{
	if (t == "axe") return "SELECT_AXE";
	if (t == "ext" || t == "extinguisher") return "SELECT_EXT";
	if (t == "hose") return "SELECT_HOSE";
	if (t == "goggles") return "SELECT_GOGGLES";
	return nullptr;
}

static LPARAM KeyLParam(int vk, bool up)
{
	LPARAM lp = 1 | (MapVirtualKeyA(vk, MAPVK_VK_TO_VSC) << 16);
	if (up)
		lp |= 0xC0000000;
	return lp;
}

// ScriptEngine verbs, which is what the game's console runs (list from
// RichardFranksComputer/fdny_info docs/console_commands).
static bool IsGameVerb(const std::string& op)
{
	static const char* verbs[] = {"action", "ambientsnd", "debugvictims", "dec", "difficulty", "exec",
		"execsetsonly", "fogdisable", "fogenable", "help", "hint", "if", "if>", "if>=", "if<", "if<=",
		"ifclear", "iffacing", "ifnot", "ifnotclear", "ifnotfacing", "ignore", "inc", "listmaps",
		"listvars", "loadhosemap", "loadmap", "loopsnd", "loopsndat", "loopsndatloc", "once", "playsnd",
		"playsndat", "print", "quake", "quit", "runrescuebot", "sendmsg", "set", "setlighttable",
		"stopsnd", "tell", "testambientsnd", "testloopsnd"};
	for (auto v : verbs)
		if (op == v)
			return true;
	return false;
}

static const char* ButtonControl(const std::string& b)
{
	if (b == "l" || b == "left") return "MOUSE_LB";
	if (b == "r" || b == "right") return "MOUSE_RB";
	if (b == "m" || b == "middle") return "MOUSE_MB";
	return nullptr;
}

// Returns an error message, or "" if the command list is valid. With out == nullptr
// it only validates. State commands (hold, axis) apply on every frame of a
// framebulk; event commands only on its first frame (first == true).
static std::string RunCommands(const std::string& commands, FrameInput* out, bool first = true)
{
	FrameInput* ev = first ? out : nullptr; // where event commands go
	std::stringstream all(commands);
	std::string cmd;
	while (std::getline(all, cmd, ';')) {
		std::istringstream ss(cmd);
		std::string op;
		if (!(ss >> op))
			continue;
		std::string a;
		if (op == "tool") {
			ss >> a;
			auto c = ToolControl(a);
			if (!c) return "unknown tool '" + a + "'";
			if (ev) ev->pressed.insert(c);
		} else if (op == "hold") {
			if (!(ss >> a)) return "hold needs a control name";
			if (out) out->held.insert(a);
		} else if (op == "press" || op == "nopress") {
			if (!(ss >> a)) return op + " needs a control name";
			if (ev) ev->pressed.insert(op == "press" ? a : "!" + a);
		} else if (op == "release" || op == "norelease") {
			if (!(ss >> a)) return op + " needs a control name";
			if (ev) ev->released.insert(op == "release" ? a : "!" + a);
		} else if (op == "axis") {
			float v;
			if (!(ss >> a >> v)) return "axis needs a control name and a value";
			if (out) out->axes[a] = v;
		} else if (op == "key" || op == "kdown" || op == "kup") {
			ss >> a;
			int vk = VKFromName(a);
			if (!vk) return "unknown key '" + a + "'";
			if (!ev) continue;
			if (op != "kup")
				ev->messages.push_back({WM_KEYDOWN, (WPARAM)vk, KeyLParam(vk, false)});
			if (op == "key") {
				UINT ch = MapVirtualKeyA(vk, MAPVK_VK_TO_CHAR);
				if (ch >= 0x20 && ch < 0x7f)
					ev->messages.push_back({WM_CHAR, (WPARAM)tolower(ch), KeyLParam(vk, false)});
				else if (vk == VK_RETURN || vk == VK_BACK || vk == VK_ESCAPE || vk == VK_TAB)
					ev->messages.push_back({WM_CHAR, (WPARAM)ch, KeyLParam(vk, false)});
			}
			if (op != "kdown")
				ev->messages.push_back({WM_KEYUP, (WPARAM)vk, KeyLParam(vk, true)});
		} else if (op == "char") {
			unsigned c;
			if (!(ss >> c)) return "char needs a character code";
			if (ev) ev->messages.push_back({WM_CHAR, (WPARAM)c, 1});
		} else if (op == "mouse") {
			int x, y;
			if (!(ss >> x >> y)) return "mouse needs x and y";
			if (ev) { ev->mousePresent = true; ev->mouseX = x; ev->mouseY = y; }
		} else if (op == "click" || op == "mdown" || op == "mup") {
			ss >> a;
			auto c = ButtonControl(a);
			if (!c) return "unknown mouse button '" + a + "'";
			if (!ev) continue;
			if (op == "click") ev->held.insert(c);  // down for this frame only
			else if (op == "mdown") heldButtons.insert(c);
			else heldButtons.erase(c);
		} else if (op == "wheel") {
			int n;
			if (!(ss >> n)) return "wheel needs a number of notches";
			if (ev) ev->axes["MOUSE_WHEEL"] = static_cast<float>(n * WHEEL_DELTA);
		} else if (op == "pause") {
			if (ev) pauseRequested = true;
		} else if (op == "rescuebot") {
			int on;
			if (!(ss >> on) || (on != 0 && on != 1)) return "rescuebot needs 0 or 1";
			if (ev) speedrun::SetRescueBot(on != 0);
		} else if (op == "spawns") {
			std::string map, list;
			if (!(ss >> map >> list)) return "spawns needs a map and a spot list (or off)";
			if (ev) {
				auto e = speedrun::SetSpawns(map, list);
				if (!e.empty()) Log("%s", e.c_str());
			}
		} else if (op == "missions") {
			// Done before the game reads its list (missions.cpp), so only from the first framebulk.
			if (!(ss >> a)) return "missions needs a list of maps";
			auto e = missions::Check(a);
			if (!e.empty()) return e;
			if (ev && currentFramebulk && a != missions::List())
				Log("Warning: missions only works in the first framebulk");
		} else if (IsGameVerb(op)) {
			// The game's own console/script verbs (loadmap, difficulty, set, ...),
			// like hltas field-8 console commands.
			if (ev) game::ExecGameLine(cmd.substr(cmd.find_first_not_of(" \t")));
		} else {
			return "unknown command '" + op + "'";
		}
	}
	return "";
}

// ---------------------------------------------------------------------------

bool Load(const std::string& path, std::string& err)
{
	ResetTASPlaybackState();
	input.Clear();
	scriptPath = ResolvePath(path);
	auto e = input.Open(scriptPath);
	if (e.Code != HLTAS::ErrorCode::OK) {
		err = HLTAS::GetErrorMessage(e);
		if (!input.GetErrorMessage().empty())
			err += ": " + input.GetErrorMessage();
		if (e.LineNumber)
			err += " (line " + std::to_string(e.LineNumber) + ")";
		return false;
	}

	// StartTASPlayback: properties.
	for (auto& prop : input.GetProperties()) {
		if (prop.first == "demo")
			demoName = prop.second;
		else if (prop.first == "save")
			saveName = prop.second;
		else if (prop.first == "seed") {
			std::istringstream ss(prop.second);
			ss >> sharedSeed >> nonSharedSeed;
		} else if (prop.first == "frametime0ms")
			frametime0ms = prop.second;
		else if (prop.first == "load_command")
			loadCommand = prop.second;
	}

	if (!loadCommand.empty() && loadCommand != "menu") {
		std::istringstream ss(loadCommand);
		std::string op, diff;
		ss >> op >> diff;
		static const char* names[] = {"normal", "hard", "easy"}; // the order clicks cycle through
		for (int i = 0; i < 3; ++i)
			if (diff == names[i])
				newgameDifficulty = i;
		if (!(ss >> newgameProfile))
			newgameProfile = 1;
		if (op == "map" && !diff.empty()) {
			// newgame into Training, then the game's loadmap verb (loadmap from the
			// menus crashes the game: no profile is active there).
			mapName = diff;
			std::string d;
			ss.clear();
			ss >> d;
			newgameDifficulty = d.empty() || d == "normal" ? 0 : d == "hard" ? 1 : d == "easy" ? 2 : -1;
			newgameProfile = 1;
			if (newgameDifficulty < 0) {
				err = "load_command map: unknown difficulty '" + d + "' (easy, normal or hard)";
				return false;
			}
		} else if (op == "load" && !diff.empty()) {
			// Profiles were copied from tas\profiles\<name>\ at startup; play from the menu.
		} else if (op != "newgame" || newgameDifficulty < 0 || newgameProfile < 1 || newgameProfile > 6) {
			err = "load_command '" + loadCommand + "' is not supported (use: menu, load <profile set>, newgame easy|normal|hard [profile 1-6], or map <name> [difficulty])";
			return false;
		}
	}

	// Check the frames once, so mistakes show up before playback starts.
	unsigned warnings = 0;
	for (size_t i = 0; i < input.GetFrames().size(); ++i) {
		auto& f = input.GetFrames()[i];
		if (!f.IsMovement())
			continue;
		auto bad = RunCommands(f.Commands, nullptr);
		if (!bad.empty()) {
			err = "framebulk " + std::to_string(i + 1) + ": " + bad;
			return false;
		}
		if ((f.Strafe || f.Lgagst || f.Autojump || f.Ducktap || f.Jumpbug || f.Dbc || f.Dbg || f.Dwj
				|| f.Up || f.Down || f.Attack2 || f.Reload) && warnings++ < 10)
			Log("Warning: framebulk %u uses fields FDNY has no use for (autofuncs, u/d, 2, r); they are ignored", (unsigned)i + 1);
		double ft = atof(f.Frametime.c_str());
		if ((ft < 0.017 - 1e-9 || ft > 0.1 + 1e-9) && warnings++ < 10)
			Log("Warning: framebulk %u frametime %s is outside 0.017..0.1; the game's frame cap/clamp will change it",
				(unsigned)i + 1, f.Frametime.c_str());
	}

	totalFramebulks = input.GetFrames().size();
	CheckData();
	Log("Loaded %s: %u framebulks, seed %u %lld, load_command '%s'", scriptPath.c_str(),
		(unsigned)totalFramebulks, sharedSeed, (long long)nonSharedSeed, loadCommand.c_str());
	return true;
}

// The missions and the profiles are needed before the first frame, when the rest is loaded.
std::string ReadStartCommand(const std::string& path, const std::string& name)
{
	std::ifstream f(ResolvePath(path));
	std::string line;
	while (std::getline(f, line)) {
		if (line.compare(0, 2, "//") == 0 || std::count(line.begin(), line.end(), '|') < 7)
			continue;
		size_t at = 0;
		for (int i = 0; i < 7; ++i)
			at = line.find('|', at) + 1;
		std::istringstream commands(line.substr(at));
		std::string c;
		while (std::getline(commands, c, ';')) {
			std::istringstream ss(c);
			std::string op, a;
			if (ss >> op >> a && op == name)
				return a;
		}
		break;
	}
	return "";
}

// Says when a script was recorded with another game: it may not play the same.
static void CheckData()
{
	std::string comments;
	for (auto& f : input.GetFrames()) {
		comments += f.Comments + "\n";
		if (f.IsMovement())
			break;
	}
	auto differs = [&](const char* name, const std::string& now) {
		std::istringstream ss(comments);
		std::string word, value;
		while (ss >> word)
			if (word == name && ss >> value && value != "?" && value != now) {
				Log("Warning: %s is %s now, but was %s when this was recorded", name, now.c_str(), value.c_str());
				return true;
			}
		return false;
	};
	char exe[MAX_PATH];
	GetModuleFileNameA(nullptr, exe, MAX_PATH);
	differs("exe_sha1", FileSha1(exe));
	differs("genesis_sha1", FileSha1(GameDirA() + "Genesis.dll"));
	if (differs("data_sha1", DataSha1()))
		game::SetStatus("This was recorded with other game data. It may not play the same.");
	if (comments.find("Recorded with") != std::string::npos && ReadStartCommand(scriptPath, "missions").empty())
		Log("Warning: this recording doesn't say which missions the game had. If it goes to another level than it should,"
			" put a missions command in its first framebulk.");
}

void SetStartFramebulk(size_t n) { startFramebulk = n; }

void Start()
{
	runningFrames = !input.GetFrames().empty();
	currentFramebulk = std::min(startFramebulk, totalFramebulks);
	currentRepeat = 0;
	startFramebulk = 0;

	// Category settings (rescuebot, spawns) in the first framebulk apply at once,
	// before the start state is built, so they cover the first level too.
	for (auto& f : input.GetFrames()) {
		if (!f.IsMovement())
			continue;
		std::stringstream all(f.Commands);
		std::string c;
		while (std::getline(all, c, ';')) {
			std::istringstream cs(c);
			std::string op;
			cs >> op;
			if (op == "rescuebot" || op == "spawns") {
				FrameInput scratch;
				RunCommands(c, &scratch, true);
			}
		}
		break;
	}

	menuSteps.clear();
	menuStep = menuRepeat = waitedFrames = 0;
	waitForPlayer = false;
	if (newgameDifficulty >= 0) {
		// Warning screen -> main menu "game" -> career: set the difficulty of the
		// chosen (fresh) profile, pick it -> briefing "GO!" -> wait for the level.
		// Menu positions within the 640x480 menu block, which the game centres on
		// its 1024x768 screen: screen = menu + (192, 144).
		auto click = [](int x, int y, unsigned after) {
			char b[64];
			snprintf(b, sizeof(b), "mouse %d %d", x + 192, y + 144);
			menuSteps.push_back({5, b});
			menuSteps.push_back({1, "click l"});
			menuSteps.push_back({after, ""});
		};
		int rowY = 110 + 55 * (newgameProfile - 1);
		menuSteps.push_back({60, ""});
		click(495, 465, 120);  // "Click to continue..."
		click(97, 457, 120);   // "game"
		for (int i = 0; i < newgameDifficulty; ++i)
			click(437, rowY, 30); // difficulty label
		click(200, rowY, 240); // profile name
		click(575, 450, 1);    // "GO!"
		waitForPlayer = true;
		Log("newgame: difficulty click(s) %d, profile %d; %u menu steps", newgameDifficulty, newgameProfile, (unsigned)menuSteps.size());
	}
}

bool Running() { return runningFrames; }
size_t CurrentFramebulk() { return currentFramebulk; }
size_t TotalFramebulks() { return totalFramebulks; }
unsigned CurrentRepeat() { return currentRepeat; }
bool PauseRequested() { return pauseRequested; }
std::string DemoName() { return demoName; }
unsigned GameSeed() { return sharedSeed; }
int64_t EngineSeed() { return nonSharedSeed; }
std::string Frametime0() { return frametime0ms; }
std::string ScriptPath() { return scriptPath; }

static float CurrentAngle(uintptr_t off, bool have, float last)
{
	if (have)
		return last;
	auto p = reinterpret_cast<uint8_t*>(game::Player());
	return p ? *reinterpret_cast<float*>(p + off) : 0.f;
}

// InsertCommands: run special frames until the next movement frame, and turn
// that frame into game input.
bool NextFrame(FrameInput& out, double& frametime)
{
	pauseRequested = false;
	if (!runningFrames)
		return false;

	if (menuStep < menuSteps.size()) {
		frametime = 0.017;
		auto& st = menuSteps[menuStep];
		RunCommands(st.commands, &out, menuRepeat == 0);
		if (++menuRepeat >= st.frames) {
			menuRepeat = 0;
			++menuStep;
		}
		return true;
	}
	if (waitForPlayer) {
		if (!game::Player()) {
			frametime = 0.017;
			if (++waitedFrames == 6000)
				Log("newgame: still no player after %u frames", waitedFrames);
			return true;
		}
		waitForPlayer = false;
		Log("newgame: player present at frame %u (waited %u frames for the level)", game::FrameCount(), waitedFrames);
		if (!mapName.empty())
			mapPhase = 1;
	}
	if (mapPhase) {
		frametime = 0.017;
		if (mapPhase == 1) {
			game::ExecGameLine("loadmap " + mapName);
			mapPhase = 2;
			waitedFrames = 0;
			return true;
		}
		if (mapPhase == 2) {
			if (game::GameState() == 1 && ++waitedFrames < 600)
				return true;
			mapPhase = 3;
		}
		if (game::GameState() != 1 || !game::Player()) {
			++waitedFrames;
			return true;
		}
		mapPhase = 0;
		Log("map: %s loaded, player present at frame %u", mapName.c_str(), game::FrameCount());
	}

	while (currentFramebulk < totalFramebulks) {
		auto& f = input.GetFrame(currentFramebulk);
		// Movement frame.
		if (currentRepeat || f.IsMovement()) {
			frametime = atof(f.Frametime.c_str());

			if (f.Forward) out.held.insert("MOVE_FORWARD");
			if (f.Left) out.held.insert("MOVE_LEFT");
			if (f.Right) out.held.insert("MOVE_RIGHT");
			if (f.Back) out.held.insert("MOVE_BACKWARD");
			if (f.Jump) out.held.insert("JUMP");
			if (f.Duck) out.held.insert("CROUCH");
			if (f.Use) out.held.insert("USE");
			if (f.Attack1) out.held.insert("ACTION");

			bool yawSet = false, pitchSet = false;
			if (f.HasYaw()) {
				yawSet = true;
				lastYaw = static_cast<float>(f.GetYaw());
				haveYaw = true;
				changeYawOver = 0;
			} else if (changeYawOver > 0) {
				float yaw = static_cast<float>(NormalizeDeg(CurrentAngle(addr::Player_Yaw, haveYaw, lastYaw)));
				float target = static_cast<float>(NormalizeDeg(changeYawFinal));
				float diff = static_cast<float>(NormalizeDeg(target - yaw));
				float rate = diff / changeYawOver;
				changeYawOver = std::max(0.f, changeYawOver - static_cast<float>(frametime));
				lastYaw = changeYawOver == 0 ? changeYawFinal : yaw + static_cast<float>(frametime) * rate;
				haveYaw = yawSet = true;
			}
			if (f.PitchPresent) {
				pitchSet = true;
				lastPitch = static_cast<float>(f.GetPitch());
				havePitch = true;
				changePitchOver = 0;
			} else if (changePitchOver > 0) {
				float pitch = CurrentAngle(addr::Player_Pitch, havePitch, lastPitch);
				float rate = (changePitchFinal - pitch) / changePitchOver;
				changePitchOver = std::max(0.f, changePitchOver - static_cast<float>(frametime));
				lastPitch = changePitchOver == 0 ? changePitchFinal : pitch + static_cast<float>(frametime) * rate;
				havePitch = pitchSet = true;
			}
			// The view is only turned on frames that set an angle (or are inside a change).
			out.yawPresent = yawSet;
			out.yaw = lastYaw;
			out.pitchPresent = pitchSet;
			out.pitch = lastPitch;

			// Event commands run once per framebulk, on its first frame (like BXT's
			// console commands); state commands on every frame.
			RunCommands(f.Commands, &out, currentRepeat == 0);
			for (auto& b : heldButtons)
				out.held.insert(b);

			if (++currentRepeat >= f.GetRepeats()) {
				currentRepeat = 0;
				currentFramebulk++;
			}
			return true;
		} else if (!f.SaveName.empty()) { // Saveload frame.
			Log("framebulk %u: save/load frames are not supported (FDNY saves are profiles); skipped",
				(unsigned)currentFramebulk + 1);
		} else if (f.SeedPresent) { // Seeds frame.
			sharedSeed = f.GetSeed();
			game::SeedRNG(sharedSeed, nonSharedSeed);
			Log("frame %u: game RNG reseeded with %u", game::FrameCount(), sharedSeed);
		} else if (f.ResetFrame) { // Reset frame: restart the game, carry on after this line.
			char env[64];
			snprintf(env, sizeof(env), "%u,%lld", (unsigned)currentFramebulk + 1, (long long)f.GetResetNonSharedRNGSeed());
			SetEnvironmentVariableA("FDNYTAS_RESUME", env);
			game::Relaunch(Mode::PLAYBACK, scriptPath);
			return false;
		} else if (f.ChangePresent) {
			switch (f.GetChangeTarget()) {
			case HLTAS::ChangeTarget::YAW:
				changeYawFinal = f.GetChangeFinalValue();
				changeYawOver = f.GetChangeOver();
				break;
			case HLTAS::ChangeTarget::PITCH:
				changePitchFinal = f.GetChangeFinalValue();
				changePitchOver = f.GetChangeOver();
				break;
			default:
				Log("framebulk %u: only 'change yaw' and 'change pitch' are supported", (unsigned)currentFramebulk + 1);
				break;
			}
		}
		// Buttons, lgagstminspeed, strafing algorithm and override frames only
		// matter to HLStrafe: skipped.

		currentFramebulk++;
	}

	// Ran through all frames.
	runningFrames = false;
	return false;
}

} // namespace tas
