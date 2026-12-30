#include "agreement.h"

#include <parakeet_capi.h>

#include <cstdlib>
#include <vector>

namespace
{

std::string take(char* text)
{
    std::string out = text != nullptr ? text : "";
    if (text != nullptr)
    {
        explicit_bzero(text, out.size());
    }
    parakeet_capi_free_string(text);
    return out;
}

// Nemotron: carries its state from chunk to chunk, so every sample is computed once.
class Streaming final : public t4lk::Engine
{
public:
    explicit Streaming(parakeet_ctx* ctx) : m_ctx(ctx)
    {
    }
    ~Streaming() override
    {
        parakeet_capi_stream_free(m_stream);
        parakeet_capi_free(m_ctx);
    }
    bool begin(const std::string& language) override
    {
        parakeet_capi_stream_free(m_stream);
        m_stream = parakeet_capi_stream_begin_lang(m_ctx, language == "de" ? "de-DE" : "en-US");
        m_first = true;
        return m_stream != nullptr;
    }
    std::string feed(const float* samples, int count) override
    {
        return m_stream != nullptr ? trim(take(parakeet_capi_stream_feed(m_stream, samples, count, nullptr))) : "";
    }
    std::string finish() override
    {
        if (m_stream == nullptr)
        {
            return {};
        }
        std::string text = trim(take(parakeet_capi_stream_finalize(m_stream)));
        parakeet_capi_stream_free(m_stream);
        m_stream = nullptr;
        return text;
    }

private:
    std::string trim(std::string text)
    {
        // The model marks the end of a sentence with a language tag such as <de-DE>.
        for (size_t at = 0; (at = text.find('<', at)) != std::string::npos;)
        {
            const size_t end = text.find('>', at);
            if (end == std::string::npos || end - at > 8)
            {
                break;
            }
            text.erase(at, end + 1 - at);
            while (at > 0 && text[at - 1] == ' ')
            {
                text.erase(--at, 1);
            }
        }
        if (m_first)
        {
            text.erase(0, text.find_first_not_of(' '));
            m_first = text.empty();
        }
        return text;
    }

    parakeet_ctx* m_ctx;
    parakeet_stream* m_stream = nullptr;
    bool m_first = true;
};

class Offline final : public t4lk::AgreementEngine
{
public:
    explicit Offline(parakeet_ctx* ctx) : AgreementEngine(8), m_ctx(ctx)
    {
    }
    ~Offline() override
    {
        parakeet_capi_free(m_ctx);
    }

protected:
    std::string transcribe(const float* samples, int count, const std::string&) override
    {
        return take(parakeet_capi_transcribe_pcm(m_ctx, samples, count, 16000, 0));
    }

private:
    parakeet_ctx* m_ctx;
};

} // namespace

extern "C" __attribute__((visibility("default"))) t4lk::Engine* t4lk_engine_create(const char* model)
{
    // Steps of 80 ms, the shortest the model offers.
    setenv("T4LK_LOOKAHEAD", "0", 0);
    parakeet_ctx* ctx = parakeet_capi_load(model);
    if (ctx == nullptr)
    {
        return nullptr;
    }
    t4lk::Engine* engine = nullptr;
    if (parakeet_stream* probe = parakeet_capi_stream_begin(ctx))
    {
        parakeet_capi_stream_free(probe);
        engine = new Streaming(ctx);
    }
    else
    {
        engine = new Offline(ctx);
    }
    // The first run compiles nothing but allocates the GPU buffers.
    std::vector<float> warm(16000 * 2);
    for (size_t i = 0; i < warm.size(); ++i)
    {
        warm[i] = 0.02f * static_cast<float>((i * 7919) % 199) / 199.0f - 0.01f;
    }
    engine->begin("en");
    engine->feed(warm.data(), static_cast<int>(warm.size()));
    engine->finish();
    return engine;
}
