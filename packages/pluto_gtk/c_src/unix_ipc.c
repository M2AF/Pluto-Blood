#define _GNU_SOURCE
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <glib.h>

/* Private Unix domain socket IPC (0600, SO_PEERCRED UID verification) for `pluto --mcp` */

static bool same_peer_user(int fd) {
    struct ucred cred;
    socklen_t len = sizeof(cred);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0) {
        return false;
    }
    return cred.uid == geteuid();
}

int32_t pluto_ipc_listen(const char *sock_path) {
    char *dir = g_path_get_dirname(sock_path);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(sock_path) >= sizeof(addr.sun_path)) {
        close(fd);
        return -1;
    }
    strcpy(addr.sun_path, sock_path);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        if (errno == EADDRINUSE) {
            /* Probe whether someone is actively listening */
            int probe = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
            if (probe >= 0) {
                if (connect(probe, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
                    close(probe);
                    close(fd);
                    return -2; /* Already in use by active Pluto */
                }
                close(probe);
            }
            unlink(sock_path);
            if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
                close(fd);
                return -1;
            }
        } else {
            close(fd);
            return -1;
        }
    }
    chmod(sock_path, 0600);
    if (listen(fd, 32) != 0) {
        close(fd);
        unlink(sock_path);
        return -1;
    }
    return fd;
}

int32_t pluto_ipc_accept(int32_t listen_fd) {
    int cfd = accept4(listen_fd, NULL, NULL, SOCK_CLOEXEC);
    if (cfd < 0) return -1;
    if (!same_peer_user(cfd)) {
        close(cfd);
        return -3;
    }
    return cfd;
}

int32_t pluto_ipc_connect(const char *sock_path) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(sock_path) >= sizeof(addr.sun_path)) {
        close(fd);
        return -1;
    }
    strcpy(addr.sun_path, sock_path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        int e = errno;
        close(fd);
        if (e == ENOENT || e == ECONNREFUSED) return -2; /* NotFound */
        return -1;
    }
    if (!same_peer_user(fd)) {
        close(fd);
        return -3; /* PermissionDenied */
    }
    return fd;
}

/* Read one newline-terminated line up to max_bytes into a freshly malloc'd buffer. */
int64_t pluto_ipc_read_line(int32_t fd, uint8_t *out, uint64_t cap) {
    uint64_t total = 0;
    while (total < cap) {
        uint8_t ch = 0;
        ssize_t n = read(fd, &ch, 1);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -2; /* Unexpected EOF before newline */
        out[total++] = ch;
        if (ch == '\n') return (int64_t)total;
    }
    return -3; /* Line too long */
}

bool pluto_ipc_write_all(int32_t fd, const uint8_t *data, uint64_t len) {
    uint64_t sent = 0;
    while (sent < len) {
        ssize_t n = write(fd, data + sent, (size_t)(len - sent));
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        sent += (uint64_t)n;
    }
    return true;
}

bool pluto_ipc_peer_closed(int32_t fd) {
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN | POLLHUP;
    pfd.revents = 0;
    int r = poll(&pfd, 1, 0);
    if (r <= 0) return false;
    if (pfd.revents & (POLLHUP | POLLERR)) return true;
    if (pfd.revents & POLLIN) {
        uint8_t b = 0;
        ssize_t n = recv(fd, &b, 1, MSG_PEEK | MSG_DONTWAIT);
        if (n == 0) return true;
    }
    return false;
}

void pluto_ipc_close(int32_t fd) {
    if (fd >= 0) close(fd);
}

int32_t pluto_ipc_poll_two(int32_t fd_a, int32_t fd_b, int32_t timeout_ms) {
    struct pollfd pfds[2];
    pfds[0].fd = fd_a;
    pfds[0].events = POLLIN | POLLHUP | POLLERR;
    pfds[0].revents = 0;
    pfds[1].fd = fd_b;
    pfds[1].events = POLLIN | POLLHUP | POLLERR;
    pfds[1].revents = 0;
    int r = poll(pfds, 2, timeout_ms);
    if (r <= 0) return 0;
    int32_t mask = 0;
    if (pfds[0].revents) mask |= 1;
    if (pfds[1].revents) mask |= 2;
    return mask;
}

void pluto_ipc_unlink(const char *sock_path) {
    if (sock_path && sock_path[0]) unlink(sock_path);
}

/* Spawn detached Pluto browser binary (for `pluto --mcp` auto-start). */
bool pluto_spawn_detached_self(void) {
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) return false;
    exe[n] = '\0';
    const char *del = " (deleted)";
    size_t dlen = strlen(del);
    if ((size_t)n > dlen && strcmp(exe + n - dlen, del) == 0) {
        exe[n - dlen] = '\0';
    }
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        setsid();
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, 0);
            dup2(devnull, 1);
            dup2(devnull, 2);
            if (devnull > 2) close(devnull);
        }
        char *argv[] = { exe, NULL };
        execv(exe, argv);
        _exit(127);
    }
    return true;
}

uint64_t pluto_current_exe(uint8_t *out, uint64_t cap) {
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) return 0;
    exe[n] = '\0';
    uint64_t len = (uint64_t)n;
    if (out && cap > 0) memcpy(out, exe, len < cap ? len : cap);
    return len;
}

void pluto_exec_self(const char *exe_path) {
    char *argv[] = { (char *)exe_path, NULL };
    execv(exe_path, argv);
}

/* GLib GIOChannel watch so main GTK loop accepts IPC connections without threads blocking Blood! */
typedef void (*CbIpcConn)(uint64_t ctx, int32_t client_fd);
static CbIpcConn g_cb_ipc_conn = NULL;
static uint64_t g_ipc_ctx = 0;

static gboolean on_ipc_readable(GIOChannel *ch, GIOCondition cond, gpointer ud) {
    (void)ch; (void)cond;
    int32_t lfd = (int32_t)(intptr_t)ud;
    int32_t cfd = pluto_ipc_accept(lfd);
    if (cfd >= 0 && g_cb_ipc_conn) {
        g_cb_ipc_conn(g_ipc_ctx, cfd);
    }
    return G_SOURCE_CONTINUE;
}

uint32_t pluto_ipc_watch_listener(int32_t listen_fd, uint64_t ctx, CbIpcConn cb) {
    g_ipc_ctx = ctx;
    g_cb_ipc_conn = cb;
    GIOChannel *ch = g_io_channel_unix_new(listen_fd);
    guint id = g_io_add_watch(ch, G_IO_IN, on_ipc_readable, (gpointer)(intptr_t)listen_fd);
    g_io_channel_unref(ch);
    return (uint32_t)id;
}
