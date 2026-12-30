#pragma once

#include "x11_input.h"

#include <string>

namespace t4lk
{

struct ModelInfo
{
    const char* id;
    const char* name;
    const char* library;
    const char* file;
};

inline constexpr ModelInfo kModels[] = {
    { "nemotron", "Nemotron 3.5 Streaming (fastest)", "libt4lk-parakeet.so", "nemotron-3.5-asr-streaming-0.6b-f16.gguf" },
    { "parakeet", "Parakeet v3 (detects the language)", "libt4lk-parakeet.so", "tdt-0.6b-v3-f16.gguf" },
    { "whisper", "Whisper large-v3-turbo", "libt4lk-whisper.so", "ggml-large-v3-turbo.bin" },
};

struct Config
{
    std::string model = "nemotron";
    std::string language = "en";
    std::string microphone;
    Shortcut shortcut;
    bool headset = true;
    std::string mouse = "off"; // off, middle or side

    static std::string folder();
    void load();
    bool save() const;
    const ModelInfo& info() const;
};

} // namespace t4lk
