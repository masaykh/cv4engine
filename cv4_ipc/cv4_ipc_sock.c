/* cv4_ipc_sock.c - the whole cv4_ipc API over a TCP socket on 127.0.0.1, and on
 * Windows also the choice between that and the named pipe.
 *
 * Why this exists: cv4_engine can be a native Linux program while cv4_modhost
 * stays a 32-bit Windows program (it has to load the mod's Windows DLL) and runs
 * under Wine. A Windows named pipe does not reach a Linux program; a socket does.
 *
 * Why loopback TCP and not a Unix-domain socket: the Windows program under Wine
 * reaches 127.0.0.1 with plain Winsock in every Wine version, and Wine hands the
 * call straight to the Linux kernel. AF_UNIX from a Windows program needs a new
 * Wine, and its path would have to be translated between the two worlds.
 *
 * Endpoints:
 *   "tcp:127.0.0.1:PORT"   a socket (this file)
 *   anything else          a Windows pipe name (cv4_ipc_pipe_win.c), Windows only
 *
 * The frames, the return values (-9 for a clean end, -7 too large, -8 wrong
 * correlation) and the rules of use are those of the pipe: blocking calls, one
 * client at a time, one thread uses a connection at a time. Other failures are
 * negative numbers below -10000 (-(WSA error) on Windows, -(10000 + errno) on
 * Linux), so that they can never be taken for one of the three above.
 *
 * Building:
 *   Linux     this file alone (BSD sockets).
 *   Windows   this file alone as well: it takes cv4_ipc_pipe_win.c in by
 *             #include, under other names, so both transports are in the
 *             program and the endpoint decides. Link ws2_32. Do not compile
 *             cv4_ipc_pipe_win.c beside it. -DCV4_IPC_NO_PIPE leaves the pipe out.
 */
#include "cv4_ipc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <windows.h>
typedef SOCKET sk_t;
#  define SK_BAD           INVALID_SOCKET
#  define sk_close(s)      closesocket(s)
#  define sk_errno()       ((int)WSAGetLastError())
#  define sk_fail(e)       (-(int)(e))                 /* WSA errors are 10004 and up */
#  define SK_SEND_FLAGS    0
#  define sk_snprintf      _snprintf
typedef int sk_len_t;
#else
#  include <errno.h>
#  include <unistd.h>
#  include <time.h>
#  include <sys/types.h>
#  include <sys/socket.h>
#  include <sys/uio.h>
#  include <sys/select.h>
#  include <netinet/in.h>
#  include <netinet/tcp.h>
#  include <arpa/inet.h>
typedef int sk_t;
#  define SK_BAD           (-1)
#  define sk_close(s)      close(s)
#  define sk_errno()       (errno)
#  define sk_fail(e)       (-(10000 + (int)(e)))
#  ifdef MSG_NOSIGNAL
#    define SK_SEND_FLAGS  MSG_NOSIGNAL                /* a closed peer is an error, not a signal */
#  else
#    define SK_SEND_FLAGS  0
#  endif
#  define sk_snprintf      snprintf
typedef socklen_t sk_len_t;
#endif

/* ───────────────────────────── the pipe, under other names ───────────────────────────── */

#if defined(_WIN32) && !defined(CV4_IPC_NO_PIPE)
#  define CV4_IPC_HAVE_PIPE 1
typedef struct cv4_pipe_conn cv4_pipe_conn;
#  define cv4_ipc_conn              cv4_pipe_conn
#  define cv4_ipc_connect           cv4_pipe_connect
#  define cv4_ipc_listen_accept     cv4_pipe_listen_accept
#  define cv4_ipc_close             cv4_pipe_close
#  define cv4_ipc_send              cv4_pipe_send
#  define cv4_ipc_recv              cv4_pipe_recv
#  define cv4_ipc_call              cv4_pipe_call
#  define cv4_ipc_post              cv4_pipe_post
#  define cv4_ipc_set_handler       cv4_pipe_set_handler
#  define cv4_ipc_serve_one         cv4_pipe_serve_one
#  define cv4_ipc_default_endpoint  cv4_pipe_default_endpoint
#  include "cv4_ipc_pipe_win.c"
#  undef cv4_ipc_conn
#  undef cv4_ipc_connect
#  undef cv4_ipc_listen_accept
#  undef cv4_ipc_close
#  undef cv4_ipc_send
#  undef cv4_ipc_recv
#  undef cv4_ipc_call
#  undef cv4_ipc_post
#  undef cv4_ipc_set_handler
#  undef cv4_ipc_serve_one
#  undef cv4_ipc_default_endpoint
#endif

/* ───────────────────────────── a connection ───────────────────────────── */

#define SK_RBUF (64 * 1024)

struct cv4_ipc_conn
{
#ifdef CV4_IPC_HAVE_PIPE
    cv4_pipe_conn*  pipe;               /* set: everything goes to the pipe file */
#endif
    sk_t            s;
    uint32_t        next_correlation;
    uint32_t        rpos, rlen;         /* bytes received and not yet handed out */
    uint8_t         rbuf[SK_RBUF];
};

static int sk_is_tcp(const char* endpoint)
{
    return endpoint && strncmp(endpoint, "tcp:", 4) == 0;
}

int cv4_ipc_is_tcp(const char* endpoint) { return sk_is_tcp(endpoint); }

static void sk_sleep_ms(unsigned ms)
{
#if defined(_WIN32)
    Sleep(ms);
#else
    struct timespec t;
    t.tv_sec = ms / 1000; t.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&t, NULL);
#endif
}

static unsigned sk_now_ms(void)
{
#if defined(_WIN32)
    return (unsigned)GetTickCount();
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned)(t.tv_sec * 1000u + t.tv_nsec / 1000000u);
#endif
}

static int sk_startup(void)
{
#if defined(_WIN32)
    static int done = 0;
    if (!done) {
        WSADATA d;
        if (WSAStartup(MAKEWORD(2, 2), &d) != 0) {
            fprintf(stderr, "[cv4_ipc] WSAStartup failed: %d\n", sk_errno());
            return -1;
        }
        done = 1;
    }
#endif
    return 0;
}

/* "tcp:127.0.0.1:PORT" -> address. Numbers only: no name lookup. */
static int sk_parse(const char* endpoint, struct sockaddr_in* a)
{
    char host[64];
    const char* p;
    const char* colon;
    size_t n;
    unsigned long port;
    if (!sk_is_tcp(endpoint)) return -1;
    p = endpoint + 4;
    colon = strrchr(p, ':');
    if (!colon || colon == p) return -1;
    n = (size_t)(colon - p);
    if (n >= sizeof host) return -1;
    memcpy(host, p, n); host[n] = 0;
    port = strtoul(colon + 1, NULL, 10);
    if (port == 0 || port > 65535) return -1;
    memset(a, 0, sizeof *a);
    a->sin_family = AF_INET;
    a->sin_port = htons((unsigned short)port);
    a->sin_addr.s_addr = inet_addr(host);
    if (a->sin_addr.s_addr == (unsigned long)0xffffffffu) return -1;   /* INADDR_NONE */
    return 0;
}

/* Before connect and before listen. Windows has a short way for 127.0.0.1 that
 * skips most of the network stack; it has to be asked for on both sides. Where
 * it is not known (Wine, old Windows) the call fails and nothing is lost. */
static void sk_tune_first(sk_t s)
{
#if defined(_WIN32)
    DWORD on = 1, got = 0;
    WSAIoctl(s, 0x98000010u /* SIO_LOOPBACK_FAST_PATH */, &on, sizeof on, NULL, 0, &got, NULL, NULL);
#else
    (void)s;
#endif
}

static void sk_tune(sk_t s)
{
    int one = 1;
    /* A request must leave at once: every call waits for its answer. */
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof one);
#if !defined(_WIN32) && defined(SO_NOSIGPIPE)
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, (const char*)&one, sizeof one);
#endif
}

static cv4_ipc_conn* sk_new(sk_t s)
{
    cv4_ipc_conn* c = (cv4_ipc_conn*)calloc(1, sizeof *c);
    if (!c) { sk_close(s); return NULL; }
    c->s = s;
    c->next_correlation = 1;
    return c;
}

/* The peer going away is a clean end, as a broken pipe is for the pipe. */
static int sk_is_gone(int e)
{
#if defined(_WIN32)
    return e == WSAECONNRESET || e == WSAECONNABORTED || e == WSAESHUTDOWN || e == WSAENOTCONN;
#else
    return e == ECONNRESET || e == EPIPE || e == ENOTCONN;
#endif
}

static int sk_write_all(sk_t s, const void* buf, uint32_t n)
{
    const char* p = (const char*)buf;
    uint32_t remaining = n;
    while (remaining > 0) {
        int wrote = (int)send(s, p, (int)remaining, SK_SEND_FLAGS);
        if (wrote <= 0) {
            int e = sk_errno();
#if !defined(_WIN32)
            if (wrote < 0 && e == EINTR) continue;
#endif
            return sk_fail(e ? e : 1);
        }
        p         += wrote;
        remaining -= (uint32_t)wrote;
    }
    return 0;
}

/* n bytes, or 0 for a clean end, or a negative error: as read_all of the pipe. */
static int sk_read_all(cv4_ipc_conn* c, void* buf, uint32_t n)
{
    uint8_t* p = (uint8_t*)buf;
    uint32_t remaining = n;
    while (remaining > 0) {
        int got;
        if (c->rlen > c->rpos) {
            uint32_t take = c->rlen - c->rpos;
            if (take > remaining) take = remaining;
            memcpy(p, c->rbuf + c->rpos, take);
            c->rpos += take; p += take; remaining -= take;
            continue;
        }
        /* Much to read: straight into the caller's buffer. Little: whatever has
         * arrived, so a header and its payload cost one call. */
        if (remaining >= SK_RBUF) got = (int)recv(c->s, (char*)p, (int)remaining, 0);
        else                      got = (int)recv(c->s, (char*)c->rbuf, SK_RBUF, 0);
        if (got < 0) {
            int e = sk_errno();
#if !defined(_WIN32)
            if (e == EINTR) continue;
#endif
            if (sk_is_gone(e)) return 0;
            return sk_fail(e ? e : 1);
        }
        if (got == 0) return 0;         /* clean EOF */
        if (remaining >= SK_RBUF) { p += got; remaining -= (uint32_t)got; }
        else                      { c->rpos = 0; c->rlen = (uint32_t)got; }
    }
    return (int)n;
}

/* ───────────────────────────── connect / accept ───────────────────────────── */

static cv4_ipc_conn* sk_connect(const char* endpoint, uint32_t timeout_ms)
{
    struct sockaddr_in a;
    unsigned start;
    int e = 0;
    if (sk_startup() < 0) return NULL;
    if (sk_parse(endpoint, &a) < 0) {
        fprintf(stderr, "[cv4_ipc] bad endpoint '%s' (want tcp:127.0.0.1:PORT)\n", endpoint ? endpoint : "");
        return NULL;
    }
    /* The server may not listen yet: try again for a while, as for the pipe. */
    start = sk_now_ms();
    for (;;) {
        sk_t s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == SK_BAD) {
            fprintf(stderr, "[cv4_ipc] socket() failed: %d\n", sk_errno());
            return NULL;
        }
        sk_tune_first(s);
        if (connect(s, (struct sockaddr*)&a, sizeof a) == 0) {
            sk_tune(s);
            return sk_new(s);
        }
        e = sk_errno();
        sk_close(s);
        if ((unsigned)(sk_now_ms() - start) >= timeout_ms) break;
        sk_sleep_ms(20);
    }
    fprintf(stderr, "[cv4_ipc] connect(%s) timed out (last err %d)\n", endpoint, e);
    return NULL;
}

/* The listening socket stays open between clients, so one that connects while
 * the last is still being closed waits in the queue instead of being refused. */
static sk_t s_listen      = SK_BAD;
static char s_listen_ep[64] = "";

static cv4_ipc_conn* sk_listen_accept(const char* endpoint)
{
    if (sk_startup() < 0) return NULL;
    if (s_listen != SK_BAD && strcmp(s_listen_ep, endpoint) != 0) {
        sk_close(s_listen);
        s_listen = SK_BAD;
    }
    if (s_listen == SK_BAD) {
        struct sockaddr_in a;
        sk_t ls;
        if (sk_parse(endpoint, &a) < 0 || strlen(endpoint) >= sizeof s_listen_ep) {
            fprintf(stderr, "[cv4_ipc] bad endpoint '%s' (want tcp:127.0.0.1:PORT)\n", endpoint ? endpoint : "");
            return NULL;
        }
        ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (ls == SK_BAD) {
            fprintf(stderr, "[cv4_ipc] socket() failed: %d\n", sk_errno());
            return NULL;
        }
#if !defined(_WIN32)
        {   /* Linux keeps a port busy for a while after its last user; Windows does
             * not, and there the same option would let a second program take it. */
            int one = 1;
            setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof one);
        }
#endif
        sk_tune_first(ls);
        if (bind(ls, (struct sockaddr*)&a, sizeof a) != 0 || listen(ls, 4) != 0) {
            fprintf(stderr, "[cv4_ipc] bind/listen(%s) failed: %d\n", endpoint, sk_errno());
            sk_close(ls);
            return NULL;
        }
        s_listen = ls;
        strcpy(s_listen_ep, endpoint);
    }
    for (;;) {
        sk_t s = accept(s_listen, NULL, NULL);
        if (s != SK_BAD) {
            sk_tune(s);
            return sk_new(s);
        }
#if !defined(_WIN32)
        if (errno == EINTR || errno == ECONNABORTED) continue;
#endif
        fprintf(stderr, "[cv4_ipc] accept failed: %d\n", sk_errno());
        return NULL;
    }
}

static void sk_conn_close(cv4_ipc_conn* c)
{
    if (c->s != SK_BAD) {
        /* What FlushFileBuffers does for the pipe: say that nothing more comes,
         * then give the peer a moment to read what was sent and close its side. */
        char scratch[512];
        unsigned start = sk_now_ms();
#if defined(_WIN32)
        shutdown(c->s, SD_SEND);
#else
        shutdown(c->s, SHUT_WR);
#endif
        while ((unsigned)(sk_now_ms() - start) < 1000) {
            fd_set r;
            struct timeval tv;
            int n;
            FD_ZERO(&r);
            FD_SET(c->s, &r);
            tv.tv_sec = 0; tv.tv_usec = 100 * 1000;
            n = select((int)c->s + 1, &r, NULL, NULL, &tv);
            if (n < 0) break;
            if (n == 0) continue;
            if (recv(c->s, scratch, sizeof scratch, 0) <= 0) break;
        }
        sk_close(c->s);
    }
}

/* ───────────────────────────── the API ───────────────────────────── */

#ifdef CV4_IPC_HAVE_PIPE
static cv4_ipc_conn* sk_wrap_pipe(cv4_pipe_conn* p)
{
    cv4_ipc_conn* c;
    if (!p) return NULL;
    c = (cv4_ipc_conn*)calloc(1, sizeof *c);
    if (!c) { cv4_pipe_close(p); return NULL; }
    c->pipe = p;
    c->s = SK_BAD;
    c->next_correlation = 1;
    return c;
}
#endif

cv4_ipc_conn* cv4_ipc_connect_ms(const char* endpoint, uint32_t timeout_ms)
{
    if (sk_is_tcp(endpoint)) return sk_connect(endpoint, timeout_ms);
#ifdef CV4_IPC_HAVE_PIPE
    return sk_wrap_pipe(cv4_pipe_connect(endpoint));     /* its own 30 seconds */
#else
    fprintf(stderr, "[cv4_ipc] '%s': only tcp: endpoints in this build\n", endpoint ? endpoint : "");
    return NULL;
#endif
}

cv4_ipc_conn* cv4_ipc_connect(const char* endpoint)
{
    return cv4_ipc_connect_ms(endpoint, 30000);
}

cv4_ipc_conn* cv4_ipc_listen_accept(const char* endpoint)
{
    if (sk_is_tcp(endpoint)) return sk_listen_accept(endpoint);
#ifdef CV4_IPC_HAVE_PIPE
    return sk_wrap_pipe(cv4_pipe_listen_accept(endpoint));
#else
    fprintf(stderr, "[cv4_ipc] '%s': only tcp: endpoints in this build\n", endpoint ? endpoint : "");
    return NULL;
#endif
}

void cv4_ipc_close(cv4_ipc_conn* c)
{
    if (!c) return;
#ifdef CV4_IPC_HAVE_PIPE
    if (c->pipe) { cv4_pipe_close(c->pipe); free(c); return; }
#endif
    sk_conn_close(c);
    free(c);
}

int cv4_ipc_send(cv4_ipc_conn* c, const cv4_ipc_header* hdr, const void* payload)
{
    uint32_t n;
    int rc;
#ifdef CV4_IPC_HAVE_PIPE
    if (c->pipe) return cv4_pipe_send(c->pipe, hdr, payload);
#endif
    n = payload ? hdr->payload_len : 0;
    /* A small frame leaves in one piece: one call into the system, one packet. */
    if (n > 0 && n <= 4096 - CV4_IPC_HEADER_SIZE) {
        uint8_t one[4096];
        memcpy(one, hdr, CV4_IPC_HEADER_SIZE);
        memcpy(one + CV4_IPC_HEADER_SIZE, payload, n);
        return sk_write_all(c->s, one, CV4_IPC_HEADER_SIZE + n);
    }
    if (n > 0) {
        /* A large one: header and payload still go down in one call, so the
         * header never travels alone as a tiny packet ahead of its payload. */
        int sent;
#if defined(_WIN32)
        WSABUF v[2];
        DWORD did = 0;
        v[0].buf = (char*)hdr;     v[0].len = CV4_IPC_HEADER_SIZE;
        v[1].buf = (char*)payload; v[1].len = n;
        sent = WSASend(c->s, v, 2, &did, 0, NULL, NULL) == 0 ? (int)did : -1;
#else
        struct iovec v[2];
        struct msghdr m;
        memset(&m, 0, sizeof m);
        v[0].iov_base = (void*)hdr;     v[0].iov_len = CV4_IPC_HEADER_SIZE;
        v[1].iov_base = (void*)payload; v[1].iov_len = n;
        m.msg_iov = v; m.msg_iovlen = 2;
        do sent = (int)sendmsg(c->s, &m, SK_SEND_FLAGS); while (sent < 0 && errno == EINTR);
#endif
        if (sent < 0) return sk_fail(sk_errno() ? sk_errno() : 1);
        if ((uint32_t)sent >= CV4_IPC_HEADER_SIZE + n) return 0;
        /* Not all of it was taken: the rest in the plain way. */
        if ((uint32_t)sent < CV4_IPC_HEADER_SIZE) {
            rc = sk_write_all(c->s, (const uint8_t*)hdr + sent, CV4_IPC_HEADER_SIZE - (uint32_t)sent);
            if (rc < 0) return rc;
            sent = CV4_IPC_HEADER_SIZE;
        }
        sent -= CV4_IPC_HEADER_SIZE;
        return sk_write_all(c->s, (const uint8_t*)payload + sent, n - (uint32_t)sent);
    }
    return sk_write_all(c->s, hdr, CV4_IPC_HEADER_SIZE);
}

int cv4_ipc_recv(cv4_ipc_conn* c, cv4_ipc_header* hdr, void* payload, uint32_t payload_cap)
{
    int rc;
#ifdef CV4_IPC_HAVE_PIPE
    if (c->pipe) return cv4_pipe_recv(c->pipe, hdr, payload, payload_cap);
#endif
    rc = sk_read_all(c, hdr, CV4_IPC_HEADER_SIZE);
    if (rc < 0) return rc;
    if (rc == 0) return -9;                                 /* peer closed cleanly before a header */

    if (hdr->payload_len > CV4_IPC_MAX_PAYLOAD) return -7;  /* protocol error */
    if (hdr->payload_len > payload_cap)         return -7;  /* caller's buffer too small */

    if (hdr->payload_len > 0) {
        rc = sk_read_all(c, payload, hdr->payload_len);
        if (rc < 0) return rc;
        if (rc == 0) return -9;                             /* peer closed inside a frame */
    }
    return (int)hdr->payload_len;
}

int cv4_ipc_call(cv4_ipc_conn* c, uint16_t iface_id, uint16_t method_id,
                 const void* req_payload, uint32_t req_payload_len,
                 void* resp_payload, uint32_t resp_payload_cap, uint8_t* out_flags)
{
    cv4_ipc_header req, resp;
    uint32_t corr;
    int rc;
    corr = c->next_correlation++;
    if (c->next_correlation == 0) c->next_correlation = 1;  /* skip 0 */

    memset(&req, 0, sizeof req);
    req.payload_len = req_payload_len;
    req.correlation = corr;
    req.iface_id    = iface_id;
    req.method_id   = method_id;
    req.flags       = CV4_IPC_FLAG_REQUEST;

    rc = cv4_ipc_send(c, &req, req_payload);
    if (rc < 0) return rc;

    memset(&resp, 0, sizeof resp);
    rc = cv4_ipc_recv(c, &resp, resp_payload, resp_payload_cap);
    if (rc < 0) return rc;
    if (resp.correlation != corr) return -8;

    if (out_flags) *out_flags = resp.flags;
    return (int)resp.payload_len;
}

int cv4_ipc_post(cv4_ipc_conn* c, uint16_t iface_id, uint16_t method_id,
                 const void* payload, uint32_t payload_len)
{
    cv4_ipc_header req;
    memset(&req, 0, sizeof req);
    req.payload_len = payload_len;
    req.correlation = 0;
    req.iface_id    = iface_id;
    req.method_id   = method_id;
    req.flags       = CV4_IPC_FLAG_REQUEST | CV4_IPC_FLAG_ASYNC;
    return cv4_ipc_send(c, &req, payload);
}

/* ───────────────────────────── server dispatch ───────────────────────────── */

static cv4_ipc_handler_fn sk_handler      = NULL;
static void*              sk_handler_user = NULL;

void cv4_ipc_set_handler(cv4_ipc_handler_fn fn, void* user_data)
{
    sk_handler      = fn;
    sk_handler_user = user_data;
}

int cv4_ipc_serve_one(cv4_ipc_conn* c)
{
    static uint8_t  s_req[4 * 1024 * 1024];   /* largest maps, the graph screen */
    static uint8_t  s_resp[256 * 1024];

    cv4_ipc_header req, resp;
    int rc, is_async, resp_len;

    rc = cv4_ipc_recv(c, &req, s_req, sizeof s_req);
    if (rc == -9) return -1;    /* clean EOF: peer closed */
    if (rc < 0)   return -2;    /* protocol error */

    is_async = (req.flags & CV4_IPC_FLAG_ASYNC) != 0;   /* no answer */
    memset(&resp, 0, sizeof resp);
    resp.correlation = req.correlation;
    resp.iface_id    = req.iface_id;
    resp.method_id   = req.method_id;

    if (!sk_handler) {
        if (!is_async) {
            const char* msg = "no handler registered";
            resp.payload_len = (uint32_t)strlen(msg);
            resp.flags       = CV4_IPC_FLAG_RESPONSE | CV4_IPC_FLAG_ERROR;
            cv4_ipc_send(c, &resp, msg);
        }
        return 0;
    }

    resp_len = sk_handler(req.iface_id, req.method_id, s_req, req.payload_len,
                          s_resp, sizeof s_resp, sk_handler_user);
    if (is_async) return 0;

    if (resp_len < 0) {
        const char* msg = "handler returned error";
        resp.payload_len = (uint32_t)strlen(msg);
        resp.flags       = CV4_IPC_FLAG_RESPONSE | CV4_IPC_FLAG_ERROR;
        return cv4_ipc_send(c, &resp, msg);
    }
    resp.payload_len = (uint32_t)resp_len;
    resp.flags       = CV4_IPC_FLAG_RESPONSE;
    return cv4_ipc_send(c, &resp, s_resp);
}

/* ───────────────────────────── endpoints ───────────────────────────── */

void cv4_ipc_default_endpoint(char* out, uint32_t out_len, uint32_t pid)
{
#ifdef CV4_IPC_HAVE_PIPE
    cv4_pipe_default_endpoint(out, out_len, pid);       /* the pipe, as it always was */
#else
    /* No pipes here. Only good for a program started by hand: a process id means
     * nothing across Wine, so the host passes the endpoint (--ipc) instead. */
    if (!out_len) return;
    sk_snprintf(out, out_len, "tcp:127.0.0.1:%u", 20000u + (unsigned)(pid % 20000u));
    out[out_len - 1] = 0;
#endif
}

int cv4_ipc_tcp_endpoint(char* out, uint32_t out_len)
{
    struct sockaddr_in a;
    sk_len_t alen = (sk_len_t)sizeof a;
    sk_t s;
    unsigned port;
    if (sk_startup() < 0 || !out_len) return -1;
    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == SK_BAD) return -1;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = inet_addr("127.0.0.1");
    a.sin_port = 0;                                     /* the system picks a free one */
    if (bind(s, (struct sockaddr*)&a, sizeof a) != 0 || getsockname(s, (struct sockaddr*)&a, &alen) != 0) {
        sk_close(s);
        return -1;
    }
    port = ntohs(a.sin_port);
    sk_close(s);
    sk_snprintf(out, out_len, "tcp:127.0.0.1:%u", port);
    out[out_len - 1] = 0;
    return (int)port;
}
