// Holds Ctrl+` on a virtual display for some seconds and prints what arrives in a text field, with times.
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XInput.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <string>

int main(int, char** argv)
{
    const char* name = std::getenv("DISPLAY");
    if (name == nullptr || std::strcmp(name, ":0") == 0) return 2;
    const double seconds = std::atof(argv[1]);
    Display* hand = XOpenDisplay(nullptr);
    Display* other = XOpenDisplay(nullptr);
    int n = 0, id = 0;
    XIDeviceInfo* list = XIQueryDevice(hand, XIAllDevices, &n);
    for (int i = 0; i < n; ++i)
        if (list[i].use == XISlaveKeyboard && !std::strstr(list[i].name, "XTEST")) id = list[i].deviceid;
    XDevice* keyboard = XOpenDevice(hand, id);
    Window w = XCreateSimpleWindow(other, DefaultRootWindow(other), 0, 0, 300, 100, 0, 0, 0);
    XSelectInput(other, w, KeyPressMask | ExposureMask);
    XMapWindow(other, w);
    XEvent e;
    do XNextEvent(other, &e); while (e.type != Expose);
    XSetInputFocus(other, w, RevertToParent, CurrentTime);
    XSync(other, False);
    const auto hit = [&](int code, bool down) { XTestFakeDeviceKeyEvent(hand, keyboard, code, down, nullptr, 0, 0); XSync(hand, False); };
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    const auto now = [&] { return std::chrono::duration<double>(Clock::now() - start).count(); };
    hit(37, true);
    hit(49, true);
    std::puts("PRESSED");
    std::fflush(stdout);
    bool held = true;
    int shortcuts = 0;
    std::string all, piece;
    double at = 0;
    while (now() < seconds + 2)
    {
        if (held && now() > seconds) { hit(49, false); hit(37, false); held = false; std::printf("%6.2f released\n", now()); }
        if (XPending(other) == 0)
        {
            if (!piece.empty() && now() - at > 0.02) { std::printf("%6.2f |%s\n", at, piece.c_str()); piece.clear(); }
            poll(nullptr, 0, 2);
            continue;
        }
        XNextEvent(other, &e);
        if (e.type == MappingNotify) { XRefreshKeyboardMapping(&e.xmapping); continue; }
        if (e.type != KeyPress) continue;
        KeySym s; char b[16];
        XLookupString(&e.xkey, b, sizeof b, &s, nullptr);
        if (IsModifierKey(s) || s == XK_ISO_Level3_Shift) continue;
        shortcuts += (e.xkey.state & ControlMask) != 0;
        const unsigned c = s >= 0x01000000 ? s - 0x01000000 : s == XK_EuroSign ? 0x20AC : s;
        std::string out;
        if (c < 0x80) out += char(c);
        else if (c < 0x800) { out += char(0xC0 | c >> 6); out += char(0x80 | (c & 63)); }
        else { out += char(0xE0 | c >> 12); out += char(0x80 | (c >> 6 & 63)); out += char(0x80 | (c & 63)); }
        all += out; piece += out; at = now();
    }
    std::printf("shortcuts %d\nTEXT %s\n", shortcuts, all.c_str());
}
