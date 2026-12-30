#pragma once

#include "engine.h"

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace t4lk
{

// Runs the speech model on its own thread. Audio that arrives while a model still loads waits in memory.
class Worker
{
public:
    enum class State
    {
        Unloaded,
        Loading,
        Ready,
        Failed
    };

    ~Worker();
    void start();
    void load(const std::string& library, const std::string& model);
    void unload();
    void begin(const std::string& language);
    void audio(const float* samples, int count);
    void end();

    // Called on the worker thread.
    std::function<void(std::string)> text;
    std::function<void()> enter; // The dictation ended with a send word, such as "transmit".
    std::function<void()> ended;
    std::function<void(State, std::string)> state;

private:
    enum class Op
    {
        Load,
        Unload,
        Begin,
        Audio,
        End,
        Quit
    };
    struct Job
    {
        Op op;
        std::string a;
        std::string b;
        std::vector<float> samples;
    };
    void push(Job job);
    void run();

    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::deque<Job> m_jobs;
    std::thread m_thread;
};

} // namespace t4lk
