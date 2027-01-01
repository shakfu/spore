# Changes needed for psnd

psnd is a GPL-3.0 music editor. Its web UI (`--web`) uses mongoose, which is GPL-2.0-only or commercial, so the two licenses conflict. spore is MIT and could replace it. This document lists what spore needs first.

Method: code reading of spore at `c44d7b7` and of psnd's `source/core/loki/host_web.c`. The macOS results below were run. The Windows port was tested in CI only. Statements marked *inferred* need a test.

## Summary

| # | Change in spore | Needed for | Priority |
|---|---|---|---|
| 1 | Windows port of the core and `ws` modules | psnd's web UI on Windows | Required |
| 2 | None: psnd keeps its own token check | Requiring the token on every request | None |
| 3 | Packaging fixes | Vendoring spore in psnd | Small |

Decisions:

- The web UI works on macOS, Linux and Windows. psnd switches in one release for all three.
- Every request needs the token, including the page.

Proposed, not decided: spore stays local-only, and psnd drops `--web-host`.

### What psnd uses

- Modules: core and `ws`. Not `llm` or `realtime`.
- One thread. psnd calls `spore_poll(srv, 16)` from its editor loop.
- One WebSocket client, `/ws`. The server sends a full screen snapshot after each event.
- One embedded page and three embedded assets, to be merged into one page ([section 2](#token-on-every-request)). psnd removed its `/api/*` routes and `--web-root`, so it serves no files from disk.

A test server with `/` and `/ws` ran on macOS under ASan and UBSan with no reports. 100 key events, each answered with a 600 KB message, took 23 ms in total. A 3 MB client message arrived whole with `max_message` set to 8 MiB.

## 1. Windows port

### Scope

Port `server.c`, `ws.c` and the build. Leave out:

- **`static.c`.** psnd does not call `spore_serve_dir()`. A direct port would allow path traversal; [windows-static.md](windows-static.md) lists the rules it needs first. `tests/test_unit.c` calls `spore_serve_dir()`, so guard that test on Windows.
- **Unix sockets.** Windows 10 has `AF_UNIX`, but without ancillary data such as peer credentials ([announcement](https://devblogs.microsoft.com/commandline/af_unix-comes-to-windows/)). The uid check in `peer_allowed()` has no direct equivalent. `spore_new()` should fail with `ENOTSUP` when `unix_path` is set.
- **`llm`, `realtime`, `backends/` and the `spore` executable.** psnd does not use them. They add condition variables, worker threads and signal handling.

`gaps.md` suggests a peer check for named pipes. That is only needed for a Unix-socket replacement, which this scope omits.

`http.c`, `json.c`, `buf.c` and `sha1.c` include no POSIX headers. `ws.c` needs only atomics.

### Structure

Put the differences in one private header, `src/port.h`, over `#ifdef` blocks in `server.c`. The loop logic then stays identical on every platform. My estimate is 200-300 lines, mostly in that header.

Done in v0.3.0: `src/port.h` holds both sides, and `server.c` and `ws.c` use it. The Unix-socket code stays in `server.c` under `#ifdef`. Line numbers in this document refer to `c44d7b7`.

### Sockets and polling

| POSIX in `server.c` | Windows | Note |
|---|---|---|
| `int fd`, `-1`, `fd < 0` | `SOCKET`, `INVALID_SOCKET` | `SOCKET` is unsigned, so `fd < 0` is never true. Applies to `conn.fd`, `lfd` and every `accept()`/`socket()` result |
| `close(fd)` | `closesocket(fd)` | |
| `errno` after a socket call | `WSAGetLastError()` | `EAGAIN` becomes `WSAEWOULDBLOCK` |
| `errno` set by `spore_new()` | map the WSA code to `errno` | The header documents `errno`. Callers need at least `EADDRINUSE` and `EACCES` |
| `fcntl(O_NONBLOCK)` | `ioctlsocket(FIONBIO)` | |
| `FD_CLOEXEC` | `SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0)` | psnd starts child processes |
| `send`/`recv` with `size_t` | length is `int` | Clamp `recv` to `INT_MAX` and `send` to 64 KiB: Winsock accepts one large non-blocking send whole (32 MiB in the probe), so stall timeouts would not see it |
| `shutdown(fd, SHUT_WR)` | `shutdown(fd, SD_SEND)` | |
| `poll()` | `WSAPoll()` | See below |
| `SIGPIPE` handling | none | |
| none | `WSAStartup()` / `WSACleanup()` | Call in `spore_new()` / `spore_free()`. The calls are reference-counted |

#### `SO_REUSEADDR` must not be used

`listen_tcp()` sets `SO_REUSEADDR` (line 1163). On Windows this option lets another socket [forcibly bind the same port](https://learn.microsoft.com/en-us/windows/win32/winsock/using-so-reuseaddr-and-so-exclusiveaddruse). Another local process could then receive spore's connections, including the token. Set `SO_EXCLUSIVEADDRUSE` instead.

The cost: the port may stay unavailable after an exit while an accepted connection is still active. The same page advises `shutdown(SD_SEND)` and reading to EOF, which `start_drain()` already does.

#### `WSAPoll` and half-closed connections

This is the likeliest behaviour bug. `spore_poll()` closes a connection on `POLLHUP` when `POLLIN` was not requested (line 1074). After a client half-close, `c->eof` is set and `POLLIN` is no longer requested.

The [`WSAPoll` page](https://learn.microsoft.com/en-us/windows/win32/api/winsock2/nf-winsock2-wsapoll) lists a graceful disconnect by the peer as a status it reports, and defines `POLLHUP` as "disconnected or aborted". A half-close does raise `POLLHUP` again on each poll, even with no events requested. Two failures follow:

1. A handler that replies later loses its connection before the reply is sent.
2. If the close is merely suppressed, `WSAPoll` returns at once each time and the loop uses a full core.

Rule on Windows, whenever `POLLIN` is not requested (EOF seen, or input buffer full):

- nothing to write: pass `INVALID_SOCKET` for that entry, so it is not polled;
- something to write: request `POLLOUT`, ignore `POLLHUP`, and let `send()` report a dead peer;
- `POLLHUP` without `POLLOUT` (a half-closed client that reads slowly): skip the entry and retry the send every 10 ms, since polling would return at once.

`WSAPoll` ignores negative entries and sets their `revents` to `POLLNVAL`. `spore_poll()` tests only `POLLIN`, `POLLHUP` and `POLLERR`, so that is harmless. The same mechanism covers the unpolled listener at line 1036.

`test_half_close_still_answered` does not cover this. Its handlers reply in the same loop pass. `test_half_closed_client_gets_whole_reply` in `test_llm.py` covers a delayed reply, but needs the `llm` module. `test_late_reply_after_half_close` in `test_unit.c` covers it for the core, with an empty and a full input buffer. It also runs on Windows.

The rule must cover a full input buffer, not only `c->eof`. `WSAPoll` reports `POLLHUP` while data before the FIN is still unread, so line 1074 would close a connection whose client is waiting for a reply. The cost: a client that disconnects is noticed only when spore next writes, as on macOS.

`tests/win/probe_poll.c` checks this rule and the UDP wake-up below. It passed in CI on 2026-12-31 (`windows-2025-vs2026` image, MSVC 19.52). `POLLOUT` gave the same `revents` for a half-closed and a reset peer, so only `send()` can tell them apart.

#### Wake-up

`wake()`, `spore_stop()` and the drain in `spore_poll()` use a pipe. `WSAPoll` accepts only sockets, and Winsock has no `socketpair()`.

| Option | Assessment |
|---|---|
| UDP socket on `127.0.0.1:0`, connected to its own address | **Recommended.** One socket, few lines. A connected UDP socket receives only from its peer address, so other processes cannot wake the loop (confirmed by the probe) |
| TCP pair through a temporary listener | Another process can connect first. The code must compare the peer's port with its own |

`write(s->wake[1])` and `read(s->wake[0])` become `send()` and `recv()`. Behaviour is otherwise the same: a full buffer still guarantees a wake-up.

### Threads, atomics and time

| POSIX | Windows | Note |
|---|---|---|
| `pthread_mutex_t` in `spore_resp` | `SRWLOCK` | Needs no destroy call. It is not recursive. `finish()` unlocks before it calls `release()`, so that path does not lock twice |
| `_Thread_local` | `__declspec(thread)` | Safe on every MSVC version |
| `<stdatomic.h>` | see below | |
| `clock_gettime(CLOCK_MONOTONIC)` | `GetTickCount64()` | About 16 ms resolution. Every timeout is in seconds |
| `gmtime_r(&t, &tm)` | `gmtime_s(&tm, &t)` | The arguments are reversed |
| `strndup` | not in the CRT | Use `malloc` and `memcpy` |
| `strcasecmp`, `strncasecmp` | `_stricmp`, `_strnicmp` | |
| `ssize_t` | `SSIZE_T` or `long long` | |

Atomics: MSVC accepts `<stdatomic.h>` in C only with `/experimental:c11atomics`, from Visual Studio 2022 17.5 ([conformance table](https://learn.microsoft.com/en-us/cpp/overview/visual-cpp-language-conformance?view=msvc-170)).

- **Recommended:** a small `Interlocked*` wrapper in `port.h`. It needs six operations: init, load, store, exchange, fetch-sub and compare-exchange. All are on `int`.
- **Alternative:** require the flag. This is less code, but every project that compiles spore's sources must also set it.

Do not copy psnd's MSVC fallback. It defines `atomic_load` and `atomic_store` as plain volatile access and has no exchange or compare-exchange. `wake_pending`, `refs`, `ended` and `close_code` depend on those.

### `long` is 32-bit on Windows

`write_head()` takes `long clen` and treats a negative value as "streamed". `spore_reply()` casts its `size_t` length to `long` (line 266). A body of 2 GiB or more then becomes negative and is sent with chunked framing headers but no chunks. Use `long long` and `%lld`. `spore_serve_dir()` can reach this with a large file, once it is ported.

The other uses of `long` hold sizes bounded by `max_header`, `max_body` or `max_message`. They are safe at the default limits.

### Build and CI

- `CMakeLists.txt:82` links `m`, which MSVC does not have. Link it only when not on Windows, and link `ws2_32` there.
- Include `winsock2.h` before `windows.h`. Define `WIN32_LEAN_AND_MEAN`.
- Leave `static.c` out of `SPORE_CORE_SRC` on Windows.
- Default `SPORE_LLM`, `SPORE_REALTIME` and `SPORE_BUILD_EXAMPLES` to off on Windows.
- Add `windows-latest` to the CI matrix, using MSVC.

The integration tests start the `spore` executable, which this scope leaves out. Two ways to test:

1. **Recommended:** a small portable test server in `tests/` with the routes the HTTP and WebSocket tests use.
2. Port `examples/serve.c`, including its signal handling and threads.

`tests/fuzz/fuzz_conn.c` uses `socketpair(AF_UNIX)`. Skip it on Windows at first. The HTTP, JSON and WebSocket replay targets should build unchanged.

### Done when

All met in CI on 2026-12-31 (job `windows`).

- [x] Core and `ws` build with MSVC without the experimental flag.
- [x] Unit tests and the HTTP, JSON and WebSocket replays pass on `windows-latest`.
- [x] HTTP and WebSocket integration tests pass, except those for Unix sockets, signals and static files.
- [x] A reply sent from another thread after a half-close arrives. CPU use stays near zero while waiting.
- [x] A second server on the same port fails with `EADDRINUSE` or `EACCES`.
- [x] A write from another thread wakes a blocked `spore_poll(srv, -1)`.

## 2. Network access

psnd has `--web-host ADDR`, which can bind `0.0.0.0`. spore cannot do this by design ([design.md](design.md#local-only-by-construction)).

### Recommendation: keep the constraint

psnd should drop `--web-host` and document a tunnel:

```sh
ssh -L 8080:127.0.0.1:8080 studio-host     # then open the printed URL locally
```

Reasons specific to psnd:

- **A client can run code.** Key events sent over `/ws` drive the whole editor, which evaluates programs and writes any file the user can write.
- **There is no TLS.** Over plain HTTP, anyone on the network path can read the token and then control the editor.
- **The tunnel needs no change in spore.** The browser still sends `Host: localhost:8080`, which passes the Host check. The local and remote ports must match, because psnd would list exact origins.

[net-security.md](net-security.md#alternatives-considered) already rejects a bind-address field for the realtime case. psnd adds no reason to revisit that.

Behind a TLS proxy, spore's existing `hosts`, `origins` and `origins_only` settings are enough. psnd would need an option to pass the public name through.

### Token on every request

A browser cannot attach a header when it opens a page or loads `<script src>`. psnd therefore serves its page and xterm assets without a token today, and requires it only on `/ws`. The change is in psnd:

1. Inline the xterm JS and CSS into the embedded page. Two routes remain, `/` and `/ws`. The vendored files contain no `</script`, `</style` or `<!--`, so they need no escaping. `host_webview.cpp` already does this at run time; share that code.
2. Require the token on both. The user opens `/?token=...`; the page already passes the token to `/ws?token=...`.
3. Leave `spore_config.token` unset. Check the token in both handlers with `spore_query_get()`, before `spore_ws_accept()`. Keep the constant-time comparison.
4. Set `origins` to `http://localhost:PORT` and `http://127.0.0.1:PORT`, and set `origins_only`. By default spore accepts any loopback origin, including other local servers.
5. Send `Cache-Control: no-store` and `Referrer-Policy: no-referrer` with the page.

The cost: the browser may keep the URL, with its token, in its history. The token changes each session, so it is useless after psnd exits.

Alternatives:

- **Exchange the token for a cookie.** The browser would send the cookie to every server on `localhost`, because cookies ignore the port. It is needed only if the page loads separate files.
- **A public page that reads `#token=`.** The fragment is never sent to the server, but the page itself is then unprotected.

Tests in psnd: `/` and `/ws` without a token, or with a wrong one, are refused; `/ws` with a valid token and a foreign `Origin` is refused.

### Separate bug: `spore serve` cannot load a page when a token is set

psnd does not depend on this. `check()` requires the token on every request, before routing (line 635). So the page that should read `#token=` is itself refused.

Reproduced with `spore serve --path www --api-key-file key`:

```
open http://localhost:18081/#token=e2c9...
GET /                              401
GET /index.html                    401
GET / with Authorization: Bearer   200
```

One fix is `spore_route_public()`: a route served without the token, with the Host and Origin checks still applied. Its rules:

- The first route that matches path and method decides, as in `dispatch()`. A public route registered after a matching private one must not open it.
- No match without a token gets 401, not 404 or 405.
- A public catch-all, such as the static directory in `spore serve`, matches every unknown path. Those paths then get 404 while private routes get 401, so a client can probe for routes. Accept and document this, or make only listed files public.

### If spore ever listens on other addresses

This is not recommended. If the decision changes, these conditions keep an unsafe setup from starting by mistake:

- A new field, `const char *bind_addr`, takes a numeric address only. NULL keeps loopback.
- `spore_new()` fails with `EINVAL` when `bind_addr` is not loopback, unless `token`, `hosts` and `origins_only` are all set.
- `peer_allowed()` skips the loopback test only in that mode.
- `test_not_reachable_on_other_interfaces` stays for the default configuration.
- The README states that the token and all traffic are readable on the network.

It also brings back work the constraint avoids: TLS, limits per client address, and slow-client defences beyond 64 connections and a 30 s deadline.

**Alternative:** accept a listening socket that the embedder created (`int listen_fd`). spore then has no address setting, and the embedder decides visibly to leave loopback. The same `token`, `hosts` and `origins_only` conditions should apply. It would also support systemd socket activation.

## 3. Packaging

- **Install rules (done in v0.3.0).** `SPORE_INSTALL` defaults to off in a subproject, so `make install` in psnd does not install spore.
- **CMake version.** spore requires 3.21 and psnd requires 3.18. psnd can raise its minimum or compile the core and `ws` sources directly (seven files, or six without `static.c`, plus `internal.h` and `port.h`), as it does with mongoose.
- **Headers (done in v0.3.0).** The core and `ws` sources need only `spore.h`, `spore_json.h` and `spore_ws.h`. No macro is needed to compile them directly.
- **Random bytes.** psnd gets its token from mongoose's `mg_random()`. `spore token` reads `/dev/urandom` in `examples/spore.c`, outside the library. A `spore_random(void *buf, size_t len)` that fails without a secure source would serve both. On Windows it would call `BCryptGenRandom()`. This is optional; psnd can write its own.
- **Release.** psnd should vendor a tagged version, since the API may change in any 0.x release.

## Order

1. spore: tag a release with section 1 and the packaging changes, both done.
2. psnd: move to spore on a branch. Development on macOS and Linux can start now, against v0.3.0.
3. psnd: test the branch on all three platforms, remove mongoose, and release.

One release avoids a version without the web UI on Windows. The cost: any psnd release with the web UI before step 3 still contains mongoose, and the license conflict.

## Open questions

- Does anyone use psnd's `--web-host`? If so, is an SSH tunnel acceptable to them?
- Must `spore` itself run on Windows, or only the library? The second is much less work.
- Should psnd publish releases before step 3? If so, should they leave out the web UI?
- Should `spore serve` make static files public by default, or only with a flag?
