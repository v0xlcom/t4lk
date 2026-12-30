#include "worker.h"

#include "spelling.h"

#include <string.h>

namespace t4lk
{

void Worker::push(Job job)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_jobs.push_back(std::move(job));
    }
    m_wake.notify_one();
}

void Worker::start()
{
    m_thread = std::thread([this] { run(); });
}

Worker::~Worker()
{
    if (m_thread.joinable())
    {
        push({ Op::Quit, {}, {}, {} });
        m_thread.join();
    }
}

void Worker::load(const std::string& library, const std::string& model)
{
    push({ Op::Load, library, model, {} });
}

void Worker::unload()
{
    push({ Op::Unload, {}, {}, {} });
}

void Worker::begin(const std::string& language)
{
    push({ Op::Begin, language, {}, {} });
}

void Worker::audio(const float* samples, int count)
{
    push({ Op::Audio, {}, {}, std::vector<float>(samples, samples + count) });
}

void Worker::end()
{
    push({ Op::End, {}, {}, {} });
}

void Worker::run()
{
    std::unique_ptr<Engine, void (*)(Engine*)> engine(nullptr, [](Engine*) {});
    bool typed = false;
    Spelling spelling;
    const auto send = [&](std::string piece) {
        if (!piece.empty())
        {
            typed = true;
            text(std::move(piece));
        }
    };
    for (;;)
    {
        Job job{ Op::Quit, {}, {}, {} };
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_wake.wait(lock, [&] { return !m_jobs.empty(); });
            job = std::move(m_jobs.front());
            m_jobs.pop_front();
            // Blocks that queued up behind a slow step are computed together.
            while (job.op == Op::Audio && !m_jobs.empty() && m_jobs.front().op == Op::Audio && job.samples.size() < 16000)
            {
                auto& next = m_jobs.front().samples;
                job.samples.insert(job.samples.end(), next.begin(), next.end());
                explicit_bzero(next.data(), next.size() * sizeof(float));
                m_jobs.pop_front();
            }
        }
        switch (job.op)
        {
        case Op::Load:
        {
            state(State::Loading, {});
            // The old model goes first, so two are never in memory.
            engine.reset();
            std::string error;
            engine = loadEngine(job.a, job.b, error);
            state(engine ? State::Ready : State::Failed, error);
            break;
        }
        case Op::Unload:
            engine.reset();
            state(State::Unloaded, {});
            break;
        case Op::Begin:
            typed = false;
            if (engine)
            {
                engine->begin(job.a);
            }
            break;
        case Op::Audio:
            if (engine)
            {
                std::string heard = engine->feed(job.samples.data(), static_cast<int>(job.samples.size()));
                send(spelling.feed(heard));
                explicit_bzero(heard.data(), heard.size());
            }
            explicit_bzero(job.samples.data(), job.samples.size() * sizeof(float));
            break;
        case Op::End:
            if (engine)
            {
                std::string heard = engine->finish();
                send(spelling.feed(heard));
                send(spelling.finish());
                explicit_bzero(heard.data(), heard.size());
            }
            if (engine && spelling.transmit())
            {
                enter();
            }
            else if (typed && !spelling.endsWithSlash())
            {
                // The next dictation starts with a gap.
                text(" ");
            }
            ended();
            break;
        case Op::Quit:
            return;
        }
    }
}

} // namespace t4lk
