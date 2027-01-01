/* Unit tests for the parser, JSON and helpers. */
#include "port.h"

#include "internal.h"
#include "spore_json.h"

#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;

#define CHECK(cond)                                                       \
    do {                                                                  \
        checks++;                                                         \
        if (!(cond)) {                                                    \
            failures++;                                                   \
            fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #cond); \
        }                                                                 \
    } while (0)

static spore_str S(const char *s) { return (spore_str){s, strlen(s)}; }

static long parse(const char *text, spore_req *req) {
    size_t scan = 0;
    return spore__parse_head(text, strlen(text), 8192, &scan, req);
}

static void test_random(void) {
    unsigned char a[300] = {0}, b[300] = {0};
    static const unsigned char zero[16];
    CHECK(spore_random(a, sizeof a - 1) == 0 && spore_random(b, sizeof b) == 0);
    CHECK(memcmp(a, b, 16) != 0);
    CHECK(memcmp(a + sizeof a - 1 - 16, zero, 16) != 0); /* filled to the end */
    CHECK(a[sizeof a - 1] == 0);                         /* and not past it */
    CHECK(spore_random(a, 0) == 0);
}

static void test_parse_head(void) {
    spore_req r;
    const char *ok = "GET /a/b?x=1&y=%20 HTTP/1.1\r\nHost: localhost\r\n"
                     "X-Pad:  v  \r\n\r\nBODY";
    CHECK(parse(ok, &r) == (long)(strlen(ok) - 4));
    CHECK(spore_str_eq(r.method, "GET"));
    CHECK(spore_str_eq(r.path, "/a/b"));
    CHECK(spore_str_eq(r.query, "x=1&y=%20"));
    CHECK(r.minor == 1);
    CHECK(r.n_headers == 2);
    CHECK(spore_str_eq(spore_header_get(&r, "x-pad"), "v"));
    CHECK(spore_str_eq(spore_header_get(&r, "HOST"), "localhost"));

    CHECK(parse("GET / HTTP/1.1\r\nHost: x\r\n", &r) == 0); /* incomplete */
    CHECK(parse("GET / HTTP/1.0\r\n\r\n", &r) > 0 && r.minor == 0);
    /* An absent query is an empty span at the end of the target, not NULL. */
    CHECK(r.query.len == 0 && r.query.ptr == r.target.ptr + r.target.len);
    CHECK(parse("GET / HTTP/2.0\r\n\r\n", &r) == -505);
    CHECK(parse("GET  / HTTP/1.1\r\n\r\n", &r) == -400);
    CHECK(parse("GET http://x/ HTTP/1.1\r\n\r\n", &r) == -400);
    CHECK(parse("GET / HTTP/1.1\r\nBad Name: x\r\n\r\n", &r) == -400);
    CHECK(parse("GET / HTTP/1.1\r\n folded\r\n\r\n", &r) == -400);
    CHECK(parse("GET / HTTP/1.1\r\nA: b\nc\r\n\r\n", &r) == -400);
    CHECK(parse("GET / HTTP/1.1\r\nA: \x01\r\n\r\n", &r) == -400);
    CHECK(parse("G\x7f / HTTP/1.1\r\n\r\n", &r) == -400);

    /* incremental scan across split reads */
    const char *full = "GET / HTTP/1.1\r\nHost: a\r\n\r\n";
    size_t scan = 0;
    for (size_t n = 1; n < strlen(full); n++)
        CHECK(spore__parse_head(full, n, 8192, &scan, &r) == 0);
    CHECK(spore__parse_head(full, strlen(full), 8192, &scan, &r) ==
          (long)strlen(full));

    /* limits */
    char big[256];
    memset(big, 'a', sizeof big);
    scan = 0;
    CHECK(spore__parse_head(big, sizeof big, 100, &scan, &r) == -431);
    char many[4096] = "GET / HTTP/1.1\r\n";
    for (int i = 0; i <= SPORE_MAX_HEADERS; i++) strcat(many, "A: b\r\n");
    strcat(many, "\r\n");
    CHECK(parse(many, &r) == -431);
}

/* Decode `in` fed `step` bytes at a time, as reads would arrive. Returns
 * the final status; the decoded body and what follows it go to `out`. */
static int dechunk(const char *in, size_t step, size_t max_body, char *out,
                   size_t *out_len, size_t *body_len) {
    spore__chunked st = {0};
    char buf[512];
    size_t len = 0, fed = 0, n = strlen(in);
    int rc = 0;
    while (!rc && fed < n) {
        size_t k = n - fed < step ? n - fed : step;
        memcpy(buf + len, in + fed, k);
        len += k, fed += k;
        rc = spore__dechunk(&st, buf, &len, max_body, 64);
    }
    memcpy(buf + len, in + fed, n - fed); /* arrives after the body */
    len += n - fed;
    memcpy(out, buf, len);
    *out_len = len;
    *body_len = st.out;
    return rc;
}

static void test_dechunk(void) {
    const char *ok = "4;a=b\r\nWiki\r\n5 ;x\r\npedia\r\nE\r\n in\r\n\r\nchunks."
                     "\r\n0\r\nX-T: v\r\n\r\nNEXT";
    for (size_t step = 1; step <= strlen(ok); step++) {
        char out[512];
        size_t len, body;
        CHECK(dechunk(ok, step, 1000, out, &len, &body) == 1);
        CHECK(body == 23 && memcmp(out, "Wikipedia in\r\n\r\nchunks.", 23) == 0);
        CHECK(len == 27 && memcmp(out + 23, "NEXT", 4) == 0); /* kept */
    }
    char out[512];
    size_t len, body;
    CHECK(dechunk("0\r\n\r\n", 1, 0, out, &len, &body) == 1 && body == 0);
    CHECK(dechunk("3\r\nabc", 1, 1000, out, &len, &body) == 0); /* more */
    CHECK(dechunk("5\r\nhello\r\n", 1, 4, out, &len, &body) == -413);
    CHECK(dechunk("3\r\nabc\r\n2\r\n", 1, 4, out, &len, &body) == -413);
    CHECK(dechunk("FFFFFFFFFFFFFFFFFFFF\r\n", 64, 1000, out, &len, &body) == -413);
    CHECK(dechunk("3\nabc\r\n0\r\n\r\n", 1, 1000, out, &len, &body) == -400);
    CHECK(dechunk("3;a\nb\r\nabc\r\n", 1, 1000, out, &len, &body) == -400);
    CHECK(dechunk("3\r\nabcXX0\r\n\r\n", 1, 1000, out, &len, &body) == -400);
    CHECK(dechunk("\r\n", 1, 1000, out, &len, &body) == -400);
    CHECK(dechunk("-1\r\n", 1, 1000, out, &len, &body) == -400);
    CHECK(dechunk("3 x\r\n", 1, 1000, out, &len, &body) == -400);
    CHECK(dechunk("0\r\nNoColon\r\n\r\n", 1, 1000, out, &len, &body) == -400);
    CHECK(dechunk("0\r\nA: \x01\r\n\r\n", 1, 1000, out, &len, &body) == -400);
    char longline[128];
    memset(longline, ';', sizeof longline - 1);
    longline[0] = '1';
    longline[sizeof longline - 1] = '\0';
    CHECK(dechunk(longline, 1, 1000, out, &len, &body) == -400); /* > 64 */
}

static void test_tokens_and_hosts(void) {
    CHECK(spore__has_token(S("keep-alive, Close"), "close"));
    CHECK(!spore__has_token(S("closed"), "close"));
    CHECK(spore__has_token(S(" ,close ,"), "close"));

    CHECK(spore__host_allowed(S("localhost"), NULL));
    CHECK(spore__host_allowed(S("LOCALHOST:8080"), NULL));
    CHECK(spore__host_allowed(S("127.0.0.1:1"), NULL));
    CHECK(spore__host_allowed(S("[::1]:8080"), NULL));
    CHECK(spore__host_allowed(S("app.localhost"), NULL));
    CHECK(!spore__host_allowed(S(".localhost"), NULL));
    CHECK(!spore__host_allowed(S("localhost.evil.com"), NULL));
    CHECK(!spore__host_allowed(S("evil.com"), NULL));
    CHECK(!spore__host_allowed(S("127.0.0.2"), NULL));
    CHECK(!spore__host_allowed(S("localhost:80x"), NULL));
    CHECK(!spore__host_allowed(S("[::1]x"), NULL));
    CHECK(!spore__host_allowed(S(""), NULL));
    const char *hosts[] = {"", "spore.example.com", NULL};
    CHECK(spore__host_allowed(S("Spore.Example.com"), hosts));
    CHECK(spore__host_allowed(S("spore.example.com:443"), hosts));
    CHECK(!spore__host_allowed(S("x.spore.example.com"), hosts));
    CHECK(!spore__host_allowed(S(""), hosts));

    const char *extra[] = {"https://app.example", NULL};
    CHECK(spore__origin_allowed(S("http://localhost:5173"), NULL, 1));
    CHECK(spore__origin_allowed(S("https://127.0.0.1"), NULL, 1));
    CHECK(spore__origin_allowed(S("https://app.example"), extra, 1));
    CHECK(!spore__origin_allowed(S("https://app.example.org"), extra, 1));
    CHECK(!spore__origin_allowed(S("null"), NULL, 1));
    CHECK(!spore__origin_allowed(S("http://evil.com"), NULL, 1));
    CHECK(!spore__origin_allowed(S("file://localhost"), NULL, 1));
    CHECK(!spore__origin_allowed(S("http://localhost/x"), NULL, 1));
    CHECK(!spore__origin_allowed(S("http://localhost:5173"), extra, 0));
    CHECK(spore__origin_allowed(S("https://app.example"), extra, 0));
}

static void test_url(void) {
    char out[32];
    CHECK(spore_url_decode("a%20b+c", 7, out, sizeof out) == 5 &&
          strcmp(out, "a b+c") == 0);
    CHECK(spore_url_decode("%2", 2, out, sizeof out) == -1);
    CHECK(spore_url_decode("%zz", 3, out, sizeof out) == -1);
    CHECK(spore_url_decode("%00", 3, out, sizeof out) == -1);
    CHECK(spore_url_decode("abcd", 4, out, 4) == -1);
    CHECK(spore_url_decode("abc", 3, out, 4) == 3);

    spore_req r;
    CHECK(parse("GET /?a=1&bb=x+y%21&c HTTP/1.1\r\n\r\n", &r) > 0);
    CHECK(spore_query_get(&r, "bb", out, sizeof out) == 4 &&
          strcmp(out, "x y!") == 0);
    CHECK(spore_query_get(&r, "c", out, sizeof out) == 0);
    CHECK(spore_query_get(&r, "b", out, sizeof out) == -1);
}

static int jparse(spore_json *d, const char *text, char *buf) {
    strcpy(buf, text);
    return spore_json_parse(d, buf, strlen(buf));
}

static void test_json_read(void) {
    char buf[512];
    spore_json d;
    CHECK(jparse(&d, " {\"a\": [1, -2.5e1, true, null], \"s\": \"x\\ny\\u00e9"
                     "\\ud83d\\ude00\", \"o\": {}} ", buf) == 0);
    const spore_jnode *root = spore_json_root(&d);
    CHECK(root->type == SPORE_JOBJ && root->len == 3);
    const spore_jnode *a = spore_json_get(&d, root, "a");
    CHECK(a && a->type == SPORE_JARR && a->len == 4);
    long iv;
    double dv;
    int bv;
    const spore_jnode *e = spore_json_child(&d, a);
    CHECK(spore_json_int(e, &iv) == 0 && iv == 1);
    e = spore_json_next(&d, e);
    CHECK(spore_json_double(e, &dv) == 0 && dv == -25.0);
    CHECK(spore_json_int(e, &iv) == 0 && iv == -25);
    e = spore_json_next(&d, e);
    CHECK(spore_json_bool(e, &bv) == 0 && bv == 1);
    e = spore_json_next(&d, e);
    CHECK(e->type == SPORE_JNULL && !spore_json_next(&d, e));
    const spore_jnode *s = spore_json_get(&d, root, "s");
    CHECK(s && s->len == 9 && strcmp(s->str, "x\ny\xc3\xa9\xf0\x9f\x98\x80") == 0);
    CHECK(spore_json_get(&d, root, "o")->len == 0);
    CHECK(!spore_json_get(&d, root, "missing"));
    CHECK(!spore_json_get(&d, a, "a")); /* not an object */
    spore_json_free(&d);

    CHECK(jparse(&d, "{\"k\":\"\\ud800x\"}", buf) == 0); /* lone surrogate */
    CHECK(strcmp(spore_json_get(&d, spore_json_root(&d), "k")->str,
                 "\xef\xbf\xbdx") == 0);
    spore_json_free(&d);

    CHECK(jparse(&d, "1.5", buf) == 0 && spore_json_int(spore_json_root(&d), &iv) == -1);
    spore_json_free(&d);

    const char *bad[] = {"", "{", "[1,]", "{\"a\":1,}", "01", "1.", "-", ".5",
                         "\"a", "\"\x01\"", "\"\\x\"", "tru", "[1 2]",
                         "{\"a\" 1}", "{1:2}", "1 1", "\"\\u12\"", "nul",
                         "\"a\\u0000b\""};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        int rc = jparse(&d, bad[i], buf);
        if (rc == 0) fprintf(stderr, "accepted bad json: %s\n", bad[i]);
        CHECK(rc == -1);
        spore_json_free(&d);
    }

    char deep[200];
    memset(deep, '[', 100);
    memset(deep + 100, ']', 100);
    CHECK(spore_json_parse(&d, deep, sizeof deep) == -1); /* depth > 64 */
    spore_json_free(&d);
    memset(deep, '[', 64);
    memset(deep + 64, ']', 64);
    CHECK(spore_json_parse(&d, deep, 128) == 0);
    spore_json_free(&d);
}

static void test_json_write(void) {
    spore_buf b = {0};
    spore_json_str(&b, "a\"\\\n\x01\xc3\xa9\xff\xed\xa0\x80z", 12);
    CHECK(strcmp(b.ptr, "\"a\\\"\\\\\\n\\u0001\xc3\xa9\xef\xbf\xbd"
                        "\xef\xbf\xbd\xef\xbf\xbd\xef\xbf\xbdz\"") == 0);
    b.len = 0;
    spore_json_str(&b, "a\0b", 3); /* NUL: the reader refuses \u0000 */
    CHECK(strcmp(b.ptr, "\"a\xef\xbf\xbd" "b\"") == 0);
    b.len = 0;
    spore_json_num(&b, 0.7);
    spore_buf_puts(&b, ",");
    spore_json_num(&b, 1e300 * 1e300);
    spore_buf_puts(&b, ",");
    spore_json_num(&b, 42);
    CHECK(strcmp(b.ptr, "0.7,null,42") == 0);

    /* A comma-radix locale must not leak into JSON or number parsing. */
    if (setlocale(LC_NUMERIC, "de_DE.UTF-8")) {
        b.len = 0;
        spore_json_num(&b, 0.25);
        CHECK(strcmp(b.ptr, "0.25") == 0);
        char buf[16];
        spore_json d;
        double v = 0;
        CHECK(jparse(&d, "0.25", buf) == 0 &&
              spore_json_double(spore_json_root(&d), &v) == 0 && v == 0.25);
        spore_json_free(&d);
        setlocale(LC_NUMERIC, "C");
    }
    spore_buf_free(&b);
}

#ifdef SPORE_WITH_REALTIME
static double rms(const float *x, size_t from, size_t to) {
    double e = 0;
    for (size_t i = from; i < to; i++) e += (double)x[i] * x[i];
    return sqrt(e / (double)(to - from));
}

static void test_rt_audio(void) {
    /* base64: round trip through the encoder, then malformed input */
    unsigned char raw[256];
    for (int i = 0; i < 256; i++) raw[i] = (unsigned char)i;
    for (size_t n = 0; n <= 256; n += 37) {
        spore_buf b = {0};
        spore__base64(&b, raw, n);
        spore_buf_add(&b, "", 0);
        long got = spore__base64_decode(b.ptr ? b.ptr : (char *)"", b.len);
        CHECK(got == (long)n && (!n || memcmp(b.ptr, raw, n) == 0));
        spore_buf_free(&b);
    }
    char bad1[] = "abc", bad2[] = "ab=c", bad3[] = "a===", bad4[] = "ab!d";
    CHECK(spore__base64_decode(bad1, 3) == -1);
    CHECK(spore__base64_decode(bad2, 4) == -1);
    CHECK(spore__base64_decode(bad3, 4) == -1);
    CHECK(spore__base64_decode(bad4, 4) == -1);

    /* resampling: length, DC gain, pass band, anti-aliasing */
    enum { N = 24000 };
    float *x = malloc(N * sizeof *x);
    size_t m;
    for (int i = 0; i < N; i++) x[i] = 0.5f;
    float *y = spore__resample(x, N, 24000, 16000, &m);
    CHECK(y && m == 16000 && fabs(y[m / 2] - 0.5) < 1e-4);
    free(y);
    for (int i = 0; i < N; i++) x[i] = (float)sin(2 * 3.14159265358979 * 1000 * i / 24000.0);
    y = spore__resample(x, N, 24000, 16000, &m);
    CHECK(y && fabs(rms(y, 1000, m - 1000) - sqrt(0.5)) < 0.01); /* 1 kHz passes */
    free(y);
    for (int i = 0; i < N; i++) x[i] = (float)sin(2 * 3.14159265358979 * 10000 * i / 24000.0);
    y = spore__resample(x, N, 24000, 16000, &m);
    CHECK(y && rms(y, 1000, m - 1000) < 0.01 * sqrt(0.5)); /* 10 kHz: >40 dB down */
    free(y);
    y = spore__resample(x, N, 16000, 24000, &m); /* upsampling length */
    CHECK(y && m == 36000);
    free(y);
    CHECK(spore__resample(x, N, 0, 16000, &m) == NULL);
    free(x);

    float f[3] = {1.5f, -1.5f, 0.5f};
    unsigned char pcm[6];
    spore__float_to_pcm16le(f, 3, pcm);
    CHECK(pcm[0] == 0xFF && pcm[1] == 0x7F && pcm[2] == 0x00 && pcm[3] == 0x80);
}

static int asr_mode, n_asr, n_generate; /* asr_mode: 0 fails, 1 returns "", 2 "hi" */

static int asr_stub(void *self, const float *pcm, size_t n, spore_buf *out) {
    (void)self, (void)pcm, (void)n;
    n_asr++;
    spore_buf_puts(out, asr_mode == 2 ? "hi" : "");
    return asr_mode ? 0 : -1;
}

static spore_llm_finish llm_stub(void *self, const spore_llm_params *p,
                                 spore_llm_emit emit, void *ctx,
                                 spore_llm_usage *u) {
    (void)self, (void)p, (void)u;
    n_generate++;
    emit(ctx, "earlier", 7);
    return SPORE_LLM_STOP;
}

static atomic_int gen_returned;
static int tts_after_generate; /* synthesis ran after generate returned */

static spore_llm_finish llm_sentences(void *self, const spore_llm_params *p,
                                      spore_llm_emit emit, void *ctx,
                                      spore_llm_usage *u) {
    (void)self, (void)p, (void)u;
    emit(ctx, "One. ", 5);
    emit(ctx, "Two.", 4);
    atomic_store(&gen_returned, 1);
    return SPORE_LLM_STOP;
}

/* Waits up to 2 s for generate to return: synthesis must not block it. */
static int tts_wait(void *self, const char *text, size_t len, const char *voice,
                    spore_rt_emit_audio emit, void *ctx) {
    (void)self, (void)text, (void)len, (void)voice;
    for (int i = 0; i < 2000 && !atomic_load(&gen_returned); i++)
        nanosleep(&(struct timespec){0, 1000000}, NULL);
    tts_after_generate += atomic_load(&gen_returned);
    static const float pcm[160];
    return emit(ctx, pcm, 160) < 0;
}

/* Handle one event on a detached session; 1 if the server's output since
 * the last call contains `want`. */
static int rt_event(spore__rt_sess *s, const char *ev, const char *want) {
    char *e = strdup(ev);
    spore__rt_event(s, e, strlen(e));
    free(e);
    spore_buf out = {0};
    spore__resp_take(spore__ws_resp(spore__rt_ws(s)), &out);
    int hit = out.ptr && spore__find(out.ptr, out.len, want, strlen(want));
    spore_buf_free(&out);
    return hit;
}

static void test_rt_asr(void) {
    static const char append[] = "{\"type\":\"input_audio_buffer.append\",\"audio\":\"AAAAAA==\"}";
    static const char audio_item[] =
        "{\"type\":\"conversation.item.create\",\"item\":{\"type\":\"message\",\"role\":\"user\","
        "\"content\":[{\"type\":\"input_audio\",\"audio\":\"AAAAAA==\"}]}}";
    static const char text_item[] =
        "{\"type\":\"conversation.item.create\",\"item\":{\"type\":\"message\",\"role\":\"user\","
        "\"content\":[{\"type\":\"input_text\",\"text\":\"earlier\"}]}}";
    static const char respond[] =
        "{\"type\":\"response.create\",\"response\":{\"output_modalities\":[\"text\"]}}";

    /* No ASR: audio input is refused, transcripts are not. */
    spore_rt_backend be = {.llm = {.model = "stub", .generate = llm_stub}};
    spore_rt *rt = spore__rt_detached(&be, NULL);
    spore__rt_sess *s = rt ? spore__rt_open(rt) : NULL;
    CHECK(s != NULL);
    if (!s) return;
    rt_event(s, "{}", "");
    CHECK(rt_event(s, append, "no speech recognition"));
    CHECK(rt_event(s, audio_item, "no speech recognition"));
    CHECK(rt_event(s, "{\"type\":\"conversation.item.create\",\"item\":{\"type\":\"message\","
                      "\"role\":\"user\",\"content\":[{\"type\":\"input_audio\",\"transcript\":\"hi\"}]}}",
                   "conversation.item.added"));
    spore__rt_close(s);
    spore_rt_free(rt);

    /* A failed or empty transcript is not answered from earlier context. */
    be.asr = (spore_rt_asr){asr_stub, NULL, 16000};
    rt = spore__rt_detached(&be, NULL);
    for (asr_mode = 0; asr_mode < 2; asr_mode++) {
        s = rt ? spore__rt_open(rt) : NULL;
        CHECK(s != NULL);
        if (!s) break;
        n_generate = 0;
        rt_event(s, text_item, "");
        rt_event(s, audio_item, "");
        CHECK(rt_event(s, respond, "\"status\":\"failed\""));
        CHECK(n_generate == 0);
        spore__rt_close(s);
    }
    spore_rt_free(rt);

    /* VAD turns: noise gets no response at all; a failed transcription is
     * reported; two turns waiting for the worker share one response; a turn
     * followed by more speech waits for that to end. */
    static const struct {
        int mode, turns, tail, asr, generated;
        const char *want;
    } vad[] = {{1, 1, 0, 1, 0, NULL}, {0, 1, 0, 1, 0, "\"status\":\"failed\""},
               {2, 1, 0, 1, 1, "\"status\":\"completed\""},
               {2, 2, 0, 2, 1, "\"status\":\"completed\""},
               {2, 1, 2400, 1, 0, NULL}};
    rt = spore__rt_detached(&be, NULL);
    for (size_t k = 0; k < sizeof vad / sizeof *vad; k++) {
        s = rt ? spore__rt_open(rt) : NULL;
        CHECK(s != NULL);
        if (!s) break;
        enum { TURN = 24000 }; /* 0.3 s of square wave, then silence */
        size_t n = (size_t)(vad[k].turns * TURN + vad[k].tail);
        unsigned char *pcm = calloc(n, 2);
        for (size_t i = 0; i < n; i++)
            if (i % TURN < TURN * 3 / 10) pcm[2 * i + 1] = i / 20 % 2 ? 0x20 : 0xE0;
        spore_buf ev = {0};
        spore_buf_puts(&ev, "{\"type\":\"input_audio_buffer.append\",\"audio\":\"");
        spore__base64(&ev, pcm, n * 2);
        spore_buf_puts(&ev, "\"}");
        asr_mode = vad[k].mode;
        n_asr = n_generate = 0;
        rt_event(s, text_item, "");
        CHECK(rt_event(s, ev.ptr, vad[k].want ? vad[k].want : "\"response.") == !!vad[k].want);
        CHECK(n_asr == vad[k].asr);
        CHECK(n_generate == vad[k].generated);
        spore_buf_free(&ev);
        free(pcm);
        spore__rt_close(s);
    }
    spore_rt_free(rt);

    /* Synthesis runs outside the LLM callback. */
    spore_rt_backend sb = {.llm = {.model = "stub", .generate = llm_sentences},
                           .tts = {tts_wait, NULL, 16000}};
    spore_rt *srt = spore__rt_detached(&sb, NULL);
    s = srt ? spore__rt_open(srt) : NULL;
    CHECK(s != NULL);
    if (s) {
        rt_event(s, text_item, "");
        CHECK(rt_event(s, "{\"type\":\"response.create\"}", "\"status\":\"completed\""));
        CHECK(tts_after_generate == 2);
        spore__rt_close(s);
    }
    spore_rt_free(srt);

    /* Buffered plus item audio is bounded by max_input_s. */
    rt = spore__rt_detached(&be, &(spore_rt_config){.max_input_s = 1});
    s = rt ? spore__rt_open(rt) : NULL;
    CHECK(s != NULL);
    if (s) {
        enum { HALF = 24000 / 2 * 2 * 6 / 5 }; /* 0.6 s of 24 kHz PCM16 */
        unsigned char *pcm = calloc(1, HALF);
        spore_buf ev = {0};
        spore_buf_puts(&ev, "{\"type\":\"input_audio_buffer.append\",\"audio\":\"");
        spore__base64(&ev, pcm, HALF);
        spore_buf_puts(&ev, "\"}");
        rt_event(s, "{\"type\":\"session.update\",\"session\":{\"type\":\"realtime\","
                    "\"audio\":{\"input\":{\"turn_detection\":null}}}}", "");
        CHECK(!rt_event(s, ev.ptr, "\"error\""));
        ev.len = 0;
        spore_buf_puts(&ev, "{\"type\":\"conversation.item.create\",\"item\":{\"type\":"
                            "\"message\",\"role\":\"user\",\"content\":[{\"type\":"
                            "\"input_audio\",\"audio\":\"");
        spore__base64(&ev, pcm, HALF);
        spore_buf_puts(&ev, "\"}]}}");
        CHECK(rt_event(s, ev.ptr, "input audio limit"));
        rt_event(s, "{\"type\":\"input_audio_buffer.clear\"}", "");
        CHECK(!rt_event(s, ev.ptr, "input audio limit"));
        spore_buf_free(&ev);
        free(pcm);
        spore__rt_close(s);
    }
    spore_rt_free(rt);

    /* At max_sessions, a new session is refused until one closes. */
    rt = spore__rt_detached(&be, &(spore_rt_config){.max_sessions = 1});
    s = rt ? spore__rt_open(rt) : NULL;
    CHECK(s != NULL);
    errno = 0;
    CHECK(rt && spore__rt_open(rt) == NULL && errno == EBUSY);
    if (s) spore__rt_close(s);
    s = rt ? spore__rt_open(rt) : NULL;
    CHECK(s != NULL);
    if (s) spore__rt_close(s);
    spore_rt_free(rt);
}
#endif

static void reply_ud(spore_req *req, spore_resp *resp, void *ud) {
    (void)req;
    spore_reply(resp, 200, "text/plain", ud, strlen(ud));
}

/* A non-blocking client socket connected to `srv`. */
static spore__sock dial(spore_server *srv) {
    spore__sock fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET,
                            .sin_port = htons(spore_port(srv))};
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(connect(fd, (struct sockaddr *)&a, sizeof a) == 0);
    CHECK(spore__sock_setup(fd) == 0);
    return fd;
}

/* recv(), running the loop on this thread until something arrives. */
static ptrdiff_t recv_polling(spore_server *srv, spore__sock fd, char *buf,
                              size_t cap) {
    ptrdiff_t n = -1;
    for (int i = 0; i < 100 && n < 0; i++) {
        spore_poll(srv, 10);
        n = spore__sock_recv(fd, buf, cap);
    }
    return n;
}

/* GET `path` on a fresh connection, with header lines `headers`. Returns the
 * status, or -1. */
static int get_status_with(spore_server *srv, const char *path,
                           const char *headers) {
    spore__sock fd = dial(srv);
    char req[256], resp[256];
    int n = snprintf(req, sizeof req,
                     "GET %s HTTP/1.1\r\n%sConnection: close\r\n\r\n", path,
                     headers);
    int status = -1;
    if (spore__sock_send(fd, req, (size_t)n) == n) {
        ptrdiff_t k = recv_polling(srv, fd, resp, sizeof resp - 1);
        if (k > 0) {
            resp[k] = '\0';
            status = atoi(resp + 9); /* "HTTP/1.1 NNN" */
        }
    }
    spore__sock_close(fd);
    return status;
}

static int get_status(spore_server *srv, const char *path) {
    return get_status_with(srv, path, "Host: localhost\r\n");
}

/* The caller's lists may be gone once spore_new() returns. */
static void test_config_lists_are_copied(void) {
    char a[] = "http://a.example", b[] = "http://b.example", h[] = "h.example";
    const char *origins[] = {a, b, NULL}, *hosts[] = {h, NULL};
    spore_server *srv = spore_new(&(spore_config){
        .origins = origins, .origins_only = 1, .hosts = hosts});
    CHECK(srv != NULL);
    if (!srv) return;
    memset(a, 'x', sizeof a - 1);
    memset(b, 'x', sizeof b - 1);
    memset(h, 'x', sizeof h - 1);
    origins[0] = hosts[0] = NULL;
    char ok[] = "ok";
    CHECK(spore_route(srv, "GET", "/", reply_ud, ok) == 0);
    CHECK(get_status_with(srv, "/", "Host: h.example\r\n") == 200);
    CHECK(get_status_with(srv, "/", "Host: localhost\r\nOrigin: http://a.example\r\n") == 200);
    CHECK(get_status_with(srv, "/", "Host: localhost\r\nOrigin: http://b.example\r\n") == 200);
    CHECK(get_status_with(srv, "/", "Host: localhost\r\nOrigin: http://c.example\r\n") == 403);
    CHECK(get_status_with(srv, "/", "Host: xxxxxxxxx\r\n") == 403);
    spore_free(srv);
}

static void test_public_routes(void) {
    spore_server *srv = spore_new(&(spore_config){.token = "t"});
    CHECK(srv != NULL);
    if (!srv) return;
    char a[] = "a";
    CHECK(spore_route(srv, "GET", "/p/private", reply_ud, a) == 0);
    CHECK(spore_route_public(srv, "GET", "/p/*", reply_ud, a) == 0);
    CHECK(spore_route(srv, "GET", "/p/late", reply_ud, a) == 0);
    CHECK(spore_route_public(srv, "POST", "/post", reply_ud, a) == 0);
    CHECK(spore_route(srv, "GET", "/post", reply_ud, a) == 0);
    CHECK(get_status(srv, "/p/x") == 200);
    CHECK(get_status(srv, "/p/private") == 401); /* registered first */
    CHECK(get_status(srv, "/p/late") == 200);    /* the prefix matches first */
    CHECK(get_status(srv, "/post") == 401);      /* public for POST only */
    CHECK(get_status(srv, "/unknown") == 401);   /* not 404 */
    CHECK(get_status_with(srv, "/p/x", "Host: evil.com\r\n") == 403);
    CHECK(get_status_with(srv, "/p/x", "Host: localhost\r\nOrigin: http://evil.com\r\n") == 403);
    CHECK(get_status_with(srv, "/p/private", "Host: localhost\r\nAuthorization: Bearer t\r\n") == 200);
    spore_free(srv);
}

static void test_unroute(void) {
    spore_server *srv = spore_new(&(spore_config){0});
    CHECK(srv != NULL);
    if (!srv) return;
    char a[] = "a", b[] = "b";
    CHECK(spore_route(srv, "GET", "/a", reply_ud, a) == 0);
    CHECK(spore_route(srv, "GET", "/b", reply_ud, b) == 0);
    CHECK(spore_route(srv, "GET", "/c", reply_ud, a) == 0);
    CHECK(get_status(srv, "/a") == 200);
    spore__unroute(srv, a);
    CHECK(get_status(srv, "/a") == 404);
    CHECK(get_status(srv, "/b") == 200);
    CHECK(get_status(srv, "/c") == 404);
    spore_free(srv);
}

static void keep_resp(spore_req *req, spore_resp *resp, void *ud) {
    (void)req;
    *(spore_resp **)ud = resp;
}

/* Connect, GET /late and wait for its handler. */
static spore__sock dial_late(spore_server *srv, spore_resp **kept) {
    CHECK(spore_route(srv, "GET", "/late", keep_resp, kept) == 0);
    spore__sock fd = dial(srv);
    static const char req[] = "GET /late HTTP/1.1\r\nHost: localhost\r\n\r\n";
    CHECK(spore__sock_send(fd, req, sizeof req - 1) == (ptrdiff_t)(sizeof req - 1));
    for (int i = 0; i < 100 && !*kept; i++) spore_poll(srv, 10);
    CHECK(*kept != NULL);
    return fd;
}

/* Polls needed to pass `ms`; a loop that spins needs thousands. */
static int count_polls(spore_server *srv, int ms) {
    int n = 0;
    for (int64_t end = spore__now_ms() + ms; spore__now_ms() < end; n++)
        spore_poll(srv, ms);
    return n;
}

/* A reply made long after the client's half-close still arrives, and the
 * loop sleeps meanwhile. `extra` bytes of further input fill the buffer, so
 * the server stops reading before it sees EOF. */
static void test_late_reply_after_half_close(size_t extra) {
    spore_resp *kept = NULL;
    spore_server *srv = spore_new(&(spore_config){0});
    CHECK(srv != NULL);
    if (!srv) return;
    spore__sock fd = dial_late(srv, &kept);
    char *junk = calloc(1, extra + 1);
    CHECK(junk && spore__sock_send(fd, junk, extra) == (ptrdiff_t)extra);
    free(junk);
    spore__sock_shut_write(fd);
    for (int i = 0; i < 5; i++) spore_poll(srv, 10); /* take in the EOF */
    CHECK(count_polls(srv, 200) < 50);
    if (kept) {
        CHECK(!spore_closed(kept));
        CHECK(spore_reply(kept, 200, "text/plain", "late", 4) == 0);
    }
    char buf[256];
    ptrdiff_t n = recv_polling(srv, fd, buf, sizeof buf);
    CHECK(n > 12 && memcmp(buf, "HTTP/1.1 200", 12) == 0);
    spore__sock_close(fd);
    spore_free(srv);
}

/* A half-closed client that stops reading does not make the loop spin, and
 * gets the whole reply once it reads. */
static void test_blocked_reply_after_half_close(void) {
    enum { SIZE = 32 << 20 };
    spore_resp *kept = NULL;
    spore_server *srv = spore_new(&(spore_config){0});
    char *body = calloc(1, SIZE);
    CHECK(srv && body);
    if (srv && body) {
        spore__sock fd = dial_late(srv, &kept);
        spore__sock_shut_write(fd);
        for (int i = 0; i < 5; i++) spore_poll(srv, 10);
        if (kept) CHECK(spore_reply(kept, 200, "text/plain", body, SIZE) == 0);
        for (int i = 0; i < 20; i++) spore_poll(srv, 10); /* fill buffers */
        CHECK(count_polls(srv, 300) < 100);
        size_t got = 0;
        ptrdiff_t n;
        while ((n = recv_polling(srv, fd, body, SIZE)) > 0) got += (size_t)n;
        CHECK(n == 0 && got > SIZE);
        spore__sock_close(fd);
    }
    free(body);
    spore_free(srv);
}

/* Failures set errno, also where the platform reports them elsewhere. */
static void test_new_sets_errno(void) {
    spore_server *srv = spore_new(&(spore_config){0});
    CHECK(srv != NULL);
    if (!srv) return;
    errno = 0;
    CHECK(!spore_new(&(spore_config){.port = spore_port(srv)}));
    CHECK(errno == EADDRINUSE || errno == EACCES);
    spore_free(srv);
#ifndef SPORE__UNIX_SOCKETS
    CHECK(!spore_new(&(spore_config){.unix_path = "x.sock"}) && errno == ENOTSUP);
#endif
}

#ifndef _WIN32 /* static.c is not ported */
static void serve_ud(spore_req *req, spore_resp *resp, void *ud) {
    spore_serve_dir(req, resp, ud);
}

static void tail_null(spore_req *req, spore_resp *resp, void *ud) {
    (void)ud;
    spore_reply(resp, req->tail.ptr ? 500 : 200, "text/plain", "", 0);
}

/* An exact route serves req->path; a prefix route serves req->tail. */
static void test_serve_dir_routes(void) {
    char root[] = "/tmp/spore-unit-XXXXXX", file[64];
    CHECK(mkdtemp(root) != NULL);
    snprintf(file, sizeof file, "%s/index.html", root);
    FILE *f = fopen(file, "w");
    CHECK(f != NULL);
    if (f) fputs("hi\n", f), fclose(f);
    spore_server *srv = spore_new(&(spore_config){0});
    CHECK(srv != NULL);
    if (srv) {
        CHECK(spore_route(srv, "GET", "/index.html", serve_ud, root) == 0);
        CHECK(spore_route(srv, "GET", "/files/*", serve_ud, root) == 0);
        CHECK(spore_route(srv, "GET", "/exact", tail_null, NULL) == 0);
        CHECK(get_status(srv, "/index.html") == 200);
        CHECK(get_status(srv, "/files/index.html") == 200);
        CHECK(get_status(srv, "/files/") == 200);
        CHECK(get_status(srv, "/exact") == 200);
        spore_free(srv);
    }
    unlink(file);
    rmdir(root);
}
#endif

int main(void) {
    test_random();
    test_parse_head();
    test_dechunk();
    test_unroute();
    test_public_routes();
    test_config_lists_are_copied();
#ifndef _WIN32
    test_serve_dir_routes();
#endif
    test_late_reply_after_half_close(0);
    test_late_reply_after_half_close(20000);
    test_blocked_reply_after_half_close();
    test_new_sets_errno();
    test_tokens_and_hosts();
    test_url();
    test_json_read();
    test_json_write();
#ifdef SPORE_WITH_REALTIME
    test_rt_audio();
    test_rt_asr();
#endif
    printf("%d/%d checks passed\n", checks - failures, checks);
    return failures != 0;
}
