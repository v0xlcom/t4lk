#pragma once

#include "engine.h"

#include <string.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>
#include <vector>

namespace t4lk
{

// Live text from a model that needs whole clips: the growing audio is transcribed again and again, and a word is
// final when two passes in a row agree on it.
class AgreementEngine : public Engine
{
public:
    bool begin(const std::string& language) override
    {
        m_language = language;
        wipe();
        m_first = true;
        return true;
    }

    std::string feed(const float* samples, int count) override
    {
        m_audio.insert(m_audio.end(), samples, samples + count);
        m_fresh += count;
        if (m_fresh < kStep)
        {
            return {};
        }
        m_fresh = 0;
        if (!speech(m_enough))
        {
            return {};
        }
        std::string out;
        if (m_audio.size() > kLongest)
        {
            // Close the part up to the quietest moment and go on with the rest.
            const size_t cut = quietest(m_audio.size() / 2, m_audio.size() - 8000);
            out = emit(words(transcribe(m_audio.data(), static_cast<int>(cut), m_language)), std::string::npos);
            m_audio.erase(m_audio.begin(), m_audio.begin() + static_cast<std::ptrdiff_t>(cut));
            m_before.clear();
            m_typed.clear();
            return out;
        }
        const auto now = words(transcribe(m_audio.data(), static_cast<int>(m_audio.size()), m_language));
        size_t same = 0;
        while (same < now.size() && same < m_before.size() && plain(now[same]) == plain(m_before[same]))
        {
            ++same;
        }
        // The last word may still be cut off by the end of the audio.
        out = emit(now, std::min(same, now.empty() ? 0 : now.size() - 1));
        m_before = now;
        return out;
    }

    std::string finish() override
    {
        std::string out;
        if (speech(5))
        {
            out = emit(words(transcribe(m_audio.data(), static_cast<int>(m_audio.size()), m_language)), std::string::npos);
        }
        wipe();
        return out;
    }

protected:
    // enough is how many 30 ms blocks of speech the model needs before its first guess can be trusted.
    explicit AgreementEngine(int enough) : m_enough(enough)
    {
    }
    virtual std::string transcribe(const float* samples, int count, const std::string& language) = 0;

private:
    static constexpr int kStep = 16000 * 3 / 10;
    static constexpr size_t kLongest = 16000 * 20;

    static std::vector<std::string> words(const std::string& text)
    {
        std::istringstream in(text);
        std::vector<std::string> list;
        for (std::string word; in >> word;)
        {
            list.push_back(word);
        }
        return list;
    }

    // Letters and digits only, so a changed comma does not count as a changed word.
    static std::string plain(const std::string& word)
    {
        std::string out;
        for (const char c : word)
        {
            const auto u = static_cast<unsigned char>(c);
            if (u >= 0x80 || std::isalnum(u))
            {
                out += static_cast<char>(std::tolower(u));
            }
        }
        return out;
    }

    // Where the text goes on after what was typed. A later pass can hear one word more or less than an earlier one.
    size_t next(const std::vector<std::string>& list) const
    {
        for (size_t length = std::min<size_t>(3, m_typed.size()); length > 0; --length)
        {
            for (size_t shift = 0; shift <= 3; ++shift)
            {
                for (const size_t at : { m_typed.size() + shift, m_typed.size() - std::min(shift, m_typed.size()) })
                {
                    if (at >= length && at <= list.size() &&
                        std::equal(m_typed.end() - static_cast<std::ptrdiff_t>(length), m_typed.end(),
                                   list.begin() + static_cast<std::ptrdiff_t>(at - length),
                                   [](const std::string& a, const std::string& b) { return a == plain(b); }))
                    {
                        return at;
                    }
                }
            }
        }
        return m_typed.size();
    }

    std::string emit(const std::vector<std::string>& list, size_t end)
    {
        std::string out;
        for (size_t i = next(list); i < std::min(end, list.size()); ++i)
        {
            out += (m_first ? "" : " ") + list[i];
            m_typed.push_back(plain(list[i]));
            m_first = false;
        }
        return out;
    }

    float level(size_t at) const
    {
        float sum = 0;
        for (size_t i = at; i < at + 480; ++i)
        {
            sum += m_audio[i] * m_audio[i];
        }
        return std::sqrt(sum / 480);
    }

    // Both models invent words for silence, so audio without speech is not sent to them. Speech is what stands out
    // from the background, however quiet the microphone is.
    bool speech(int blocks) const
    {
        std::vector<float> levels;
        for (size_t i = 0; i + 480 <= m_audio.size(); i += 480)
        {
            levels.push_back(level(i));
        }
        if (levels.size() < 5)
        {
            return false;
        }
        std::vector<float> sorted = levels;
        std::sort(sorted.begin(), sorted.end());
        const float limit = std::min(0.02f, std::max(0.0003f, 3 * sorted[sorted.size() / 10]));
        return std::count_if(levels.begin(), levels.end(), [&](float l) { return l > limit; }) >= blocks;
    }

    size_t quietest(size_t from, size_t to) const
    {
        size_t best = from;
        float low = 1e9f;
        for (size_t i = from; i + 480 <= to; i += 480)
        {
            const float now = level(i);
            if (now < low)
            {
                low = now;
                best = i + 240;
            }
        }
        return best;
    }

    void wipe()
    {
        explicit_bzero(m_audio.data(), m_audio.size() * sizeof(float));
        m_audio.clear();
        m_before.clear();
        m_typed.clear();
        m_fresh = 0;
    }

    const int m_enough;
    std::string m_language;
    std::vector<float> m_audio;
    std::vector<std::string> m_before;
    std::vector<std::string> m_typed;
    int m_fresh = 0;
    bool m_first = true;
};

} // namespace t4lk
