/* A window-less stand-in for cv4_engine: answers every call with nothing, and
 * hands the host one line of actions.txt (cwd) per menu poll.
 *
 * Builds on Windows (with cv4_ipc_sock.c or cv4_ipc_pipe_win.c) and on Linux
 * (cv4_ipc_sock.c): cc -I ../../cv4_ipc -o stub stub.c ../../cv4_ipc/cv4_ipc_sock.c
 * Like the engine it listens where the host says (--ipc tcp:127.0.0.1:PORT), else
 * on the pipe named after its process. What it was started with goes to
 * stub_args.txt (cwd), one argument a line: a test reads there what the host
 * handed over (paths, --drives). */
#if defined(_WIN32)
#  include <windows.h>
#  define stub_pid() ((uint32_t)GetCurrentProcessId())
#else
#  include <unistd.h>
#  define stub_pid() ((uint32_t)getpid())
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cv4_ipc.h"
static int handler(uint16_t iface, uint16_t method, const void* req, uint32_t len, void* resp, uint32_t cap, void* u)
{
    (void)req; (void)len; (void)u;
    if (iface == CV4_IFACE_CONTROL && method == CV4_CTRL_METHOD_POLL_MENU_ACTION) {
        FILE* f = fopen("actions.txt", "rb");
        if (!f) return 0;
        static char all[65536]; size_t n = fread(all, 1, sizeof all - 1, f); fclose(f); all[n] = 0;
        char* nl = strchr(all, '\n');
        size_t first = nl ? (size_t)(nl - all) : n;
        if (first >= cap) first = 0;
        memcpy(resp, all, first);
        if (nl && nl[1]) { f = fopen("actions.txt", "wb"); fwrite(nl + 1, 1, strlen(nl + 1), f); fclose(f); }
        else remove("actions.txt");
        return (int)first;
    }
    return 0;
}
int main(int argc, char** argv)
{
    char ep[64]; cv4_ipc_default_endpoint(ep, sizeof ep, stub_pid());
    FILE* a = fopen("stub_args.txt", "wb");
    for (int i = 0; i < argc; ++i) {
        if (a) fprintf(a, "%s\n", argv[i]);
        if (i + 1 < argc && strcmp(argv[i], "--ipc") == 0) { strncpy(ep, argv[i + 1], sizeof ep - 1); ep[sizeof ep - 1] = 0; }
    }
    if (a) { fprintf(a, "(listening on %s)\n", ep); fclose(a); }
    cv4_ipc_set_handler(handler, NULL);
    /* One host, then the end; CV4_STUB_CLIENTS=n takes n one after another, as the
     * engine does when a new host comes for the next game. */
    const char* many = getenv("CV4_STUB_CLIENTS");
    for (int left = many ? atoi(many) : 1; left > 0; --left) {
        cv4_ipc_conn* c = cv4_ipc_listen_accept(ep);
        if (!c) return 2;
        while (cv4_ipc_serve_one(c) == 0) {}
        cv4_ipc_close(c);
    }
    return 0;
}
