#include "control.h"

#include <cstdlib>
#include <cstring>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace t4lk
{
namespace
{

bool addressOf(sockaddr_un& address)
{
    const std::string path = controlPath();
    address = {};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof address.sun_path)
    {
        return false;
    }
    std::strcpy(address.sun_path, path.c_str());
    return true;
}

void limitWait(int fd, int milliseconds)
{
    const timeval wait{ milliseconds / 1000, (milliseconds % 1000) * 1000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof wait);
}

bool readLine(int fd, std::string& line)
{
    char buffer[4096];
    line.clear();
    while (line.size() < 65536)
    {
        const ssize_t n = recv(fd, buffer, sizeof buffer, 0);
        if (n <= 0)
        {
            return false;
        }
        line.append(buffer, static_cast<size_t>(n));
        const size_t end = line.find('\n');
        if (end != std::string::npos)
        {
            line.resize(end);
            return true;
        }
    }
    return false;
}

} // namespace

std::string controlPath()
{
    const char* folder = std::getenv("XDG_RUNTIME_DIR");
    return (folder != nullptr && *folder != '\0' ? std::string(folder) : "/run/user/" + std::to_string(getuid())) + "/t4lk.sock";
}

bool askControl(const std::string& request, std::string& reply)
{
    sockaddr_un address;
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    limitWait(fd, 3000);
    const std::string line = request + "\n";
    const bool ok = addressOf(address) && connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0 &&
                    send(fd, line.data(), line.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(line.size()) && readLine(fd, reply);
    close(fd);
    return ok;
}

int openControl()
{
    sockaddr_un address;
    std::string reply;
    if (!addressOf(address) || askControl("{\"op\":\"status\"}", reply))
    {
        return -1;
    }
    // Left over from an earlier run: the locked process cannot remove it when it ends.
    unlink(address.sun_path);
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    const mode_t before = umask(0177);
    const bool ok = bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0 && listen(fd, 4) == 0;
    umask(before);
    if (!ok)
    {
        close(fd);
        return -1;
    }
    return fd;
}

int readControl(int listener, std::string& request)
{
    const int fd = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
    if (fd < 0)
    {
        return -1;
    }
    limitWait(fd, 200);
    ucred peer{};
    socklen_t size = sizeof peer;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) != 0 || peer.uid != getuid() || !readLine(fd, request))
    {
        close(fd);
        return -1;
    }
    return fd;
}

void answerControl(int connection, const std::string& reply)
{
    const std::string line = reply + "\n";
    if (send(connection, line.data(), line.size(), MSG_NOSIGNAL) < 0)
    {
        // The client is gone.
    }
    close(connection);
}

} // namespace t4lk
