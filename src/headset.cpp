#include "headset.h"

#include "lockdown.h"

#include <cerrno>
#include <cstdio>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <linux/hidraw.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace t4lk
{
namespace
{
constexpr unsigned char kButtons = 8; // Bit 0 mic button, bit 1 hook switch.
constexpr unsigned char kLights = 9; // Bit 0 mute, bit 1 off hook.

void trace(const char* what, int value)
{
    static const bool on = std::getenv("T4LK_TRACE") != nullptr;
    if (on)
    {
        timespec now{};
        clock_gettime(CLOCK_REALTIME, &now);
        std::fprintf(stderr, "t4lk: %ld.%03ld headset %s %d\n", now.tv_sec % 1000, now.tv_nsec / 1000000, what, value);
    }
}

int g_opener = -1;

int findDevice()
{
    for (int i = 0; i < 64; ++i)
    {
        const int fd = ::open(("/dev/hidraw" + std::to_string(i)).c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        hidraw_devinfo info{};
        if (fd < 0)
        {
            continue;
        }
        if (ioctl(fd, HIDIOCGRAWINFO, &info) == 0 && static_cast<unsigned short>(info.vendor) == 0x1395 &&
            static_cast<unsigned short>(info.product) == 0x0291)
        {
            return fd;
        }
        close(fd);
    }
    return -1;
}

// One byte each way. The answer carries the descriptor when the headset is there.
struct Message
{
    char byte = 0;
    iovec data{ &byte, 1 };
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
    msghdr header{};

    Message()
    {
        header.msg_iov = &data;
        header.msg_iovlen = 1;
        header.msg_control = control;
        header.msg_controllen = sizeof control;
    }
};

// Never sees audio or text: it starts before both, and gets nothing but the request.
[[noreturn]] void runOpener(int socket)
{
    prctl(PR_SET_NAME, "t4lk-headset");
    std::string error;
    char request = 0;
    if (!lockDown("/dev", error))
    {
        _exit(1);
    }
    // Ends together with t4lk, which closes the other end.
    while (::read(socket, &request, 1) == 1)
    {
        const int fd = findDevice();
        Message answer;
        if (fd >= 0)
        {
            cmsghdr* part = CMSG_FIRSTHDR(&answer.header);
            part->cmsg_level = SOL_SOCKET;
            part->cmsg_type = SCM_RIGHTS;
            part->cmsg_len = CMSG_LEN(sizeof fd);
            std::memcpy(CMSG_DATA(part), &fd, sizeof fd);
        }
        else
        {
            answer.header.msg_control = nullptr;
            answer.header.msg_controllen = 0;
        }
        const bool sent = sendmsg(socket, &answer.header, MSG_NOSIGNAL) == 1;
        if (fd >= 0)
        {
            close(fd);
        }
        if (!sent)
        {
            break;
        }
    }
    _exit(0);
}
} // namespace

void Headset::startOpener()
{
    int ends[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) != 0)
    {
        return;
    }
    const pid_t child = fork();
    if (child == 0)
    {
        close(ends[0]);
        // The terminal's Ctrl+C is for t4lk, which then ends the call and this process.
        signal(SIGINT, SIG_IGN);
        runOpener(ends[1]);
    }
    close(ends[1]);
    if (child < 0)
    {
        close(ends[0]);
        return;
    }
    // A helper that hangs must not stop push-to-talk.
    const timeval limit{ 0, 500000 };
    setsockopt(ends[0], SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
    g_opener = ends[0];
}

Headset::~Headset()
{
    if (m_fd >= 0)
    {
        set(false, false);
        close(m_fd);
    }
}

int Headset::open()
{
    if (m_fd >= 0 || g_opener < 0)
    {
        return m_fd;
    }
    Message answer;
    if (send(g_opener, "?", 1, MSG_NOSIGNAL) != 1 || recvmsg(g_opener, &answer.header, MSG_CMSG_CLOEXEC) != 1)
    {
        // Without its helper the headset stays off. A late answer would be taken for the next one.
        std::fprintf(stderr, "t4lk: the headset helper does not answer\n");
        close(g_opener);
        g_opener = -1;
        return -1;
    }
    const cmsghdr* part = CMSG_FIRSTHDR(&answer.header);
    if (part != nullptr && part->cmsg_type == SCM_RIGHTS)
    {
        std::memcpy(&m_fd, CMSG_DATA(part), sizeof m_fd);
        m_down = m_call = m_hook = false;
    }
    return m_fd;
}

bool Headset::read()
{
    unsigned char report[64];
    ssize_t n = 0;
    while (m_fd >= 0 && (n = ::read(m_fd, report, sizeof report)) > 0)
    {
        if (report[0] != kButtons || n < 2)
        {
            continue;
        }
        trace("says", report[1]);
        // Every press arrives as down and up at once.
        const bool isDown = report[1] & 1;
        if (isDown && !m_down && micButton)
        {
            micButton();
        }
        m_down = isDown;
        if (m_call && (report[1] & 2) == 0 && !isDown && m_hook)
        {
            m_call = false;
            if (callEnded)
            {
                callEnded();
            }
        }
        m_hook = (report[1] & 2) != 0;
    }
    if (m_fd >= 0 && (n == 0 || (errno != EAGAIN && errno != EINTR)))
    {
        close(m_fd);
        m_fd = -1;
        return false;
    }
    return m_fd >= 0;
}

void Headset::set(bool call, bool muted)
{
    const unsigned char report[2] = { kLights, static_cast<unsigned char>((call ? 2 : 0) | (muted ? 1 : 0)) };
    m_call = call;
    trace("set", report[1]);
    if (m_fd >= 0 && write(m_fd, report, sizeof report) < 0)
    {
        // The headset was just unplugged. read notices it.
    }
}

} // namespace t4lk
