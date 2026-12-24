// moonshift-ui: terminal slider. Pure C, raw syscalls only.
// Links only libSystem. No AppKit, no Foundation, no libobjc, no window.
// While it waits for a key it sleeps in read(). Arrows and +/- redraw
// one text line with write(). Enter forks the setter, which commits
// once and exits. Measured footprint while sliding: about 1008 KB.
#include <mach-o/dyld.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

static volatile sig_atomic_t gStop = 0;
static struct termios gOrig;
static int gRaw = 0;

static void OnSignal(int sig) {
    (void)sig;
    gStop = 1;
}

static void RestoreTerminal(void) {
    if (gRaw) {
        tcsetattr(STDIN_FILENO, TCSANOW, &gOrig);
        gRaw = 0;
    }
}

static void WriteStr(int fd, const char *s) {
    ssize_t ignored = write(fd, s, strlen(s));
    (void)ignored;
}

static int Append(char *dst, int pos, const char *s) {
    while (*s) dst[pos++] = *s++;
    return pos;
}

static int AppendInt3(char *dst, int pos, int v) {
    if (v >= 100) {
        dst[pos++] = (char)('0' + v / 100);
        v %= 100;
        dst[pos++] = (char)('0' + v / 10);
        dst[pos++] = (char)('0' + v % 10);
    } else if (v >= 10) {
        dst[pos++] = ' ';
        dst[pos++] = (char)('0' + v / 10);
        dst[pos++] = (char)('0' + v % 10);
    } else {
        dst[pos++] = ' ';
        dst[pos++] = ' ';
        dst[pos++] = (char)('0' + v);
    }
    return pos;
}

static void DrawSlider(int value) {
    char buf[256];
    int pos = Append(buf, 0, "\rNight Shift [");
    int filled = value * 40 / 100;
    for (int i = 0; i < 40; i++) buf[pos++] = i < filled ? '#' : '-';
    pos = Append(buf, pos, "] ");
    pos = AppendInt3(buf, pos, value);
    pos = Append(buf, pos, "%  (arrows or +/- adjust, Enter apply, q quit)        ");
    ssize_t ignored = write(STDOUT_FILENO, buf, (size_t)pos);
    (void)ignored;
}

static int SelfPath(char *buf, uint32_t size) {
    return _NSGetExecutablePath(buf, &size) == 0;
}

// Full path of the sibling setter binary, or NULL.
static const char *SetterPath(void) {
    static char buf[1024];
    if (!SelfPath(buf, sizeof(buf))) return NULL;
    char *slash = strrchr(buf, '/');
    if (!slash) return NULL;
    strcpy(slash + 1, "moonshift-cli");
    return buf;
}

extern char **environ;

static int RunSetter(const char *arg1, const char *arg2, char *out, int outSize) {
    const char *setter = SetterPath();
    if (!setter) return -1;
    int fds[2];
    if (pipe(fds) != 0) return -1;
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) return -1;
    if (out) posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, fds[0]);
    posix_spawn_file_actions_addclose(&actions, fds[1]);
    char *spawnArgv[4];
    spawnArgv[0] = "moonshift-cli";
    spawnArgv[1] = (char *)arg1;
    spawnArgv[2] = (char *)arg2;
    spawnArgv[3] = NULL;
    pid_t pid;
    int spawnErr = posix_spawn(&pid, setter, &actions, NULL, spawnArgv, environ);
    posix_spawn_file_actions_destroy(&actions);
    if (spawnErr != 0) return -1;
    close(fds[1]);
    int total = 0;
    if (out) {
        ssize_t n;
        while (total < outSize - 1 && (n = read(fds[0], out + total, (size_t)(outSize - 1 - total))) > 0) {
            total += (int)n;
        }
        out[total] = '\0';
    }
    close(fds[0]);
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}

static int InitialValue(void) {
    char out[32];
    if (RunSetter("--get-percent", NULL, out, sizeof(out)) != 0) return 50;
    int v = 0;
    int seen = 0;
    for (int i = 0; out[i]; i++) {
        if (out[i] < '0' || out[i] > '9') break;
        v = v * 10 + (out[i] - '0');
        seen = 1;
    }
    if (!seen || v < 0 || v > 100) return 50;
    return v;
}

static int ReadByte(void) {
    char c;
    ssize_t n;
    do {
        n = read(STDIN_FILENO, &c, 1);
    } while (n < 0 && gStop == 0);
    if (n != 1) return -1;
    return (unsigned char)c;
}

static int ReadEscapeFinal(void) {
    struct pollfd pfd;
    pfd.fd = STDIN_FILENO;
    pfd.events = POLLIN;
    pfd.revents = 0;
    if (poll(&pfd, 1, 20) <= 0) return 0;
    int intro = ReadByte();
    if (intro != '[' && intro != 'O') return 0;
    pfd.revents = 0;
    if (poll(&pfd, 1, 20) <= 0) return 0;
    return ReadByte();
}

static int LaunchInTerminal(void) {
    char self[1024];
    if (!SelfPath(self, sizeof(self))) return 1;
    pid_t pid = fork();
    if (pid == 0) {
        execl("/usr/bin/open", "open", "-a", "Terminal", self, (char *)NULL);
        _exit(127);
    }
    if (pid > 0) {
        int status = 0;
        (void)waitpid(pid, &status, 0);
    }
    return 0;
}

int main(int argc, const char *argv[]) {
    if (argc >= 2 && strcmp(argv[1], "--help") == 0) {
        WriteStr(STDOUT_FILENO,
                 "moonshift-ui - terminal Night Shift slider\n\n"
                 "  moonshift-ui   arrows or +/- adjust, Enter apply, q quit\n");
        return 0;
    }

    if (!isatty(STDIN_FILENO)) {
        struct stat st;
        int isPipe = (fstat(STDIN_FILENO, &st) == 0 && S_ISFIFO(st.st_mode));
        if (!isPipe) {
            int ttyfd = open("/dev/tty", O_RDWR);
            if (ttyfd >= 0) {
                dup2(ttyfd, STDIN_FILENO);
                dup2(ttyfd, STDOUT_FILENO);
                if (ttyfd > STDERR_FILENO) close(ttyfd);
            } else {
                return LaunchInTerminal();
            }
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = OnSignal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    int value = InitialValue();

    if (isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &gOrig) == 0) {
        struct termios raw = gOrig;
        raw.c_lflag &= (tcflag_t)~(ECHO | ICANON);
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0) gRaw = 1;
    }

    DrawSlider(value);
    int result = 0;
    for (;;) {
        int c = ReadByte();
        if (c < 0) {
            result = gStop ? 130 : 0;
            break;
        }
        if (c == 'q' || c == 'Q') {
            WriteStr(STDOUT_FILENO, "\nDiscarded.\n");
            result = 0;
            break;
        }
        if (c == '\n' || c == '\r') {
            char num[8];
            int len = 0;
            if (value >= 100) num[len++] = '1', num[len++] = '0', num[len++] = '0';
            else if (value >= 10) num[len++] = (char)('0' + value / 10), num[len++] = (char)('0' + value % 10);
            else num[len++] = (char)('0' + value);
            num[len] = '\0';
            RestoreTerminal();
            WriteStr(STDOUT_FILENO, "\nApplying ");
            WriteStr(STDOUT_FILENO, num);
            WriteStr(STDOUT_FILENO, "%...\n");
            result = RunSetter("--set", num, NULL, 0);
            if (result != 0) WriteStr(STDERR_FILENO, "error: cannot apply Night Shift strength\n");
            break;
        }
        if (c == '+' || c == '=') {
            if (value < 100) value++;
            DrawSlider(value);
        } else if (c == '-') {
            if (value > 0) value--;
            DrawSlider(value);
        } else if (c == 27) {
            int f = ReadEscapeFinal();
            if (f == 'C' && value < 100) value++;
            else if (f == 'D' && value > 0) value--;
            else continue;
            DrawSlider(value);
        }
    }
    RestoreTerminal();
    return result;
}
