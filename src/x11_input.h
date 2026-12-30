#pragma once

#include <X11/Xlib.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace t4lk
{

struct Shortcut
{
    int keycode = 49; // The key under Esc.
    unsigned mods = ControlMask; // Shift is always allowed in addition.

    std::string label(Display* display) const;
    // Reads "ctrl+grave" or "Ctrl+`". False when it names no key, or a key that types a character on its own.
    static bool parse(Display* display, const std::string& text, Shortcut& out);
};

// Push-to-talk key. While it is held, the keyboard it was pressed on belongs to t4lk alone, so the held keys and
// their repeats reach no window and text typed by Typer is not turned into Ctrl shortcuts.
class Hotkey
{
public:
    bool open(Display* display);
    // False when another program holds the shortcut. The previous one is then kept.
    bool set(const Shortcut& shortcut);
    void clear();
    // Feeds one X event. Calls down and up.
    void handle(XEvent& event);
    // Hands the keyboard back whatever happens.
    void release();

    std::function<void()> down;
    std::function<void()> up;

    enum class Mouse
    {
        Off,
        Middle, // The wheel button.
        Side // The back button.
    };
    // The button is hidden from other programs. passClick gives them a click that was too short to talk.
    void setMouse(Mouse mode);
    void passClick();
    std::function<void(bool)> mouse;

private:
    bool grab(const Shortcut& shortcut);
    void ungrab(const Shortcut& shortcut);
    bool modifiersHeld() const;

    Display* m_display = nullptr;
    int m_opcode = 0;
    int m_master = 3;
    Shortcut m_shortcut;
    bool m_set = false;
    int m_source = 0; // Keyboard that is held, 0 when none.
    bool m_talking = false;
    std::vector<int> m_down;
    void grabButton(bool on);
    int m_pointer = 2;
    Mouse m_mouse = Mouse::Off;
    bool m_held = false;
};

// Types text into the focused window with key events, one character at a time.
class Typer
{
public:
    explicit Typer(Display* display);
    ~Typer();
    void type(const std::string& utf8);
    // Presses the Enter key.
    void enter();
    // Call on MappingNotify.
    void layoutChanged();

private:
    struct Stroke
    {
        int keycode = 0;
        unsigned mods = 0;
    };
    struct Spare
    {
        int keycode = 0;
        KeySym plain = NoSymbol;
        KeySym shifted = NoSymbol;
    };
    void prepare();
    bool find(KeySym symbol, Stroke& stroke);
    bool borrow(KeySym symbol, Stroke& stroke);
    void press(const Stroke& stroke);
    bool typeIntoH4ck(const std::string& utf8);

    Display* m_display;
    std::vector<Spare> m_spares;
};

} // namespace t4lk
