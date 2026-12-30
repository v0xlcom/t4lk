// The offline lock: internet sockets and file writes must fail, local sockets and the settings folder must work.
#include "../src/lockdown.h"
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <linux/io_uring.h>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>
int main(int argc, char** argv)
{
    bool swapAllowed = true;
    t4lk::leaveSwap(argv, swapAllowed);
    std::string error;
    char dir[] = "/tmp/t4lk-lock-XXXXXX";
    if (argc < 1 || mkdtemp(dir) == nullptr || !t4lk::lockDown(dir, error)) { std::printf("no lock: %s\n", error.c_str()); return 1; }
    int bad = 0;
    const auto check = [&](const char* what, bool ok) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; };
    const auto writes = [](const std::string& path) { const int fd = open(path.c_str(), O_WRONLY | O_CREAT, 0600); if (fd >= 0) close(fd); return fd >= 0; };
    check("no swapping", !swapAllowed);
    check("no IPv4 TCP", socket(AF_INET, SOCK_STREAM, 0) < 0);
    check("no IPv4 UDP", socket(AF_INET, SOCK_DGRAM, 0) < 0);
    check("no IPv6", socket(AF_INET6, SOCK_STREAM, 0) < 0);
    check("no netlink or raw packets", socket(AF_NETLINK, SOCK_RAW, 0) < 0 && socket(AF_PACKET, SOCK_RAW, 0) < 0);
    io_uring_params params{};
    check("no io_uring", syscall(SYS_io_uring_setup, 4, &params) < 0);
    check("child programs cannot connect either", std::system("bash -c 'exec 3<>/dev/tcp/127.0.0.1/1' 2>&1 | grep -q 'not supported'") == 0);
    check("local sockets work", socket(AF_UNIX, SOCK_STREAM, 0) >= 0);
    check("no file in the home folder", !writes(std::string(std::getenv("HOME")) + "/t4lk-lock-test"));
    check("no file in /tmp", !writes("/tmp/t4lk-lock-test"));
    check("no file in /dev/shm", !writes("/dev/shm/t4lk-lock-test"));
    check("settings folder works", writes(std::string(dir) + "/config.ini"));
    unlink((std::string(dir) + "/config.ini").c_str());
    return bad;
}
