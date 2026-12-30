#include "lockdown.h"

#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/landlock.h>
#include <linux/seccomp.h>

#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <malloc.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

namespace t4lk
{
namespace
{

bool swapIsOff()
{
    std::ifstream file("/proc/self/cgroup");
    for (std::string line; std::getline(file, line);)
    {
        if (line.rfind("0::", 0) == 0)
        {
            std::ifstream limit("/sys/fs/cgroup" + line.substr(3) + "/memory.swap.max");
            std::string value;
            return (limit >> value) && value == "0";
        }
    }
    return false;
}

bool allowWrites(int ruleset, const char* path, __u64 access)
{
    const int fd = open(path, O_PATH | O_CLOEXEC);
    if (fd < 0)
    {
        return errno == ENOENT;
    }
    landlock_path_beneath_attr rule{};
    rule.allowed_access = access;
    rule.parent_fd = fd;
    const long failed = syscall(SYS_landlock_add_rule, ruleset, LANDLOCK_RULE_PATH_BENEATH, &rule, 0);
    close(fd);
    return failed == 0;
}

} // namespace

void leaveSwap(char** argv, bool& swapAllowed)
{
    swapAllowed = !swapIsOff();
    if (!swapAllowed || std::getenv("T4LK_SCOPED") != nullptr)
    {
        return;
    }
    setenv("T4LK_SCOPED", "1", 1);
    char self[4096];
    const ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    if (n <= 0)
    {
        return;
    }
    self[n] = 0;
    // Test first, so a system without the user manager still starts t4lk.
    const pid_t child = fork();
    if (child == 0)
    {
        execlp("systemd-run", "systemd-run", "--user", "--scope", "-q", "-p", "MemorySwapMax=0", "true", nullptr);
        _exit(127);
    }
    int status = 1;
    if (child < 0 || waitpid(child, &status, 0) < 0 || status != 0)
    {
        return;
    }
    std::string args[] = { "systemd-run", "--user", "--scope", "-q", "-p", "MemorySwapMax=0", self };
    char* list[64];
    int count = 0;
    for (auto& arg : args)
    {
        list[count++] = arg.data();
    }
    for (int i = 1; argv[i] != nullptr && count < 63; ++i)
    {
        list[count++] = argv[i];
    }
    list[count] = nullptr;
    execvp("systemd-run", list);
}

bool lockDown(const std::string& configDir, std::string& error)
{
    // Freed memory is overwritten, and no crash writes the memory to disk.
    mallopt(M_PERTURB, 0x5A);
    // With 1 the kernel writes no core file and starts no crash handler either. With 0 it would still start one.
    const rlimit none{ 1, 1 };
    setrlimit(RLIMIT_CORE, &none);
    prctl(PR_SET_DUMPABLE, 0);
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0)
    {
        error = "no_new_privs";
        return false;
    }

    const __u64 writes = LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_TRUNCATE | LANDLOCK_ACCESS_FS_REMOVE_FILE |
                         LANDLOCK_ACCESS_FS_REMOVE_DIR | LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_DIR |
                         LANDLOCK_ACCESS_FS_MAKE_SYM | LANDLOCK_ACCESS_FS_MAKE_FIFO | LANDLOCK_ACCESS_FS_MAKE_CHAR |
                         LANDLOCK_ACCESS_FS_MAKE_BLOCK | LANDLOCK_ACCESS_FS_REFER;
    landlock_ruleset_attr attr{};
    attr.handled_access_fs = writes;
    const int ruleset = static_cast<int>(
        syscall(SYS_landlock_create_ruleset, &attr, offsetof(landlock_ruleset_attr, handled_access_fs) + sizeof(__u64), 0));
    if (ruleset < 0)
    {
        error = "landlock";
        return false;
    }
    const __u64 devices = LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_TRUNCATE;
    bool ok = allowWrites(ruleset, configDir.c_str(), writes & ~LANDLOCK_ACCESS_FS_REFER);
    for (const char* device : { "/dev/nvidia0", "/dev/nvidiactl", "/dev/nvidia-uvm", "/dev/nvidia-uvm-tools",
                                "/dev/nvidia-modeset", "/dev/null", "/dev/dri" })
    {
        ok = allowWrites(ruleset, device, devices) && ok;
    }
    // Not a disk: CUDA writes the names of its threads there.
    ok = allowWrites(ruleset, "/proc/self", devices) && ok;
    ok = syscall(SYS_landlock_restrict_self, ruleset, 0) == 0 && ok;
    close(ruleset);
    if (!ok)
    {
        error = "landlock rules";
        return false;
    }

    const auto refuse = [](int code) { return static_cast<__u32>(SECCOMP_RET_ERRNO | code); };
    sock_filter code[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        // io_uring could open sockets without the socket call.
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_io_uring_setup, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, refuse(EPERM)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_ptrace, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, refuse(EPERM)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_socket, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, args[0])),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AF_UNIX, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        BPF_STMT(BPF_RET | BPF_K, refuse(EAFNOSUPPORT)),
    };
    sock_fprog program{ static_cast<unsigned short>(sizeof code / sizeof code[0]), code };
    if (syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, &program) != 0)
    {
        error = "seccomp";
        return false;
    }
    return true;
}

} // namespace t4lk
