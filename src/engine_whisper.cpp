#include "agreement.h"

#include <whisper.h>

#include <algorithm>

namespace
{

class Whisper final : public t4lk::AgreementEngine
{
public:
    explicit Whisper(whisper_context* ctx) : AgreementEngine(30), m_ctx(ctx)
    {
    }
    ~Whisper() override
    {
        whisper_free(m_ctx);
    }

protected:
    std::string transcribe(const float* samples, int count, const std::string& language) override
    {
        whisper_full_params params = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
        params.n_threads = 4;
        params.language = language.c_str();
        params.no_context = true;
        params.no_timestamps = true;
        params.single_segment = true;
        params.suppress_nst = true;
        params.print_progress = false;
        params.print_realtime = false;
        params.print_timestamps = false;
        params.print_special = false;
        params.temperature_inc = 0;
        // The full 30 s window is kept: with a shorter one Whisper starts to repeat itself.
        params.max_tokens = 24 + count / 16000 * 10;
        if (whisper_full(m_ctx, params, samples, count) != 0)
        {
            return {};
        }
        std::string text;
        for (int i = 0; i < whisper_full_n_segments(m_ctx); ++i)
        {
            if (whisper_full_get_segment_no_speech_prob(m_ctx, i) < 0.6f)
            {
                text += whisper_full_get_segment_text(m_ctx, i);
            }
        }
        return loops(text) ? std::string() : text;
    }

private:
    // True when the same five words come twice: Whisper got stuck, and the next pass is usually fine.
    static bool loops(const std::string& text)
    {
        std::istringstream in(text);
        std::vector<std::string> words;
        for (std::string word; in >> word;)
        {
            words.push_back(word);
        }
        for (size_t i = 0; i + 10 <= words.size(); ++i)
        {
            for (size_t k = i + 5; k + 5 <= words.size(); ++k)
            {
                if (std::equal(words.begin() + static_cast<std::ptrdiff_t>(i), words.begin() + static_cast<std::ptrdiff_t>(i) + 5,
                               words.begin() + static_cast<std::ptrdiff_t>(k)))
                {
                    return true;
                }
            }
        }
        return false;
    }

    whisper_context* m_ctx;
};

} // namespace

extern "C" __attribute__((visibility("default"))) t4lk::Engine* t4lk_engine_create(const char* model)
{
    whisper_log_set([](ggml_log_level, const char*, void*) {}, nullptr);
    whisper_context_params params = whisper_context_default_params();
    params.use_gpu = true;
    params.flash_attn = true;
    whisper_context* ctx = whisper_init_from_file_with_params(model, params);
    return ctx != nullptr ? new Whisper(ctx) : nullptr;
}
