/* Socket behaviour the Windows port relies on; see docs/dev/psnd.md.
 * SPDX-License-Identifier: MIT
 *
 * "observe" lines record what the platform does. "PASS"/"FAIL" lines are
 * conditions the planned design needs; any FAIL exits with status 1. Also
 * builds on POSIX, to check the program itself. */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET sock;
typedef WSAPOLLFD pfd;
#define do_poll(p, n, ms) WSAPoll(p, n, ms)
#define sock_err() WSAGetLastError()
#define SHUT_WR SD_SEND
#define SEND_FLAGS 0
static long long now_ms(void) { return (long long)GetTickCount64(); }
static void wait_ms(int ms) { Sleep((DWORD)ms); }
static int set_nonblock(sock s) {
    u_long on = 1;
    return ioctlsocket(s, FIONBIO, &on);
}
#else
#define _DEFAULT_SOURCE
#define _DARWIN_C_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
typedef int sock;
typedef struct pollfd pfd;
#define INVALID_SOCKET (-1)
#define do_poll(p, n, ms) poll(p, n, ms)
#define sock_err() errno
#define closesocket close
#define SEND_FLAGS 0
static long long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static void wait_ms(int ms) { poll(NULL, 0, ms); }
static int set_nonblock(sock s) { return fcntl(s, F_SETFL, O_NONBLOCK); }
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WAIT = 300, SLACK = 100 }; /* ms; GetTickCount64 steps by about 16 */

static int failures;

static void check(int ok, const char *what) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    failures += !ok;
}

/* A broken setup says nothing about the platform: stop. */
static void need(int ok, const char *what) {
    if (ok) return;
    printf("SETUP FAILED  %s (error %d)\n", what, sock_err());
    exit(2);
}

/* Poll once, print the result, and return the elapsed milliseconds. */
static long long observe(const char *what, pfd *p, int n, int ms, int *ret) {
    long long t = now_ms();
    *ret = do_poll(p, (unsigned)n, ms);
    int err = *ret < 0 ? sock_err() : 0;
    t = now_ms() - t;
    int re = p[n - 1].revents;
    printf("observe  %s: ret=%d err=%d after %lld ms, revents=0x%x%s%s%s%s%s\n",
           what, *ret, err, t, (unsigned)re, re & POLLIN ? " IN" : "",
           re & POLLOUT ? " OUT" : "", re & POLLHUP ? " HUP" : "",
           re & POLLERR ? " ERR" : "", re & POLLNVAL ? " NVAL" : "");
    return t;
}

static struct sockaddr_in loopback(void) {
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return a;
}

static void tcp_pair(sock *srv, sock *cli) {
    struct sockaddr_in a = loopback();
    socklen_t len = sizeof a;
    sock l = socket(AF_INET, SOCK_STREAM, 0);
    need(l != INVALID_SOCKET, "socket");
    need(!bind(l, (struct sockaddr *)&a, sizeof a) && !listen(l, 1), "listen");
    need(!getsockname(l, (struct sockaddr *)&a, &len), "getsockname");
    *cli = socket(AF_INET, SOCK_STREAM, 0);
    need(*cli != INVALID_SOCKET, "socket");
    need(!connect(*cli, (struct sockaddr *)&a, sizeof a), "connect");
    *srv = accept(l, NULL, NULL);
    need(*srv != INVALID_SOCKET, "accept");
    closesocket(l);
}

static sock udp_self(struct sockaddr_in *a) {
    socklen_t len = sizeof *a;
    sock s = socket(AF_INET, SOCK_DGRAM, 0);
    need(s != INVALID_SOCKET, "udp socket");
    *a = loopback();
    need(!bind(s, (struct sockaddr *)a, sizeof *a), "udp bind");
    need(!getsockname(s, (struct sockaddr *)a, &len), "udp getsockname");
    need(!connect(s, (struct sockaddr *)a, sizeof *a), "udp self-connect");
    need(!set_nonblock(s), "udp nonblocking");
    return s;
}

static void half_close(void) {
    puts("\n-- client half-close, reply sent later");
    sock srv, cli, wake;
    struct sockaddr_in a;
    char buf[16];
    int ret;
    tcp_pair(&srv, &cli);
    wake = udp_self(&a);
    need(send(cli, "req", 3, SEND_FLAGS) == 3, "send");
    need(!shutdown(cli, SHUT_WR), "shutdown");

    pfd p = {srv, POLLIN, 0};
    observe("request and FIN, POLLIN", &p, 1, 2000, &ret);
    check(ret == 1 && (p.revents & (POLLIN | POLLHUP)), "input is reported");
    check(recv(srv, buf, sizeof buf, 0) == 3, "request is read");
    p.revents = 0;
    observe("FIN only, POLLIN", &p, 1, 2000, &ret);
    check(ret == 1 && (p.revents & (POLLIN | POLLHUP)), "EOF is reported");
    check(recv(srv, buf, sizeof buf, 0) == 0, "recv returns EOF");

    /* spore_poll() closes the connection if this reports POLLHUP. */
    for (int i = 0; i < 2; i++) {
        p = (pfd){srv, 0, 0};
        observe("after EOF, no events requested", &p, 1, WAIT, &ret);
    }

    /* Planned: do not poll the connection until there is output. */
    pfd two[2] = {{wake, POLLIN, 0}, {INVALID_SOCKET, 0, 0}};
    long long ms = observe("after EOF, entry skipped", two, 2, WAIT, &ret);
    check(ret >= 0 && ms >= WAIT - SLACK, "a skipped entry does not end the wait");
    check(!(two[1].revents & (POLLIN | POLLHUP | POLLERR)),
          "a skipped entry reports nothing spore_poll() acts on");
    two[0].revents = two[1].revents = 0;
    need(send(wake, "x", 1, 0) == 1, "wake send");
    observe("entry skipped, wake pending", two, 2, 2000, &ret);
    check(ret >= 1 && (two[0].revents & POLLIN), "wake-up works beside a skipped entry");

    p = (pfd){srv, POLLOUT, 0};
    observe("after EOF, POLLOUT", &p, 1, 2000, &ret);
    check(ret == 1 && (p.revents & POLLOUT), "socket is writable after EOF");
    check(send(srv, "reply", 5, SEND_FLAGS) == 5, "late reply is accepted");
    pfd q = {cli, POLLIN, 0};
    check(do_poll(&q, 1, 2000) == 1 && recv(cli, buf, sizeof buf, 0) == 5,
          "client receives the late reply");
    closesocket(srv);
    closesocket(cli);
    closesocket(wake);
}

/* spore retries a blocked send on a timer if this returns at once. */
static void blocked_output(void) {
    puts("\n-- client half-closes and stops reading");
    static char block[65536];
    sock srv, cli;
    char buf[16];
    int ret;
    tcp_pair(&srv, &cli);
    need(!shutdown(cli, SHUT_WR), "shutdown");
    need(recv(srv, buf, sizeof buf, 0) == 0, "recv EOF");
    need(!set_nonblock(srv), "nonblocking");
    for (int idle = 0; idle < 5;) { /* until the buffers stay full */
        if (send(srv, block, sizeof block, SEND_FLAGS) > 0) idle = 0;
        else idle++, wait_ms(20);
    }
    pfd p = {srv, POLLOUT, 0};
    observe("output blocked, POLLOUT", &p, 1, WAIT, &ret);
    closesocket(srv);
    closesocket(cli);
}

/* Why port.h caps the size of one send. */
static void large_send(void) {
    enum { LARGE = 32 << 20 };
    puts("\n-- one large non-blocking send to a client that does not read");
    sock srv, cli;
    char *data = calloc(1, LARGE);
    need(data != NULL, "calloc");
    tcp_pair(&srv, &cli);
    need(!set_nonblock(srv), "nonblocking");
    long n = (long)send(srv, data, LARGE, SEND_FLAGS);
    printf("observe  send() of %d bytes returned %ld\n", (int)LARGE, n);
    free(data);
    closesocket(srv);
    closesocket(cli);
}

static void dead_peer(void) {
    puts("\n-- client resets after half-close");
    sock srv, cli;
    char buf[16];
    int ret, failed = 0;
    tcp_pair(&srv, &cli);
    need(!shutdown(cli, SHUT_WR), "shutdown");
    need(recv(srv, buf, sizeof buf, 0) == 0, "recv EOF");
    struct linger lg = {1, 0};
    need(!setsockopt(cli, SOL_SOCKET, SO_LINGER, (const char *)&lg, sizeof lg),
         "SO_LINGER");
    closesocket(cli);
    need(!set_nonblock(srv), "nonblocking");
    pfd p = {srv, POLLOUT, 0};
    observe("after reset, POLLOUT", &p, 1, 2000, &ret);
    check(ret == 1, "a dead peer ends the wait");
    /* POLLHUP is to be ignored here, so send() must report the failure. */
    for (int i = 0; i < 20 && !failed; i++) {
        failed = send(srv, "x", 1, SEND_FLAGS) < 0;
        p = (pfd){srv, 0, 0};
        if (!failed) do_poll(&p, 1, 10);
    }
    check(failed, "send() reports a dead peer");
    closesocket(srv);
}

static void udp_wake(void) {
    puts("\n-- wake-up through a self-connected UDP socket");
    struct sockaddr_in a;
    char buf[16];
    int ret, sent = 0, got = 0;
    sock s = udp_self(&a);
    pfd p = {s, POLLIN, 0};
    long long ms = observe("idle", &p, 1, WAIT, &ret);
    check(ret == 0 && ms >= WAIT - SLACK, "idle socket does not wake the loop");

    sock other = socket(AF_INET, SOCK_DGRAM, 0);
    need(other != INVALID_SOCKET, "second udp socket");
    need(sendto(other, "x", 1, 0, (struct sockaddr *)&a, sizeof a) == 1, "sendto");
    p.revents = 0;
    observe("datagram from another socket", &p, 1, WAIT, &ret);
    check(ret == 0, "other sockets cannot wake the loop");

    while (sent < 100000 && send(s, "x", 1, 0) == 1) sent++;
    printf("observe  %d sends before %s\n", sent,
           sent == 100000 ? "the limit of this test" : "send() failed");
    p.revents = 0;
    observe("buffer filled", &p, 1, 2000, &ret);
    check(ret == 1 && (p.revents & POLLIN), "a full buffer still wakes the loop");
    while (recv(s, buf, sizeof buf, 0) > 0) got++;
    printf("observe  %d datagrams read\n", got);
    p.revents = 0;
    observe("drained", &p, 1, WAIT, &ret);
    check(ret == 0, "drained socket is quiet");
    check(send(s, "x", 1, 0) == 1 && do_poll(&p, 1, 2000) == 1,
          "wake-up works again after a full buffer");
    closesocket(other);
    closesocket(s);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
#ifdef _WIN32
    WSADATA wd;
    if (WSAStartup(MAKEWORD(2, 2), &wd)) return 2;
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    half_close();
    blocked_output();
    large_send();
    dead_peer();
    udp_wake();
#ifdef _WIN32
    WSACleanup();
#endif
    printf("\n%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
