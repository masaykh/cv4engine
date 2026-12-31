/* cv4_ipc_test.c - checks a transport of cv4_ipc and times it. Builds on Windows
 * and on Linux, against cv4_ipc_sock.c (which on Windows holds the pipe too).
 *
 *   cv4_ipc_test server <endpoint> [clients]   answer `clients` clients one after another (default 2)
 *   cv4_ipc_test client <endpoint> [calls]     the checks, then `calls` timed calls (default 20000)
 *   cv4_ipc_test port                          print a free tcp endpoint
 *
 * endpoint: tcp:127.0.0.1:PORT, or on Windows a pipe name (\\.\pipe\name).
 * The two sides may be on different systems (Windows and WSL share 127.0.0.1).
 * The client connects twice: the second time checks that the server takes a new
 * client after the first has gone, as the engine does for the next game's host.
 * Exit code 0: all checks passed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cv4_ipc.h"

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
static double now_s(void)
{
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / (double)f.QuadPart;
}
#else
#  include <time.h>
static double now_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}
#endif

#define BIG (3u * 1024u * 1024u)        /* as large as a big map's snapshot */

static unsigned g_posted = 0, g_posted_sum = 0;

/* method 1: answer = request with every byte + 1; 2: empty answer; 3: an error;
 * 4: how many posts came and the sum of their first bytes; 5 (async): counted. */
static int handler(uint16_t iface, uint16_t method, const void* req, uint32_t n,
                   void* resp, uint32_t cap, void* user)
{
    (void)user;
    if (iface != CV4_IFACE_CONTROL) return -1;
    if (method == 1) {
        uint32_t i;
        if (n > cap) return -1;
        for (i = 0; i < n; ++i) ((uint8_t*)resp)[i] = (uint8_t)(((const uint8_t*)req)[i] + 1);
        return (int)n;
    }
    if (method == 2) return 0;
    if (method == 3) return -1;
    if (method == 4) { uint32_t v[2]; v[0] = g_posted; v[1] = g_posted_sum; memcpy(resp, v, sizeof v); return (int)sizeof v; }
    if (method == 5) { ++g_posted; if (n) g_posted_sum += ((const uint8_t*)req)[0] + ((const uint8_t*)req)[n - 1]; return 0; }
    return -1;
}

static int run_server(const char* endpoint, int clients)
{
    int i;
    cv4_ipc_set_handler(handler, NULL);
    for (i = 0; i < clients; ++i) {
        int rc, n = 0;
        cv4_ipc_conn* c = cv4_ipc_listen_accept(endpoint);
        if (!c) { fprintf(stderr, "[server] listen/accept failed\n"); return 2; }
        while ((rc = cv4_ipc_serve_one(c)) == 0) ++n;
        fprintf(stderr, "[server] client %d: %d frames, ended with %d (%s)\n", i + 1, n, rc, rc == -1 ? "clean end" : "ERROR");
        cv4_ipc_close(c);
        if (rc != -1) return 1;
    }
    return 0;
}

static int g_fail = 0;
#define CHECK(what, cond) do { if (!(cond)) { ++g_fail; fprintf(stderr, "[client] FAIL: %s\n", what); } else fprintf(stderr, "[client] ok: %s\n", what); } while (0)

static int run_client(const char* endpoint, int calls)
{
    static uint8_t big[BIG], back[BIG];
    uint8_t small[64], resp[256], flags = 0;
    uint32_t v[2] = { 0, 0 }, i;
    int rc, k, ok;
    double t0, t1;
    cv4_ipc_conn* c = cv4_ipc_connect(endpoint);
    if (!c) { fprintf(stderr, "[client] connect failed\n"); return 2; }

    for (i = 0; i < sizeof small; ++i) small[i] = (uint8_t)i;
    rc = cv4_ipc_call(c, CV4_IFACE_CONTROL, 1, small, sizeof small, resp, sizeof resp, &flags);
    ok = rc == (int)sizeof small && flags == CV4_IPC_FLAG_RESPONSE;
    for (i = 0; ok && i < sizeof small; ++i) ok = resp[i] == (uint8_t)(i + 1);
    CHECK("call with a small payload", ok);

    flags = 0xff;
    rc = cv4_ipc_call(c, CV4_IFACE_CONTROL, 2, NULL, 0, resp, sizeof resp, &flags);
    CHECK("empty request, empty answer is 0 and not an end", rc == 0 && flags == CV4_IPC_FLAG_RESPONSE);

    rc = cv4_ipc_call(c, CV4_IFACE_CONTROL, 3, small, 4, resp, sizeof resp, &flags);
    CHECK("handler error comes back with the error flag and a message", rc > 0 && (flags & CV4_IPC_FLAG_ERROR));

    for (i = 0; i < BIG; ++i) big[i] = (uint8_t)(i * 7 + (i >> 11));
    for (k = 0; k < 10; ++k) {              /* posts of mixed sizes, back to back */
        uint32_t n = k % 3 == 0 ? BIG : k % 3 == 1 ? 5000u : 17u;
        rc = cv4_ipc_post(c, CV4_IFACE_CONTROL, 5, big + k, n);
        if (rc != 0) break;
        v[1] += big[k] + big[k + n - 1];
    }
    CHECK("ten posts sent", k == 10);
    {
        uint32_t got[2] = { 0, 0 };
        rc = cv4_ipc_call(c, CV4_IFACE_CONTROL, 4, NULL, 0, got, sizeof got, &flags);
        CHECK("the posts arrived whole and in order before the next call", rc == 8 && got[0] == 10 && got[1] == v[1]);
    }

    /* The answer buffer of the server is 256 KB: a larger echo must fail cleanly. */
    rc = cv4_ipc_call(c, CV4_IFACE_CONTROL, 1, big, 200u * 1024u, back, BIG, &flags);
    ok = rc == 200 * 1024 && !(flags & CV4_IPC_FLAG_ERROR);
    for (i = 0; ok && i < 200u * 1024u; ++i) ok = back[i] == (uint8_t)(big[i] + 1);
    CHECK("200 KB there and back", ok);

    rc = cv4_ipc_call(c, CV4_IFACE_CONTROL, 1, big, 100, resp, 10, &flags);
    CHECK("answer larger than the caller's buffer gives -7", rc == -7);
    cv4_ipc_close(c);

    /* Again: the server must take the next client; the stream starts fresh. */
    c = cv4_ipc_connect(endpoint);
    CHECK("second connection", c != NULL);
    if (!c) return 1;
    rc = cv4_ipc_call(c, CV4_IFACE_CONTROL, 1, small, sizeof small, resp, sizeof resp, &flags);
    CHECK("call on the second connection", rc == (int)sizeof small && resp[5] == 6);

    t0 = now_s();
    for (k = 0; k < calls; ++k) {
        rc = cv4_ipc_call(c, CV4_IFACE_CONTROL, 2, NULL, 0, resp, sizeof resp, NULL);
        if (rc != 0) break;
    }
    t1 = now_s();
    CHECK("timed calls", k == calls);
    printf("%s: %d empty calls in %.3f s = %.1f us a call\n", endpoint, calls, t1 - t0, (t1 - t0) * 1e6 / (calls ? calls : 1));

    t0 = now_s();
    for (k = 0; k < 200; ++k) if (cv4_ipc_post(c, CV4_IFACE_CONTROL, 5, big, 1024u * 1024u) != 0) break;
    rc = cv4_ipc_call(c, CV4_IFACE_CONTROL, 2, NULL, 0, resp, sizeof resp, NULL);
    t1 = now_s();
    CHECK("200 posts of 1 MB", k == 200 && rc == 0);
    printf("%s: 200 MB posted in %.3f s = %.0f MB/s\n", endpoint, t1 - t0, 200.0 / (t1 - t0));

    t0 = now_s();
    for (k = 0; k < 2000; ++k) {
        if (cv4_ipc_post(c, CV4_IFACE_CONTROL, 5, big, 60u * 1024u) != 0) break;
        if (cv4_ipc_call(c, CV4_IFACE_CONTROL, 2, NULL, 0, resp, sizeof resp, NULL) != 0) break;
    }
    t1 = now_s();
    CHECK("2000 times a 60 KB post and a poll (a game's tick)", k == 2000);
    printf("%s: post 60 KB + poll: %.1f us a pair\n", endpoint, (t1 - t0) * 1e6 / 2000);

    cv4_ipc_close(c);
    fprintf(stderr, "[client] %s\n", g_fail ? "FAILED" : "all checks passed");
    return g_fail ? 1 : 0;
}

int main(int argc, char** argv)
{
    if (argc >= 2 && strcmp(argv[1], "port") == 0) {
        char ep[64];
        if (cv4_ipc_tcp_endpoint(ep, sizeof ep) < 0) return 2;
        printf("%s\n", ep);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "server") == 0) return run_server(argv[2], argc >= 4 ? atoi(argv[3]) : 2);
    if (argc >= 3 && strcmp(argv[1], "client") == 0) return run_client(argv[2], argc >= 4 ? atoi(argv[3]) : 20000);
    fprintf(stderr, "usage: cv4_ipc_test server|client <endpoint> [n]  |  cv4_ipc_test port\n");
    return 2;
}
