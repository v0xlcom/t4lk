#include "engine.h"

#include <dlfcn.h>
#include <sys/prctl.h>

namespace t4lk
{

std::unique_ptr<Engine, void (*)(Engine*)> loadEngine(const std::string& library, const std::string& model,
                                                       std::string& error)
{
    std::unique_ptr<Engine, void (*)(Engine*)> none(nullptr, [](Engine*) {});
    void* handle = dlopen(library.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr)
    {
        error = dlerror();
        return none;
    }
    const auto create = reinterpret_cast<Engine* (*)(const char*)>(dlsym(handle, "t4lk_engine_create"));
    // CUDA must name its threads through /proc/self, which a closed process may not do.
    prctl(PR_SET_DUMPABLE, 1);
    Engine* engine = create != nullptr ? create(model.c_str()) : nullptr;
    prctl(PR_SET_DUMPABLE, 0);
    if (engine == nullptr)
    {
        error = "cannot load " + model;
        return none;
    }
    // The library stays mapped: CUDA does not support being unloaded. The model itself is freed.
    return { engine, [](Engine* e) { delete e; } };
}

} // namespace t4lk
