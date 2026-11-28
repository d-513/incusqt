// incusqt-admin-helper: runs as root via pkexec.
//
// It never creates files and never proxies data. It connects back to a socket
// the GUI is listening on, checks that the peer really is the user who was
// authorised by polkit, and then, for every byte received, connects to the
// privileged Incus socket and passes that file descriptor back (SCM_RIGHTS).
// When the GUI goes away the control socket closes and the helper exits.
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static int connectUnix(const char *path)
{
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(addr.sun_path))
        return -1;
    strcpy(addr.sun_path, path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    if (connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int connectIncus()
{
    static const char *paths[] = {"/var/lib/incus/unix.socket", "/run/incus/unix.socket"};
    for (const char *p : paths) {
        int fd = connectUnix(p);
        if (fd >= 0)
            return fd;
    }
    return -1;
}

static bool sendReply(int ctrl, char status, int fd)
{
    msghdr msg{};
    iovec iov{&status, 1};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    char buf[CMSG_SPACE(sizeof(int))] = {};
    if (fd >= 0) {
        msg.msg_control = buf;
        msg.msg_controllen = sizeof(buf);
        cmsghdr *c = CMSG_FIRSTHDR(&msg);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c), &fd, sizeof(int));
    }
    return sendmsg(ctrl, &msg, MSG_NOSIGNAL) == 1;
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: incusqt-admin-helper <control-socket>\n");
        return 2;
    }
    if (geteuid() != 0) {
        fprintf(stderr, "incusqt-admin-helper must be started through pkexec\n");
        return 2;
    }
    const char *uidEnv = getenv("PKEXEC_UID");
    if (!uidEnv) {
        fprintf(stderr, "PKEXEC_UID is not set; refusing to run outside pkexec\n");
        return 2;
    }
    char *end = nullptr;
    const unsigned long wantUid = strtoul(uidEnv, &end, 10);
    if (!end || *end) {
        fprintf(stderr, "bad PKEXEC_UID\n");
        return 2;
    }

    int ctrl = connectUnix(argv[1]);
    if (ctrl < 0) {
        fprintf(stderr, "cannot connect to control socket: %s\n", strerror(errno));
        return 1;
    }
    ucred cred{};
    socklen_t len = sizeof(cred);
    if (getsockopt(ctrl, SOL_SOCKET, SO_PEERCRED, &cred, &len) < 0 || cred.uid != wantUid) {
        fprintf(stderr, "control socket is not owned by the authorised user\n");
        return 1;
    }

    for (;;) {
        char c;
        ssize_t n = read(ctrl, &c, 1);
        if (n == 0)
            return 0;
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return 1;
        }
        int fd = connectIncus();
        bool ok = sendReply(ctrl, fd >= 0 ? 'k' : 'e', fd);
        if (fd >= 0)
            close(fd);
        if (!ok)
            return 1;
    }
}
