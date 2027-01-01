# spore

A minimal HTTP/1.1 server in C11 that only serves the local machine. It includes an optional OpenAI-compatible API layer, so it can stand in for `llama-server`.

- MIT licensed, written from public specifications. See [PROVENANCE.md](PROVENANCE.md).

- Linux, macOS and BSD. On Windows (MSVC), the core and `ws` only, without static files and Unix sockets. No dependencies beyond libc and pthreads, or Winsock.

- 6,100 lines of C in `src/` (2,800 in the core) plus 500 lines of headers. The `spore` executable has 105 KB of code with every module (41 KB core only, `MinSizeRel`) and runs in 2 MB RSS.

## Scope

spore can only listen on loopback (`127.0.0.1` or `::1`) or on a Unix socket. There is no address parameter, so the listener cannot be bound elsewhere by configuration. A forwarder on the same host still exposes it: `ssh -L`, `socat` or a reverse proxy connects from loopback and passes the peer check. Then only the token authenticates remote clients. See [docs/dev/net-security.md](docs/dev/net-security.md).

## Security

### Approach

Binding to loopback stops remote hosts. It does not stop a web page in the user's browser, which is a local server's main attacker, or other users of the machine. So every request passes these checks before routing, and a handler cannot skip them:

| Check | Blocks |
|---|---|
| `Host` must be `localhost`, `*.localhost`, `127.0.0.1`, `[::1]` or listed in `spore_config.hosts`. Checked on TCP, and on a Unix socket when `hosts` is set | DNS rebinding |
| `Origin`, if present, must be listed in `spore_config.origins`, or be a loopback origin unless `origins_only` is set | cross-site requests (CSRF) |
| Without `Origin`, `Sec-Fetch-Site: cross-site` is refused unless the request is a GET navigation | cross-site `<img>`/`<script>` loads, which send no `Origin` |
| Optional `Authorization: Bearer <token>`, compared in constant time | other local users and processes |
| Unix socket peers must have the server's effective uid; the socket is mode `0600` | other local users |
| TCP peers must have a loopback address | defence in depth |

CORS preflights from allowed origins are answered automatically. TLS is not supported: loopback traffic never leaves the host.

Loopback origins are allowed by default so a UI dev server on another port works without configuration. That also admits pages from every other local server. A deployment that knows its UI origin sets `origins_only` (`spore serve --origins-only --origin ...`).

Which transport to use:

| Client | Transport |
|---|---|
| Non-browser process on the host | Unix socket. The kernel checks the peer uid; a token adds nothing |
| Browser | TCP with a token |
| Anything behind a forwarder or proxy | TCP with a token |
| Any client, single-user host, no forwarder | TCP without a token is acceptable. Any local process can connect |

`spore token PATH` writes a random 32-byte key to `PATH` with mode `0600`. `spore serve --api-key-file PATH` reads it and prints `http://localhost:<port>/#token=<key>`. Browsers never send the fragment to a server, so it appears in no log or `Referer`. A page reads it and sends `Authorization: Bearer`. To serve such a page with `--path`, add `--public-path`: it serves every file there without the key, and anyone who can connect can read them. `--api-key KEY` also works, but other users can read `KEY` with `ps`. A program that starts `spore serve` can pass the key in the environment variable `LLAMA_API_KEY`, which other users cannot read.

Not covered:

- processes of the same user, which can read the token file and the server's memory;

- what a handler does with a request: paths, commands and SQL built from input are the application's to check;

- repeated token guesses, which are not limited. A random 32-byte token makes guessing impractical; a short one does not.

To report a vulnerability, see [SECURITY.md](SECURITY.md).

### Do

- **Set a token on TCP** if other users share the machine, or if anything forwards to the port.

- **Generate the token** with `spore token`, or with `spore_random()` in your own program.

- **Set `origins_only` and list exact origins** when you know the UI's address.

- **Use a Unix socket** for clients that are not browsers.

- **Keep `GET` handlers free of side effects.** A link on any website can open a `GET` URL here: navigation is allowed and sends no `Origin`. Without a token, the handler runs.

- **Check the token yourself on every sensitive route** if you leave `spore_config.token` unset. Compare in constant time, and check before `spore_ws_accept()`.

### Don't

- **Don't forward the port to a network without a token and TLS.** For one remote user, `ssh -L` provides the encryption.

- **Don't rewrite `Host` to `localhost` in a proxy.** That disables the DNS rebinding check.

- **Don't pass the key with `--api-key` on a shared machine.** Use `--api-key-file` or `LLAMA_API_KEY`.

- **Don't put the token in a cookie.** Browsers send cookies to every port on `localhost`, so other local servers receive it.

- **Don't put the token in a page's query string.** It can reach logs and the `Referer` header. Use the fragment, as `spore serve` does.

- **Don't serve a directory that holds private files.** Names starting with `.` are refused, but symlinks are followed, also out of the directory.

### Behind a reverse proxy

The proxy passes the client's `Host` unchanged, and spore accepts the public name through `--allow-host`. spore's Host check then still rejects DNS rebinding through the proxy. An nginx example:

```nginx
map $http_upgrade $connection_upgrade { default upgrade; '' close; }

server {
    listen 443 ssl;
    server_name spore.example.com;
    ssl_certificate     /etc/ssl/spore.pem;
    ssl_certificate_key /etc/ssl/spore.key;

    location / {
        proxy_pass http://127.0.0.1:8080;
        proxy_http_version 1.1;
        proxy_set_header Host $host;
        proxy_set_header Upgrade $http_upgrade;
        proxy_set_header Connection $connection_upgrade;
        proxy_buffering off;      # stream SSE as it is produced
        proxy_read_timeout 1h;    # long-lived WebSockets
    }
}
```

```sh
spore token ~/.spore-token
spore serve --port 8080 --api-key-file ~/.spore-token \
    --allow-host spore.example.com --origins-only --origin https://spore.example.com
```

- **Require the token.** Every remote client arrives from the proxy's loopback address.

- **Allow the public origin** with `--origin`. Browsers send `Origin` on POST requests and WebSocket upgrades, same-origin ones included. `--origins-only` drops the loopback origins, which mean nothing to a remote browser.

- **Use TCP, not the Unix socket.** nginx runs as another user, so the uid check rejects it.

The configuration has not been run against nginx in this repository's tests.

## Download

[Releases](https://github.com/shakfu/spore/releases) have prebuilt archives for Linux (x64), macOS (arm64) and Windows (x64), from 0.3.0 on. Each holds the static library, the headers, a CMake package and, from 0.4.0 on, a pkg-config file. Linux and macOS also get `bin/spore`, with every module but no engines: without them, chat and realtime answer from test backends. The Windows library has the core and `ws` only, and links with MSVC.

## Build and test

spore builds with CMake 3.21 or later. The `Makefile` is a thin frontend to `cmake` and `ctest`.

Modules are chosen at compile time. The core is always built. Each module adds only its own objects to `libspore.a`:

| Module | CMake option | Adds | Needs | `spore` code size |
|---|---|---|---|---|
| core | - | HTTP/1.1, access policy, static files, JSON | - | 41 KB |
| `ws` | `SPORE_WS` | WebSocket (`spore_ws.h`) | core | +15 KB |
| `llm` | `SPORE_LLM` | OpenAI-compatible chat, completions, embeddings (`spore_llm.h`) | core | +20 KB |
| `realtime` | `SPORE_REALTIME` | OpenAI Realtime API, speech to speech, `/v1/audio/speech` (`spore_realtime.h`) | `ws` | +37 KB |

Tests for modules left out are skipped. `spore modules` lists what was built.

```sh
make                      # build/libspore.a, build/spore; MODULES="ws llm realtime" by default
make MODULES="ws"         # choose modules
make test                 # ctest: unit tests, fuzz seed replay, pytest integration (needs uv)
make asan tsan            # the same suites under sanitizers
make check-modules        # build and test every module set
make fuzz-run             # libFuzzer: HTTP, JSON, WebSocket, realtime events, connections (clang), FUZZ_TIME=60 each
make autobahn             # Autobahn WebSocket testsuite against /ws/echo (Docker)
make engines              # build/spore-engines with llama.cpp, whisper.cpp, OuteTTS (LLAMA_DIR, WHISPER_DIR)
make test-engines         # end-to-end with real models (MODELS=dir, ASR_SAMPLE=wav)
make install PREFIX=...   # headers, libspore.a, CMake package, spore.pc
```

The same builds without the frontend:

```sh
cmake -S . -B build -DSPORE_WS=ON -DSPORE_LLM=OFF
cmake --build build && ctest --test-dir build
```

Other options: `SPORE_SANITIZE` (for example `address,undefined`), `SPORE_FUZZ`, `SPORE_LLAMA_DIR`, and `SPORE_BUILD_TESTS` / `SPORE_BUILD_EXAMPLES` / `SPORE_INSTALL`. The last three default to on only when spore is the top-level project.

On Windows, run `cmake` directly, without the `Makefile`. `SPORE_LLM`, `SPORE_REALTIME` and `SPORE_BUILD_EXAMPLES` default to off there and cannot be turned on. `spore_new()` fails with `ENOTSUP` if `unix_path` is set.

To use spore from another CMake project, vendor it or install it:

```cmake
add_subdirectory(spore)          # or: find_package(spore 0.4 REQUIRED)
target_link_libraries(app PRIVATE spore::spore)
```

`spore::spore` carries `SPORE_WITH_WS`, `SPORE_WITH_LLM` and `SPORE_WITH_REALTIME` as compile definitions, so the application can `#ifdef` on the modules it was built with. As a subproject, spore adds no install rules unless `SPORE_INSTALL` is on.

Other build systems can use the installed `spore.pc`, which carries the same definitions:

```sh
cc app.c $(pkg-config --cflags --libs spore)
```

To compile the core and `ws` into a project without CMake, copy these files:

- from `src/`: `buf.c`, `http.c`, `json.c`, `server.c`, `sha1.c`, `ws.c`, `internal.h`, `port.h`, and `static.c` except on Windows;

- from `include/`: `spore.h`, `spore_json.h`, `spore_ws.h`.

They need C11 and no macros. Link pthreads, or `ws2_32` on Windows.

## Command line

`spore` is one binary with subcommands. `spore-engines` is the same binary linked with the engines (`make engines`).

| Command | Does |
|---|---|
| `spore serve` | The HTTP server: static files, the OpenAI-compatible API, realtime |
| `spore transcribe -m MODEL FILE.wav` | Print the speech in a 16-bit PCM WAV, any rate (whisper.cpp) |
| `spore speak -m MODEL --vocoder PATH -o OUT.wav TEXT` | Synthesize 24 kHz mono speech (OuteTTS) |
| `spore token FILE` | Write a random key with mode `0600`, for `serve --api-key-file` |
| `spore modules`, `spore version` | Print the compiled-in modules and engines, or the version |

`spore <command> --help` lists the options. `transcribe` and `speak` need `spore-engines`.

`serve` takes llama-server's names for the options both have: `-m`, `-a`/`--alias`, `-c`/`--ctx-size`, `-ngl`, `-t`, `-np`/`--parallel`, `--embedding`, `--api-key`, `--api-key-file`, `--path` and `--port`. A link named `llama-server` runs `serve`:

```sh
ln -s "$(command -v spore-engines)" ~/bin/llama-server
llama-server -m Qwen3-0.6B-Q8_0.gguf -c 8192 --port 8080
```

Any other llama-server option, such as `--jinja` or `--temp`, exits with status 2. `--host` accepts only `127.0.0.1`, `localhost`, `::1`, or a socket path ending in `.sock`. Other addresses exit with status 2. spore's own Host allowlist is `--allow-host`.

## Library use

The C API and ABI may change in any 0.x release. Pin a tag.

```c
#include "spore.h"

static void hello(spore_req *req, spore_resp *resp, void *ud) {
    spore_reply(resp, 200, "text/plain", "hi\n", 3);
}

int main(void) {
    spore_server *srv = spore_new(&(spore_config){.port = 8080});
    spore_route(srv, "GET", "/hello", hello, NULL);
    spore_run(srv);          /* until spore_stop(), e.g. from a signal handler */
    spore_shutdown(srv, 5000); /* finish in-flight requests, at most 5 s */
    spore_free(srv);
}
```

One thread runs the event loop and calls handlers. Each handler finishes its response once, in one of two ways:

- with `spore_reply()`, or

- with `spore_begin()`, `spore_write()` / `spore_sse()`, then `spore_end()`.

It can finish immediately, or later from any thread. Handlers never block the loop. They hand long work to their own threads, which stream results back. `spore_closed()` reports a client disconnect so that work can stop.

Other pieces:

- `spore_poll()` runs one iteration, for embedding in a host's own loop.

- `spore_new()` copies the strings and lists in `spore_config`, so they may be temporary.

- `spore_serve_dir()` serves static files, with `Range`, `ETag` and `If-None-Match`.

- `spore_random()` fills a buffer with secure random bytes, for a token.

- `spore_route_public()` registers a route that needs no token, for a page that reads its token from the URL fragment.

- `spore_json.h` provides an in-place JSON reader and escaping writers.

## WebSockets

`spore_ws.h` is optional. With static linking, `ws.o` and `sha1.o` are linked only if it is used.

```c
static void on_message(spore_ws *ws, int type, char *data, size_t len, void *ud) {
    spore_ws_send(ws, type, data, len);          /* echo */
}
static void on_close(spore_ws *ws, int code, void *ud) { spore_ws_release(ws); }

static void upgrade(spore_req *req, spore_resp *resp, void *ud) {
    spore_ws_accept(req, resp, &(spore_ws_config){.on_message = on_message,
                                                  .on_close = on_close}, NULL);
}
```

Callbacks run on the loop thread. `spore_ws_send()` and `spore_ws_close()` are safe from any thread, so an audio thread can send frames directly. `spore_ws_pending()` reports queued bytes. A real-time producer can drop or coarsen frames when a client falls behind, instead of letting latency grow. `/ws/stream` in `examples/serve.c` shows this policy. A producer that must not drop can pause instead, and resume when `on_drain` reports the queue empty (`/ws/stream?wait=1`). A send that would queue more than `spore_config.max_pending` bytes closes the connection.

`/ws/duplex` shows the full-duplex pattern for speech in and audio out:

- `on_message` only copies inbound frames into a bounded queue, and a full queue drops its oldest frame.

- A worker thread processes the queue and sends results.

- A `cancel` text message (barge-in) empties the queue. No output from before the cancel is sent after its acknowledgement.

`tests/test_ws.py` checks ordering, drop accounting and barge-in under TSan.

The upgrade request passes the same Host, Origin and token checks as any other request. The Origin check matters most here, because browsers apply no CORS to WebSockets.

Measured on one core over loopback, with a Python client:

| Test | Result |
|---|---|
| Echo round trip, 640 B binary | 37 us p50, 43 us p99 |
| Producer thread to client, 640 B frames | 280k frames/s |
| Producer thread to client, 16 KB frames | 850 MB/s |

Not supported: extensions (including `permessage-deflate`) and server-initiated pings.

Browsers cannot set `Authorization` on a WebSocket. When `spore_config.token` is set, the core also accepts the token as the subprotocol `openai-insecure-api-key.<token>`, which is OpenAI's browser convention. This applies to any route. The key entry is never echoed back. A browser fails a handshake that offers subprotocols and gets none selected ([WHATWG Fetch](https://fetch.spec.whatwg.org/#websocket-opening-handshake)). So the route must set `spore_ws_config.protocol`, and the browser must offer it beside the key, as with `realtime`.

## Realtime API

`spore_rt_new(srv, &backend, &cfg)` serves `GET /v1/realtime` with the GA event protocol of the OpenAI Realtime API. The official SDK connects unmodified with `client.realtime.connect()`. Browsers connect with the subprotocols `realtime` and `openai-insecure-api-key.<token>`.

At most `spore_rt_config.max_sessions` (4) sessions run at once; more get 503. Each session can hold 600 s of input audio, about 125 MB at its peak during transcription.

Speech to speech runs as a pipeline of three blocking backend calls, in order on a per-session worker thread:

| Step | Backend call | Audio |
|---|---|---|
| transcribe the committed turn | `transcribe` (for example whisper.cpp) | float at `asr_rate` |
| generate the reply | `llm.generate`, the same interface as `spore_llm` | - |
| speak it, sentence by sentence | `synthesize` | float at `tts_rate` |

On the wire, audio is 24 kHz mono 16-bit PCM in base64. The module resamples to and from the backend rates with a windowed-sinc filter.

Supported:

- session updates;

- `server_vad` turn detection, with an energy detector standing in for OpenAI's model-based VAD. A turn with an empty transcript, such as noise, gets no response;

- barge-in: speech during a response cancels it with `turn_detected`;

- manual commit;

- conversation item create, delete, retrieve and truncate;

- text or audio output;

- `response.cancel`;

- input transcription events.

With a TTS stage, `spore_rt_new()` also serves `POST /v1/audio/speech`, OpenAI's text-to-speech endpoint. It returns 24 kHz mono 16-bit audio as `wav` (the default, sent whole) or `pcm` (raw samples, streamed as they are synthesized). The text is synthesized sentence by sentence; at most 4 requests run at once, and more get 503. `mp3`, `opus`, `aac`, `flac`, SSE streaming and `speed` other than 1 get 400. `voice` is passed to the engine, which may ignore it.

Not supported yet: tools, G.711 formats, transcription-only sessions, out-of-band responses (`conversation: "none"`), and audio in `conversation.item.retrieved`. See [docs/dev/gaps.md](docs/dev/gaps.md).

`spore serve` uses the mock backend in `examples/rt_mock_backend.c`: its transcripts report the audio length, it echoes the text, and it speaks a tone.

`spore-engines serve` replaces the mock stages with the engines it was given:

```sh
make engines
build/spore-engines serve --model Llama-3.2-1B-Instruct-Q8_0.gguf --asr ggml-base.en.bin \
    --tts OuteTTS-0.3-1B-Q6_K.gguf --vocoder WavTokenizer-Large-75-F16.gguf
```

| Stage | Engine | Adapter |
|---|---|---|
| ASR | whisper.cpp | `backends/whisper/` (C) |
| LLM | llama.cpp | `backends/llama/` (C++) |
| TTS | OuteTTS 0.2/0.3 + WavTokenizer on llama.cpp | `backends/outetts/` (C++) |

TTS real-time factor (synthesis time / speech duration; below 1 is faster than real time), with the full speaker profile. Measured on a Ryzen 9 7940HX with an RTX 4060 (8 GiB):

| TTS model | CPU, 16 threads | GPU (`--gpu`) |
|---|---|---|
| OuteTTS-0.3-1B Q6_K | 2.6-3.1 | 0.50-0.58 |
| OuteTTS-0.3-500M Q8_0 | 1.15-1.63 | 0.28-0.30 |

- **Only the GPU is real-time.** Whisper transcribes the synthesized speech back verbatim in every case.

- **ASR is fast even on CPU:** whisper `ggml-base.en` transcribes 11 s of speech in 0.4-0.5 s.

- **Speaker profile:** `--tts-speaker-words 10` shortens it and helps on CPU (real-time factor 2.1-2.5 for the 1B model). Voice consistency with the shorter profile is not measured.

- **Streaming:** audio streams while a sentence is generated. The vocoder runs over windows of 40 codes (16 for the first), with 64 codes of context and 16 of lookahead. On the RTX 4060, first audio arrives after 0.27-0.35 s instead of 1.3-2.4 s.

- **Streamed audio differs** from whole-sentence vocoding of the same codes: waveform SNR 11-18 dB, spectral SNR 17-24 dB. WavTokenizer's attention spans the whole window. Intelligibility is unchanged (whisper round trips). Perceived quality has not been rated by listeners. `--tts-chunk -1` restores whole-sentence synthesis.

- **Memory:** all three engines in one server use 3-4 GiB of GPU memory with the 1B models. Two such servers do not fit in 8 GiB. ggml aborts the process on a CUDA out-of-memory error.

For a GPU build, point `LLAMA_DIR` and `WHISPER_DIR` at llama.cpp and whisper.cpp built with one shared ggml (same `GGML_MAX_NAME`). cyllama's build script does this when run from a spore checkout:

```sh
mkdir -p deps && cd deps
GGML_CUDA=1 CMAKE_CUDA_ARCHITECTURES=89 python3 ~/projects/cyllama/scripts/manage.py build -l -w -D --cuda
cd .. && make engines BUILD=build-gpu LLAMA_DIR=deps/thirdparty/llama.cpp WHISPER_DIR=deps/thirdparty/whisper.cpp
build-gpu/spore-engines serve --gpu --model ... --asr ... --tts ... --vocoder ...
```

CMake links `libggml-cuda.a` (or `libggml-vulkan.a`) when it is present in `LLAMA_DIR`.

Model weights carry their own licenses, separate from spore's MIT code. Check the OuteTTS model cards: the 0.3 models are reported as CC BY-NC-SA 4.0 (1B) and CC BY-SA 4.0 (500M).

Engine adapters are separate CMake targets outside `libspore`. They are built only when `SPORE_LLAMA_DIR` or `SPORE_WHISPER_DIR` is set, and ggml is linked once, from llama.cpp.

## LLM endpoints

`spore_llm_new(srv, &backend, &cfg)` registers:

| Route | Backend function |
|---|---|
| `GET /health`, `GET /v1/models` | none |
| `POST /v1/chat/completions`, `POST /v1/completions` | `generate` |
| `POST /v1/embeddings` (`float` and `base64`) | `embed` |

A backend is a blocking function that pushes text through a callback. spore runs it on worker threads (`workers`, default 1) behind a bounded queue (`queue`, default 16; 503 when full). spore handles the protocol work:

- request validation;

- SSE framing;

- `stop` sequences, including matches split across tokens;

- holding back UTF-8 sequences split across tokens;

- `max_tokens`;

- usage reporting;

- cancellation when the client disconnects.

Sampling defaults follow llama-server: temperature 0.8, top_k 40, top_p 0.95, min_p 0.05.

`backends/llama/` wraps llama.cpp in 340 lines of C++:

```sh
make engines
build/spore-engines serve --model Qwen3-0.6B-Q8_0.gguf --port 8080
build/spore-engines serve --model bge-small-en-v1.5-q8_0.gguf --embedding --port 8081
```

The official `openai` Python SDK passes against both (`tests/test_llm.py`, `tests/test_llama.py`).

The backend keeps its KV cache between requests. It re-evaluates only the prompt suffix that is not already cached, and reports reused tokens in `usage.prompt_tokens_details.cached_tokens`. `spore_llama_config.n_slots` sets the number of cache slots. The library default is 1; `spore serve` uses 4 (`-np`/`--parallel`). With several slots, interleaved conversations do not evict each other:

- A request extends the slot with the longest shared prefix, when that discards at most one token.

- Otherwise that prefix is copied into the least recently used slot. Copies share KV cells, so a common system prompt is stored once.

- When the context is full, other slots are evicted, least recently used first.

All slots share one `n_ctx`-sized KV buffer, and attention spans every cell in it. With three other slots holding about 2k tokens each, generation with Qwen3-0.6B on CPU drops from 67.6 to 58.0 tokens/s. `--parallel 1` restores the single-cache behaviour. As in llama-server, cached and uncached runs can differ in their greedy output, because logits depend on batch shape. Send `"cache_prompt": false` for reproducible output.

A leading `<think>` block in a chat reply, as Qwen3 emits, goes to `reasoning_content`, streamed or not. Send `"reasoning_format": "none"` for the raw text. When the chat template opens the block in the prompt, `spore_llama` emits the tag first, so the reply is split the same way. The realtime module neither sends nor speaks the block.

A backend can reject a request with a message: `SPORE_LLM_INVALID` becomes a 400, `SPORE_LLM_ERROR` a 500, both with the backend's text. A streamed request gets the status too, because the stream head waits for the first event. The llama backend answers a prompt longer than the context with "the prompt has N tokens; the context holds M".

Not supported: tool calls, images, `n > 1`, logprobs, and batching across requests.

## Limits

Defaults, all set in `spore_config`:

| Setting | Default |
|---|---|
| Connections | 64 |
| Request head | 8 KiB, 32 headers |
| Request body | 8 MiB |
| Idle keep-alive | 30 s |
| Receive deadline per request | 30 s |
| Unsent streamed output per response | 16 MiB; past it the connection closes |

Absolute-form request targets get 400. A client that half-closes its connection (`shutdown(SHUT_WR)`) after sending requests still receives the responses. `spore_serve_dir()` reads each file, or the requested `Range`, whole, so it suits UI assets and media clips, not large media. `spore_config.log` receives one record per request; `spore serve --log` prints them. Design decisions are in [docs/dev/design.md](docs/dev/design.md). Known gaps are in [docs/dev/gaps.md](docs/dev/gaps.md).
