#pragma once

#include <memory>
#include <string>

namespace t4lk
{

// One speech model. Every call runs on the same thread.
class Engine
{
public:
    virtual ~Engine() = default;
    // Starts an utterance. language is "en" or "de".
    virtual bool begin(const std::string& language) = 0;
    // Takes 16 kHz mono audio and returns text that is final and can be typed.
    virtual std::string feed(const float* samples, int count) = 0;
    virtual std::string finish() = 0;
};

// Loads libt4lk-parakeet.so or libt4lk-whisper.so. Each one carries its own copy of ggml, so they do not mix.
std::unique_ptr<Engine, void (*)(Engine*)> loadEngine(const std::string& library, const std::string& model,
                                                       std::string& error);

} // namespace t4lk

// What each engine library exports.
extern "C" t4lk::Engine* t4lk_engine_create(const char* model);
