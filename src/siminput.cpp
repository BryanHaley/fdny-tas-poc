// Simulated human input for test runs (FDNYTAS_SIMINPUT=<file>, recording only).
// Feeds keyboard and mouse events to the game through DirectInput GetDeviceData,
// exactly where real input arrives, so a recording can be made without touching
// the desktop. Real input is ignored while it is active.
//
// File: one event per line, "<frame> <op> [args]", frames counted from the
// first engine frame (the warning screen). '#' starts a comment.
//   kd <dik> / ku <dik>   key down / up (DIK scan code, e.g. 0x11 = W)
//   mm <dx> <dy>          relative mouse movement this frame
//   bd <n> / bu <n>       mouse button n (0 = left, 1 = right) down / up
//   wm|wld|wlu <x> <y>    post WM_MOUSEMOVE / WM_LBUTTONDOWN / WM_LBUTTONUP
//   cursor <x> <y>        move the menu cursor to (x, y) over the next frames
//                         (closed loop on the game's cursor, like a hand would)
//   wk <vk>               post WM_KEYDOWN / WM_KEYUP for a virtual key
//   wc <char>             post WM_CHAR
//   wr <vk>               post WM_KEYDOWN / WM_CHAR as the repeats of a held key
//   end                   stop recording and save (then exit with FDNYTAS_EXIT=1)
#include "fdnytas.hpp"
#include <fstream>
#include <sstream>
#include <map>

namespace siminput {

struct Event { std::string op; int a = 0, b = 0; };
static std::multimap<unsigned, Event> s_events;
static bool s_active, s_end;
static std::vector<std::pair<DWORD, DWORD>> s_kbd, s_mouse; // (dwOfs, dwData) for this frame
static bool s_cursor;
static int s_cx, s_cy;
static DWORD s_seq;

bool Load(const std::string& path)
{
	std::ifstream f(path);
	if (!f) {
		Log("siminput: cannot open %s", path.c_str());
		return false;
	}
	std::string line;
	while (std::getline(f, line)) {
		auto hash = line.find('#');
		if (hash != std::string::npos)
			line.resize(hash);
		std::istringstream ss(line);
		unsigned frame;
		Event e;
		if (!(ss >> frame >> e.op))
			continue;
		std::string a, b;
		ss >> a >> b;
		e.a = a.empty() ? 0 : (int)strtol(a.c_str(), nullptr, 0);
		e.b = b.empty() ? 0 : (int)strtol(b.c_str(), nullptr, 0);
		s_events.emplace(frame, e);
	}
	s_active = true;
	Log("siminput: %u events from %s", (unsigned)s_events.size(), path.c_str());
	return true;
}

bool Active() { return s_active; }
bool EndRequested() { return s_end; }

void BeginFrame(unsigned frame)
{
	if (!s_active)
		return;
	s_kbd.clear();
	s_mouse.clear();
	int dx = 0, dy = 0;
	auto range = s_events.equal_range(frame);
	for (auto it = range.first; it != range.second; ++it) {
		auto& e = it->second;
		if (e.op == "kd") s_kbd.push_back({(DWORD)e.a, 0x80});
		else if (e.op == "ku") s_kbd.push_back({(DWORD)e.a, 0});
		else if (e.op == "mm") { dx += e.a; dy += e.b; }
		else if (e.op == "bd") s_mouse.push_back({(DWORD)(12 + e.a), 0x80});
		else if (e.op == "bu") s_mouse.push_back({(DWORD)(12 + e.a), 0});
		else if (e.op == "cursor") { s_cursor = true; s_cx = e.a; s_cy = e.b; }
		else if (e.op == "end") s_end = true;
		else if (e.op == "wk" || e.op == "wc") {
			if (HWND w = game::Window()) {
				if (e.op == "wc") PostMessageA(w, WM_CHAR, e.a, 1);
				else { PostMessageA(w, WM_KEYDOWN, e.a, 1); PostMessageA(w, WM_KEYUP, e.a, 0xC0000001); }
			}
		}
		else if (e.op == "wr") {
			if (HWND w = game::Window()) {
				PostMessageA(w, WM_KEYDOWN, e.a, 0x40000001);
				PostMessageA(w, WM_CHAR, e.a, 0x40000001);
			}
		}
		// Window mouse messages, as a real mouse also sends them: wm x y (move),
		// wld/wlu x y (left button down/up).
		else if (e.op == "wm" || e.op == "wld" || e.op == "wlu") {
			UINT msg = e.op == "wm" ? WM_MOUSEMOVE : e.op == "wld" ? WM_LBUTTONDOWN : WM_LBUTTONUP;
			if (HWND w = game::Window())
				PostMessageA(w, msg, e.op == "wld" ? MK_LBUTTON : 0, MAKELPARAM(e.a, e.b));
		}
	}
	if (s_cursor) {
		auto ui = *reinterpret_cast<uint8_t**>(reloc::At(addr::pUI));
		if (ui) {
			// +0x288/+0x28c hold the cursor position between frames.
			int x = *reinterpret_cast<int*>(ui + 0x288), y = *reinterpret_cast<int*>(ui + 0x28c);
			// Move at most 25 units a frame toward the target.
			auto step = [](int d) { return d > 25 ? 25 : d < -25 ? -25 : d; };
			dx += step(s_cx - x);
			dy += step(s_cy - y);
			if (x == s_cx && y == s_cy)
				s_cursor = false;
		}
	}
	if (dx) s_mouse.push_back({0, (DWORD)dx});
	if (dy) s_mouse.push_back({4, (DWORD)dy});
}

HRESULT Fill(bool keyboard, DWORD cb, void* data, DWORD* inOut)
{
	auto& q = keyboard ? s_kbd : s_mouse;
	DWORD cap = inOut ? *inOut : 0, n = 0;
	for (auto& ev : q) {
		if (n >= cap || !data || cb < 16)
			break;
		auto p = reinterpret_cast<uint8_t*>(data) + n * cb;
		memset(p, 0, cb);
		auto d = reinterpret_cast<DWORD*>(p);
		d[0] = ev.first;                 // dwOfs
		d[1] = ev.second;                // dwData
		d[2] = GetTickCount();           // dwTimeStamp
		d[3] = ++s_seq;                  // dwSequence
		++n;
	}
	q.clear();
	if (inOut)
		*inOut = n;
	return 0; // DI_OK
}

} // namespace siminput
