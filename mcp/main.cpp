// MCP server for t4lk: stdio, one JSON object per line. It talks to the running t4lk over its local socket.
// There is no tool that opens the microphone or returns dictated text, and none may be added: only the user's own
// key, mouse or headset starts listening.

#include "../src/control.h"
#include "../src/json.h"

#include <cctype>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

using t4lk::Json;
using t4lk::jsonEscape;

namespace
{

const char* const kTools = R"([
{"name":"app_status","description":"Whether t4lk runs, whether it listens, its settings, the microphones and the installed models. Never contains dictated text","inputSchema":{"type":"object","properties":{}},"annotations":{"readOnlyHint":true}},
{"name":"app_notes","description":"Know-how about t4lk: push-to-talk, headset, mouse, models, what to check when nothing is typed, building. Read it before fixing or changing t4lk","inputSchema":{"type":"object","properties":{}},"annotations":{"readOnlyHint":true}},
{"name":"app_start","description":"Start t4lk in the user's taskbar and wait until its model is loaded. It does not listen until the user presses a key or button","inputSchema":{"type":"object","properties":{}}},
{"name":"app_quit","description":"Quit t4lk","inputSchema":{"type":"object","properties":{}}},
{"name":"app_restart","description":"Quit t4lk and start it again, for example after a rebuild","inputSchema":{"type":"object","properties":{}}},
{"name":"settings_set","description":"Change settings. Only the given ones change, at once and for later starts. Refused while t4lk listens","inputSchema":{"type":"object","properties":{
"model":{"type":"string","enum":["nemotron","parakeet","whisper"],"description":"nemotron is the fastest; parakeet and whisper make fewer mistakes in English but show text later"},
"language":{"type":"string","enum":["en","de"],"description":"Parakeet detects the language itself"},
"shortcut":{"type":"string","description":"Push-to-talk keys, such as ctrl+grave or super+F9. Shift is always allowed in addition"},
"mouse":{"type":"string","enum":["off","middle","side"],"description":"Mouse button to hold for push-to-talk"},
"headset":{"type":"boolean","description":"Use the mic on/off button of the EPOS IMPACT 60"},
"microphone":{"type":"string","description":"An id from app_status, or empty for automatic"}}}},
{"name":"settings_open","description":"Open the Settings window on the user's desktop","inputSchema":{"type":"object","properties":{}}},
{"name":"model_load","description":"Load the selected model into GPU memory","inputSchema":{"type":"object","properties":{}}},
{"name":"model_unload","description":"Free the GPU memory of the model (1.5 to 2 GB). It loads again at the next push-to-talk","inputSchema":{"type":"object","properties":{}}}
])";

std::string failure(const std::string& why)
{
    return "{\"ok\":false,\"error\":\"" + jsonEscape(why) + "\"}";
}

// A t4lk of this user that does not answer on the socket is older than the socket.
bool processExists()
{
    DIR* dir = opendir("/proc");
    bool found = false;
    while (dirent* entry = dir != nullptr ? readdir(dir) : nullptr)
    {
        if (!std::isdigit(static_cast<unsigned char>(entry->d_name[0])))
        {
            continue;
        }
        const std::string folder = std::string("/proc/") + entry->d_name;
        std::ifstream comm(folder + "/comm");
        std::ifstream status(folder + "/status");
        std::string name;
        std::getline(comm, name);
        if (name != "t4lk")
        {
            continue;
        }
        for (std::string line; std::getline(status, line);)
        {
            if (line.rfind("Uid:", 0) == 0)
            {
                found = found || std::strtoul(line.c_str() + 4, nullptr, 10) == getuid();
            }
        }
    }
    if (dir != nullptr)
    {
        closedir(dir);
    }
    return found;
}

std::string ask(const std::string& request)
{
    std::string reply;
    if (t4lk::askControl(request, reply))
    {
        return reply;
    }
    if (processExists())
    {
        return failure("t4lk runs but does not answer. It may be an older version: the user has to quit it in its taskbar menu and start it again");
    }
    return failure("t4lk is not running");
}

std::string start()
{
    std::string reply;
    if (t4lk::askControl("{\"op\":\"status\"}", reply))
    {
        return reply;
    }
    if (processExists())
    {
        return ask("{\"op\":\"status\"}");
    }
    if (std::getenv("DISPLAY") == nullptr)
    {
        return failure("no desktop: DISPLAY is not set");
    }
    const pid_t child = fork();
    if (child == 0)
    {
        // Free of this server, so t4lk stays when the server ends.
        setsid();
        if (fork() != 0)
        {
            _exit(0);
        }
        const int null = open("/dev/null", O_RDWR);
        dup2(null, 0);
        dup2(null, 1);
        dup2(null, 2);
        execl(T4LK_APP, "t4lk", nullptr);
        _exit(127);
    }
    waitpid(child, nullptr, 0);
    for (int i = 0; i < 150; ++i)
    {
        usleep(100000);
        if (t4lk::askControl("{\"op\":\"status\"}", reply) && reply.find("\"modelState\":\"loading\"") == std::string::npos)
        {
            return reply;
        }
    }
    return failure("t4lk did not get ready within 15 seconds");
}

std::string quit()
{
    const std::string reply = ask("{\"op\":\"quit\"}");
    for (int i = 0; i < 50 && reply.find("\"ok\":true") != std::string::npos && processExists(); ++i)
    {
        usleep(100000);
    }
    return reply;
}

std::string call(const std::string& name, const Json* arguments)
{
    if (name == "app_status")
    {
        std::string reply;
        if (t4lk::askControl("{\"op\":\"status\"}", reply))
        {
            return reply;
        }
        return processExists() ? ask("{\"op\":\"status\"}") : "{\"ok\":true,\"running\":false}";
    }
    if (name == "app_notes")
    {
        std::ifstream file(T4LK_NOTES);
        const std::string notes{ std::istreambuf_iterator<char>(file), {} };
        return notes.empty() ? failure("cannot read " T4LK_NOTES) : notes;
    }
    if (name == "app_start")
    {
        return start();
    }
    if (name == "app_quit")
    {
        return quit();
    }
    if (name == "app_restart")
    {
        const std::string reply = quit();
        return processExists() ? (reply.find("\"ok\":true") != std::string::npos ? failure("t4lk did not end") : reply) : start();
    }
    if (name == "settings_open")
    {
        return ask("{\"op\":\"settings\"}");
    }
    if (name == "model_load" || name == "model_unload")
    {
        return ask("{\"op\":\"" + name.substr(6) + "\"}");
    }
    if (name == "settings_set")
    {
        std::string request = "{\"op\":\"set\"";
        int count = 0;
        for (const char* key : { "model", "language", "shortcut", "mouse", "headset", "microphone" })
        {
            const Json* value = arguments != nullptr ? arguments->find(key) : nullptr;
            if (value != nullptr)
            {
                request += std::string(",\"") + key + "\":\"" + jsonEscape(value->text) + "\"";
                ++count;
            }
        }
        if (arguments != nullptr && count != static_cast<int>(arguments->members.size()))
        {
            return failure("unknown setting. Known: model, language, shortcut, mouse, headset, microphone");
        }
        return count > 0 ? ask(request + "}") : failure("give at least one setting");
    }
    return {};
}

} // namespace

int main()
{
    std::string line;
    std::string tools;
    for (const char* c = kTools; *c != '\0'; ++c)
    {
        if (*c != '\n')
        {
            tools.push_back(*c);
        }
    }
    while (std::getline(std::cin, line))
    {
        if (line.find_first_not_of(" \t\r") == std::string::npos)
        {
            continue;
        }
        Json message;
        t4lk::Parser parser{ line };
        const auto send = [](const std::string& id, const std::string& body) {
            std::cout << "{\"jsonrpc\":\"2.0\",\"id\":" << id << "," << body << "}" << std::endl;
        };
        if (!parser.value(message) || message.type != 'o')
        {
            send("null", "\"error\":{\"code\":-32700,\"message\":\"Parse error\"}");
            continue;
        }
        const Json* idField = message.find("id");
        if (idField == nullptr)
        {
            continue; // A notification needs no answer.
        }
        const std::string id = idField->type == 's' ? "\"" + jsonEscape(idField->text) + "\"" : idField->text;
        const Json* methodField = message.find("method");
        const std::string method = methodField != nullptr ? methodField->text : "";
        const Json* params = message.find("params");
        const auto param = [&](const char* key) { return params != nullptr ? params->find(key) : nullptr; };
        if (method == "initialize")
        {
            const Json* version = param("protocolVersion");
            send(id, "\"result\":{\"protocolVersion\":\"" + jsonEscape(version != nullptr ? version->text : "2025-06-18") +
                         "\",\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"t4lk_mcp\",\"version\":\"0.1.0\"},"
                         "\"instructions\":\"Controls t4lk, the user's offline push-to-talk dictation app. Start with app_status, and read app_notes before fixing or changing anything. "
                         "No tool can open the microphone or read dictated text: only the user's key, mouse or headset does. "
                         "Quit, restart and change settings only when the user asks.\"}");
        }
        else if (method == "ping")
        {
            send(id, "\"result\":{}");
        }
        else if (method == "tools/list")
        {
            send(id, "\"result\":{\"tools\":" + tools + "}");
        }
        else if (method == "tools/call")
        {
            const Json* name = param("name");
            const std::string text = call(name != nullptr ? name->text : "", param("arguments"));
            if (text.empty())
            {
                send(id, "\"error\":{\"code\":-32602,\"message\":\"Unknown tool\"}");
                continue;
            }
            const bool bad = text.rfind("{\"ok\":false", 0) == 0;
            send(id, "\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"" + jsonEscape(text) + "\"}],\"isError\":" + (bad ? "true" : "false") + "}");
        }
        else
        {
            send(id, "\"error\":{\"code\":-32601,\"message\":\"Method not found\"}");
        }
    }
    return 0;
}
