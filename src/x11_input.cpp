#include "x11_input.h"

#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace t4lk
{
namespace
{

const unsigned kLocks[] = { 0, LockMask, Mod2Mask, LockMask | Mod2Mask };

std::vector<XIGrabModifiers> grabModifiers(unsigned mods)
{
    std::vector<XIGrabModifiers> list;
    for (unsigned lock : kLocks)
    {
        list.push_back({ static_cast<int>(mods | lock), 0 });
        // Ctrl+~ is Ctrl+` with Shift.
        if ((mods & ShiftMask) == 0)
        {
            list.push_back({ static_cast<int>(mods | ShiftMask | lock), 0 });
        }
    }
    return list;
}

int buttonOf(Hotkey::Mouse mode)
{
    return mode == Hotkey::Mouse::Middle ? 2 : 8;
}

std::vector<uint32_t> decode(const std::string& text)
{
    std::vector<uint32_t> out;
    for (size_t i = 0; i < text.size();)
    {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        const int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        uint32_t code = extra == 3 ? c & 7u : extra == 2 ? c & 15u : extra == 1 ? c & 31u : c;
        for (int k = 1; k <= extra && i + k < text.size(); ++k)
        {
            code = (code << 6) | (static_cast<unsigned char>(text[i + k]) & 63u);
        }
        out.push_back(code);
        i += static_cast<size_t>(extra) + 1;
    }
    return out;
}

// The text goes only to a program of the same user.
bool sameUser(int fd)
{
    ucred peer{};
    socklen_t size = sizeof peer;
    return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 && peer.uid == getuid();
}

KeySym symbolOf(uint32_t code)
{
    if (code == '\n')
    {
        return XK_Return;
    }
    return code < 0x100 ? code : 0x01000000u | code;
}

} // namespace

std::string Shortcut::label(Display* display) const
{
    std::string text;
    text += mods & ControlMask ? "Ctrl+" : "";
    text += mods & Mod1Mask ? "Alt+" : "";
    text += mods & Mod4Mask ? "Super+" : "";
    text += mods & ShiftMask ? "Shift+" : "";
    const KeySym symbol = XkbKeycodeToKeysym(display, static_cast<KeyCode>(keycode), 0, 0);
    if (symbol > 0x20 && symbol < 0x7F)
    {
        const char c = static_cast<char>(symbol);
        text += c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
        return text;
    }
    const char* name = XKeysymToString(symbol);
    return text + (name != nullptr ? name : "key " + std::to_string(keycode));
}

bool Shortcut::parse(Display* display, const std::string& text, Shortcut& out)
{
    Shortcut wanted;
    wanted.mods = 0;
    size_t at = 0;
    for (size_t plus; (plus = text.find('+', at)) != std::string::npos && plus + 1 < text.size(); at = plus + 1)
    {
        const std::string part = text.substr(at, plus - at);
        const auto is = [&](const char* name) { return strcasecmp(part.c_str(), name) == 0; };
        const unsigned mod = is("ctrl") || is("control") ? ControlMask :
                             is("alt")                   ? Mod1Mask :
                             is("super")                 ? Mod4Mask :
                             is("shift")                 ? ShiftMask :
                                                           0;
        if (mod == 0)
        {
            return false;
        }
        wanted.mods |= mod;
    }
    const std::string key = text.substr(at);
    if (key.empty())
    {
        return false;
    }
    KeySym symbol = key.size() == 1 ? static_cast<KeySym>(std::tolower(static_cast<unsigned char>(key[0]))) : XStringToKeysym(key.c_str());
    if (symbol == NoSymbol)
    {
        symbol = XStringToKeysym((static_cast<char>(std::toupper(static_cast<unsigned char>(key[0]))) + key.substr(1)).c_str());
    }
    wanted.keycode = symbol != NoSymbol ? XKeysymToKeycode(display, symbol) : 0;
    const bool prints = symbol <= 0xFF || (symbol & 0xFF000000u) == 0x01000000u;
    if (wanted.keycode == 0 || IsModifierKey(symbol) || (prints && (wanted.mods & ~ShiftMask) == 0))
    {
        return false;
    }
    out = wanted;
    return true;
}

bool Hotkey::open(Display* display)
{
    m_display = display;
    int event = 0;
    int error = 0;
    int major = 2;
    int minor = 2;
    if (!XQueryExtension(display, "XInputExtension", &m_opcode, &event, &error) ||
        XIQueryVersion(display, &major, &minor) != Success)
    {
        return false;
    }
    XIGetClientPointer(display, None, &m_master);
    int count = 0;
    XIDeviceInfo* devices = XIQueryDevice(display, XIAllMasterDevices, &count);
    for (int i = 0; i < count; ++i)
    {
        if (devices[i].use == XIMasterKeyboard)
        {
            m_master = devices[i].deviceid;
            m_pointer = devices[i].attachment;
            break;
        }
    }
    XIFreeDeviceInfo(devices);
    // An unplugged keyboard sends no release.
    unsigned char bits[XIMaskLen(XI_LASTEVENT)] = {};
    XISetMask(bits, XI_HierarchyChanged);
    XIEventMask mask{ XIAllDevices, sizeof bits, bits };
    XISelectEvents(display, DefaultRootWindow(display), &mask, 1);
    return true;
}

void Hotkey::grabButton(bool on)
{
    XIGrabModifiers any{ static_cast<int>(XIAnyModifier), 0 };
    if (!on)
    {
        XIUngrabButton(m_display, m_pointer, buttonOf(m_mouse), DefaultRootWindow(m_display), 1, &any);
        return;
    }
    unsigned char bits[XIMaskLen(XI_LASTEVENT)] = {};
    XISetMask(bits, XI_ButtonPress);
    XISetMask(bits, XI_ButtonRelease);
    XIEventMask mask{ m_pointer, sizeof bits, bits };
    XIGrabButton(m_display, m_pointer, buttonOf(m_mouse), DefaultRootWindow(m_display), None, XIGrabModeAsync,
                 XIGrabModeAsync, False, &mask, 1, &any);
}

void Hotkey::setMouse(Mouse mode)
{
    if (m_mouse != Mouse::Off)
    {
        grabButton(false);
    }
    if (m_held)
    {
        m_held = false;
        mouse(false);
    }
    m_mouse = mode;
    if (m_mouse != Mouse::Off)
    {
        grabButton(true);
    }
    XFlush(m_display);
}

void Hotkey::passClick()
{
    if (m_mouse == Mouse::Off)
    {
        return;
    }
    const auto number = static_cast<unsigned>(buttonOf(m_mouse));
    grabButton(false);
    XTestFakeButtonEvent(m_display, number, True, CurrentTime);
    XTestFakeButtonEvent(m_display, number, False, CurrentTime);
    grabButton(true);
    XSync(m_display, False);
}

bool Hotkey::grab(const Shortcut& shortcut)
{
    unsigned char bits[XIMaskLen(XI_LASTEVENT)] = {};
    XISetMask(bits, XI_KeyPress);
    XISetMask(bits, XI_KeyRelease);
    XIEventMask mask{ m_master, sizeof bits, bits };
    auto mods = grabModifiers(shortcut.mods);
    const int failed = XIGrabKeycode(m_display, m_master, shortcut.keycode, DefaultRootWindow(m_display), XIGrabModeAsync,
                                     XIGrabModeAsync, False, &mask, static_cast<int>(mods.size()), mods.data());
    return failed == 0;
}

void Hotkey::ungrab(const Shortcut& shortcut)
{
    auto mods = grabModifiers(shortcut.mods);
    XIUngrabKeycode(m_display, m_master, shortcut.keycode, DefaultRootWindow(m_display), static_cast<int>(mods.size()),
                    mods.data());
}

bool Hotkey::set(const Shortcut& shortcut)
{
    if (m_set)
    {
        ungrab(m_shortcut);
    }
    if (grab(shortcut))
    {
        m_shortcut = shortcut;
        m_set = true;
        return true;
    }
    ungrab(shortcut);
    m_set = m_set && grab(m_shortcut);
    return false;
}

void Hotkey::clear()
{
    if (m_set)
    {
        ungrab(m_shortcut);
    }
    m_set = false;
}

void Hotkey::release()
{
    if (m_source != 0)
    {
        XIUngrabDevice(m_display, m_source, CurrentTime);
        XFlush(m_display);
        m_source = 0;
    }
    m_down.clear();
    if (m_talking)
    {
        m_talking = false;
        if (up)
        {
            up();
        }
    }
}

bool Hotkey::modifiersHeld() const
{
    unsigned held = 0;
    for (int code : m_down)
    {
        held |= XkbKeysymToModifiers(m_display, XkbKeycodeToKeysym(m_display, static_cast<KeyCode>(code), 0, 0));
    }
    return (held & m_shortcut.mods) == m_shortcut.mods;
}

void Hotkey::handle(XEvent& event)
{
    if (event.type != GenericEvent || event.xcookie.extension != m_opcode || !XGetEventData(m_display, &event.xcookie))
    {
        return;
    }
    const int type = event.xcookie.evtype;
    if (type == XI_HierarchyChanged)
    {
        const auto* change = static_cast<XIHierarchyEvent*>(event.xcookie.data);
        bool gone = false;
        for (int i = 0; i < change->num_info; ++i)
        {
            gone = gone || (change->info[i].deviceid == m_source && (change->info[i].flags & (XISlaveRemoved | XIDeviceDisabled)));
        }
        XFreeEventData(m_display, &event.xcookie);
        if (gone && m_source != 0)
        {
            release();
        }
        return;
    }
    if (type == XI_ButtonPress || type == XI_ButtonRelease)
    {
        const int number = static_cast<XIDeviceEvent*>(event.xcookie.data)->detail;
        XFreeEventData(m_display, &event.xcookie);
        const bool pressed = type == XI_ButtonPress;
        if (m_mouse != Mouse::Off && number == buttonOf(m_mouse) && pressed != m_held)
        {
            m_held = pressed;
            mouse(pressed);
        }
        return;
    }
    if (type != XI_KeyPress && type != XI_KeyRelease)
    {
        XFreeEventData(m_display, &event.xcookie);
        return;
    }
    const XIDeviceEvent key = *static_cast<XIDeviceEvent*>(event.xcookie.data);
    XFreeEventData(m_display, &event.xcookie);
    if (type == XI_KeyPress && m_source == 0 && key.detail == m_shortcut.keycode)
    {
        unsigned char bits[XIMaskLen(XI_LASTEVENT)] = {};
        XISetMask(bits, XI_KeyPress);
        XISetMask(bits, XI_KeyRelease);
        XIEventMask mask{ key.sourceid, sizeof bits, bits };
        // The keyboard is taken before the key grab ends, so no repeat slips through.
        const int status = XIGrabDevice(m_display, key.sourceid, DefaultRootWindow(m_display), CurrentTime, None,
                                        XIGrabModeAsync, XIGrabModeAsync, False, &mask);
        XIUngrabDevice(m_display, m_master, CurrentTime);
        if (status != XIGrabSuccess)
        {
            std::fprintf(stderr, "t4lk: cannot take the keyboard (%d)\n", status);
            XFlush(m_display);
            return;
        }
        m_source = key.sourceid;
        // The other windows still see the keys as held. Lift them there.
        m_down.clear();
        char state[32];
        XQueryKeymap(m_display, state);
        for (int code = 8; code < 256; ++code)
        {
            if (state[code / 8] & (1 << (code % 8)))
            {
                m_down.push_back(code);
                XTestFakeKeyEvent(m_display, static_cast<unsigned>(code), False, CurrentTime);
            }
        }
        if (std::find(m_down.begin(), m_down.end(), key.detail) == m_down.end())
        {
            m_down.push_back(key.detail);
        }
        XSync(m_display, False);
        m_talking = true;
        if (down)
        {
            down();
        }
        return;
    }
    if (m_source == 0 || key.sourceid != m_source)
    {
        return;
    }
    if (type == XI_KeyPress)
    {
        // A key that is already down only repeats.
        if (std::find(m_down.begin(), m_down.end(), key.detail) != m_down.end())
        {
            return;
        }
        m_down.push_back(key.detail);
        // The modifier may stay down between two presses of the key.
        if (!m_talking && key.detail == m_shortcut.keycode && modifiersHeld())
        {
            m_talking = true;
            if (down)
            {
                down();
            }
        }
        return;
    }
    if (type != XI_KeyRelease)
    {
        return;
    }
    m_down.erase(std::remove(m_down.begin(), m_down.end(), key.detail), m_down.end());
    if (m_talking)
    {
        // Letting go of either key ends it.
        m_talking = false;
        if (up)
        {
            up();
        }
    }
    // Handing the keyboard back with a key still held would make that key stick.
    if (m_down.empty())
    {
        XIUngrabDevice(m_display, m_source, CurrentTime);
        XFlush(m_display);
        m_source = 0;
    }
}

Typer::Typer(Display* display) : m_display(display)
{
    prepare();
}

Typer::~Typer()
{
    for (const Spare& spare : m_spares)
    {
        if (spare.plain != NoSymbol)
        {
            KeySym row[2] = { NoSymbol, NoSymbol };
            XChangeKeyboardMapping(m_display, spare.keycode, 2, row, 1);
        }
    }
    XSync(m_display, False);
}

// Gives the characters that the keyboard layout lacks a key of their own. Doing it ahead of time matters: programs
// need a moment to notice a new key, and would otherwise show the wrong character.
void Typer::prepare()
{
    int low = 0;
    int high = 0;
    XDisplayKeycodes(m_display, &low, &high);
    int per = 0;
    KeySym* map = XGetKeyboardMapping(m_display, static_cast<KeyCode>(low), high - low + 1, &per);
    m_spares.clear();
    for (int code = high; code > low; --code)
    {
        const KeySym* row = map + static_cast<ptrdiff_t>(code - low) * per;
        if (std::all_of(row, row + per, [](KeySym s) { return s == NoSymbol; }))
        {
            m_spares.push_back({ code });
        }
    }
    XFree(map);
    const KeySym pairs[][2] = {
        { XK_adiaeresis, XK_Adiaeresis }, { XK_odiaeresis, XK_Odiaeresis },       { XK_udiaeresis, XK_Udiaeresis },
        { XK_ssharp, XK_EuroSign },       { XK_eacute, XK_agrave },               { 0x0100201E, 0x0100201C },
        { 0x01002019, 0x0100201D },       { 0x01002013, 0x01002014 },
    };
    for (const auto& pair : pairs)
    {
        Stroke stroke;
        if ((find(pair[0], stroke) && find(pair[1], stroke)) || m_spares.size() < 2)
        {
            continue;
        }
        const auto spare = std::find_if(m_spares.begin(), m_spares.end(), [](const Spare& s) { return s.plain == NoSymbol; });
        // One key stays free for everything else.
        if (spare == m_spares.end() || spare + 1 == m_spares.end())
        {
            break;
        }
        spare->plain = pair[0];
        spare->shifted = pair[1];
        KeySym row[2] = { pair[0], pair[1] };
        XChangeKeyboardMapping(m_display, spare->keycode, 2, row, 1);
    }
    XSync(m_display, False);
}

void Typer::layoutChanged()
{
    // A new layout wipes the extra keys. Our own changes arrive here too and need nothing.
    const auto wiped = [&](const Spare& s) {
        return s.plain != NoSymbol && XkbKeycodeToKeysym(m_display, static_cast<KeyCode>(s.keycode), 0, 0) != s.plain;
    };
    if (std::any_of(m_spares.begin(), m_spares.end(), wiped))
    {
        prepare();
    }
}

bool Typer::find(KeySym symbol, Stroke& stroke)
{
    XkbStateRec state{};
    XkbGetState(m_display, XkbUseCoreKbd, &state);
    // Shift is level 1, AltGr level 2, both level 3.
    const unsigned mods[] = { 0, ShiftMask, Mod5Mask, ShiftMask | Mod5Mask };
    const KeySym latin = (symbol & 0xFF000000u) == 0x01000000u && (symbol & 0xFFFFFFu) < 0x100 ? symbol & 0xFF : symbol;
    for (int level = 0; level < 4; ++level)
    {
        for (int code = 8; code < 256; ++code)
        {
            const KeySym have = XkbKeycodeToKeysym(m_display, static_cast<KeyCode>(code), state.group, level);
            if (have == symbol || have == latin)
            {
                stroke = { code, mods[level] };
                return true;
            }
        }
    }
    return false;
}

bool Typer::borrow(KeySym symbol, Stroke& stroke)
{
    if (m_spares.empty())
    {
        return false;
    }
    Spare& spare = m_spares.back();
    // Programs may still have the previous character of this key in their queue.
    usleep(60000);
    spare.plain = spare.shifted = symbol;
    KeySym row[2] = { symbol, symbol };
    XChangeKeyboardMapping(m_display, spare.keycode, 2, row, 1);
    XSync(m_display, False);
    usleep(60000);
    stroke = { spare.keycode, 0 };
    return true;
}

void Typer::press(const Stroke& stroke)
{
    const auto modifier = [&](KeySym symbol, bool down) {
        XTestFakeKeyEvent(m_display, XKeysymToKeycode(m_display, symbol), down, CurrentTime);
    };
    if (stroke.mods & ShiftMask)
    {
        modifier(XK_Shift_L, true);
    }
    if (stroke.mods & Mod5Mask)
    {
        modifier(XK_ISO_Level3_Shift, true);
    }
    XTestFakeKeyEvent(m_display, static_cast<unsigned>(stroke.keycode), True, CurrentTime);
    XTestFakeKeyEvent(m_display, static_cast<unsigned>(stroke.keycode), False, CurrentTime);
    if (stroke.mods & Mod5Mask)
    {
        modifier(XK_ISO_Level3_Shift, false);
    }
    if (stroke.mods & ShiftMask)
    {
        modifier(XK_Shift_L, false);
    }
    XFlush(m_display);
}

// h4ck reads key codes from a fixed US table, so its shells get the text over its socket.
bool Typer::typeIntoH4ck(const std::string& utf8)
{
    Window focus = None;
    int revert = 0;
    XGetInputFocus(m_display, &focus, &revert);
    for (int depth = 0; focus > PointerRoot && depth < 8; ++depth)
    {
        XClassHint hint{};
        char* title = nullptr;
        bool match = false;
        if (XGetClassHint(m_display, focus, &hint))
        {
            match = hint.res_class != nullptr && strcasestr(hint.res_class, "h4ck") != nullptr;
            XFree(hint.res_class);
            XFree(hint.res_name);
        }
        if (!match && XFetchName(m_display, focus, &title) && title != nullptr)
        {
            match = std::strcmp(title, "h4ck") == 0;
            XFree(title);
        }
        if (match)
        {
            break;
        }
        Window root = None;
        Window parent = None;
        Window* children = nullptr;
        unsigned count = 0;
        if (!XQueryTree(m_display, focus, &root, &parent, &children, &count))
        {
            return false;
        }
        XFree(children);
        if (parent == root || parent == None)
        {
            return false;
        }
        focus = parent;
    }
    if (focus <= PointerRoot)
    {
        return false;
    }
    const auto ask = [](const std::string& line) {
        std::string reply;
        const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        std::strcpy(address.sun_path, "/tmp/h4ck.sock");
        timeval wait{ 0, 300000 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
        if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0 && sameUser(fd) &&
            send(fd, line.data(), line.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(line.size()))
        {
            char buffer[512];
            const ssize_t n = recv(fd, buffer, sizeof buffer, 0);
            reply.assign(buffer, n > 0 ? static_cast<size_t>(n) : 0);
        }
        close(fd);
        return reply;
    };
    const std::string selected = ask("{\"op\":\"session.selected\"}\n");
    const size_t at = selected.find("\"id\":");
    if (at == std::string::npos)
    {
        return false;
    }
    std::string escaped;
    for (char c : utf8)
    {
        if (c == '"' || c == '\\')
        {
            escaped.push_back('\\');
        }
        escaped += c == '\r' ? std::string("\\r") : std::string(1, c);
    }
    const std::string id = std::to_string(std::atoi(selected.c_str() + at + 5));
    return ask("{\"op\":\"session.write\",\"id\":" + id + ",\"text\":\"" + escaped + "\"}\n").find("true") != std::string::npos;
}

void Typer::enter()
{
    // AI CLIs take an Enter that arrives together with text for a pasted line break and do not send.
    usleep(120000);
    Stroke stroke;
    if (!typeIntoH4ck("\r") && find(XK_Return, stroke))
    {
        press(stroke);
    }
}

void Typer::type(const std::string& utf8)
{
    if (utf8.empty() || typeIntoH4ck(utf8))
    {
        return;
    }
    for (uint32_t code : decode(utf8))
    {
        const KeySym symbol = symbolOf(code);
        Stroke stroke;
        if (find(symbol, stroke) || borrow(symbol, stroke))
        {
            press(stroke);
        }
    }
}

} // namespace t4lk
