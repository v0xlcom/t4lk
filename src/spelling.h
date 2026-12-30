#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <string>

namespace t4lk
{

// How dictated text is written: all letters small, and the spoken word "slash" as the character. What follows a slash
// is joined to it and loses the sentence mark that the models like to add, so "Slash clear." becomes "/clear".
// Text comes in pieces that can end anywhere, so the start of a possible "slash" waits for the next piece.
// "open code" becomes "opencode", the command of that AI CLI.
// A send word ("transmit", "submit", "send", "senden", "absenden", "übermitteln") as the last word is not written: it stands for
// the Enter key. It waits until it is known to be the last.
class Spelling
{
public:
    std::string feed(const std::string& piece)
    {
        std::string out;
        out.reserve(piece.size() + kSlash.size() + 8);
        for (size_t i = 0; i < piece.size(); ++i)
        {
            auto c = static_cast<unsigned char>(piece[i]);
            // Two-byte capitals from À to Þ, without the multiplication sign between them.
            const bool accent = m_last == 0xC3 && c >= 0x80 && c <= 0x9E && c != 0x97;
            m_last = c;
            c = accent ? c + 0x20 : c < 0x80 ? static_cast<unsigned char>(std::tolower(c)) : c;
            put(static_cast<char>(c), out);
        }
        return out;
    }

    // Returns what was still waiting.
    std::string finish()
    {
        std::string out;
        endWord(out);
        m_transmit = !m_held.empty();
        m_held.clear();
        m_endsWithSlash = m_place == Place::AfterSlash;
        m_place = Place::Text;
        m_marks.clear();
        m_last = ' ';
        m_before = ' ';
        return out;
    }

    // After a slash no gap is typed, so the name can follow in the next dictation.
    bool endsWithSlash() const
    {
        return m_endsWithSlash;
    }

    // Whether the text before finish() ended with a send word.
    bool transmit() const
    {
        return m_transmit;
    }

private:
    enum class Place
    {
        Text,
        AfterSlash,
        Name // The word joined to a slash.
    };
    inline static const std::string kSlash = "slash";
    inline static const std::array<std::string, 7> kSend = { "transmit", "submit", "send", "senden", "absenden", "\xC3\xBC" "bermitteln", "uebermitteln" };
    inline static const std::string kOpen = "open ";
    inline static const std::string kOpenCode = "open code";
    inline static const std::string kOpenCodeHyphen = "open-code";

    bool mayBecomeCommand() const
    {
        // Joined to a slash, a send word is a name.
        return kSlash.compare(0, m_waiting.size(), m_waiting) == 0 ||
               kOpenCode.compare(0, m_waiting.size(), m_waiting) == 0 ||
               kOpenCodeHyphen.compare(0, m_waiting.size(), m_waiting) == 0 ||
               (m_place == Place::Text && std::any_of(kSend.begin(), kSend.end(), [this](const std::string& word) {
                    return word.compare(0, m_waiting.size(), m_waiting) == 0;
                }));
    }

    void put(char c, std::string& out)
    {
        const auto u = static_cast<unsigned char>(c);
        if (u >= 0x80 || std::isalnum(u) || std::strchr("_-'", c) != nullptr)
        {
            // More words follow, so the send word was an ordinary one.
            out += m_held;
            m_held.clear();
            // A mark inside a name stays, as in config.ini.
            out += m_marks;
            m_marks.clear();
            m_place = m_place == Place::AfterSlash ? Place::Name : m_place;
            if (m_inWord)
            {
                out += c;
            }
            else
            {
                m_waiting += c;
                if (!mayBecomeCommand() && m_waiting.compare(0, kOpen.size(), kOpen) == 0)
                {
                    // Another word than "code" follows, which can be a command itself.
                    out += kOpen;
                    m_waiting.erase(0, kOpen.size());
                    m_place = Place::Text;
                }
                if (!mayBecomeCommand())
                {
                    out += m_waiting;
                    m_waiting.clear();
                    m_inWord = true;
                }
            }
            m_before = c;
            return;
        }
        if (std::isspace(u) != 0 && (m_waiting + ' ' == kOpen || m_waiting == kOpen))
        {
            m_waiting = kOpen;
            m_before = ' ';
            return;
        }
        endWord(out);
        if (!m_held.empty() && c != '/')
        {
            m_held += c;
            m_before = c;
            return;
        }
        out += m_held;
        m_held.clear();
        const bool space = std::isspace(u) != 0;
        const bool mark = std::strchr(".,!?;:", c) != nullptr;
        if (m_place == Place::AfterSlash && (space || mark))
        {
            return;
        }
        if (m_place == Place::Name && mark)
        {
            m_marks += c;
            return;
        }
        m_marks.clear();
        // Some models write the character themselves.
        m_place = c == '/' && (m_place != Place::Text || m_before == ' ') ? Place::AfterSlash : Place::Text;
        out += c;
        m_before = c;
    }

    void endWord(std::string& out)
    {
        if (m_waiting == kSlash)
        {
            out += '/';
            m_place = Place::AfterSlash;
        }
        else if (std::find(kSend.begin(), kSend.end(), m_waiting) != kSend.end())
        {
            m_held = m_waiting;
        }
        else if (m_waiting == kOpenCode || m_waiting == kOpenCodeHyphen)
        {
            out += "opencode";
        }
        else
        {
            m_place = m_waiting.compare(0, kOpen.size(), kOpen) == 0 ? Place::Text : m_place;
            out += m_waiting;
        }
        m_waiting.clear();
        m_inWord = false;
    }

    Place m_place = Place::Text;
    std::string m_waiting;
    std::string m_marks;
    std::string m_held; // A send word and the marks after it.
    bool m_transmit = false;
    bool m_inWord = false;
    bool m_endsWithSlash = false;
    unsigned char m_last = ' ';
    char m_before = ' ';
};

} // namespace t4lk
