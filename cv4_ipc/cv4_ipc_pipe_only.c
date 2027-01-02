/* cv4_ipc_pipe_only.c - the cv4_ipc API with the Windows named pipe alone.
 *
 * For a program that never needs the socket: the host in the Windows package.
 * There both programs are Windows ones and talk over the pipe, so this build
 * leaves Winsock (ws2_32.dll) out of the program altogether. The host in the
 * Linux package is built with cv4_ipc_sock.c instead and has both.
 *
 * Compile this file in place of cv4_ipc_sock.c, not beside it. */
#include <string.h>
#include "cv4_ipc_pipe_win.c"

int cv4_ipc_is_tcp(const char* endpoint)
{
    return endpoint && strncmp(endpoint, "tcp:", 4) == 0;
}

int cv4_ipc_tcp_endpoint(char* out, uint32_t out_len)
{
    (void)out; (void)out_len;
    return -1;      /* no sockets in this build */
}

cv4_ipc_conn* cv4_ipc_connect_ms(const char* endpoint, uint32_t timeout_ms)
{
    (void)timeout_ms;       /* the pipe has its own 30 seconds */
    if (cv4_ipc_is_tcp(endpoint)) {
        fprintf(stderr, "[cv4_ipc] '%s': this build has the pipe only\n", endpoint);
        return NULL;
    }
    return cv4_ipc_connect(endpoint);
}
