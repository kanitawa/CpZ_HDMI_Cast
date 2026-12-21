#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define TERM_WIDTH 45
#define UNIT_NAME "cpz-hdmi-cast"
#define SERVICE_NAME "cpz-hdmi-cast.service"
#define LAUNCH_BIN "/usr/bin/cpz-hdmi-cast-launch"
#define DEFAULT_TUI_BIN "/usr/bin/cpz-hdmi-cast-tui"
#define INTERNAL_KBD_NAME "tca8418c"

/* ANSI styles matching raspi-config / ExtKB built-in terminal (45x10) */
#define ANSI_RST        "\x1b[0m"
#define ANSI_BAR        "\x1b[44;97;1m"
#define ANSI_FOOT       "\x1b[44;93;1m"
#define ANSI_PANEL      "\x1b[47;30m"
#define ANSI_PANEL_OK   "\x1b[47;38;5;22;1m"
#define ANSI_PANEL_WARN "\x1b[47;38;5;124;1m"
#define ANSI_PANEL_INFO "\x1b[47;38;5;18;1m"
#define ANSI_SEL        "\x1b[41;97;1m"

typedef enum {
    TUI_KEY_NONE = 0,
    TUI_KEY_LEFT,
    TUI_KEY_RIGHT,
    TUI_KEY_UP,
    TUI_KEY_DOWN,
    TUI_KEY_TAB,
    TUI_KEY_ENTER,
    TUI_KEY_ESC,
    TUI_KEY_QUIT
} TuiKeyCode;

typedef enum {
    MSG_NONE = 0,
    MSG_INFO,
    MSG_OK,
    MSG_WARN
} MsgKind;

static struct termios g_orig_term;
static bool g_raw_active = false;
static volatile sig_atomic_t g_signal_exit = 0;

static void handle_signal(int signo) {
    (void)signo;
    g_signal_exit = 1;
}

static void sleep_ms(long ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000L;
    ts.tv_nsec = (ms % 1000L) * 1000000L;
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {
        /* continue */
    }
}

static void restore_terminal(void) {
    if (g_raw_active) {
        tcsetattr(STDIN_FILENO, TCSADRAIN, &g_orig_term);
        g_raw_active = false;
    }
    const char *cleanup = ANSI_RST "\x1b[?25h\x1b[2J\x1b[H";
    ssize_t unused = write(STDOUT_FILENO, cleanup, strlen(cleanup));
    (void)unused;
}

static bool enable_raw_mode(void) {
    if (!isatty(STDIN_FILENO)) {
        return false;
    }
    if (tcgetattr(STDIN_FILENO, &g_orig_term) != 0) {
        return false;
    }
    struct termios raw = g_orig_term;
    raw.c_iflag &= (tcflag_t)~(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON);
    raw.c_oflag &= (tcflag_t)~(OPOST);
    raw.c_lflag &= (tcflag_t)~(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    raw.c_cflag &= (tcflag_t)~(CSIZE | PARENB);
    raw.c_cflag |= CS8;
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;

    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) {
        return false;
    }
    g_raw_active = true;
    return true;
}

static void ensure_user_systemd_env(void) {
    const char *xdg = getenv("XDG_RUNTIME_DIR");
    char runtime_buf[64];
    if (xdg == NULL || xdg[0] == '\0') {
        snprintf(runtime_buf, sizeof(runtime_buf), "/run/user/%u", (unsigned int)getuid());
        setenv("XDG_RUNTIME_DIR", runtime_buf, 1);
        xdg = getenv("XDG_RUNTIME_DIR");
    }

    const char *dbus = getenv("DBUS_SESSION_BUS_ADDRESS");
    if ((dbus == NULL || dbus[0] == '\0') && xdg != NULL) {
        char dbus_buf[128];
        snprintf(dbus_buf, sizeof(dbus_buf), "unix:path=%s/bus", xdg);
        setenv("DBUS_SESSION_BUS_ADDRESS", dbus_buf, 1);
    }
}

static bool resolve_applaunch_kbd_device(char *out, size_t out_sz) {
    const char *env_vars[] = {
        "APPLAUNCH_LINUX_KEYBOARD_DEVICE",
        "LV_LINUX_KEYBOARD_DEVICE"
    };
    for (size_t i = 0; i < sizeof(env_vars) / sizeof(env_vars[0]); ++i) {
        const char *val = getenv(env_vars[i]);
        if (val != NULL && val[0] != '\0' && access(val, W_OK) == 0) {
            snprintf(out, out_sz, "%s", val);
            return true;
        }
    }

    /* Fallback for environments without CpZ_ExtKB: find internal tca8418c keyboard */
    DIR *dir = opendir("/sys/class/input");
    if (dir == NULL) {
        return false;
    }

    struct dirent *ent;
    bool found = false;
    while ((ent = readdir(dir)) != NULL) {
        if (strncmp(ent->d_name, "event", 5) != 0) {
            continue;
        }
        char name_path[300];
        snprintf(name_path, sizeof(name_path), "/sys/class/input/%s/device/name", ent->d_name);
        FILE *fp = fopen(name_path, "r");
        if (fp == NULL) {
            continue;
        }
        char dev_name[128];
        if (fgets(dev_name, sizeof(dev_name), fp) != NULL) {
            size_t len = strlen(dev_name);
            while (len > 0 && (dev_name[len - 1] == '\n' || dev_name[len - 1] == '\r')) {
                dev_name[--len] = '\0';
            }
            if (strcmp(dev_name, INTERNAL_KBD_NAME) == 0) {
                char dev_path[300];
                int n = snprintf(dev_path, sizeof(dev_path), "/dev/input/%s", ent->d_name);
                if (n > 0 && (size_t)n < out_sz && access(dev_path, W_OK) == 0) {
                    memcpy(out, dev_path, (size_t)n + 1);
                    found = true;
                }
            }
        }
        fclose(fp);
        if (found) {
            break;
        }
    }
    closedir(dir);
    return found;
}

static bool write_evdev_event(int fd, uint16_t type, uint16_t code, int32_t value) {
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = type;
    ev.code = code;
    ev.value = value;
    ssize_t n = write(fd, &ev, sizeof(ev));
    return n == (ssize_t)sizeof(ev);
}

static bool key_is_pressed(int fd, unsigned int code) {
    uint8_t keybits[(KEY_MAX / 8) + 1];
    memset(keybits, 0, sizeof(keybits));
    if (ioctl(fd, EVIOCGKEY(sizeof(keybits)), keybits) < 0) {
        return false;
    }
    return (keybits[code / 8] & (1u << (code % 8))) != 0;
}

static bool emit_shift_tap(int fd) {
    uint16_t tap_code = KEY_LEFTSHIFT;
    if (key_is_pressed(fd, KEY_LEFTSHIFT)) {
        tap_code = KEY_RIGHTSHIFT;
        if (key_is_pressed(fd, KEY_RIGHTSHIFT)) {
            return true;
        }
    }
    if (!write_evdev_event(fd, EV_KEY, tap_code, 1)) {
        return false;
    }
    if (!write_evdev_event(fd, EV_SYN, SYN_REPORT, 0)) {
        return false;
    }
    sleep_ms(30);
    if (!write_evdev_event(fd, EV_KEY, tap_code, 0)) {
        return false;
    }
    if (!write_evdev_event(fd, EV_SYN, SYN_REPORT, 0)) {
        return false;
    }
    return true;
}

static int run_dismiss_mode(const char *arg_dev) {
    char dev_path[128];
    if (arg_dev != NULL && arg_dev[0] != '\0') {
        snprintf(dev_path, sizeof(dev_path), "%s", arg_dev);
    } else if (!resolve_applaunch_kbd_device(dev_path, sizeof(dev_path))) {
        return 1;
    }

    /* Match APPLaunch UISTPage exit-prompt poll timing (250ms and 450ms) */
    sleep_ms(250);
    int fd = open(dev_path, O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        return 1;
    }
    bool ok1 = emit_shift_tap(fd);
    sleep_ms(170);
    bool ok2 = emit_shift_tap(fd);
    close(fd);
    return (ok1 && ok2) ? 0 : 1;
}

static int run_cmd_quiet(char *const argv[]) {
    pid_t pid = fork();
    if (pid < 0) {
        return -1;
    }
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > 2) {
                close(devnull);
            }
        }
        execvp(argv[0], argv);
        _exit(127);
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            return -1;
        }
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    return -1;
}

static void schedule_exit_dismiss(void) {
    char dev_path[128];
    if (!resolve_applaunch_kbd_device(dev_path, sizeof(dev_path))) {
        return;
    }

    char self_path[256];
    ssize_t n = readlink("/proc/self/exe", self_path, sizeof(self_path) - 1);
    if (n > 0) {
        self_path[n] = '\0';
    } else {
        snprintf(self_path, sizeof(self_path), "%s", DEFAULT_TUI_BIN);
    }

    char *const argv[] = {
        "systemd-run",
        "--user",
        "--quiet",
        "--no-block",
        "--collect",
        "--description=Dismiss APPLaunch terminal prompt",
        self_path,
        "--dismiss",
        dev_path,
        NULL
    };
    (void)run_cmd_quiet(argv);
}

static int run_systemctl_user(const char *action, const char *extra_flag) {
    if (extra_flag != NULL) {
        char *const argv[] = {
            "systemctl", "--user", (char *)action, (char *)extra_flag, (char *)SERVICE_NAME, NULL
        };
        return run_cmd_quiet(argv);
    }
    char *const argv[] = {
        "systemctl", "--user", (char *)action, (char *)SERVICE_NAME, NULL
    };
    return run_cmd_quiet(argv);
}

static int start_cast_service(void) {
    (void)run_systemctl_user("reset-failed", NULL);
    char *const argv[] = {
        "systemd-run",
        "--user",
        "--unit=" UNIT_NAME,
        "--quiet",
        "--no-block",
        "--collect",
        "--description=CardputerZero LCD to HDMI Mirroring (HDMI Cast)",
        "--property=After=graphical-session.target",
        "--property=Restart=no",
        "--property=KillMode=mixed",
        "--property=TimeoutStopSec=5",
        "--property=StandardOutput=journal",
        "--property=StandardError=journal",
        (char *)LAUNCH_BIN,
        NULL
    };
    return run_cmd_quiet(argv);
}

static bool is_cast_active(void) {
    return run_systemctl_user("is-active", "--quiet") == 0;
}

static void append_padded(char *dst, size_t dst_sz, size_t *pos, const char *text, size_t width) {
    size_t len = strlen(text);
    if (len > width) {
        len = width;
    }
    if (*pos + len < dst_sz) {
        memcpy(dst + *pos, text, len);
        *pos += len;
    }
    for (size_t i = len; i < width && *pos + 1 < dst_sz; ++i) {
        dst[(*pos)++] = ' ';
    }
    dst[*pos] = '\0';
}

static void append_str(char *dst, size_t dst_sz, size_t *pos, const char *s) {
    size_t len = strlen(s);
    if (*pos + len >= dst_sz) {
        len = (dst_sz > *pos + 1) ? (dst_sz - *pos - 1) : 0;
    }
    if (len > 0) {
        memcpy(dst + *pos, s, len);
        *pos += len;
    }
    dst[*pos] = '\0';
}

static void render_screen(int selected, const char *msg, MsgKind msg_kind) {
    /* selected: 0 = ON, 1 = OFF */
    char buf[2048];
    size_t pos = 0;
    buf[0] = '\0';

    append_str(buf, sizeof(buf), &pos, "\x1b[H");

    /* Line 1: Header */
    append_str(buf, sizeof(buf), &pos, ANSI_BAR);
    append_padded(buf, sizeof(buf), &pos, " HDMI Cast", TERM_WIDTH);
    append_str(buf, sizeof(buf), &pos, ANSI_RST "\r\n");

    /* Lines 2-3: Blank panel */
    for (int i = 0; i < 2; ++i) {
        append_str(buf, sizeof(buf), &pos, ANSI_PANEL);
        append_padded(buf, sizeof(buf), &pos, "", TERM_WIDTH);
        append_str(buf, sizeof(buf), &pos, ANSI_RST "\r\n");
    }

    /* Line 4: HDMI out :    <  ON  >    <  OFF  > (17 + 8 + 4 + 9 + 7 = 45) */
    append_str(buf, sizeof(buf), &pos, ANSI_PANEL "   HDMI out :    ");
    append_str(buf, sizeof(buf), &pos, (selected == 0) ? ANSI_SEL : ANSI_PANEL);
    append_str(buf, sizeof(buf), &pos, "<  ON  >");
    append_str(buf, sizeof(buf), &pos, ANSI_PANEL "    ");
    append_str(buf, sizeof(buf), &pos, (selected == 1) ? ANSI_SEL : ANSI_PANEL);
    append_str(buf, sizeof(buf), &pos, "<  OFF  >");
    append_str(buf, sizeof(buf), &pos, ANSI_PANEL "       " ANSI_RST "\r\n");

    /* Line 5: Blank panel */
    append_str(buf, sizeof(buf), &pos, ANSI_PANEL);
    append_padded(buf, sizeof(buf), &pos, "", TERM_WIDTH);
    append_str(buf, sizeof(buf), &pos, ANSI_RST "\r\n");

    /* Line 6: Transient action/error message (blank when idle) */
    const char *msg_style = ANSI_PANEL;
    if (msg_kind == MSG_OK) {
        msg_style = ANSI_PANEL_OK;
    } else if (msg_kind == MSG_WARN) {
        msg_style = ANSI_PANEL_WARN;
    } else if (msg_kind == MSG_INFO) {
        msg_style = ANSI_PANEL_INFO;
    }
    char msg_line[64];
    if (msg != NULL && msg[0] != '\0') {
        snprintf(msg_line, sizeof(msg_line), "   %s", msg);
    } else {
        msg_line[0] = '\0';
    }
    append_str(buf, sizeof(buf), &pos, msg_style);
    append_padded(buf, sizeof(buf), &pos, msg_line, TERM_WIDTH);
    append_str(buf, sizeof(buf), &pos, ANSI_RST "\r\n");

    /* Lines 7-9: Blank panel */
    for (int i = 0; i < 3; ++i) {
        append_str(buf, sizeof(buf), &pos, ANSI_PANEL);
        append_padded(buf, sizeof(buf), &pos, "", TERM_WIDTH);
        append_str(buf, sizeof(buf), &pos, ANSI_RST "\r\n");
    }

    /* Line 10: Footer (no trailing newline to avoid scroll on 45x10 terminal) */
    append_str(buf, sizeof(buf), &pos, ANSI_FOOT);
    append_padded(buf, sizeof(buf), &pos, " [Z/C,<-/->]Sel  [Enter]OK        [Esc]Exit  ", TERM_WIDTH);
    append_str(buf, sizeof(buf), &pos, ANSI_RST);

    ssize_t unused = write(STDOUT_FILENO, buf, pos);
    (void)unused;
}

static bool wait_for_byte(int fd, int timeout_ms, unsigned char *out) {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);

    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;

    int ret = select(fd + 1, &rfds, NULL, NULL, &tv);
    if (ret <= 0) {
        return false;
    }
    ssize_t n = read(fd, out, 1);
    return n == 1;
}

static TuiKeyCode read_key(int fd, int timeout_ms) {
    unsigned char ch = 0;
    if (!wait_for_byte(fd, timeout_ms, &ch)) {
        return TUI_KEY_NONE;
    }

    if (ch == 0x1B) {
        unsigned char seq[8];
        size_t len = 0;
        seq[len++] = ch;
        while (len < sizeof(seq)) {
            unsigned char nxt = 0;
            if (!wait_for_byte(fd, 35, &nxt)) {
                break;
            }
            seq[len++] = nxt;
            if (len >= 3 && (seq[1] == '[' || seq[1] == 'O')) {
                if (nxt >= 0x40 && nxt <= 0x7E) {
                    break;
                }
            }
        }
        if (len == 1) {
            return TUI_KEY_ESC;
        }
        if (len == 3 && (seq[1] == '[' || seq[1] == 'O')) {
            switch (seq[2]) {
                case 'A': return TUI_KEY_UP;
                case 'B': return TUI_KEY_DOWN;
                case 'C': return TUI_KEY_RIGHT;
                case 'D': return TUI_KEY_LEFT;
                default:  return TUI_KEY_NONE;
            }
        }
        return TUI_KEY_NONE;
    }

    if (ch == 'z' || ch == 'Z') {
        return TUI_KEY_LEFT;
    }
    if (ch == 'c' || ch == 'C') {
        return TUI_KEY_RIGHT;
    }
    if (ch == '\r' || ch == '\n') {
        return TUI_KEY_ENTER;
    }
    if (ch == '\t') {
        return TUI_KEY_TAB;
    }
    if (ch == 0x03 || ch == 'q' || ch == 'Q') {
        return TUI_KEY_QUIT;
    }
    return TUI_KEY_NONE;
}

int main(int argc, char **argv) {
    ensure_user_systemd_env();

    if (argc >= 2 && strcmp(argv[1], "--dismiss") == 0) {
        const char *dev = (argc >= 3) ? argv[2] : NULL;
        return run_dismiss_mode(dev);
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    if (!enable_raw_mode()) {
        fprintf(stderr, "cpz-hdmi-cast-tui: stdin is not a tty\n");
        return 1;
    }

    const char *init_seq = "\x1b[?25l\x1b[2J";
    ssize_t unused = write(STDOUT_FILENO, init_seq, strlen(init_seq));
    (void)unused;

    /* Start focused on the current state (raspi-config --yesno convention) */
    bool active = is_cast_active();
    int selected = active ? 0 : 1;
    const char *msg = "";
    MsgKind msg_kind = MSG_NONE;
    bool dismiss_on_exit = false;

    while (!g_signal_exit) {
        render_screen(selected, msg, msg_kind);

        TuiKeyCode key = read_key(STDIN_FILENO, 500);
        if (key == TUI_KEY_NONE) {
            continue;
        }

        if (key == TUI_KEY_ESC || key == TUI_KEY_QUIT) {
            dismiss_on_exit = true;
            break;
        }

        if (key == TUI_KEY_LEFT) {
            selected = 0;
            msg = "";
            msg_kind = MSG_NONE;
        } else if (key == TUI_KEY_RIGHT) {
            selected = 1;
            msg = "";
            msg_kind = MSG_NONE;
        } else if (key == TUI_KEY_UP || key == TUI_KEY_DOWN || key == TUI_KEY_TAB) {
            selected = 1 - selected;
            msg = "";
            msg_kind = MSG_NONE;
        } else if (key == TUI_KEY_ENTER) {
            active = is_cast_active();
            if (selected == 0) {
                if (active) {
                    msg = "Already ON";
                    msg_kind = MSG_INFO;
                } else {
                    render_screen(selected, "Starting...", MSG_INFO);
                    int rc = start_cast_service();
                    sleep_ms(350); /* detect immediate exit when Wayland is unavailable */
                    active = is_cast_active();
                    if (rc == 0 && active) {
                        msg = "Started";
                        msg_kind = MSG_OK;
                    } else {
                        selected = 1;
                        msg = "Failed (No active HDMI/Wayland)";
                        msg_kind = MSG_WARN;
                    }
                }
            } else {
                if (!active) {
                    msg = "Already OFF";
                    msg_kind = MSG_INFO;
                } else {
                    render_screen(selected, "Stopping...", MSG_INFO);
                    int rc = run_systemctl_user("stop", NULL);
                    active = is_cast_active();
                    if (rc == 0 && !active) {
                        msg = "Stopped";
                        msg_kind = MSG_OK;
                    } else {
                        selected = 0;
                        msg = "Failed to stop";
                        msg_kind = MSG_WARN;
                    }
                }
            }
        }
    }

    restore_terminal();
    if (dismiss_on_exit) {
        schedule_exit_dismiss();
    }
    return 0;
}
