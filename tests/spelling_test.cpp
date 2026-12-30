// Checks how dictated text is written, with every text cut into pieces at every place.
#include "../src/spelling.h"

#include <cstdio>

int main()
{
    const struct { const char* in; const char* out; bool transmit = false; } cases[] = {
        { "Hello World.", "hello world." },
        { "ÄRGER Über Öl, Straße É × 5", "ärger über öl, straße é × 5" },
        { "Slash clear.", "/clear" },
        { "Slash, clear", "/clear" },
        { "Slash. Help me, please.", "/help me, please." },
        { "Type slash help, then wait.", "type /help then wait." },
        { "slash home slash MAX slash config.ini.", "/home /max /config.ini" },
        { "Slash slash", "//" },
        { "SLASH", "/" },
        { "Slash T4LK_MCP", "/t4lk_mcp" },
        { "/ help.", "/help" },
        { "and/or. Yes.", "and/or. yes." },
        { "Backslash slashes slashed sl sla.", "backslash slashes slashed sl sla." },
        { "So she sells", "so she sells" },
        { "It's slow.", "it's slow." },
        { "", "" },
        { "Hello World. Transmit.", "hello world. ", true },
        { "Hello transmit", "hello ", true },
        { "Transmit!", "", true },
        { "Slash clear, transmit.", "/clear ", true },
        { "Slash clear. Transmit.", "/clear ", true },
        { "Transmit the file.", "transmit the file." },
        { "We transmit. And then", "we transmit. and then" },
        { "Transmit, transmit.", "transmit, ", true },
        { "Transmit / help", "transmit /help" },
        { "Slash transmit", "/transmit" },
        { "Transmitted transmitter tran", "transmitted transmitter tran" },
        { "Retransmit.", "retransmit." },
        { "Hello World. Submit.", "hello world. ", true },
        { "Submit!", "", true },
        { "Slash clear, submit.", "/clear ", true },
        { "Submit the form.", "submit the form." },
        { "Submit, transmit.", "submit, ", true },
        { "Transmit submit", "transmit ", true },
        { "Slash submit", "/submit" },
        { "Submitted submits sub su resubmit.", "submitted submits sub su resubmit." },
        { "Open submit", "open ", true },
        { "Hello World. Send.", "hello world. ", true },
        { "Send!", "", true },
        { "Slash clear, send.", "/clear ", true },
        { "Send the file.", "send the file." },
        { "Send, senden.", "send, ", true },
        { "Slash send", "/send" },
        { "Sends sender sending resend.", "sends sender sending resend." },
        { "Hallo Welt. Senden.", "hallo welt. ", true },
        { "Hallo Welt absenden", "hallo welt ", true },
        { "Mach weiter. Übermitteln!", "mach weiter. ", true },
        { "Mach weiter, übermitteln.", "mach weiter, ", true },
        { "Uebermitteln", "", true },
        { "Slash clear, senden.", "/clear ", true },
        { "Senden wir die Datei.", "senden wir die datei." },
        { "Absenden, senden.", "absenden, ", true },
        { "Slash senden", "/senden" },
        { "Sende Sendung versenden Absender über übermittelt gesendet.", "sende sendung versenden absender über übermittelt gesendet." },
        { "Das Absendende übe ü ab a", "das absendende übe ü ab a" },
        { "Open code.", "opencode." },
        { "OpenCode", "opencode" },
        { "Open-Code", "opencode" },
        { "Please open  code now", "please opencode now" },
        { "Open code, transmit.", "opencode, ", true },
        { "Open code transmit", "opencode ", true },
        { "Open codex and open codes", "open codex and open codes" },
        { "Open the code. Open.", "open the code. open." },
        { "Open co", "open co" },
        { "Open open code", "open opencode" },
        { "Open slash home", "open /home" },
        { "Open / help", "open /help" },
        { "Slash open slash help.", "/open /help" },
        { "Slash open. Code", "/open code" },
        { "Open transmit", "open ", true },
        { "Transmit open code", "transmit opencode" },
        { "Reopen code", "reopen code" },
        { "Open", "open" },
    };
    int bad = 0;
    for (const auto& test : cases)
    {
        const std::string in = test.in;
        for (size_t size = 1; size <= in.size() + 1; ++size)
        {
            t4lk::Spelling spelling;
            std::string out;
            for (int twice = 0; twice < 2; ++twice) // Nothing may stay behind from the dictation before.
            {
                out.clear();
                for (size_t at = 0; at < in.size(); at += size) out += spelling.feed(in.substr(at, size));
                out += spelling.finish();
            }
            const bool slash = !out.empty() && out.back() == '/';
            if (out != test.out || spelling.endsWithSlash() != slash || spelling.transmit() != test.transmit)
            {
                std::printf("FAIL size %zu: %s -> %s, wanted %s\n", size, test.in, out.c_str(), test.out);
                ++bad;
            }
        }
    }
    std::printf("%zu texts, %d failed\n", sizeof cases / sizeof *cases, bad);
    return bad != 0;
}
