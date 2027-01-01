# Known gaps

Open issues found during the 0.1.0 work. Deliberate deviations from the RFCs are in [design.md](design.md), not here.

## Security and robustness

| Gap | Effect | Suggested fix |
|---|---|---|
| A closed TCP client is seen only on write | EOF is a half-close, so a TCP client that closes is noticed when a write fails. A non-streaming LLM reply keeps generating until it ends. On Linux, Unix-socket peers raise `POLLHUP` and are noticed at once; on macOS they are noticed like TCP | None that keeps half-close: TCP cannot tell `close()` from `shutdown(SHUT_WR)` without writing |
| Unix socket mode set after `bind` | Between `bind` and `chmod` the mode follows the umask; `chmod` follows a swapped-in symlink. The peer-uid check still applies | A `0177` umask around `bind`, but umask is process-wide and races other threads; `fchmod` before `bind` works on Linux only |

## HTTP server

- **Static files are read whole.** `spore_serve_dir()` loads each file into memory. It suits UI assets, not large media. Fix: stream in chunks, or use `sendfile()`.

- **Windows: core and `ws` only.** Not ported: Unix sockets, static files ([windows-static.md](windows-static.md)), `llm`, `realtime`, `backends/` and the `spore` executable. A client that disconnects while its reply is pending is noticed only at the next send.

- **Multiple ranges** in one `Range` header get the whole file.

## WebSockets

- **Autobahn: non-strict on fragmented UTF-8.** `make autobahn` (2026-10-02): 0 of 277 cases failed. 6.4.1-6.4.4 are non-strict because text is validated after reassembly (below). Messages over 1 MiB (`max_message`) and compression cases are excluded.

- **No keep-alive pings.** On loopback and Unix sockets, the kernel closes a dead process's sockets, so a vanished peer is always seen. Pings would only detect a hung process, such as one stopped in a debugger. Browsers answer pings in their network stack, so a frozen tab would still pass.

- **Send queue overflow closes.** A send past `spore_config.max_pending` closes the connection; there is no blocking send. Producers should drop frames on `spore_ws_pending()`, or pause until `on_drain`.

- **No extensions.** `permessage-deflate` is not offered. Compressed audio gains little from it.

- **Text validated after reassembly.** Invalid UTF-8 in a fragmented message is detected once the message is complete, not at the first bad fragment. RFC 6455 allows this.

## Realtime

- **Energy VAD.** Background noise above the threshold starts turns. A turn with an empty transcript gets no response. But noise during the transcription of a question discards that question's response, as any speech would. `semantic_vad` is accepted but maps `eagerness` onto silence lengths (300/600/1200 ms).

- **Not implemented:** tools and function calls, G.711 (`audio/pcmu`, `audio/pcma`), transcription-only sessions, out-of-band responses (`conversation: "none"`, `response.input`), `idle_timeout_ms`, input transcription deltas, and audio in `conversation.item.retrieved` (only lengths are stored).

- **One content part per item.** Multi-part user messages are joined into one text.

- **Unbounded conversation.** Item count and text per item have no cap, and `find_item` is a linear scan. A cap would end long sessions that are legitimate.

- **VAD at the input cap.** While speech continues, the buffer is not trimmed. After `max_input_s` of continuous sound, every append is refused until the client commits or clears.

- **`speech_stopped` can be skipped.** A `turn_detection` change, `input_audio_buffer.clear` or a manual commit during speech ends it without the event. Whether OpenAI sends it there is not verified.

- **`/v1/audio/speech` encodes only WAV and raw PCM.** OpenAI's default, `mp3`, gets 400; so do `opus`, `aac` and `flac`. An omitted `response_format` gives WAV.

- **Per-chunk resampling of synthesized audio** (realtime, and `pcm` from `/v1/audio/speech`). Chunks are resampled independently, so a TTS rate other than 24 kHz gets small discontinuities at chunk edges. OuteTTS produces 24 kHz, so no resampling happens there.

- **No rate limits.** `rate_limits.updated` is never sent. Clients treat it as optional.

- **Batch transcription.** whisper runs once the turn is committed, so its time (about 4% of the audio length with `ggml-base.en` on CPU) adds directly to response latency. There are no transcription deltas while the user speaks.

- **TTS is real-time only on a GPU.** On a Ryzen 9 7940HX, OuteTTS runs at real-time factor 1.15-1.63 (500M) and 2.6-3.1 (1B). On an RTX 4060 it runs at 0.28-0.58.

- **OuteTTS sometimes garbles a word, usually the first.** It is a sampled LLM-TTS: it can open with a pause inside the first word's duration and then compress the word. In a whisper check of 6 sentences starting with multi-syllable words, the 1B model got 5-6 of 6 first words right, varying by seed ("streaming" failed under 3 of 4 seeds). Lower temperatures moved the error to other words. The 500M model got 2-4 of 6. The effect is identical with and without streaming. Accepted as a model limit. A phoneme-based TTS (Kokoro, Piper) would avoid it.

- **Streamed TTS: first listening check done.** Streamed audio differs from whole-sentence vocoding (spectral SNR 17-24 dB), with unchanged intelligibility. An informal A/B listen found no audible difference on 3 sentences. On CPU, generation is slower than playback, so streamed audio will stall between chunks.

- **CUDA out-of-memory aborts the process.** ggml aborts rather than returning an error, so one engine server per GPU is the safe limit on 8 GiB.

- **One voice, English only.** `voice` is ignored in favour of the built-in `en_male_1` profile. Text is reduced to ASCII words, so accented letters are dropped. Speaker-profile files are not loaded yet.

- **ggml version skew.** whisper.cpp (ggml 0.23) links against llama.cpp's ggml 0.25. It is verified for the installed builds only; see `design.md`.

## LLM layer

- **Embedding input is capped at 8192 tokens by default**, also for models with a longer context; `-c N` raises the cap. The whole input must fit one micro-batch, and its buffers grow with the square of the size.

- **Prompt-cache slots share one KV buffer.** Attention covers the cells of every slot, so filled slots slow generation (about 14% with three 2k-token slots on CPU). Separate buffers would split `n_ctx` between slots instead.

- **No context shift.** A conversation that fills `n_ctx` ends with `finish_reason: "length"`; nothing is discarded to make room.

- **No batching.** One context behind a mutex. `workers > 1` gains nothing with `spore_llama`.

- **Only a leading `<think>` block is separated.** A block opened by the chat template is detected only by a backend that emits the tag, as `spore_llama` does.

- **Unsupported request features:** tool calls, image and audio content, `n > 1`, logprobs, token-array inputs to embeddings.

- **Ignored sampling fields.** `presence_penalty`, `frequency_penalty`, `logit_bias` and embeddings `dimensions` are accepted and ignored. Clients send the penalties by default, so refusing them would break those clients.

- **Duplicate JSON keys: the first wins.** A proxy that parses with Python or JavaScript reads the last. Rejecting duplicates costs O(n^2) per object without a hash.

- **Embeddings are printed with 17 digits.** Float vectors go out at double precision. That matches llama-server, but `%.9g` would round-trip float32 in about half the bytes. `encoding_format: "base64"` already avoids the cost.
