// Holds Ctrl+` on the keyboard device of a virtual display and types while it is held.
#include "../src/x11_input.h"
#include <X11/Xutil.h>
#include <X11/extensions/XInput.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>

int main(int argc, char** argv)
{
    const char* name = std::getenv("DISPLAY");
    if (name == nullptr || std::strcmp(name, ":0") == 0) { std::puts("refusing to run on the desktop"); return 2; }
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    const std::string text = argc > 2 ? argv[2] : "Hallo Welt, w and q: äöüß ÄÖÜ (test) \"x\"? 100% ~`€";
    Display* app = XOpenDisplay(nullptr);   // t4lk
    Display* hand = XOpenDisplay(nullptr);  // the user
    Display* other = XOpenDisplay(nullptr); // a program with a text field
    int n = 0, id = 0;
    XIDeviceInfo* list = XIQueryDevice(hand, XIAllDevices, &n);
    for (int i = 0; i < n; ++i)
    {
        std::printf("device %d use %d %s\n", list[i].deviceid, list[i].use, list[i].name);
        if (list[i].use == XISlaveKeyboard && !std::strstr(list[i].name, "XTEST")) id = list[i].deviceid;
    }
    XDevice* keyboard = XOpenDevice(hand, id);
    Window w = XCreateSimpleWindow(other, DefaultRootWindow(other), 0, 0, 300, 100, 0, 0, 0);
    XSelectInput(other, w, KeyPressMask | KeyReleaseMask | ExposureMask);
    XMapWindow(other, w);
    XEvent e;
    do XNextEvent(other, &e); while (e.type != Expose);
    XSetInputFocus(other, w, RevertToParent, CurrentTime);
    XSync(other, False);
    t4lk::Hotkey key;
    int downs = 0, ups = 0;
    key.down = [&] { ++downs; };
    key.up = [&] { ++ups; };
    if (!key.open(app) || !key.set({})) { std::puts("no hotkey"); return 1; }
    t4lk::Typer typer(app);
    std::string got;
    int shortcuts = 0, stray = 0;
    const auto pump = [&](int ms) {
        for (int t = 0; t < ms; t += 5)
        {
            while (XPending(app)) { XNextEvent(app, &e); if (e.type == MappingNotify) { XRefreshKeyboardMapping(&e.xmapping); typer.layoutChanged(); } key.handle(e); }
            while (XPending(other))
            {
                XNextEvent(other, &e);
                if (e.type == MappingNotify) { XRefreshKeyboardMapping(&e.xmapping); continue; }
                if (e.type != KeyPress) continue;
                KeySym s; char b[16];
                XLookupString(&e.xkey, b, sizeof b, &s, nullptr);
                if (IsModifierKey(s) || s == XK_ISO_Level3_Shift) continue;
                if (e.xkey.state & ControlMask) { ++shortcuts; std::printf("shortcut: %s\n", XKeysymToString(s)); }
                const unsigned c = s == XK_Return ? 0x0D : s >= 0x01000000 ? s - 0x01000000 : s == XK_EuroSign ? 0x20AC : s;
                if (c < 0x80) got += char(c);
                else if (c < 0x800) { got += char(0xC0 | c >> 6); got += char(0x80 | (c & 63)); }
                else { got += char(0xE0 | c >> 12); got += char(0x80 | (c >> 6 & 63)); got += char(0x80 | (c & 63)); }
            }
            poll(nullptr, 0, 5);
        }
    };
    const auto hit = [&](int code, bool down) { XTestFakeDeviceKeyEvent(hand, keyboard, code, down, nullptr, 0, 0); XSync(hand, False); };
    int good = 0;
    for (int r = 0; r < rounds; ++r)
    {
        got.clear();
        hit(37, true); pump(10); hit(49, true); pump(20);
        typer.type(text);
        pump(rounds > 1 ? 30 : 700);              // long enough for key repeat in a single round
        if (r % 2) { hit(49, false); pump(10); hit(37, false); } else { hit(37, false); pump(10); hit(49, false); }
        pump(20);
        if (got == text) ++good; else std::printf("round %d got [%s]\n", r, got.c_str());
        got.clear();
        hit(24, true); hit(24, false); pump(15); // ordinary q afterwards
        if (got != "q") { ++stray; std::printf("after: [%s]\n", got.c_str()); }
    }
    // Ctrl stays down while the key is pressed again and again.
    int again = 0;
    got.clear();
    hit(37, true); pump(10);
    for (int i = 0; i < 5; ++i)
    {
        const int d = downs, u = ups;
        hit(49, true); pump(i == 2 ? 700 : 20);  // once long enough for key repeat
        const bool on = downs == d + 1 && ups == u;
        typer.type("ab"); pump(20);
        hit(49, false); pump(20);
        again += on && downs == d + 1 && ups == u + 1;
    }
    // Without Ctrl the key must not start anything, also while another key keeps the keyboard taken.
    hit(49, true); pump(10); hit(38, true); pump(10); hit(49, false); hit(37, false); pump(10);
    const int before = downs;
    hit(49, true); pump(20); hit(49, false); hit(38, false); pump(20);
    const bool held = again == 5 && downs == before && got == "ababababab";
    std::printf("again with Ctrl held %d/5, without Ctrl %d, text [%s]\n", again, downs - before, got.c_str());
    downs -= 6; ups -= 6;
    got.clear();
    hit(37, true); pump(10); hit(49, true); pump(20); hit(49, false); pump(20);
    typer.enter(); pump(20);                     // Ctrl is still down, yet it must be a plain Enter
    hit(37, false); pump(20);
    const bool entered = got == "\x0d";
    std::printf("enter %s\n", entered ? "ok" : "FAILED");
    --downs; --ups;
    char state[32]; XQueryKeymap(other, state); int stuck = 0; for (char c : state) stuck += c != 0;
    std::printf("text ok %d/%d, shortcuts %d, bad afterwards %d, down %d up %d, stuck %d\n", good, rounds, shortcuts, stray, downs, ups, stuck);
    return good == rounds && !shortcuts && !stray && downs == rounds && ups == rounds && !stuck && held && entered ? 0 : 1;
}
