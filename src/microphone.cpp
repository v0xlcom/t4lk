#include "microphone.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace t4lk
{

void Microphone::onContext(pa_context* context, void* self)
{
    auto* me = static_cast<Microphone*>(self);
    const auto refresh = [](pa_context* c, void* s) {
        auto* mic = static_cast<Microphone*>(s);
        mic->m_sources.clear();
        mic->m_muted.clear();
        mic->m_others = 0;
        pa_operation* op = pa_context_get_source_info_list(
            c,
            [](pa_context*, const pa_source_info* info, int, void* user) {
                if (info != nullptr && info->monitor_of_sink == PA_INVALID_INDEX)
                {
                    static_cast<Microphone*>(user)->m_sources.emplace_back(info->name, info->description);
                    if (info->mute)
                    {
                        static_cast<Microphone*>(user)->m_muted.insert(info->name);
                    }
                }
            },
            s);
        if (op != nullptr)
        {
            pa_operation_unref(op);
        }
        op = pa_context_get_sink_input_info_list(
            c,
            [](pa_context*, const pa_sink_input_info* info, int end, void* user) {
                auto* m = static_cast<Microphone*>(user);
                if (info != nullptr)
                {
                    const char* program = pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_NAME);
                    m->m_voiceCount += program != nullptr && std::strcmp(program, "h4ck voice") == 0 ? 1 : 0;
                }
                else if (end != 0)
                {
                    if (m->m_voice > 0 && m->m_voiceCount == 0)
                    {
                        m->m_deafUntil = pa_rtclock_now() + 250000; // The sound is still in the headset and the room.
                    }
                    m->m_voice = m->m_voiceCount;
                    m->m_voiceCount = 0;
                }
            },
            s);
        if (op != nullptr)
        {
            pa_operation_unref(op);
        }
        op = pa_context_get_source_output_info_list(
            c,
            [](pa_context* own, const pa_source_output_info* info, int, void* user) {
                // Level meters, such as the one in the sound settings, read only a few values per second.
                if (info != nullptr && info->client != pa_context_get_index(own) && info->sample_spec.rate >= 8000)
                {
                    ++static_cast<Microphone*>(user)->m_others;
                }
            },
            s);
        if (op != nullptr)
        {
            pa_operation_unref(op);
        }
    };
    if (pa_context_get_state(context) == PA_CONTEXT_READY)
    {
        static void (*again)(pa_context*, void*) = refresh;
        pa_context_set_subscribe_callback(
            context, [](pa_context* c, pa_subscription_event_type_t, uint32_t, void* s) { again(c, s); }, me);
        if (pa_operation* op = pa_context_subscribe(context, static_cast<pa_subscription_mask_t>(PA_SUBSCRIPTION_MASK_SOURCE | PA_SUBSCRIPTION_MASK_SOURCE_OUTPUT | PA_SUBSCRIPTION_MASK_SINK_INPUT), nullptr, nullptr))
        {
            pa_operation_unref(op);
        }
        refresh(context, me);
    }
    pa_threaded_mainloop_signal(me->m_loop, 0);
}

void Microphone::onRead(pa_stream* stream, size_t, void* self)
{
    auto* me = static_cast<Microphone*>(self);
    while (pa_stream_readable_size(stream) > 0)
    {
        const void* data = nullptr;
        size_t bytes = 0;
        if (pa_stream_peek(stream, &data, &bytes) != 0 || bytes == 0)
        {
            return;
        }
        const pa_usec_t now = pa_rtclock_now();
        if (data != nullptr && stream == me->m_stream && me->audio && me->m_voice == 0 && now >= me->m_deafUntil)
        {
            const auto* samples = static_cast<const float*>(data);
            const int count = static_cast<int>(bytes / sizeof(float));
            float sum = 0.f;
            for (int i = 0; i < count; ++i)
            {
                sum += samples[i] * samples[i];
            }
            const float loud = std::sqrt(sum / static_cast<float>(std::max(count, 1)));
            // The quietest moments are the room. It rises slowly, so that a fan does not count as speech for ever.
            me->m_floor = std::min(std::max(loud, 0.0005f), me->m_floor * 1.003f);
            if (loud > std::max(0.004f, me->m_floor * 4.f))
            {
                me->m_spoke = now;
            }
            me->audio(samples, count);
        }
        pa_stream_drop(stream);
    }
}

void Microphone::connect()
{
    if (m_context != nullptr)
    {
        pa_context_set_state_callback(m_context, nullptr, nullptr);
        pa_context_disconnect(m_context);
        pa_context_unref(m_context);
    }
    m_context = pa_context_new(pa_threaded_mainloop_get_api(m_loop), "t4lk");
    pa_context_set_state_callback(m_context, onContext, this);
    pa_context_connect(m_context, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr);
}

bool Microphone::open()
{
    m_loop = pa_threaded_mainloop_new();
    if (m_loop == nullptr || pa_threaded_mainloop_start(m_loop) != 0)
    {
        return false;
    }
    pa_threaded_mainloop_lock(m_loop);
    connect();
    pa_context_state_t state = pa_context_get_state(m_context);
    while (state != PA_CONTEXT_READY && PA_CONTEXT_IS_GOOD(state))
    {
        pa_threaded_mainloop_wait(m_loop);
        state = pa_context_get_state(m_context);
    }
    pa_threaded_mainloop_unlock(m_loop);
    return state == PA_CONTEXT_READY;
}

void Microphone::reconnect()
{
    pa_threaded_mainloop_lock(m_loop);
    if (m_stream == nullptr && !PA_CONTEXT_IS_GOOD(pa_context_get_state(m_context)))
    {
        // What was known about other programs and the mute is out of date.
        m_others = 0;
        m_voice = 0;
        m_voiceCount = 0;
        m_muted.clear();
        m_sources.clear();
        connect();
    }
    pa_threaded_mainloop_unlock(m_loop);
}

std::string Microphone::pick(const std::string& source) const
{
    std::string name;
    for (const auto& [id, label] : m_sources)
    {
        if (id == source)
        {
            return id;
        }
        if (name.empty() && id.find("alsa_input.usb-") == 0 && id.find("EPOS") != std::string::npos)
        {
            name = id;
        }
    }
    return name;
}

bool Microphone::muted(const std::string& source)
{
    pa_threaded_mainloop_lock(m_loop);
    const std::string name = pick(source);
    // Without a name the default microphone is used. It counts as muted when all are.
    const bool yes = name.empty() ? !m_sources.empty() && m_muted.size() == m_sources.size() : m_muted.count(name) != 0;
    pa_threaded_mainloop_unlock(m_loop);
    return yes;
}

void Microphone::unmute(const std::string& source)
{
    pa_threaded_mainloop_lock(m_loop);
    const std::string name = pick(source);
    if (m_muted.count(name) != 0)
    {
        if (pa_operation* op = pa_context_set_source_mute_by_name(m_context, name.c_str(), 0, nullptr, nullptr))
        {
            pa_operation_unref(op);
        }
        m_muted.erase(name);
    }
    pa_threaded_mainloop_unlock(m_loop);
}

bool Microphone::shared()
{
    pa_threaded_mainloop_lock(m_loop);
    const bool yes = m_others > 0;
    pa_threaded_mainloop_unlock(m_loop);
    return yes;
}

int Microphone::quiet()
{
    pa_threaded_mainloop_lock(m_loop);
    const int ms = m_stream == nullptr ? 0 : static_cast<int>((pa_rtclock_now() - m_spoke) / 1000);
    pa_threaded_mainloop_unlock(m_loop);
    return ms;
}

void Microphone::start(const std::string& source)
{
    pa_threaded_mainloop_lock(m_loop);
    if (!PA_CONTEXT_IS_GOOD(pa_context_get_state(m_context)))
    {
        // The sound server was restarted.
        connect();
        while (pa_context_get_state(m_context) != PA_CONTEXT_READY && PA_CONTEXT_IS_GOOD(pa_context_get_state(m_context)))
        {
            pa_threaded_mainloop_wait(m_loop);
        }
    }
    m_spoke = pa_rtclock_now(); // Who opens the microphone is about to speak.
    m_floor = 0.01f;
    const std::string name = pick(source);
    const pa_sample_spec spec{ PA_SAMPLE_FLOAT32LE, 16000, 1 };
    pa_buffer_attr buffer{};
    buffer.maxlength = static_cast<uint32_t>(-1);
    buffer.fragsize = 160 * sizeof(float); // 10 ms
    m_stream = pa_stream_new(m_context, "push-to-talk", &spec, nullptr);
    if (m_stream != nullptr)
    {
        pa_stream_set_read_callback(m_stream, onRead, this);
        pa_stream_set_state_callback(
            m_stream,
            [](pa_stream* s, void* self) {
                if (pa_stream_get_state(s) == PA_STREAM_FAILED && static_cast<Microphone*>(self)->failed)
                {
                    static_cast<Microphone*>(self)->failed();
                }
            },
            this);
        pa_stream_connect_record(m_stream, name.empty() ? nullptr : name.c_str(), &buffer, PA_STREAM_ADJUST_LATENCY);
    }
    else if (failed)
    {
        failed();
    }
    pa_threaded_mainloop_unlock(m_loop);
}

void Microphone::stop()
{
    pa_threaded_mainloop_lock(m_loop);
    if (m_stream != nullptr)
    {
        // A stream that is still being opened cannot be closed: the sound server would keep recording into nothing, and
        // h4ck's voice stays silent as long as anything records.
        pa_stream_set_read_callback(m_stream, nullptr, nullptr);
        pa_stream_set_state_callback(
            m_stream, [](pa_stream*, void* loop) { pa_threaded_mainloop_signal(static_cast<pa_threaded_mainloop*>(loop), 0); }, m_loop);
        while (pa_stream_get_state(m_stream) == PA_STREAM_CREATING)
        {
            pa_threaded_mainloop_wait(m_loop);
        }
        pa_stream_set_state_callback(m_stream, nullptr, nullptr);
        pa_stream_disconnect(m_stream);
        pa_stream_unref(m_stream);
        m_stream = nullptr;
    }
    pa_threaded_mainloop_unlock(m_loop);
}

std::vector<std::pair<std::string, std::string>> Microphone::list()
{
    pa_threaded_mainloop_lock(m_loop);
    auto copy = m_sources;
    pa_threaded_mainloop_unlock(m_loop);
    return copy;
}

Microphone::~Microphone()
{
    if (m_loop == nullptr)
    {
        return;
    }
    stop();
    pa_threaded_mainloop_lock(m_loop);
    pa_context_set_state_callback(m_context, nullptr, nullptr);
    pa_context_disconnect(m_context);
    pa_context_unref(m_context);
    pa_threaded_mainloop_unlock(m_loop);
    pa_threaded_mainloop_stop(m_loop);
    pa_threaded_mainloop_free(m_loop);
}

} // namespace t4lk
