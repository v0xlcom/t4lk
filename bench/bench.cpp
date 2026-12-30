// Feeds a 16 kHz mono recording as a microphone would and reports how long after the sound its text is ready.
#include "../src/engine.h"
#include "../src/lockdown.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <thread>
#include <vector>
#include <unistd.h>

int main(int argc, char** argv)
{
    if (argc < 5)
    {
        std::puts("t4lk-bench LIBRARY MODEL en|de WAV...");
        return 2;
    }
    std::string error;
    setenv("CUDA_CACHE_DISABLE", "1", 1);
    setenv("GGML_NO_BACKTRACE", "1", 1);
    if (!t4lk::lockDown("/nonexistent", error))
    {
        std::printf("lock failed: %s\n", error.c_str());
        return 1;
    }
    using Clock = std::chrono::steady_clock;
    const auto ms = [](Clock::time_point a) { return std::chrono::duration<double, std::milli>(Clock::now() - a).count(); };
    auto t0 = Clock::now();
    auto engine = t4lk::loadEngine(argv[1], argv[2], error);
    if (!engine)
    {
        std::printf("%s\n", error.c_str());
        return 1;
    }
    std::printf("load %.0f ms\n", ms(t0));
    for (int f = 4; f < argc; ++f)
    {
        std::ifstream in(argv[f], std::ios::binary);
        std::vector<char> raw((std::istreambuf_iterator<char>(in)), {});
        const auto* pcm = reinterpret_cast<const int16_t*>(raw.data() + 44);
        std::vector<float> audio((raw.size() - 44) / 2);
        for (size_t i = 0; i < audio.size(); ++i)
        {
            audio[i] = static_cast<float>(pcm[i]) / 32768.0f;
        }
        engine->begin(argv[3]);
        std::string text;
        std::vector<double> busy;
        double first = 0;
        size_t done = 0;
        const auto start = Clock::now();
        while (done < audio.size())
        {
            // Everything "recorded" by now, in 10 ms blocks.
            // With FAST only the text matters, not the time.
            const size_t have = std::min(audio.size(), std::getenv("FAST") != nullptr ? done + 160 : static_cast<size_t>(ms(start) * 16) / 160 * 160);
            if (have == done && have < audio.size())
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            const auto a = Clock::now();
            const std::string piece = engine->feed(audio.data() + done, static_cast<int>(have - done));
            done = have;
            if (ms(a) > 1)
            {
                busy.push_back(ms(a));
            }
            if (!piece.empty())
            {
                if (first == 0)
                {
                    first = ms(start);
                }
                if (std::getenv("SHOW") != nullptr)
                {
                    std::printf("%6.0f ms |%s\n", ms(start), piece.c_str());
                }
                text += piece;
            }
        }
        const auto end = Clock::now();
        text += engine->finish();
        std::sort(busy.begin(), busy.end());
        std::printf("%s: %.1f s, first text %.0f ms, step median %.0f ms, worst %.0f ms, after release %.0f ms\n  %s\n", argv[f],
                    audio.size() / 16000.0, first, busy.empty() ? 0 : busy[busy.size() / 2], busy.empty() ? 0 : busy.back(),
                    ms(end), text.c_str());
    }
    std::fflush(stdout);
    engine.reset();
    _exit(0); // ggml frees GPU memory in an exit handler that runs after CUDA has ended.
}
