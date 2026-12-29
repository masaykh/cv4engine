/* cv4_ipc_pipe_win.c — Windows named-pipe transport for cv4_ipc.
 *
 * Implementation choices:
 *   - PIPE_TYPE_BYTE (no message framing from the OS). We frame ourselves
 *     via the 16-byte header → payload pattern in cv4_ipc.h. Reason: byte
 *     mode interoperates straightforwardly with the same protocol over
 *     Unix domain sockets on Linux.
 *   - Synchronous I/O (no overlapped). Civ4 logic is synchronous per host
 *     process, so the IPC thread can block on read/write without losing
 *     anything.
 *   - One client per endpoint.
 *
 * Endpoint format: "\\.\pipe\cv4_ipc_<pid>" (decimal pid). Server creates,
 * client opens.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cv4_ipc.h"

struct cv4_ipc_conn
{
    HANDLE              pipe;
    uint32_t            next_correlation;
    cv4_ipc_handler_fn  handler;
    void*               handler_user;
};

/* ───────────────────────────── helpers ───────────────────────────── */

static int write_all(HANDLE h, const void* buf, uint32_t n)
{
    const uint8_t* p = (const uint8_t*)buf;
    uint32_t remaining = n;
    while (remaining > 0) {
        DWORD wrote = 0;
        if (!WriteFile(h, p, remaining, &wrote, NULL) || wrote == 0)
            return -(int)GetLastError();
        p         += wrote;
        remaining -= wrote;
    }
    return 0;
}

static int read_all(HANDLE h, void* buf, uint32_t n)
{
    uint8_t* p = (uint8_t*)buf;
    uint32_t remaining = n;
    while (remaining > 0) {
        DWORD got = 0;
        if (!ReadFile(h, p, remaining, &got, NULL)) {
            DWORD err = GetLastError();
            if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED)
                return 0;
            return -(int)err;
        }
        if (got == 0)
            return 0;   /* clean EOF */
        p         += got;
        remaining -= got;
    }
    return (int)n;
}

/* ───────────────────────────── connect / accept ───────────────────────────── */

cv4_ipc_conn* cv4_ipc_connect(const char* endpoint)
{
    /* Connect with retry. WaitNamedPipe only waits for an existing-but-busy
     * pipe to become available — it fails immediately if the pipe doesn't
     * exist yet. Since the server may not have called CreateNamedPipe by
     * the time we run, we poll CreateFile with a small sleep between tries.
     * Total budget: 30 seconds. */
    HANDLE h = INVALID_HANDLE_VALUE;
    DWORD  err = 0;
    DWORD  deadline = GetTickCount() + 30000;
    for (;;) {
        h = CreateFileA(endpoint,
                        GENERIC_READ | GENERIC_WRITE,
                        0, NULL, OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) break;

        err = GetLastError();
        if (err == ERROR_PIPE_BUSY) {
            /* All instances are busy — wait for one to free up. */
            WaitNamedPipeA(endpoint, 1000);
        } else if (err != ERROR_FILE_NOT_FOUND) {
            /* Hard error. */
            fprintf(stderr, "[cv4_ipc] CreateFile(%s) failed: %lu\n",
                    endpoint, err);
            return NULL;
        }
        if ((LONG)(GetTickCount() - deadline) >= 0) {
            fprintf(stderr, "[cv4_ipc] connect(%s) timed out (last err %lu)\n",
                    endpoint, err);
            return NULL;
        }
        Sleep(20);
    }

    DWORD mode = PIPE_READMODE_BYTE;
    SetNamedPipeHandleState(h, &mode, NULL, NULL);

    cv4_ipc_conn* c = (cv4_ipc_conn*)calloc(1, sizeof *c);
    c->pipe = h;
    c->next_correlation = 1;
    return c;
}

cv4_ipc_conn* cv4_ipc_listen_accept(const char* endpoint)
{
    HANDLE h = CreateNamedPipeA(endpoint,
                                PIPE_ACCESS_DUPLEX,
                                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                                1,                          /* max instances  */
                                256 * 1024,                 /* out buffer hint */
                                256 * 1024,                 /* in  buffer hint */
                                0,                          /* default timeout */
                                NULL);
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "[cv4_ipc] CreateNamedPipe(%s) failed: %lu\n",
                endpoint, GetLastError());
        return NULL;
    }

    /* Block until a client connects. ERROR_PIPE_CONNECTED means we raced
     * the client and they're already in — still a success. */
    BOOL ok = ConnectNamedPipe(h, NULL);
    if (!ok && GetLastError() != ERROR_PIPE_CONNECTED) {
        fprintf(stderr, "[cv4_ipc] ConnectNamedPipe failed: %lu\n", GetLastError());
        CloseHandle(h);
        return NULL;
    }

    cv4_ipc_conn* c = (cv4_ipc_conn*)calloc(1, sizeof *c);
    c->pipe = h;
    c->next_correlation = 1;
    return c;
}

void cv4_ipc_close(cv4_ipc_conn* c)
{
    if (!c) return;
    if (c->pipe && c->pipe != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(c->pipe);
        DisconnectNamedPipe(c->pipe);  /* no-op on client side */
        CloseHandle(c->pipe);
    }
    free(c);
}

/* ───────────────────────────── send / recv ───────────────────────────── */

int cv4_ipc_send(cv4_ipc_conn* c,
                 const cv4_ipc_header* hdr,
                 const void*           payload)
{
    int rc = write_all(c->pipe, hdr, CV4_IPC_HEADER_SIZE);
    if (rc < 0) return rc;
    if (hdr->payload_len > 0 && payload)
        return write_all(c->pipe, payload, hdr->payload_len);
    return 0;
}

int cv4_ipc_recv(cv4_ipc_conn*   c,
                 cv4_ipc_header* hdr,
                 void*           payload,
                 uint32_t        payload_cap)
{
    /* Distinguish "clean EOF on header" from "successful empty-payload
     * response". Caller needs to tell those apart — see cv4_ipc_call. */
    int rc = read_all(c->pipe, hdr, CV4_IPC_HEADER_SIZE);
    if (rc < 0) return rc;
    if (rc == 0) return -9;  /* peer closed cleanly before sending header */

    if (hdr->payload_len > CV4_IPC_MAX_PAYLOAD) return -7;  /* protocol error */
    if (hdr->payload_len > payload_cap)         return -7;  /* caller buf too small */

    if (hdr->payload_len > 0) {
        rc = read_all(c->pipe, payload, hdr->payload_len);
        if (rc < 0) return rc;
        if (rc == 0) return -9;  /* peer closed mid-frame */
    }
    return (int)hdr->payload_len;
}

/* ───────────────────────────── sync RPC ───────────────────────────── */

int cv4_ipc_call(cv4_ipc_conn* c,
                 uint16_t      iface_id,
                 uint16_t      method_id,
                 const void*   req_payload,
                 uint32_t      req_payload_len,
                 void*         resp_payload,
                 uint32_t      resp_payload_cap,
                 uint8_t*      out_flags)
{
    uint32_t corr = c->next_correlation++;
    if (c->next_correlation == 0) c->next_correlation = 1;  /* skip 0 */

    cv4_ipc_header req = {0};
    req.payload_len = req_payload_len;
    req.correlation = corr;
    req.iface_id    = iface_id;
    req.method_id   = method_id;
    req.flags       = CV4_IPC_FLAG_REQUEST;

    int rc = cv4_ipc_send(c, &req, req_payload);
    if (rc < 0) return rc;

    cv4_ipc_header resp = {0};
    rc = cv4_ipc_recv(c, &resp, resp_payload, resp_payload_cap);
    if (rc < 0) return rc;
    /* rc == 0 is a legitimate empty-payload response (e.g. void-returning
     * methods). cv4_ipc_recv signals real EOF with -9. */

    /* Sanity-check correlation; if it doesn't match we drained a stale
     * response (shouldn't happen with synchronous RPC, but be defensive). */
    if (resp.correlation != corr) return -8;

    if (out_flags) *out_flags = resp.flags;
    return (int)resp.payload_len;
}

int cv4_ipc_post(cv4_ipc_conn* c,
                 uint16_t      iface_id,
                 uint16_t      method_id,
                 const void*   payload,
                 uint32_t      payload_len)
{
    cv4_ipc_header req = {0};
    req.payload_len = payload_len;
    req.correlation = 0;  /* async — no correlation needed */
    req.iface_id    = iface_id;
    req.method_id   = method_id;
    req.flags       = CV4_IPC_FLAG_REQUEST | CV4_IPC_FLAG_ASYNC;
    return cv4_ipc_send(c, &req, payload);
}

/* ───────────────────────────── server dispatch ───────────────────────────── */

static cv4_ipc_handler_fn s_handler      = NULL;
static void*              s_handler_user = NULL;

void cv4_ipc_set_handler(cv4_ipc_handler_fn fn, void* user_data)
{
    s_handler      = fn;
    s_handler_user = user_data;
}

int cv4_ipc_serve_one(cv4_ipc_conn* c)
{
    /* Allocate a payload buffer on first use. 256 KB is enough for any
     * IFace call we've seen; if we hit it we'll bump on demand. */
    static uint8_t  s_req_buf[4 * 1024 * 1024];   /* largest maps, the graph screen */
    static uint8_t  s_resp_buf[256 * 1024];

    cv4_ipc_header req;
    int rc = cv4_ipc_recv(c, &req, s_req_buf, sizeof s_req_buf);
    if (rc == -9) return -1;  /* clean EOF — peer closed */
    if (rc < 0)   return -2;  /* protocol error */

    /* Async requests don't get a response. */
    int is_async = (req.flags & CV4_IPC_FLAG_ASYNC) != 0;

    if (!s_handler) {
        if (!is_async) {
            /* No handler installed → respond with error. */
            cv4_ipc_header resp = {0};
            const char* msg = "no handler registered";
            uint32_t mlen = (uint32_t)strlen(msg);
            resp.payload_len = mlen;
            resp.correlation = req.correlation;
            resp.iface_id    = req.iface_id;
            resp.method_id   = req.method_id;
            resp.flags       = CV4_IPC_FLAG_RESPONSE | CV4_IPC_FLAG_ERROR;
            cv4_ipc_send(c, &resp, msg);
        }
        return 0;
    }

    int resp_len = s_handler(req.iface_id,
                             req.method_id,
                             s_req_buf,
                             req.payload_len,
                             s_resp_buf,
                             sizeof s_resp_buf,
                             s_handler_user);

    if (is_async) return 0;

    cv4_ipc_header resp = {0};
    resp.correlation = req.correlation;
    resp.iface_id    = req.iface_id;
    resp.method_id   = req.method_id;
    if (resp_len < 0) {
        const char* msg = "handler returned error";
        uint32_t mlen = (uint32_t)strlen(msg);
        resp.payload_len = mlen;
        resp.flags       = CV4_IPC_FLAG_RESPONSE | CV4_IPC_FLAG_ERROR;
        return cv4_ipc_send(c, &resp, msg);
    }
    resp.payload_len = (uint32_t)resp_len;
    resp.flags       = CV4_IPC_FLAG_RESPONSE;
    return cv4_ipc_send(c, &resp, s_resp_buf);
}

/* ───────────────────────────── helpers ───────────────────────────── */

void cv4_ipc_default_endpoint(char* out, uint32_t out_len, uint32_t pid)
{
    _snprintf(out, out_len, "\\\\.\\pipe\\cv4_ipc_%u", (unsigned)pid);
    if (out_len) out[out_len - 1] = 0;
}
