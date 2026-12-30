#include "config.h"
#include "control.h"
#include "headset.h"
#include "json.h"
#include "lockdown.h"
#include "microphone.h"
#include "worker.h"

#include <gdk/gdkx.h>
#include <glib-unix.h>
#include <gtk/gtk.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <cstring>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

// libxapp has no installed headers here. These are the functions of its public API that t4lk uses.
extern "C"
{
    typedef struct _XAppStatusIcon XAppStatusIcon;
    XAppStatusIcon* xapp_status_icon_new_with_name(const gchar* name);
    void xapp_status_icon_set_icon_name(XAppStatusIcon* icon, const gchar* name);
    void xapp_status_icon_set_tooltip_text(XAppStatusIcon* icon, const gchar* text);
    void xapp_status_icon_set_visible(XAppStatusIcon* icon, gboolean visible);
    void xapp_status_icon_set_primary_menu(XAppStatusIcon* icon, GtkMenu* menu);
    void xapp_status_icon_set_secondary_menu(XAppStatusIcon* icon, GtkMenu* menu);
}

namespace t4lk
{
namespace
{

void onMain(std::function<void()> work)
{
    g_idle_add_full(
        G_PRIORITY_HIGH,
        [](gpointer data) -> gboolean {
            (*static_cast<std::function<void()>*>(data))();
            return G_SOURCE_REMOVE;
        },
        new std::function<void()>(std::move(work)), [](gpointer data) { delete static_cast<std::function<void()>*>(data); });
}

class App
{
public:
    App(GtkApplication* app, int control) : m_app(app), m_control(control)
    {
    }

    bool start()
    {
        m_config.load();
        m_display = XOpenDisplay(nullptr);
        if (m_display == nullptr || !m_hotkey.open(m_display))
        {
            std::fprintf(stderr, "t4lk: needs an X11 session\n");
            return false;
        }
        m_typer = std::make_unique<Typer>(m_display);
        makeTray();

        m_hotkey.down = [this] { talk(true, By::Key); };
        m_hotkey.up = [this] {
            if (m_by == By::Key)
            {
                talk(false, By::Key);
            }
        };
        m_hotkey.mouse = [this](bool on) {
            if (on)
            {
                // A short click is meant for the window, not for t4lk.
                m_holdTimer = g_timeout_add(
                    180,
                    [](gpointer data) -> gboolean {
                        auto* self = static_cast<App*>(data);
                        self->m_holdTimer = 0;
                        self->talk(true, By::Mouse);
                        return G_SOURCE_REMOVE;
                    },
                    this);
            }
            else if (m_holdTimer != 0)
            {
                g_source_remove(m_holdTimer);
                m_holdTimer = 0;
                m_hotkey.passClick();
            }
            else if (m_by == By::Mouse)
            {
                talk(false, By::Mouse);
            }
        };
        useMouse();
        if (!m_hotkey.set(m_config.shortcut))
        {
            m_problem = m_config.shortcut.label(m_display) + " is used by another program. Choose another shortcut in Settings.";
        }
        g_unix_fd_add(
            ConnectionNumber(m_display), G_IO_IN,
            [](gint, GIOCondition, gpointer self) -> gboolean {
                static_cast<App*>(self)->events();
                return G_SOURCE_CONTINUE;
            },
            this);
        // Replies to our own requests can bring events along without waking the descriptor.
        g_timeout_add(
            50,
            [](gpointer self) -> gboolean {
                static_cast<App*>(self)->events();
                return G_SOURCE_CONTINUE;
            },
            this);

        m_microphone.audio = [this](const float* samples, int count) {
            if (m_listening)
            {
                m_worker.audio(samples, count);
            }
        };
        m_microphone.failed = [this] {
            onMain([this] {
                talk(false, m_by);
                m_problem = "The microphone could not be opened.";
                show();
            });
        };
        if (!m_microphone.open())
        {
            m_problem = "No connection to the sound server.";
        }

        m_worker.text = [this](std::string piece) {
            onMain([this, piece = std::move(piece)]() mutable {
                m_typer->type(piece);
                explicit_bzero(piece.data(), piece.size());
                events();
            });
        };
        m_worker.enter = [this] {
            onMain([this] {
                m_typer->enter();
                events();
            });
        };
        m_worker.ended = [this] {
            onMain([this] {
                m_pending = m_pending > 0 ? m_pending - 1 : 0;
                show();
            });
        };
        m_worker.state = [this](Worker::State state, std::string error) {
            onMain([this, state, error = std::move(error)] {
                m_state = state;
                if (state == Worker::State::Failed)
                {
                    std::fprintf(stderr, "t4lk: %s\n", error.c_str());
                    m_problem = std::string("Could not load ") + m_config.info().name + ".";
                }
                show();
            });
        };
        m_worker.start();
        loadModel();

        m_headset.micButton = [this] {
            // Opening the call can bring a press along that nobody made.
            if (m_headsetReady && g_get_monotonic_time() > m_ignoreUntil)
            {
                talk(!m_talking, m_talking ? m_by : By::Headset);
            }
        };
        m_headset.callEnded = [this] { m_headsetReady = false; };
        findHeadset();
        g_timeout_add_seconds(
            3,
            [](gpointer self) -> gboolean {
                static_cast<App*>(self)->findHeadset();
                static_cast<App*>(self)->m_microphone.reconnect();
                return G_SOURCE_CONTINUE;
            },
            this);
        show();
        if (m_control >= 0)
        {
            g_unix_fd_add(
                m_control, G_IO_IN,
                [](gint fd, GIOCondition, gpointer self) -> gboolean {
                    std::string request;
                    const int client = readControl(fd, request);
                    if (client >= 0)
                    {
                        answerControl(client, static_cast<App*>(self)->control(request));
                    }
                    return G_SOURCE_CONTINUE;
                },
                this);
        }
        return true;
    }

    void openSettings();

private:
    enum class By
    {
        Key,
        Headset,
        Mouse
    };

    // Requests of the MCP server. They can neither start listening nor read what was said: only the user's key,
    // mouse or headset opens the microphone.
    std::string control(const std::string& request)
    {
        const auto fail = [](const std::string& why) { return "{\"ok\":false,\"error\":\"" + jsonEscape(why) + "\"}"; };
        Json json;
        Parser parser{ request };
        if (!parser.value(json) || json.type != 'o')
        {
            return fail("not a JSON object");
        }
        const auto text = [&](const char* key) {
            const Json* found = json.find(key);
            return found != nullptr ? found->text : std::string();
        };
        const std::string op = text("op");
        if (op == "status")
        {
            return status();
        }
        if (op == "quit")
        {
            // After the answer is out.
            g_timeout_add(
                50,
                [](gpointer app) -> gboolean {
                    g_application_quit(G_APPLICATION(app));
                    return G_SOURCE_REMOVE;
                },
                m_app);
            return "{\"ok\":true}";
        }
        if (op == "settings")
        {
            openSettings();
            return "{\"ok\":true}";
        }
        if (op == "load" || op == "unload")
        {
            if (op == "load" && (m_state == Worker::State::Unloaded || m_state == Worker::State::Failed))
            {
                m_problem.clear();
                loadModel();
            }
            else if (op == "unload" && m_talking)
            {
                return fail("t4lk is listening");
            }
            else if (op == "unload" && m_state != Worker::State::Unloaded)
            {
                m_worker.unload();
            }
            return "{\"ok\":true}";
        }
        if (op != "set")
        {
            return fail("unknown op");
        }
        // Everything is checked before anything changes.
        Config wanted = m_config;
        const auto oneOf = [&](const char* key, std::string& value, const std::vector<std::string>& allowed) {
            if (json.find(key) == nullptr)
            {
                return true;
            }
            value = text(key);
            return std::find(allowed.begin(), allowed.end(), value) != allowed.end();
        };
        if (m_talking)
        {
            return fail("t4lk is listening");
        }
        if (!oneOf("model", wanted.model, { "nemotron", "parakeet", "whisper" }))
        {
            return fail("model: nemotron, parakeet or whisper");
        }
        if (!hasModel(wanted.info()))
        {
            return fail("the file of this model is missing, run tools/get-models.sh");
        }
        if (!oneOf("language", wanted.language, { "en", "de" }))
        {
            return fail("language: en or de");
        }
        if (!oneOf("mouse", wanted.mouse, { "off", "middle", "side" }))
        {
            return fail("mouse: off, middle or side");
        }
        std::vector<std::string> microphones{ "" };
        for (const auto& entry : m_microphone.list())
        {
            microphones.push_back(entry.first);
        }
        if (!oneOf("microphone", wanted.microphone, microphones))
        {
            return fail("microphone: an id from status, or empty for automatic");
        }
        std::string headset = m_config.headset ? "true" : "false";
        if (!oneOf("headset", headset, { "true", "false" }))
        {
            return fail("headset: true or false");
        }
        wanted.headset = headset == "true";
        if (json.find("shortcut") != nullptr)
        {
            if (!Shortcut::parse(m_display, text("shortcut"), wanted.shortcut))
            {
                return fail("shortcut: modifiers and a key, such as ctrl+grave or super+F9");
            }
            if (!m_hotkey.set(wanted.shortcut))
            {
                return fail("another program uses this shortcut");
            }
        }
        const bool reload = wanted.model != m_config.model;
        m_config = wanted;
        m_problem.clear();
        useMouse();
        save();
        if (reload)
        {
            loadModel();
        }
        if (m_window != nullptr)
        {
            gtk_widget_destroy(m_window);
            openSettings();
        }
        return status();
    }

    static bool hasModel(const ModelInfo& info)
    {
        return access((std::string(T4LK_MODEL_DIR) + "/" + info.file).c_str(), R_OK) == 0;
    }

    std::string status()
    {
        const auto quote = [](const std::string& value) { return "\"" + jsonEscape(value) + "\""; };
        const auto flag = [](bool value) { return std::string(value ? "true" : "false"); };
        const char* model = m_state == Worker::State::Ready   ? "ready" :
                            m_state == Worker::State::Loading ? "loading" :
                            m_state == Worker::State::Failed  ? "failed" :
                                                                "unloaded";
        std::string out = "{\"ok\":true,\"running\":true,\"pid\":" + std::to_string(getpid());
        out += ",\"listening\":" + flag(m_talking) + ",\"model\":" + quote(m_config.model) + ",\"modelState\":" + quote(model);
        out += ",\"language\":" + quote(m_config.language) + ",\"shortcut\":" + quote(m_config.shortcut.label(m_display));
        out += ",\"mouse\":" + quote(m_config.mouse) + ",\"headset\":" + flag(m_config.headset);
        out += ",\"headsetConnected\":" + flag(m_headsetFd >= 0) + ",\"microphone\":" + quote(m_config.microphone);
        out += ",\"microphoneMuted\":" + flag(m_microphone.muted(m_config.microphone));
        out += ",\"otherProgramRecords\":" + flag(m_microphone.shared()) + ",\"problem\":" + quote(m_problem);
        // For h4ck's voice: it speaks in a pause, and the headset button, a switch, ends it also when it closes the microphone.
        out += ",\"quietMs\":" + std::to_string(m_talking ? m_microphone.quiet() : 0) + ",\"switched\":" + flag(m_talking && m_by == By::Headset);
        out += ",\"microphones\":[";
        const char* comma = "";
        for (const auto& [id, name] : m_microphone.list())
        {
            out += comma + ("{\"id\":" + quote(id)) + ",\"name\":" + quote(name) + "}";
            comma = ",";
        }
        out += "],\"models\":[";
        comma = "";
        for (const ModelInfo& info : kModels)
        {
            out += comma + ("{\"id\":" + quote(info.id)) + ",\"name\":" + quote(info.name) + ",\"installed\":" + flag(hasModel(info)) + "}";
            comma = ",";
        }
        return out + "]}";
    }

    void useMouse()
    {
        m_hotkey.setMouse(m_config.mouse == "middle" ? Hotkey::Mouse::Middle :
                          m_config.mouse == "side"   ? Hotkey::Mouse::Side :
                                                       Hotkey::Mouse::Off);
    }

    void events()
    {
        while (XPending(m_display) > 0)
        {
            XEvent event;
            XNextEvent(m_display, &event);
            if (event.type == MappingNotify)
            {
                XRefreshKeyboardMapping(&event.xmapping);
                m_typer->layoutChanged();
                continue;
            }
            m_hotkey.handle(event);
        }
    }

    void talk(bool on, By by)
    {
        if (on == m_talking)
        {
            return;
        }
        m_talking = on;
        m_blink = true; // Magenta at once, not at the next blink.
        if (on)
        {
            m_by = by;
            m_problem.clear();
            if (m_state == Worker::State::Unloaded || m_state == Worker::State::Failed)
            {
                loadModel();
            }
            m_worker.begin(m_config.language);
            m_listening = true;
            m_started = g_get_monotonic_time();
            if (m_headsetReady)
            {
                m_headset.set(true, false);
                m_microphone.unmute(m_config.microphone);
            }
            m_microphone.start(m_config.microphone);
            if (!m_headsetReady && m_microphone.muted(m_config.microphone))
            {
                m_problem = "The microphone is muted. Press the mic button of the headset or unmute it in the sound settings.";
            }
        }
        else
        {
            m_microphone.stop();
            m_listening = false;
            ++m_pending;
            m_worker.end();
            if (m_headsetReady)
            {
                m_headset.set(true, true);
            }
        }
        show();
    }

    void loadModel()
    {
        const ModelInfo& info = m_config.info();
        m_state = Worker::State::Loading;
        m_worker.load(std::string(T4LK_LIB_DIR) + "/" + info.library, std::string(T4LK_MODEL_DIR) + "/" + info.file);
        show();
    }

    // Keeps headset, shortcut and icon in one state. Runs three times a second.
    void tendHeadset()
    {
        const bool mine = m_headsetFd >= 0 && m_config.headset && !m_microphone.shared();
        if (!mine)
        {
            if (m_headsetReady)
            {
                // Another program has the microphone now, or the option was switched off.
                m_headsetReady = false;
                m_headset.set(m_config.headset, false);
            }
            m_headsetStep = 0;
            if (m_talking && m_by == By::Headset)
            {
                talk(false, By::Headset);
            }
            return;
        }
        if (!m_headsetReady)
        {
            // The headset takes the mute only some time after the call is open. It is set twice to be sure.
            const int step = m_headsetStep++;
            if (step == 0)
            {
                m_ignoreUntil = g_get_monotonic_time() + 2500000;
                m_headset.set(true, false);
            }
            else if (step == 4 || step == 7)
            {
                m_headset.set(true, !m_talking);
            }
            if (step >= 7)
            {
                m_headsetReady = true;
                m_headsetStep = 0;
            }
            return;
        }
        if (m_talking && m_microphone.muted(m_config.microphone))
        {
            // The desktop switches its own mute with the same button. That is undone right after the start. Later it
            // means that the user muted the microphone in the desktop.
            if (g_get_monotonic_time() - m_started < 1000000)
            {
                m_microphone.unmute(m_config.microphone);
            }
            else if (m_by == By::Headset)
            {
                talk(false, By::Headset);
            }
        }
    }

    void findHeadset()
    {
        if (m_headsetFd >= 0)
        {
            return;
        }
        m_headsetFd = m_headset.open();
        if (m_headsetFd >= 0)
        {
            g_unix_fd_add(
                m_headsetFd, static_cast<GIOCondition>(G_IO_IN | G_IO_HUP | G_IO_ERR),
                [](gint, GIOCondition, gpointer data) -> gboolean {
                    auto* self = static_cast<App*>(data);
                    if (self->m_headset.read())
                    {
                        return G_SOURCE_CONTINUE;
                    }
                    self->m_headsetFd = -1;
                    self->m_headsetReady = false;
                    self->m_headsetStep = 0;
                    if (self->m_by == By::Headset)
                    {
                        self->talk(false, By::Headset);
                    }
                    return G_SOURCE_REMOVE;
                },
                this);
        }
    }

    void makeTray()
    {
        GtkWidget* menu = gtk_menu_new();
        const auto item = [&](const char* label, GCallback call) {
            GtkWidget* entry = gtk_menu_item_new_with_label(label);
            g_signal_connect_swapped(entry, "activate", call, this);
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), entry);
            return entry;
        };
        m_status = item("", G_CALLBACK(+[](App*) {}));
        gtk_widget_set_sensitive(m_status, FALSE);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
        item("Settings", G_CALLBACK(+[](App* self) { self->openSettings(); }));
        m_unload = item("Unload model", G_CALLBACK(+[](App* self) {
                            if (self->m_state == Worker::State::Ready)
                            {
                                self->m_worker.unload();
                            }
                            else if (self->m_state != Worker::State::Loading)
                            {
                                self->loadModel();
                            }
                        }));
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
        item("Quit", G_CALLBACK(+[](App* self) { g_application_quit(G_APPLICATION(self->m_app)); }));
        gtk_widget_show_all(menu);
        m_tray = xapp_status_icon_new_with_name("t4lk");
        xapp_status_icon_set_primary_menu(m_tray, GTK_MENU(menu));
        xapp_status_icon_set_secondary_menu(m_tray, GTK_MENU(menu));
        xapp_status_icon_set_visible(m_tray, TRUE);
        g_timeout_add(
            300,
            [](gpointer data) -> gboolean {
                auto* self = static_cast<App*>(data);
                self->m_blink = !self->m_blink;
                self->tendHeadset();
                if (self->m_talking || self->m_state == Worker::State::Loading)
                {
                    self->show();
                }
                return G_SOURCE_CONTINUE;
            },
            this);
    }

    void show()
    {
        const std::string key = m_config.shortcut.label(m_display);
        const char* icon = "idle";
        std::string text = "Hold " + key + " and speak (" + (m_config.language == "de" ? "German" : "English") + ")";
        if (m_talking)
        {
            icon = !m_problem.empty() ? "error" : m_blink ? "talk" : "talk-dim";
            text = !m_problem.empty() ? m_problem : "Listening";
        }
        else if (!m_problem.empty())
        {
            icon = "error";
            text = m_problem;
        }
        else if (m_state == Worker::State::Loading)
        {
            icon = m_blink ? "loading" : "idle";
            text = std::string("Loading ") + m_config.info().name;
        }
        else if (m_pending > 0)
        {
            icon = "work";
            text = "Finishing";
        }
        else if (m_state == Worker::State::Unloaded)
        {
            text = "Model unloaded. " + text;
        }
        const std::string path = std::string(T4LK_ICON_DIR) + "/t4lk-" + icon + ".svg";
        if (path != m_icon)
        {
            m_icon = path;
            xapp_status_icon_set_icon_name(m_tray, path.c_str());
            if (std::getenv("T4LK_TRACE") != nullptr)
            {
                std::fprintf(stderr, "t4lk: icon %s\n", icon);
            }
        }
        xapp_status_icon_set_tooltip_text(m_tray, ("t4lk: " + text).c_str());
        gtk_menu_item_set_label(GTK_MENU_ITEM(m_status), text.c_str());
        gtk_menu_item_set_label(GTK_MENU_ITEM(m_unload),
                                m_state == Worker::State::Ready || m_state == Worker::State::Loading ? "Unload model" : "Load model");
    }

    void save()
    {
        if (!m_config.save())
        {
            m_problem = "The settings could not be saved.";
        }
        show();
    }

    void endCapture(const char* note);
    gboolean capture(GdkEventKey* event);

    GtkApplication* m_app;
    int m_control;
    Config m_config;
    Display* m_display = nullptr;
    Hotkey m_hotkey;
    std::unique_ptr<Typer> m_typer;
    Microphone m_microphone;
    Headset m_headset;
    int m_headsetFd = -1;
    bool m_headsetReady = false; // The call is open and the mute is ours.
    int m_headsetStep = 0;
    gint64 m_ignoreUntil = 0;
    gint64 m_started = 0;
    XAppStatusIcon* m_tray = nullptr;
    GtkWidget* m_status = nullptr;
    GtkWidget* m_unload = nullptr;
    GtkWidget* m_window = nullptr;
    GtkWidget* m_key = nullptr;
    GtkWidget* m_note = nullptr;
    bool m_capturing = false;
    bool m_talking = false;
    By m_by = By::Key;
    bool m_blink = false;
    int m_pending = 0;
    guint m_holdTimer = 0;
    std::atomic<bool> m_listening{ false };
    Worker::State m_state = Worker::State::Unloaded;
    std::string m_problem;
    std::string m_icon;
    Worker m_worker; // Last, so it stops first.
};

void App::endCapture(const char* note)
{
    m_capturing = false;
    if (m_window != nullptr)
    {
        gtk_button_set_label(GTK_BUTTON(m_key), m_config.shortcut.label(m_display).c_str());
        gtk_label_set_text(GTK_LABEL(m_note), note);
    }
}

gboolean App::capture(GdkEventKey* event)
{
    if (!m_capturing)
    {
        return FALSE;
    }
    if (event->is_modifier)
    {
        return TRUE;
    }
    Shortcut wanted;
    wanted.keycode = event->hardware_keycode;
    wanted.mods = event->state & (ControlMask | ShiftMask | Mod1Mask | Mod4Mask);
    const bool prints = gdk_keyval_to_unicode(event->keyval) != 0;
    if (event->keyval == GDK_KEY_Escape && wanted.mods == 0)
    {
        m_hotkey.set(m_config.shortcut);
        endCapture("");
        return TRUE;
    }
    if (prints && (wanted.mods & ~ShiftMask) == 0)
    {
        gtk_label_set_text(GTK_LABEL(m_note), "This key types a character. Add Ctrl, Alt or Super.");
        return TRUE;
    }
    if (m_hotkey.set(wanted))
    {
        m_config.shortcut = wanted;
        m_problem.clear();
        save();
        endCapture("");
    }
    else
    {
        m_hotkey.set(m_config.shortcut);
        endCapture("Another program uses these keys. The shortcut was not changed.");
    }
    return TRUE;
}

void App::openSettings()
{
    if (m_window != nullptr)
    {
        gtk_window_present(GTK_WINDOW(m_window));
        return;
    }
    m_window = gtk_application_window_new(m_app);
    gtk_window_set_title(GTK_WINDOW(m_window), "t4lk Settings");
    gtk_window_set_resizable(GTK_WINDOW(m_window), FALSE);
    gtk_window_set_icon_from_file(GTK_WINDOW(m_window), T4LK_ICON_DIR "/t4lk-app.svg", nullptr);
    GtkWidget* grid = gtk_grid_new();
    g_object_set(grid, "margin", 18, "row-spacing", 10, "column-spacing", 16, nullptr);
    gtk_container_add(GTK_CONTAINER(m_window), grid);
    int row = 0;
    const auto add = [&](const char* label, GtkWidget* widget) {
        GtkWidget* name = gtk_label_new(label);
        gtk_widget_set_halign(name, GTK_ALIGN_START);
        gtk_grid_attach(GTK_GRID(grid), name, 0, row, 1, 1);
        gtk_widget_set_hexpand(widget, TRUE);
        gtk_grid_attach(GTK_GRID(grid), widget, 1, row++, 1, 1);
    };

    GtkWidget* model = gtk_combo_box_text_new();
    for (const ModelInfo& info : kModels)
    {
        if (hasModel(info))
        {
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(model), info.id, info.name);
        }
    }
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(model), m_config.model.c_str());
    g_signal_connect(model, "changed", G_CALLBACK(+[](GtkComboBox* box, App* self) {
                         const char* id = gtk_combo_box_get_active_id(box);
                         if (id != nullptr && self->m_config.model != id)
                         {
                             self->talk(false, self->m_by);
                             self->m_config.model = id;
                             self->m_problem.clear();
                             self->save();
                             self->loadModel();
                         }
                     }),
                     this);
    add("AI model", model);

    GtkWidget* language = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(language), "en", "English");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(language), "de", "German");
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(language), m_config.language.c_str());
    g_signal_connect(language, "changed", G_CALLBACK(+[](GtkComboBox* box, App* self) {
                         self->m_config.language = gtk_combo_box_get_active_id(box);
                         self->save();
                     }),
                     this);
    add("Language", language);

    m_key = gtk_button_new_with_label(m_config.shortcut.label(m_display).c_str());
    gtk_widget_set_tooltip_text(m_key, "Click, then press the new keys. Esc cancels.");
    g_signal_connect_swapped(m_key, "clicked", G_CALLBACK(+[](App* self) {
                                 self->m_capturing = true;
                                 // The present shortcut must reach this window too.
                                 self->m_hotkey.clear();
                                 XSync(self->m_display, False);
                                 gtk_button_set_label(GTK_BUTTON(self->m_key), "Press the new keys");
                                 gtk_label_set_text(GTK_LABEL(self->m_note), "");
                             }),
                             this);
    add("Push-to-talk", m_key);

    GtkWidget* headset = gtk_check_button_new_with_label("Mic on/off button of the EPOS IMPACT 60");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(headset), m_config.headset);
    g_signal_connect(headset, "toggled", G_CALLBACK(+[](GtkToggleButton* box, App* self) {
                         self->m_config.headset = gtk_toggle_button_get_active(box);
                         self->save();
                     }),
                     this);
    add("Headset", headset);

    GtkWidget* mouse = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mouse), "off", "Off");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mouse), "side", "Hold the side button (back)");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mouse), "middle", "Hold the middle button (wheel)");
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(mouse), m_config.mouse.c_str());
    g_signal_connect(mouse, "changed", G_CALLBACK(+[](GtkComboBox* box, App* self) {
                         self->m_config.mouse = gtk_combo_box_get_active_id(box);
                         self->useMouse();
                         self->save();
                     }),
                     this);
    add("Mouse", mouse);

    GtkWidget* source = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(source), "", "Automatic (headset first)");
    for (const auto& [id, name] : m_microphone.list())
    {
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(source), id.c_str(), name.c_str());
    }
    if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(source), m_config.microphone.c_str()))
    {
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(source), "");
    }
    g_signal_connect(source, "changed", G_CALLBACK(+[](GtkComboBox* box, App* self) {
                         self->m_config.microphone = gtk_combo_box_get_active_id(box);
                         self->save();
                     }),
                     this);
    add("Microphone", source);

    m_note = gtk_label_new("");
    gtk_grid_attach(GTK_GRID(grid), m_note, 0, row, 2, 1);
    g_signal_connect(m_window, "key-press-event",
                     G_CALLBACK(+[](GtkWidget*, GdkEventKey* event, App* self) { return self->capture(event); }), this);
    g_signal_connect_swapped(m_window, "destroy", G_CALLBACK(+[](App* self) {
                                 self->m_window = nullptr;
                                 if (self->m_capturing)
                                 {
                                     self->m_capturing = false;
                                     self->m_hotkey.set(self->m_config.shortcut);
                                 }
                             }),
                             this);
    gtk_widget_show_all(m_window);
}

// CUDA needs a device file that a helper with root rights makes after a restart. The locked process cannot run it.
void prepareGpu()
{
    if (access("/dev/nvidia-uvm", F_OK) != 0)
    {
        const pid_t child = fork();
        if (child == 0)
        {
            execl("/usr/bin/nvidia-modprobe", "nvidia-modprobe", "-c=0", "-u", nullptr);
            _exit(127);
        }
        waitpid(child, nullptr, 0);
    }
}

} // namespace
} // namespace t4lk

int main(int argc, char** argv)
{
    bool swapAllowed = false;
    t4lk::leaveSwap(argv, swapAllowed);
    if (swapAllowed)
    {
        std::fprintf(stderr, "t4lk: could not turn swapping off for this program\n");
    }
    t4lk::Headset::startOpener();
    setenv("CUDA_CACHE_DISABLE", "1", 1);
    setenv("GGML_NO_BACKTRACE", "1", 1);
    setenv("GIO_USE_VFS", "local", 1);
    t4lk::prepareGpu();
    const std::string folder = t4lk::Config::folder();
    g_mkdir_with_parents(folder.c_str(), 0700);
    const int control = t4lk::openControl();
    std::string error;
    if (!t4lk::lockDown(folder, error))
    {
        // Without the lock t4lk does not listen at all.
        std::fprintf(stderr, "t4lk: the offline lock failed (%s)\n", error.c_str());
        return 1;
    }
    GtkApplication* app = gtk_application_new("com.v0xl.t4lk", G_APPLICATION_DEFAULT_FLAGS);
    std::unique_ptr<t4lk::App> state;
    struct Context
    {
        GtkApplication* app;
        std::unique_ptr<t4lk::App>* state;
        int control;
        int code = 0;
    } context{ app, &state, control };
    g_signal_connect(app, "activate", G_CALLBACK(+[](GtkApplication* a, Context* c) {
                         if (*c->state)
                         {
                             // Started a second time.
                             (*c->state)->openSettings();
                             return;
                         }
                         g_application_hold(G_APPLICATION(a));
                         *c->state = std::make_unique<t4lk::App>(a, c->control);
                         if (!(*c->state)->start())
                         {
                             c->code = 1;
                             g_application_quit(G_APPLICATION(a));
                         }
                     }),
                     &context);
    for (int sig : { SIGINT, SIGTERM })
    {
        g_unix_signal_add(
            sig,
            [](gpointer a) -> gboolean {
                g_application_quit(G_APPLICATION(a));
                return G_SOURCE_REMOVE;
            },
            app);
    }
    const int code = g_application_run(G_APPLICATION(app), argc, argv);
    state.reset();
    g_object_unref(app);
    std::fflush(nullptr);
    // ggml frees GPU memory in an exit handler that runs after CUDA has ended.
    _exit(code != 0 ? code : context.code);
}
