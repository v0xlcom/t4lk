#include "config.h"

#include <glib.h>

namespace t4lk
{

std::string Config::folder()
{
    return std::string(g_get_user_config_dir()) + "/t4lk";
}

void Config::load()
{
    GKeyFile* file = g_key_file_new();
    if (g_key_file_load_from_file(file, (folder() + "/config.ini").c_str(), G_KEY_FILE_NONE, nullptr))
    {
        const auto text = [&](const char* key, std::string& value) {
            if (char* found = g_key_file_get_string(file, "t4lk", key, nullptr))
            {
                value = found;
                g_free(found);
            }
        };
        text("model", model);
        text("language", language);
        text("microphone", microphone);
        text("mouse", mouse);
        const int keycode = g_key_file_get_integer(file, "t4lk", "keycode", nullptr);
        if (keycode >= 8 && keycode < 256)
        {
            shortcut.keycode = keycode;
            shortcut.mods = static_cast<unsigned>(g_key_file_get_integer(file, "t4lk", "modifiers", nullptr)) &
                            (ControlMask | ShiftMask | Mod1Mask | Mod4Mask);
        }
        if (g_key_file_has_key(file, "t4lk", "headset", nullptr))
        {
            headset = g_key_file_get_boolean(file, "t4lk", "headset", nullptr);
        }
    }
    g_key_file_free(file);
    model = info().id;
    // Left and right together was the first version of this.
    mouse = mouse == "leftright" ? "middle" : mouse;
    language = language == "de" ? "de" : "en";
}

bool Config::save() const
{
    GKeyFile* file = g_key_file_new();
    g_key_file_set_string(file, "t4lk", "model", model.c_str());
    g_key_file_set_string(file, "t4lk", "language", language.c_str());
    g_key_file_set_string(file, "t4lk", "microphone", microphone.c_str());
    g_key_file_set_integer(file, "t4lk", "keycode", shortcut.keycode);
    g_key_file_set_integer(file, "t4lk", "modifiers", static_cast<int>(shortcut.mods));
    g_key_file_set_string(file, "t4lk", "mouse", mouse.c_str());
    g_key_file_set_boolean(file, "t4lk", "headset", headset);
    const bool ok = g_key_file_save_to_file(file, (folder() + "/config.ini").c_str(), nullptr);
    g_key_file_free(file);
    return ok;
}

const ModelInfo& Config::info() const
{
    for (const ModelInfo& entry : kModels)
    {
        if (model == entry.id)
        {
            return entry;
        }
    }
    return kModels[0];
}

} // namespace t4lk
