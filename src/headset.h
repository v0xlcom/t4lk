#pragma once

#include <functional>

namespace t4lk
{

// Mic on/off button and mute light of the EPOS IMPACT 60 (USB 1395:0291), over its HID reports.
// The headset reports the button only during a call, so t4lk keeps one open while it uses the headset. It reports a
// press and not a state. t4lk therefore sets the mute itself, and the red light always shows what t4lk does.
class Headset
{
public:
    // Starts the helper process that opens the headset. Call before lockDown: the lock ties every permission to a
    // device that exists at that moment, and a headset that is plugged in again is a new one.
    static void startOpener();
    // Ends the call.
    ~Headset();
    // Looks for the headset. Call now and then: it may be plugged in later. Returns its descriptor or -1.
    int open();
    // Reads what has arrived. False when the headset is gone.
    bool read();
    void set(bool call, bool muted);

    std::function<void()> micButton;
    std::function<void()> callEnded; // Someone pressed the call button.

private:
    int m_fd = -1;
    bool m_down = false;
    bool m_call = false;
    bool m_hook = false;
};

} // namespace t4lk
