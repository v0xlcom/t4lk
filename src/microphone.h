#pragma once

#include <pulse/pulseaudio.h>

#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace t4lk
{

// Records 16 kHz mono from PipeWire. The device is open only between start and stop.
class Microphone
{
public:
    ~Microphone();
    bool open();
    // Connects again after the sound server was restarted. Call now and then.
    void reconnect();
    // source is empty for automatic: a headset when one is plugged in, else the default microphone.
    void start(const std::string& source);
    void stop();
    std::vector<std::pair<std::string, std::string>> list();
    // True when the system has muted the microphone that start would open.
    bool muted(const std::string& source);
    // Switches the system's mute of that microphone off.
    void unmute(const std::string& source);
    // True while another program records, for example in a call.
    bool shared();
    // Milliseconds since the last speech, 0 when not recording. h4ck's voice waits for a pause with it.
    int quiet();

    // Called on the audio thread.
    std::function<void(const float*, int)> audio;
    std::function<void()> failed;

private:
    void connect();
    std::string pick(const std::string& source) const;
    static void onContext(pa_context* context, void* self);
    static void onRead(pa_stream* stream, size_t bytes, void* self);

    pa_threaded_mainloop* m_loop = nullptr;
    pa_context* m_context = nullptr;
    pa_stream* m_stream = nullptr;
    std::vector<std::pair<std::string, std::string>> m_sources;
    std::set<std::string> m_muted;
    int m_others = 0;
    // While h4ck's voice speaks, nothing is passed on: otherwise its words would be written down.
    int m_voice = 0;
    int m_voiceCount = 0;
    pa_usec_t m_deafUntil = 0;
    pa_usec_t m_spoke = 0;
    float m_floor = 0.f; // Loudness of the room.
};

} // namespace t4lk
