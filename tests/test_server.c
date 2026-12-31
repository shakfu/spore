/* The core and ws server the HTTP and WebSocket tests need, without POSIX
 * calls, so they also run on Windows. Takes a subset of `spore serve`'s
 * options and prints the same first line. Each byte on stdin acts as a stop
 * signal, and so does its end.
 * SPDX-License-Identifier: MIT */
#include "port.h"

#include "spore.h"
#ifdef SPORE_WITH_WS
#include "spore_ws.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- threads ------------------------------------------------------------ */

typedef struct {
    void (*fn)(void *);
    void *arg;
} thread_start;

static void run_start(void *p) {
    thread_start t = *(thread_start *)p;
    free(p);
    t.fn(t.arg);
}

#ifdef _WIN32
static DWORD WINAPI thread_main(LPVOID p) {
    run_start(p);
    return 0;
}
static int spawn(void *p) {
    HANDLE h = CreateThread(NULL, 0, thread_main, p, 0, NULL);
    if (!h) return -1;
    CloseHandle(h);
    return 0;
}
static void sleep_ms(long ms) { Sleep((DWORD)ms); }
#else
static void *thread_main(void *p) {
    run_start(p);
    return NULL;
}
static int spawn(void *p) {
    pthread_t t;
    if (pthread_create(&t, NULL, thread_main, p)) return -1;
    pthread_detach(t);
    return 0;
}
static void sleep_ms(long ms) {
    nanosleep(&(struct timespec){ms / 1000, (ms % 1000) * 1000000}, NULL);
}
#endif

static void start(void (*fn)(void *), void *arg) {
    thread_start *t = malloc(sizeof *t);
    if (t) *t = (thread_start){fn, arg};
    if (!t || spawn(t)) {
        fprintf(stderr, "test_server: cannot start a thread\n");
        exit(1);
    }
}

/* ---- routes ------------------------------------------------------------- */

static long query_long(spore_req *req, const char *key, long dflt) {
    char v[32];
    return spore_query_get(req, key, v, sizeof v) > 0 ? atol(v) : dflt;
}

static void on_health(spore_req *req, spore_resp *resp, void *ud) {
    (void)req, (void)ud;
    spore_reply(resp, 200, "application/json", "{\"status\":\"ok\"}", 15);
}

static void on_echo(spore_req *req, spore_resp *resp, void *ud) {
    (void)ud;
    spore_str ct = spore_header_get(req, "Content-Type");
    char type[128] = "application/octet-stream";
    if (ct.ptr && ct.len < sizeof type) {
        memcpy(type, ct.ptr, ct.len);
        type[ct.len] = '\0';
    }
    spore_reply(resp, 200, type, req->body, req->body_len);
}

typedef struct {
    spore_resp *resp;
    long ms, size;
} late_job;

static void late_thread(void *arg) {
    late_job *j = arg;
    sleep_ms(j->ms);
    char *body = calloc(1, (size_t)j->size + 1);
    if (body) spore_reply(j->resp, 200, "text/plain", body, (size_t)j->size);
    else spore_reply(j->resp, 500, "text/plain", "", 0);
    free(body);
    free(j);
}

/* /late?ms=N&size=N: `size` zero bytes, sent by another thread after `ms`. */
static void on_late(spore_req *req, spore_resp *resp, void *ud) {
    (void)ud;
    late_job *j = malloc(sizeof *j);
    if (!j) {
        spore_reply(resp, 500, "text/plain", "", 0);
        return;
    }
    *j = (late_job){resp, query_long(req, "ms", 0), query_long(req, "size", 4)};
    start(late_thread, j);
}

#ifdef SPORE_WITH_WS
static void echo_message(spore_ws *ws, int type, char *data, size_t len,
                         void *ud) {
    (void)ud;
    spore_ws_send(ws, type, data, len);
}

static void echo_close(spore_ws *ws, int code, void *ud) {
    (void)code, (void)ud;
    spore_ws_release(ws);
}

/* `ud` names the subprotocol. */
static void on_ws_echo(spore_req *req, spore_resp *resp, void *ud) {
    spore_ws_config cfg = {.on_message = echo_message, .on_close = echo_close,
                           .protocol = ud};
    spore_ws_accept(req, resp, &cfg, NULL);
}

/* As /ws/stream in examples/serve.c, but waits by sleeping. */
typedef struct {
    spore_ws *ws;
    long frames, size, max_pending, wait;
    spore__atomic drained, closed, refs;
} stream_job;

static void stream_unref(stream_job *j) {
    if (spore__atomic_sub(&j->refs, 1) == 1) free(j);
}

static void stream_drain(spore_ws *ws, void *ud) {
    (void)ws;
    spore__atomic_store(&((stream_job *)ud)->drained, 1);
}

static void stream_close(spore_ws *ws, int code, void *ud) {
    (void)ws, (void)code;
    spore__atomic_store(&((stream_job *)ud)->closed, 1);
    stream_unref(ud);
}

static void stream_thread(void *arg) {
    stream_job *j = arg;
    char *buf = malloc((size_t)j->size + 1);
    long sent = 0, dropped = 0, waits = 0;
    for (long i = 0; buf && i < j->frames; i++) {
        int full = j->max_pending &&
                   spore_ws_pending(j->ws) > (size_t)j->max_pending;
        if (full && !j->wait) {
            dropped++;
            continue;
        }
        if (full) {
            waits++;
            while (!spore__atomic_exchange(&j->drained, 0) &&
                   !spore__atomic_load(&j->closed))
                sleep_ms(1);
        }
        memset(buf, (int)(i & 0xFF), (size_t)j->size);
        if (spore_ws_send(j->ws, SPORE_WS_BINARY, buf, (size_t)j->size)) break;
        sent++;
    }
    char s[96];
    int n = snprintf(s, sizeof s, "{\"sent\":%ld,\"dropped\":%ld", sent, dropped);
    n += snprintf(s + n, sizeof s - (size_t)n, j->wait ? ",\"waits\":%ld}" : "}",
                  waits);
    spore_ws_send(j->ws, SPORE_WS_TEXT, s, (size_t)n);
    spore_ws_close(j->ws, 1000, "done");
    spore_ws_release(j->ws);
    free(buf);
    stream_unref(j);
}

static void on_ws_stream(spore_req *req, spore_resp *resp, void *ud) {
    (void)ud;
    stream_job *j = calloc(1, sizeof *j);
    if (!j) {
        spore_reply(resp, 500, "text/plain", "", 0);
        return;
    }
    j->frames = query_long(req, "frames", 100);
    j->size = query_long(req, "size", 640);
    j->max_pending = query_long(req, "max_pending", 0);
    j->wait = query_long(req, "wait", 0);
    spore__atomic_init(&j->refs, 2); /* thread + on_close */
    spore_ws_config cfg = {.on_close = stream_close, .on_drain = stream_drain,
                           .drain_at = (size_t)j->max_pending};
    if (!(j->ws = spore_ws_accept(req, resp, &cfg, j))) {
        free(j);
        return;
    }
    start(stream_thread, j);
}
#endif

/* ---- main --------------------------------------------------------------- */

static void on_access(const spore_access *a, void *ud) {
    (void)ud;
    fprintf(stderr, "spore: %.*s %.*s %d %llu %lldms%s%s%s\n",
            (int)a->method.len, a->method.ptr ? a->method.ptr : "",
            (int)a->target.len, a->target.ptr ? a->target.ptr : "", a->status,
            (unsigned long long)a->bytes, (long long)a->ms,
            a->aborted ? " aborted" : "", a->reason ? " " : "",
            a->reason ? a->reason : "");
}

static void stdin_thread(void *srv) {
    while (getchar() != EOF) spore_stop(srv);
    spore_stop(srv);
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "modules")) {
#ifdef SPORE_WITH_WS
        puts("ws");
#endif
        return 0;
    }
    spore_config cfg = {0};
    const char *origins[16] = {0}, *hosts[16] = {0};
    size_t n_origins = 0, n_hosts = 0;
    int grace_ms = 5000;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--ipv6")) cfg.ipv6 = 1;
        else if (!strcmp(a, "--log")) cfg.log = on_access;
        else if (!strcmp(a, "--origins-only")) cfg.origins_only = 1;
        else if (i + 1 == argc) goto usage;
        else if (!strcmp(a, "--port")) cfg.port = (uint16_t)atoi(argv[++i]);
        else if (!strcmp(a, "--unix")) cfg.unix_path = argv[++i];
        else if (!strcmp(a, "--api-key")) cfg.token = argv[++i];
        else if (!strcmp(a, "--idle-ms")) cfg.idle_ms = atoi(argv[++i]);
        else if (!strcmp(a, "--request-ms")) cfg.request_ms = atoi(argv[++i]);
        else if (!strcmp(a, "--grace-ms")) grace_ms = atoi(argv[++i]);
        else if (!strcmp(a, "--origin") && n_origins < 15)
            origins[n_origins++] = argv[++i];
        else if (!strcmp(a, "--allow-host") && n_hosts < 15)
            hosts[n_hosts++] = argv[++i];
        else goto usage;
    }
    cfg.origins = origins;
    if (n_hosts) cfg.hosts = hosts;

    spore_server *srv = spore_new(&cfg);
    if (!srv) {
        int e = errno;
        const char *name = e == EADDRINUSE ? "EADDRINUSE"
                         : e == EACCES     ? "EACCES"
                         : e == ENOTSUP    ? "ENOTSUP" : "";
        fprintf(stderr, "spore: %s %s\n", name, strerror(e));
        return 1;
    }
    int err = spore_route(srv, "GET", "/health", on_health, NULL) ||
              spore_route(srv, "POST", "/echo", on_echo, NULL) ||
              spore_route(srv, "GET", "/late", on_late, NULL);
#ifdef SPORE_WITH_WS
    static char echo[] = "echo", duplex[] = "duplex";
    err |= spore_route(srv, "GET", "/ws/echo", on_ws_echo, echo) ||
           spore_route(srv, "GET", "/ws/duplex", on_ws_echo, duplex) ||
           spore_route(srv, "GET", "/ws/stream", on_ws_stream, NULL);
#endif
    if (err) return 1;
    if (cfg.unix_path) printf("spore listening on unix:%s\n", cfg.unix_path);
    else printf("spore listening on http://%s:%u\n",
                cfg.ipv6 ? "[::1]" : "127.0.0.1", spore_port(srv));
    fflush(stdout);
    start(stdin_thread, srv);
    int rc = spore_run(srv);
    if (!rc) spore_shutdown(srv, grace_ms);
    /* Not exit(): it waits for the stdin lock, which stdin_thread holds. That
     * thread and running jobs may still use srv, so it is not freed. */
    _Exit(rc ? 1 : 0);
usage:
    fprintf(stderr, "test_server: bad option %s\n", argv[argc - 1]);
    return 2;
}
