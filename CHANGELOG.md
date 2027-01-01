# Changelog

## [0.4.0]

- `spore serve --public-path` serves the `--path` files without the key. Before, a page that reads `#token=` could not load, because the token was checked before routing and a browser cannot attach it when it opens a URL. This is a flag, not the default: `--path` may hold private files, and the key protected them until now. With a key and no flag, `serve` prints a hint. The library call is `spore_route_public()`.

- `spore_random()` fills a buffer from the system's secure generator, or fails. An embedder needs it to make a token, and `spore token` had the only copy, for POSIX. On Windows it uses `rand_s()` instead of `BCryptGenRandom()`, which would add `bcrypt` to the libraries to link.

- `spore serve` reads its key from `LLAMA_API_KEY` when neither `--api-key` nor `--api-key-file` is given. A parent process can then pass a key that `ps` does not show to other users. The name is llama-server's. An empty or malformed value exits with status 2, so a parent's mistake does not start a server without a key. **A server started with this variable already set now requires the key.**

- `spore serve --api-key ""` exits with status 2. Before, an unset variable in a script, as in `--api-key "$KEY"`, started a server whose key was empty.

- `spore_serve_dir()` sends an `ETag` and honours `If-None-Match` (304) and `If-Range`. The tag comes from the file's size and change time, not its modification time, which tools such as `cp -p` and `rsync` set back. There is no `Last-Modified`: browsers derive a cache lifetime from it, and would show an old UI after an update.

- The install includes `spore.pc` for pkg-config, for builds that do not use CMake. Its paths are relative to the file, so it works from an unpacked release archive.

- Realtime: a VAD turn with an empty transcript gets no response. Before, noise that triggered the VAD ended in a response with status `failed`. The response to a VAD turn is now created after transcription, so `response.created` arrives later and `response.cancel` during transcription reports no active response. A turn whose transcription fails still gets a `failed` response.

- `backends/llama`: with `--embedding` and no `-c`, an input may have as many tokens as the model's training context, up to 8192. Before, the limit was 512 for every model. The cap bounds memory: the buffers of a model with a 40960-token context take 5.4 GiB without it and 1.1 GiB with it. A model with an 8192-token context now uses 450 MiB instead of 21 MiB; `-c 512` restores the old size.

## [0.3.1]

- `spore_new()` copies `spore_config.origins` and `hosts`, as it already did `token` and `unix_path`. Before, it kept the caller's pointers, so lists that did not outlive the call were read after they were gone, and allowed origins got 403.

## [0.3.0]

- The core and `ws` modules build on Windows with MSVC. `spore_serve_dir()`, `spore_mime()`, `unix_path` (`ENOTSUP`), `llm`, `realtime` and the `spore` executable are not available there. `WSAPoll()` reports `POLLHUP` on every call after a client half-close, so on Windows the loop does not poll such a connection, and only a failed send shows that the client is gone. The listener uses `SO_EXCLUSIVEADDRUSE`, because `SO_REUSEADDR` on Windows lets another process take over the port. A project that vendors the sources now also needs `src/port.h`.

- `SPORE_INSTALL` controls the install rules and defaults to on only when spore is the top-level project. Before, `make install` in a parent project also installed spore. A parent that relied on this must set it to `ON`.

- The core and `ws` sources compile without `spore_llm.h` and `spore_realtime.h`, so a project can vendor only the files it uses. `src/internal.h` now includes module headers only under `SPORE_WITH_WS` and `SPORE_WITH_REALTIME`. A project that compiles `realtime.c` directly must define both.

- `spore_serve_dir()` on an exact route served the root directory and answered `GET /index.html` with a redirect to `/index.html/`. An exact route set `req->tail` to a non-NULL empty span, so the `req->path` fallback never ran. `req->tail.ptr` is now NULL on exact routes.

- `spore_rt_config.max_sessions` (default 4) caps concurrent realtime sessions; a further `GET /v1/realtime` gets 503 before the upgrade. Before, each connection started a session and a thread, and each session can peak at about 125 MB while transcribing 600 s of input. A 503 was chosen over accepting and closing with WebSocket 1013: it costs no session state, and the SDK reports it as a failed connect.

- Realtime: `response.created` is sent when a response is accepted, not when the session worker starts it. A response queued behind a transcription had no `response.created`, so a second `response.create` was refused with `conversation_already_has_active_response` for a response the client had not seen.

- Realtime: client events are parsed, and appended audio is base64-decoded, before the session lock is taken. A 16 MiB append held the lock for the whole parse, and audio and text deltas, which need the lock, waited.

- `spore_llm` refuses with 400 the features it cannot serve, instead of ignoring them: `logprobs` and `top_logprobs` set to anything but null, false or 0; `tools` that is not an empty array; and `tool_choice` other than `"none"` or `"auto"`. A malformed `stream_options` or `include_usage` is also 400; before, it silently dropped the usage chunk.

- Realtime: a client item can no longer take an id the server has announced, such as the `item_id` of `speech_started` or of the active response, and server ids skip ids clients already use. Before, a client could pre-create the next server id, and transcripts, deletes and truncates then reached the client's item. `input_audio_buffer.clear` now drops the announced id, so a later commit no longer reuses it. Errors with code `server_error` now have `type: "server_error"`.

## [0.2.0]

- The C API and ABI may change in any 0.x release (README, "Library use"). Tool calls, for one, will extend `spore_llm_msg` and the emit callback.

- `/ws/duplex` in `spore serve` selects the subprotocol `duplex`, so a browser can authenticate there with `openai-insecure-api-key.<token>`. A browser fails a handshake that offers subprotocols and gets none selected. The README now says a route must set `spore_ws_config.protocol` for this.

- `spored` and `spored-engines` are now `spore` and `spore-engines`, one binary with the subcommands `serve`, `transcribe`, `speak`, `token`, `modules` and `version`. `serve` takes llama-server's option names where both have the option, and a link named `llama-server` runs it. llama-server options spore lacks, such as `--jinja`, exit with status 2 instead of being ignored, because ignoring one would silently change the output. Renamed: `--ctx` to `-c`/`--ctx-size`, `--gpu-layers` to `-ngl`, `--slots` to `-np`/`--parallel`, `--static` to `--path`, `--token` to `--api-key`, and spore's `--host` to `--allow-host`. `--host` now takes llama-server's meaning, a listen address, and accepts only loopback or a `.sock` path. `--token-file` is split into `spore token FILE` and `serve --api-key-file FILE`, so a key survives restarts. `--ipv6` is `--host ::1`, and `--modules` is `spore modules`.

- `serve` checks numeric options. Before, `atoi` turned `--ctx 8k` into an 8-token context and `--workers -1` into a failed allocation.

## [0.1.0]

Initial release.

- HTTP/1.1 server restricted to loopback TCP or a Unix socket, with keep-alive, pipelining, `Expect: 100-continue`, chunked and SSE responses. Responses can be completed from any thread.

- Access policy: `Host` allowlist (DNS rebinding), `Origin` check with automatic CORS preflight, optional bearer token, peer-uid check on Unix sockets.

- Static file serving; in-place JSON reader and writers.

- `spore_llm`: OpenAI-compatible chat, completion, embedding, model and health endpoints over a backend vtable, with stop sequences, UTF-8-safe streaming, a worker pool and cancellation on disconnect.

- `backends/llama`: llama.cpp backend; `spored` demo server.

- libFuzzer targets for the HTTP head parser and the JSON reader and writers (`make fuzz`, `make fuzz-run`). Each checks properties, not just crashes: incremental and one-shot parsing agree, every span stays inside the head, JSON re-serialisation keeps its shape, and valid UTF-8 round-trips through the string writer. `make test` replays the seed corpus without clang.

- Prompt caching in `backends/llama`. The KV cache persists between requests, and only the prompt suffix that differs from the previous request is evaluated. On a 3.7k-token prompt with Qwen3-0.6B on 4 cores, a repeated request drops from 13 s to 0.45 s. Reused tokens are reported as `usage.prompt_tokens_details.cached_tokens`. Cached and uncached greedy runs can differ, because logits depend on batch shape (the same caveat as llama-server's `cache_prompt`). A request can send `"cache_prompt": false` to opt out.

- `spore_ws`: optional WebSocket module (RFC 6455) on a new core upgrade hook. Sends are thread-safe, and `spore_ws_pending()` lets real-time producers drop frames instead of queueing when a client falls behind. Fragmentation, ping/pong, the close handshake and UTF-8 validation are handled on the loop thread. Protocol violations close with 1002, 1007 or 1009. A close frame is queued and the stream ended under one lock, so no data frame can follow it. Adds `fuzz_ws` and 33 integration tests against the `websockets` client. `/ws/duplex` in `spored` demonstrates full-duplex audio with a bounded inbound queue and barge-in.

- Compile-time module selection: CMake options `SPORE_WS` and `SPORE_LLM`, or `make MODULES="ws llm"`. The core (HTTP, access policy, static files, JSON) is always built, and a build without a module contains none of its code. `make check-modules` builds and tests every module set.

- CMake build (3.21+). The `Makefile` is now only a frontend to `cmake` and `ctest`. Other projects can consume spore via `add_subdirectory` or `find_package(spore)` and link `spore::spore`, which exports the enabled modules as compile definitions. Tests and examples build only when spore is the top-level project.

- `spore_realtime`: the OpenAI Realtime API (GA) at `GET /v1/realtime`, as the optional module `SPORE_REALTIME` (needs `SPORE_WS`). It runs speech to speech as a backend pipeline: transcribe, generate (any `spore_llm_backend`), then synthesize sentence by sentence. A per-session worker keeps the steps in order, and barge-in cancels the running response. Tested against the official `openai` SDK's realtime client, the `websockets` client, and a browser-style subprotocol handshake. The mock backend in `examples/` needs no models.

- Browser authentication: with `spore_config.token` set, the token is also accepted as the WebSocket subprotocol `openai-insecure-api-key.<token>`, OpenAI's browser convention.

- `spore_ws_config.on_message` now receives `char *data`, which may be modified in place, for example by `spore_json_parse`. This avoids a copy of large messages such as 15 MiB audio appends.

- `backends/whisper`: whisper.cpp speech-to-text for `spore_realtime`. whisper.cpp and llama.cpp share llama.cpp's ggml in one binary. `spored-engines` (`make engines`) replaces `spored-llama` and combines whichever engines are configured. `make test-engines` checks a verbatim transcript of a known recording and a spoken turn answered by Llama-3.2-1B.

- `spore_rt_backend` now has one sub-struct per stage (`asr`, `tts`), each with its own function, context and rate, so independent engine adapters can be combined. Phase 1 had a single shared `self`.

- `backends/outetts`: OuteTTS 0.2/0.3 text-to-speech on llama.cpp, with the WavTokenizer vocoder, for `spore_realtime`. It is ported from cyllama's generation loop, and so from llama.cpp's OuteTTS example. Changes from those:

  - text normalization without `std::regex`;

  - an inverse DFT with a precomputed twiddle table (the vocoder takes about 0.1 s per sentence);

  - cancellation polled during code generation (`emit(ctx, NULL, 0)`);

  - a configurable speaker-profile length.

  `make test-engines` transcribes the synthesized speech back with whisper and checks the words. On a Ryzen 9 7940HX the 1B model runs 2-3x slower than real time.

- GPU engines. CMake links `libggml-cuda.a` or `libggml-vulkan.a` when `LLAMA_DIR` has them, and `spored-engines --gpu` offloads the LLM, whisper and OuteTTS. On an RTX 4060, OuteTTS runs 2-3.5x faster than real time (CPU: 1.2-3x slower). The README documents building the GPU libraries with cyllama's `manage.py`.

- OuteTTS streams: the vocoder runs over overlapping windows as codes arrive (`chunk_codes`, `--tts-chunk`; `-1` is whole sentences). First audio drops from 1.3-2.4 s to 0.27-0.35 s on an RTX 4060. The streamed audio is not bit-identical to whole-sentence vocoding (see `docs/dev/design.md`).

- Prompt evaluation in `spore_llama` and `spore_outetts` runs in batches and polls for cancellation between them. An emit with no data now polls in both backend interfaces. A cancel during an OuteTTS prompt waited 0.64 s on CPU and now takes 0.25 s. This was found through an intermittent test failure.

- Prompt-cache slots in `backends/llama` (`n_slots`, default 1; `spored --slots`, default 4). Each slot is a llama.cpp sequence in one unified KV buffer, so interleaved conversations keep their caches, and a shared system prompt is copied between slots without new cells. Separate per-slot buffers were rejected: they divide `n_ctx` between slots. The cost is attention over every slot's cells: 14% slower generation with three 2k-token slots filled (Qwen3-0.6B, CPU). The library defaults to 1 so an embedder serving one client does not pay that cost.

- `spore_config.max_pending` (16 MiB): a streamed write or WebSocket send that would queue more unsent output fails and closes the connection. Before, a client that stopped reading let the buffer grow until generation ended. Closing over blocking keeps workers from stalling on a client that never reads.

- `spored --token-file PATH` writes a generated token with mode `0600` and prints a URL with the token in the fragment. `--token T` is kept and documented as visible in `ps`. The README now states which transport suits which client, that a forwarder exposes the loopback listener, and an nginx reverse-proxy setup.

- `fuzz_rt`: realtime client events against a detached session, with queued transcriptions and responses run inline on a stub backend. Every server event must be a JSON object with a string `type` and `event_id`.

- CI (`.github/workflows/ci.yml`): `make fuzz-run` on every push (120 s per target) and nightly (600 s), with the corpus kept in the Actions cache; and `make autobahn`, the Autobahn testsuite against `/ws/echo` in Docker.

- `spore_config.hosts`: extra allowed `Host` names. When set, the Host check also runs on a Unix socket. A reverse proxy can now pass `Host` unchanged and keep spore's DNS-rebinding check, instead of validating and rewriting it itself. `spore_config.origins_only` drops the implicit loopback origins. `spored --host`, `--origins-only`.

- Half-close: EOF from a client ends input but no longer cancels its responses. Buffered requests are answered, then the connection closes. The cost: a TCP client that closes is now noticed only when a write fails, so a non-streaming reply runs to the end. TCP cannot tell `close()` from `shutdown(SHUT_WR)` without writing.

- Backend errors carry a message: `spore_llm_usage.error`, and a new finish value `SPORE_LLM_INVALID` that maps to 400. The SSE head now waits for the first event, so a streamed request can get the 400 too. The llama backend reports a prompt longer than the context as a 400 that names both lengths.

- A leading `<think>` block in a chat reply goes to `reasoning_content`, streamed or not, as in llama-server. `"reasoning_format": "none"` keeps the raw text.

- `spore_poll()` waits until the nearest connection deadline instead of waking every second, so timeouts fire on time.

- `POST /v1/audio/speech` in the realtime module when a TTS stage is configured: WAV (whole) or raw PCM (streamed), at most 4 concurrent requests.

- `fuzz_conn`: the connection state machine. It drives `spore_poll()` over a socketpair with fuzzed bytes and split points, against echo, streaming and deferred handlers. After a half-close, the server must answer and close within 256 polls. `spore__adopt()` serves an already connected socket for it.

- Autobahn testsuite, first recorded run: 0 of 277 cases failed. 6.4.1-6.4.4 are non-strict: invalid UTF-8 in a fragmented message is detected after reassembly (see `docs/dev/gaps.md`). 7.1.6, 7.13.1 and 7.13.2 are informational.

- Realtime: a leading `<think>` block is neither sent nor spoken. Before, a thinking model's reasoning went to TTS.

- `backends/llama`: when the chat template opens a `<think>` block in the prompt (llama.cpp's `bailing-think`), the backend emits the tag first, so the reasoning is separated. `spore_llm` cannot detect this itself without buffering the whole reply.

- `spore_llm_backend.embed` returns `spore_llm_finish` and fills a `spore_llm_usage`, as `generate` does. Errors name their cause, and `SPORE_LLM_INVALID` gives 400. The llama backend reports an input over `n_batch` with both token counts; before, it was a bare 500. Empty inputs get 400.

- Chunked request bodies (`Transfer-Encoding: chunked`) are decoded in place, within `max_body`. Before, they got 501, which turned away Node `fetch` with a stream body, `curl -T -` and Python generator bodies. Framing stays strict: `chunked` with `Content-Length`, on HTTP/1.0, or combined with another coding is rejected, as is a bare LF or control byte in a chunk line. A reply sent before the body is read (401, preflight) closes the connection, so the body is never parsed as a request.

- `spore_shutdown(srv, timeout_ms)`: closes the listener and idle connections, sends WebSocket 1001, and runs the loop until in-flight requests finish or the deadline passes. `spored` calls it after a signal, so `SIGTERM` no longer exits at once: it waits up to `--grace-ms` (5000). A second signal ends the wait.

- `spore_config.log`: one `spore_access` record per request (method, target, status, bytes, duration, aborted), with a `reason` when the core answered instead of a handler, such as `"host"` or `"token"`. `spored --log` prints them.

- `spore_ws_config.on_drain`: called when the send queue empties after holding `drain_at` bytes (64 KiB), so a producer that must not drop frames can pause and resume. `/ws/stream?wait=1` demonstrates it.

- `spore_serve_dir()` answers a single `Range: bytes=` request with 206 and reads only that range, or 416 past the end. Safari plays `<audio>` and `<video>` only from servers that do. Multiple ranges and any `If-Range` get the whole file, since there are no validators.

- A request with `Sec-Fetch-Site: cross-site` and no `Origin` gets 403, unless it is a GET navigation. Browsers send no `Origin` on `<img>` and `<script>` loads, so another site could trigger GET requests without a token. Links to the local UI still work.

- Static responses carry `X-Content-Type-Options: nosniff`.

### Fixed before release

- `spore_serve_dir()` served hidden files: `.env` and `.git/config` reached any allowed client. Any path segment starting with `.` now gets 404.

- A 405 had no `Allow` header, which RFC 9110 requires. It now lists the path's methods.

- `accept()` failing with `EMFILE` left the listener readable, so the loop spun on one core until a descriptor freed. The listener is now unpolled for 100 ms after such a failure.

- A directory redirect for `//dir` sent `Location: //dir/`, a scheme-relative URL to the host `dir`. Leading slashes are collapsed.

- A Unix socket path held by a running server was unlinked and taken over. The path is now replaced only when `connect()` is refused.

- `on_close` could report code 0 when the connection dropped while another thread was closing: the close flag and code were separate atomics. They are now one.

- `spore_json_int()` converted values beyond `long` without a check, which is undefined behaviour where `long` is 32 bits.

- Lost wake-up in the event loop. The loop cleared `wake_pending` before draining the wake pipe. A worker byte written between the two was drained, but the flag stayed set, so no later worker wrote again. Every cross-thread reply then waited for the 1 s poll cap. `test_no_lost_wakeups_under_streaming` measures the stall.

- `spore_llm_new()` could leave routes pointing at its freed handle when a later `spore_route()` failed. It now starts its workers first and removes its own routes on failure.

- `POLLHUP` on a connection whose input buffer was full went unhandled: the loop read only when it had room, so it spun on the event until the response ended. `POLLHUP` now closes the connection, except while draining.

- Non-streaming LLM requests were not cancelled when the client disconnected. Only a failed write stopped generation, and a non-streaming reply writes nothing until the end.

- An absent query string was `{NULL, 0}`, so `spore_query_get()` computed `NULL + 0` (undefined behaviour). It is now an empty span at the end of the target. Found by `fuzz_http` under UBSan.

- Heap use-after-free on a request whose body grows the input buffer. The `Expect` lookup ran after the realloc, through header spans into the freed buffer. A six-letter header name (`Accept`, `Origin`, `Cookie`) made the comparison read those bytes. Found by `fuzz_conn` in about 20 s.

- A VAD turn that ended while a response was still active got no reply. The auto-response was refused as "already active" and the refusal was dropped. This happened after barge-in, when the turn ended before the cancelled response reached `response.done`, and always with `interrupt_response: false`. The response now starts once the active one is done.

- `backends/llama` sized embeddings by `llama_model_n_embd()`, not by the pooled width `llama_model_n_embd_out()`. On a model where they differ, `/v1/embeddings` read past the vector. Reranker models (RANK pooling, which returns `n_cls_out` scores) are now refused at load.

- Truncating the assistant item of a running response was undone when the response ended. The worker overwrote the item's text and status, so the transcript the client never played went back into the LLM context. The truncation now holds.

- A NULL `asr.fn` did not refuse audio input, as `spore_realtime.h` states. `input_audio_buffer.append` and audio content in `conversation.item.create` are now refused. A response to user audio whose transcript failed or is empty now fails; before, the LLM answered the message before it.

- CI runs `make test` and `make asan` on Linux and macOS, plus `make tsan` and `make check-modules` on Linux. Before, it ran only fuzzing and Autobahn.

- A client that stopped reading held its queued output forever. Only streamed writes were capped by `max_pending`; a whole reply, such as a static file, was queued at any size with no timeout. A connection whose queued output makes no progress for `idle_ms` is now closed. `HEAD` on a static file no longer reads the file.

- `/v1/embeddings` accepts at most 2048 inputs, OpenAI's limit. Before, any count was embedded under the backend lock, and the loop went on after the output buffer had failed.

- Realtime audio waiting for transcription counts toward `max_input_s`, with the input buffer. `conversation.item.create` with audio bypassed the cap, so a client could queue audio faster than it was transcribed with no bound.

- Realtime speech synthesis ran inside the LLM callback. With `spore_llama`, every sentence's synthesis held the backend mutex, so it blocked other sessions and `/v1/chat/completions`. An audio response now synthesizes on its own speaker thread. A synthesis failure now also stops generation; before, later sentences were still generated and spoken.

- Text without punctuation went to TTS whole once it passed 400 bytes. OuteTTS then filled its context, stopped mid-text and reported success. Such text is now cut at the last space within 400 bytes, and OuteTTS reports a filled context as an error.

- The JSON reader refuses `\u0000`. Strings are used as C strings, so a stop sequence of `"\u0000"` matched at once and ended generation, and message content was cut at the NUL. The writer now emits U+FFFD for a NUL byte, so the reader accepts all its output. Found by `fuzz_json` in CI.

- `/v1/chat/completions` and `/v1/completions` refuse a `response_format` other than `text`, as they refuse tools. Before, JSON mode returned free text with 200. A streamed request that ends before its stream starts (shutdown, or a departed client) gets a JSON 503, not a bodiless 500. `seed` accepts its full range on 32-bit targets.

- `session.update` validates `speed` (0.25 to 1.5) and `eagerness` (`low`, `medium`, `high`, `auto`) before applying anything.

- Smaller fixes: a `Content-Length` with junk after a long digit run is 400, and the parse cannot wrap for any `max_body`. MIME types match the extension in any case. A directory redirect keeps the query string. `backends/llama` returns 400 for an empty prompt and warns at load if llama.cpp cannot apply the model's chat template. `spored` rejects an out-of-range `--port` and says why a 16th `--origin` or `--host` fails.

- On macOS, a half-closed client got RST in place of its replies. macOS raises `POLLHUP` on a half-close, and the loop closed on `POLLHUP` with input unread. It now reads to EOF first; `POLLHUP` closes only once input is no longer polled. Found by the new macOS CI job, which also needed Unix socket paths under 104 bytes in the tests.
