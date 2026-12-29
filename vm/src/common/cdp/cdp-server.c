/* Layer 3 Built-in Cross-Platform HTTP /json + RFC 6455 WebSocket Dev Server.
 *
 * Security & portability guarantees:
 * - Zero third-party dependencies (built-in SHA-1, Base64, OS CSPRNG UUIDv4).
 * - On Windows, ws2_32.dll and bcrypt.dll/advapi32.dll are loaded dynamically via
 *   LoadLibraryA/GetProcAddress so static CRT executables keep KERNEL32.dll-only imports.
 * - Direct inet_pton literal binding + dual-stack localhost (127.0.0.1 & ::1) without getaddrinfo.
 * - Anti-DNS-Rebinding HTTP Host whitelist + anti-CSWSH WebSocket Origin check (403).
 * - Full RFC 6455 framing (7/16/64-bit lengths, fragmented frames + interleaved Ping/Pong/Close,
 *   mandatory client MASK=1 enforcement, concurrent HTTP /json alongside single active WS).
 */

#include "cdp-internal.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__EMSCRIPTEN__) || defined(__wasi__)

QJS_CDP_EXTERN void QJS_CdpServerOptionsInit(QJSCdpServerOptions *opts)
{
    if (!opts)
        return;
    memset(opts, 0, sizeof(*opts));
    opts->struct_size = (uint32_t)sizeof(*opts);
    opts->host = "127.0.0.1";
    opts->port = 9229;
    opts->console_flags = QJS_CDP_CONSOLE_DEFAULT;
    opts->target_title = "quickjs-turbo";
    opts->shutdown_drain_ms = 350;
}

QJS_CDP_EXTERN QJSCdpSession *QJS_CdpStartServer(JSContext *ctx, const QJSCdpServerOptions *opts)
{
    (void)ctx;
    (void)opts;
    return NULL;
}

QJS_CDP_EXTERN QJSCdpSession *QJS_CdpStartFromEnv(JSContext *ctx)
{
    (void)ctx;
    return NULL;
}

QJS_CDP_EXTERN uint16_t QJS_CdpGetBoundPort(const QJSCdpSession *session)
{
    (void)session;
    return 0;
}

QJS_CDP_EXTERN const char *QJS_CdpGetWsUrl(const QJSCdpSession *session)
{
    (void)session;
    return "";
}

QJS_CDP_EXTERN const char *QJS_CdpGetUuid(const QJSCdpSession *session)
{
    (void)session;
    return "";
}

QJS_CDP_EXTERN int QJS_CdpPoll(QJSCdpSession *session)
{
    (void)session;
    return 0;
}

QJS_CDP_EXTERN int QJS_CdpWaitForAttach(QJSCdpSession *session, int timeout_ms)
{
    (void)session;
    (void)timeout_ms;
    return -1;
}

QJS_CDP_EXTERN void QJS_CdpStopServer(QJSCdpSession *session)
{
    QJS_CdpDestroy(session);
}

QJS_CDP_EXTERN intptr_t QJS_CdpGetWakeupHandle(const QJSCdpSession *session)
{
    (void)session;
    return -1;
}

QJS_CDP_EXTERN int QJS_CdpShouldKeepAlive(const QJSCdpSession *session)
{
    (void)session;
    return 0;
}

#else /* Native POSIX / _WIN32 dev server implementation */

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET cdp_sock_t;
#define CDP_INVALID_SOCK INVALID_SOCKET
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
typedef int cdp_sock_t;
#define CDP_INVALID_SOCK (-1)
#endif

#define CDP_MAX_HTTP_CONNS 8
#define CDP_HTTP_IDLE_TIMEOUT_MS 5000u
#define CDP_HTTP_MAX_REQ 16384u
#define CDP_WS_MAX_MSG (16u * 1024u * 1024u)

/* --- Inline Byte-Order Helpers (zero ws2_32 static dependency) --- */

static uint16_t cdp_htons(uint16_t v)
{
    uint16_t probe = 1;
    if (*(const uint8_t *)&probe == 1)
        return (uint16_t)((v >> 8) | (v << 8));
    return v;
}

static uint16_t cdp_ntohs(uint16_t v)
{
    return cdp_htons(v);
}

static uint64_t cdp_monotonic_ms(void)
{
#if defined(_WIN32)
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
        return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
    return 0;
#endif
}

/* --- Dynamic Windows Winsock2 Function Table (KERNEL32.dll-only static imports) --- */

#if defined(_WIN32)
typedef int(WSAAPI *pfn_WSAStartup)(WORD, LPWSADATA);
typedef int(WSAAPI *pfn_WSACleanup)(void);
typedef SOCKET(WSAAPI *pfn_socket)(int, int, int);
typedef int(WSAAPI *pfn_closesocket)(SOCKET);
typedef int(WSAAPI *pfn_bind)(SOCKET, const struct sockaddr *, int);
typedef int(WSAAPI *pfn_listen)(SOCKET, int);
typedef SOCKET(WSAAPI *pfn_accept)(SOCKET, struct sockaddr *, int *);
typedef int(WSAAPI *pfn_setsockopt)(SOCKET, int, int, const char *, int);
typedef int(WSAAPI *pfn_getsockname)(SOCKET, struct sockaddr *, int *);
typedef int(WSAAPI *pfn_ioctlsocket)(SOCKET, long, u_long *);
typedef int(WSAAPI *pfn_recv)(SOCKET, char *, int, int);
typedef int(WSAAPI *pfn_send)(SOCKET, const char *, int, int);
typedef int(WSAAPI *pfn_shutdown)(SOCKET, int);
typedef int(WSAAPI *pfn_inet_pton)(int, const char *, void *);
typedef WSAEVENT(WSAAPI *pfn_WSACreateEvent)(void);
typedef BOOL(WSAAPI *pfn_WSACloseEvent)(WSAEVENT);
typedef int(WSAAPI *pfn_WSAEventSelect)(SOCKET, WSAEVENT, long);
typedef int(WSAAPI *pfn_WSAEnumNetworkEvents)(SOCKET, WSAEVENT, LPWSANETWORKEVENTS);
typedef BOOL(WSAAPI *pfn_WSASetEvent)(WSAEVENT);
typedef BOOL(WSAAPI *pfn_WSAResetEvent)(WSAEVENT);
typedef DWORD(WSAAPI *pfn_WSAWaitForMultipleEvents)(DWORD, const WSAEVENT *, BOOL, DWORD, BOOL);
typedef int(WSAAPI *pfn_WSAGetLastError)(void);

typedef struct CdpWs2Api {
    HMODULE mod;
    pfn_WSAStartup WSAStartup;
    pfn_WSACleanup WSACleanup;
    pfn_socket socket;
    pfn_closesocket closesocket;
    pfn_bind bind;
    pfn_listen listen;
    pfn_accept accept;
    pfn_setsockopt setsockopt;
    pfn_getsockname getsockname;
    pfn_ioctlsocket ioctlsocket;
    pfn_recv recv;
    pfn_send send;
    pfn_shutdown shutdown;
    pfn_inet_pton inet_pton;
    pfn_WSACreateEvent WSACreateEvent;
    pfn_WSACloseEvent WSACloseEvent;
    pfn_WSAEventSelect WSAEventSelect;
    pfn_WSAEnumNetworkEvents WSAEnumNetworkEvents;
    pfn_WSASetEvent WSASetEvent;
    pfn_WSAResetEvent WSAResetEvent;
    pfn_WSAWaitForMultipleEvents WSAWaitForMultipleEvents;
    pfn_WSAGetLastError WSAGetLastError;
} CdpWs2Api;

static int cdp_ws2_load(CdpWs2Api *api)
{
    WSADATA wsa;
    memset(api, 0, sizeof(*api));
    api->mod = LoadLibraryA("ws2_32.dll");
    if (!api->mod)
        return -1;
#define LOAD_WS2(name_)                                                                            \
    do {                                                                                           \
        FARPROC fp_ = GetProcAddress(api->mod, #name_);                                            \
        if (!fp_) {                                                                                \
            FreeLibrary(api->mod);                                                                 \
            memset(api, 0, sizeof(*api));                                                          \
            return -1;                                                                             \
        }                                                                                          \
        memcpy(&api->name_, &fp_, sizeof(fp_));                                                    \
    } while (0)
    LOAD_WS2(WSAStartup);
    LOAD_WS2(WSACleanup);
    LOAD_WS2(socket);
    LOAD_WS2(closesocket);
    LOAD_WS2(bind);
    LOAD_WS2(listen);
    LOAD_WS2(accept);
    LOAD_WS2(setsockopt);
    LOAD_WS2(getsockname);
    LOAD_WS2(ioctlsocket);
    LOAD_WS2(recv);
    LOAD_WS2(send);
    LOAD_WS2(shutdown);
    LOAD_WS2(inet_pton);
    LOAD_WS2(WSACreateEvent);
    LOAD_WS2(WSACloseEvent);
    LOAD_WS2(WSAEventSelect);
    LOAD_WS2(WSAEnumNetworkEvents);
    LOAD_WS2(WSASetEvent);
    LOAD_WS2(WSAResetEvent);
    LOAD_WS2(WSAWaitForMultipleEvents);
    LOAD_WS2(WSAGetLastError);
#undef LOAD_WS2
    if (api->WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        FreeLibrary(api->mod);
        memset(api, 0, sizeof(*api));
        return -1;
    }
    return 0;
}

static void cdp_ws2_unload(CdpWs2Api *api)
{
    if (api->mod) {
        api->WSACleanup();
        FreeLibrary(api->mod);
        memset(api, 0, sizeof(*api));
    }
}
#endif

/* --- Built-in RFC 3174 SHA-1 & RFC 4648 Base64 --- */

typedef struct CdpSha1Ctx {
    uint32_t state[5];
    uint64_t bit_len;
    uint8_t buf[64];
    size_t buf_len;
} CdpSha1Ctx;

static uint32_t cdp_rol32(uint32_t x, unsigned n)
{
    return (x << n) | (x >> (32u - n));
}

static void cdp_sha1_block(CdpSha1Ctx *ctx, const uint8_t block[64])
{
    uint32_t w[80];
    uint32_t a, b, c, d, e;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) | (uint32_t)block[i * 4 + 3];
    }
    for (i = 16; i < 80; i++)
        w[i] = cdp_rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    a = ctx->state[0];
    b = ctx->state[1];
    c = ctx->state[2];
    d = ctx->state[3];
    e = ctx->state[4];

    for (i = 0; i < 80; i++) {
        uint32_t f, k, temp;
        if (i < 20) {
            f = (b & c) | ((~b) & d);
            k = 0x5A827999u;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1u;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCu;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6u;
        }
        temp = cdp_rol32(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = cdp_rol32(b, 30);
        b = a;
        a = temp;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
}

static void cdp_sha1(const uint8_t *data, size_t len, uint8_t out[20])
{
    CdpSha1Ctx ctx;
    size_t i = 0;

    ctx.state[0] = 0x67452301u;
    ctx.state[1] = 0xEFCDAB89u;
    ctx.state[2] = 0x98BADCFEu;
    ctx.state[3] = 0x10325476u;
    ctx.state[4] = 0xC3D2E1F0u;
    ctx.bit_len = (uint64_t)len * 8u;
    ctx.buf_len = 0;

    while (i + 64 <= len) {
        cdp_sha1_block(&ctx, data + i);
        i += 64;
    }
    if (i < len) {
        ctx.buf_len = len - i;
        memcpy(ctx.buf, data + i, ctx.buf_len);
    }
    ctx.buf[ctx.buf_len++] = 0x80u;
    if (ctx.buf_len > 56) {
        memset(ctx.buf + ctx.buf_len, 0, 64 - ctx.buf_len);
        cdp_sha1_block(&ctx, ctx.buf);
        ctx.buf_len = 0;
    }
    memset(ctx.buf + ctx.buf_len, 0, 56 - ctx.buf_len);
    for (i = 0; i < 8; i++)
        ctx.buf[56 + i] = (uint8_t)(ctx.bit_len >> (56 - i * 8));
    cdp_sha1_block(&ctx, ctx.buf);

    for (i = 0; i < 5; i++) {
        out[i * 4] = (uint8_t)(ctx.state[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(ctx.state[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(ctx.state[i] >> 8);
        out[i * 4 + 3] = (uint8_t)(ctx.state[i]);
    }
}

static size_t cdp_base64_encode(const uint8_t *in, size_t len, char *out)
{
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i = 0, o = 0;
    while (i < len) {
        size_t avail = len - i;
        uint32_t a = in[i];
        uint32_t b = (avail > 1) ? in[i + 1] : 0;
        uint32_t c = (avail > 2) ? in[i + 2] : 0;
        uint32_t triple = (a << 16) | (b << 8) | c;
        out[o++] = tbl[(triple >> 18) & 0x3Fu];
        out[o++] = tbl[(triple >> 12) & 0x3Fu];
        out[o++] = (avail > 1) ? tbl[(triple >> 6) & 0x3Fu] : '=';
        out[o++] = (avail > 2) ? tbl[triple & 0x3Fu] : '=';
        i += 3;
    }
    out[o] = '\0';
    return o;
}

/* --- OS CSPRNG UUIDv4 --- */

static int cdp_random_bytes(uint8_t *buf, size_t len)
{
#if defined(_WIN32)
    {
        typedef long(WINAPI * pfn_BCryptGenRandom)(void *, unsigned char *, unsigned long,
                                                   unsigned long);
        HMODULE mod = LoadLibraryA("bcrypt.dll");
        if (mod) {
            FARPROC fp = GetProcAddress(mod, "BCryptGenRandom");
            pfn_BCryptGenRandom fn = NULL;
            long status = -1;
            if (fp) {
                memcpy(&fn, &fp, sizeof(fp));
                /* BCRYPT_USE_SYSTEM_PREFERRED_RNG = 0x00000002 */
                status = fn(NULL, buf, (unsigned long)len, 2ul);
            }
            FreeLibrary(mod);
            if (status == 0)
                return 0;
        }
    }
    {
        typedef BOOLEAN(WINAPI * pfn_RtlGenRandom)(void *, unsigned long);
        HMODULE mod = LoadLibraryA("advapi32.dll");
        if (mod) {
            FARPROC fp = GetProcAddress(mod, "SystemFunction036");
            pfn_RtlGenRandom fn = NULL;
            BOOLEAN ok = FALSE;
            if (fp) {
                memcpy(&fn, &fp, sizeof(fp));
                ok = fn(buf, (unsigned long)len);
            }
            FreeLibrary(mod);
            if (ok)
                return 0;
        }
    }
    return -1;
#else
    int fd = open("/dev/urandom", O_RDONLY);
    size_t got = 0;
    if (fd < 0)
        return -1;
    while (got < len) {
        ssize_t n = read(fd, buf + got, len - got);
        if (n <= 0) {
            if (n < 0 && errno == EINTR)
                continue;
            close(fd);
            return -1;
        }
        got += (size_t)n;
    }
    close(fd);
    return 0;
#endif
}

static int cdp_generate_uuid_v4(char out[37])
{
    uint8_t b[16];
    if (cdp_random_bytes(b, sizeof(b)) < 0)
        return -1;
    b[6] = (uint8_t)((b[6] & 0x0Fu) | 0x40u); /* version 4 */
    b[8] = (uint8_t)((b[8] & 0x3Fu) | 0x80u); /* RFC 4122 variant */
    snprintf(out, 37, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", b[0],
             b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13],
             b[14], b[15]);
    return 0;
}

/* --- Cross-Thread Message Queues & Server Structures --- */

typedef enum CdpInMsgKind {
    CDP_IN_CONNECT = 1,
    CDP_IN_TEXT = 2,
    CDP_IN_DISCONNECT = 3,
} CdpInMsgKind;

typedef struct CdpInMsg {
    struct CdpInMsg *next;
    CdpInMsgKind kind;
    char *data;
    size_t len;
} CdpInMsg;

typedef struct CdpOutMsg {
    struct CdpOutMsg *next;
    uint8_t opcode;
    uint8_t *data;
    size_t len;
} CdpOutMsg;

typedef struct CdpByteBuf {
    uint8_t *data;
    size_t len;
    size_t cap;
} CdpByteBuf;

static int cdp_bb_append(CdpByteBuf *b, const uint8_t *src, size_t n)
{
    size_t needed;
    if (n == 0)
        return 0;
    if (n > SIZE_MAX - b->len)
        return -1;
    needed = b->len + n;
    if (needed > b->cap) {
        size_t ncap = b->cap ? b->cap : 512;
        uint8_t *nd;
        while (ncap < needed) {
            if (ncap > SIZE_MAX / 2) {
                ncap = needed;
                break;
            }
            ncap *= 2;
        }
        nd = (uint8_t *)realloc(b->data, ncap);
        if (!nd)
            return -1;
        b->data = nd;
        b->cap = ncap;
    }
    memcpy(b->data + b->len, src, n);
    b->len = needed;
    return 0;
}

static void cdp_bb_consume(CdpByteBuf *b, size_t n)
{
    if (n >= b->len) {
        b->len = 0;
        return;
    }
    memmove(b->data, b->data + n, b->len - n);
    b->len -= n;
}

static void cdp_bb_free(CdpByteBuf *b)
{
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

typedef struct CdpHttpConn {
    cdp_sock_t sock;
#if defined(_WIN32)
    WSAEVENT ev;
#endif
    CdpByteBuf rx;
    CdpByteBuf tx;
    uint64_t last_activity_ms;
    uint8_t closing;
} CdpHttpConn;

struct QJSCdpServer {
    QJSCdpSession *session;
    JSRuntime *rt;
#if defined(_WIN32)
    CdpWs2Api ws2;
    HANDLE io_thread;
    WSAEVENT io_wake_ev;
    WSAEVENT listen_evs[2];
    WSAEVENT ws_ev;
    HANDLE js_wake_ev;
    CRITICAL_SECTION in_mu;
    CONDITION_VARIABLE in_cv;
    CRITICAL_SECTION out_mu;
    CRITICAL_SECTION sig_mu;
#else
    pthread_t io_thread;
    int io_wake_pipe[2];
    int js_wake_pipe[2];
    pthread_mutex_t in_mu;
    pthread_cond_t in_cv;
    pthread_mutex_t out_mu;
    pthread_mutex_t sig_mu;
#endif
    int thread_started;

    cdp_sock_t listen_socks[2];
    int listen_count;
    uint16_t bound_port;
    int is_loopback;
    int wait_for_disconnect;
    uint32_t shutdown_drain_ms;

    char host_display[128];
    char uuid[37];
    char ws_url[256];
    char target_title[128];
    char target_url[256];

    /* Owned by I/O thread exclusively while running: */
    CdpHttpConn http_conns[CDP_MAX_HTTP_CONNS];
    cdp_sock_t ws_sock;
    int ws_active;
    CdpByteBuf ws_rx;
    CdpByteBuf ws_tx;
    CdpByteBuf ws_frag;
    uint8_t ws_in_frag;
    uint8_t ws_frag_opcode;
    uint8_t ws_closing;
    uint8_t ws_shutdown_sent;
    uint64_t ws_close_deadline_ms;

    /* Protected by in_mu: */
    CdpInMsg *in_head;
    CdpInMsg *in_tail;

    /* Protected by out_mu: */
    CdpOutMsg *out_head;
    CdpOutMsg *out_tail;
    int stopping;
    uint64_t drain_deadline_ms;

    /* Protected by sig_mu: */
    QJSDebugSignal *sig;
    int sampling_active;
    uint32_t sample_interval_us;
};

/* --- Cross-Platform Lock / Wakeup Wrappers --- */

static void cdp_lock_in(QJSCdpServer *srv)
{
#if defined(_WIN32)
    EnterCriticalSection(&srv->in_mu);
#else
    pthread_mutex_lock(&srv->in_mu);
#endif
}

static void cdp_unlock_in(QJSCdpServer *srv)
{
#if defined(_WIN32)
    LeaveCriticalSection(&srv->in_mu);
#else
    pthread_mutex_unlock(&srv->in_mu);
#endif
}

static void cdp_lock_out(QJSCdpServer *srv)
{
#if defined(_WIN32)
    EnterCriticalSection(&srv->out_mu);
#else
    pthread_mutex_lock(&srv->out_mu);
#endif
}

static void cdp_unlock_out(QJSCdpServer *srv)
{
#if defined(_WIN32)
    LeaveCriticalSection(&srv->out_mu);
#else
    pthread_mutex_unlock(&srv->out_mu);
#endif
}

static void cdp_lock_sig(QJSCdpServer *srv)
{
#if defined(_WIN32)
    EnterCriticalSection(&srv->sig_mu);
#else
    pthread_mutex_lock(&srv->sig_mu);
#endif
}

static void cdp_unlock_sig(QJSCdpServer *srv)
{
#if defined(_WIN32)
    LeaveCriticalSection(&srv->sig_mu);
#else
    pthread_mutex_unlock(&srv->sig_mu);
#endif
}

static void cdp_wake_io(QJSCdpServer *srv)
{
#if defined(_WIN32)
    if (srv->io_wake_ev)
        srv->ws2.WSASetEvent(srv->io_wake_ev);
#else
    if (srv->io_wake_pipe[1] >= 0) {
        uint8_t b = 1;
        ssize_t r = write(srv->io_wake_pipe[1], &b, 1);
        (void)r;
    }
#endif
}

static void cdp_wake_js(QJSCdpServer *srv)
{
#if defined(_WIN32)
    if (srv->js_wake_ev)
        SetEvent(srv->js_wake_ev);
#else
    if (srv->js_wake_pipe[1] >= 0) {
        uint8_t b = 1;
        ssize_t r = write(srv->js_wake_pipe[1], &b, 1);
        (void)r;
    }
#endif
}

static void cdp_drain_js_wake(QJSCdpServer *srv)
{
#if defined(_WIN32)
    if (srv->js_wake_ev)
        ResetEvent(srv->js_wake_ev);
#else
    if (srv->js_wake_pipe[0] >= 0) {
        uint8_t tmp[64];
        while (read(srv->js_wake_pipe[0], tmp, sizeof(tmp)) > 0) {}
    }
#endif
}

static void cdp_server_update_signal_cb(QJSDebugSignal *new_sig, void *opaque)
{
    QJSCdpServer *srv = (QJSCdpServer *)opaque;
    QJSDebugSignal *old_sig;
    if (!srv)
        return;
    if (new_sig) {
        /* Caller passes a live signal owned by session; acquire server's own reference. */
        QJSDebugSignal *dup = QJS_DebugAcquireSignal(srv->session->rt);
        new_sig = dup;
    }
    cdp_lock_sig(srv);
    old_sig = srv->sig;
    srv->sig = new_sig;
    if (!new_sig)
        srv->sampling_active = 0;
    cdp_unlock_sig(srv);
    if (old_sig)
        QJS_DebugReleaseSignal(old_sig);
}

static void cdp_server_set_sampling_cb(int active, uint32_t interval_us, void *opaque)
{
    QJSCdpServer *srv = (QJSCdpServer *)opaque;
    if (!srv)
        return;
    cdp_lock_sig(srv);
    srv->sampling_active = active ? 1 : 0;
    if (interval_us > 0)
        srv->sample_interval_us = interval_us;
    cdp_unlock_sig(srv);
    cdp_wake_io(srv);
}

/* --- Low-Level Socket Helpers --- */

static void cdp_close_sock(QJSCdpServer *srv, cdp_sock_t s)
{
    if (s == CDP_INVALID_SOCK)
        return;
#if defined(_WIN32)
    srv->ws2.closesocket(s);
#else
    (void)srv;
    close(s);
#endif
}

static int cdp_set_nonblock_and_nodelay(QJSCdpServer *srv, cdp_sock_t s)
{
    int one = 1;
#if defined(_WIN32)
    u_long nb = 1;
    if (srv->ws2.ioctlsocket(s, FIONBIO, &nb) != 0)
        return -1;
    (void)srv->ws2.setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, (int)sizeof(one));
#else
    int flags = fcntl(s, F_GETFL, 0);
    (void)srv;
    if (flags < 0 || fcntl(s, F_SETFL, flags | O_NONBLOCK) < 0)
        return -1;
    (void)setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef SO_NOSIGPIPE
    (void)setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
#endif
    return 0;
}

static int cdp_sock_would_block(QJSCdpServer *srv)
{
#if defined(_WIN32)
    int e = srv->ws2.WSAGetLastError();
    return (e == WSAEWOULDBLOCK || e == WSAEINTR);
#else
    (void)srv;
    return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR);
#endif
}

static int cdp_sock_send_nb(QJSCdpServer *srv, cdp_sock_t s, const uint8_t *buf, size_t len)
{
    int chunk = (len > 65536u) ? 65536 : (int)len;
#if defined(_WIN32)
    return srv->ws2.send(s, (const char *)buf, chunk, 0);
#else
    int flags = 0;
    (void)srv;
#ifdef MSG_NOSIGNAL
    flags |= MSG_NOSIGNAL;
#endif
    return (int)send(s, buf, (size_t)chunk, flags);
#endif
}

static int cdp_sock_recv_nb(QJSCdpServer *srv, cdp_sock_t s, uint8_t *buf, size_t len)
{
#if defined(_WIN32)
    return srv->ws2.recv(s, (char *)buf, (int)len, 0);
#else
    (void)srv;
    return (int)recv(s, buf, len, 0);
#endif
}

static int cdp_flush_tx(QJSCdpServer *srv, cdp_sock_t s, CdpByteBuf *tx)
{
    while (tx->len > 0) {
        int n = cdp_sock_send_nb(srv, s, tx->data, tx->len);
        if (n > 0) {
            cdp_bb_consume(tx, (size_t)n);
        } else if (n < 0 && cdp_sock_would_block(srv)) {
            return 0;
        } else {
            return -1;
        }
    }
    return 0;
}

/* --- Incoming / Outgoing Queue Helpers --- */

static void cdp_enqueue_in(QJSCdpServer *srv, CdpInMsgKind kind, const char *data, size_t len)
{
    CdpInMsg *m = (CdpInMsg *)calloc(1, sizeof(*m));
    if (!m)
        return;
    m->kind = kind;
    if (data && len > 0) {
        m->data = cdp_strdup_len(data, len);
        m->len = len;
        if (!m->data) {
            free(m);
            return;
        }
    }
    cdp_lock_in(srv);
    if (srv->in_tail)
        srv->in_tail->next = m;
    else
        srv->in_head = m;
    srv->in_tail = m;
#if defined(_WIN32)
    WakeConditionVariable(&srv->in_cv);
#else
    pthread_cond_signal(&srv->in_cv);
#endif
    cdp_wake_js(srv);
    QJS_DebugSignalInterrupt(srv->rt);
    cdp_unlock_in(srv);
}

static void cdp_enqueue_out(QJSCdpServer *srv, uint8_t opcode, const uint8_t *data, size_t len)
{
    CdpOutMsg *m = (CdpOutMsg *)calloc(1, sizeof(*m));
    if (!m)
        return;
    m->opcode = opcode;
    if (data && len > 0) {
        m->data = (uint8_t *)malloc(len);
        if (!m->data) {
            free(m);
            return;
        }
        memcpy(m->data, data, len);
        m->len = len;
    }
    cdp_lock_out(srv);
    if (srv->out_tail)
        srv->out_tail->next = m;
    else
        srv->out_head = m;
    srv->out_tail = m;
    cdp_unlock_out(srv);
    cdp_wake_io(srv);
}

/* --- RFC 6455 Framing --- */

static int cdp_ws_append_frame(CdpByteBuf *tx, uint8_t opcode, const uint8_t *payload, size_t len)
{
    uint8_t hdr[10];
    size_t hlen = 0;

    hdr[0] = (uint8_t)(0x80u | (opcode & 0x0Fu)); /* FIN=1, RSV=0 */
    if (len <= 125u) {
        hdr[1] = (uint8_t)len;
        hlen = 2;
    } else if (len <= 65535u) {
        hdr[1] = 126u;
        hdr[2] = (uint8_t)(len >> 8);
        hdr[3] = (uint8_t)(len & 0xFFu);
        hlen = 4;
    } else {
        uint64_t l64 = (uint64_t)len;
        hdr[1] = 127u;
        hdr[2] = (uint8_t)(l64 >> 56);
        hdr[3] = (uint8_t)(l64 >> 48);
        hdr[4] = (uint8_t)(l64 >> 40);
        hdr[5] = (uint8_t)(l64 >> 32);
        hdr[6] = (uint8_t)(l64 >> 24);
        hdr[7] = (uint8_t)(l64 >> 16);
        hdr[8] = (uint8_t)(l64 >> 8);
        hdr[9] = (uint8_t)(l64 & 0xFFu);
        hlen = 10;
    }
    {
        size_t saved_len = tx->len;
        if (cdp_bb_append(tx, hdr, hlen) < 0)
            return -1;
        if (len > 0 && cdp_bb_append(tx, payload, len) < 0) {
            tx->len = saved_len;
            return -1;
        }
    }
    return 0;
}

static void cdp_shutdown_write(QJSCdpServer *srv, cdp_sock_t s)
{
    if (s == CDP_INVALID_SOCK)
        return;
#if defined(_WIN32)
    (void)srv->ws2.shutdown(s, SD_SEND);
#else
    (void)srv;
    (void)shutdown(s, SHUT_WR);
#endif
}

static void cdp_drain_sock_rx(QJSCdpServer *srv, cdp_sock_t s)
{
    uint8_t tmp[512];
    int iters = 0;
    if (s == CDP_INVALID_SOCK)
        return;
    while (iters++ < 16 && cdp_sock_recv_nb(srv, s, tmp, sizeof(tmp)) > 0) {}
}

static void cdp_ws_send_close(QJSCdpServer *srv, uint16_t code)
{
    uint8_t body[2];
    if (!srv->ws_active || srv->ws_closing)
        return;
    body[0] = (uint8_t)(code >> 8);
    body[1] = (uint8_t)(code & 0xFFu);
    (void)cdp_ws_append_frame(&srv->ws_tx, 0x8u, body, 2);
    srv->ws_closing = 1;
    srv->ws_shutdown_sent = 0;
    srv->ws_close_deadline_ms = cdp_monotonic_ms() + 100u;
    (void)cdp_flush_tx(srv, srv->ws_sock, &srv->ws_tx);
    if (srv->ws_tx.len == 0) {
        cdp_shutdown_write(srv, srv->ws_sock);
        srv->ws_shutdown_sent = 1;
    }
}

static void cdp_ws_close_now(QJSCdpServer *srv)
{
    if (!srv->ws_active)
        return;
    cdp_lock_sig(srv);
    if (srv->sig)
        (void)QJS_DebugSignalAbortEval(srv->sig);
    cdp_unlock_sig(srv);

    cdp_drain_sock_rx(srv, srv->ws_sock);
#if defined(_WIN32)
    if (srv->ws_ev) {
        srv->ws2.WSAEventSelect(srv->ws_sock, NULL, 0);
        srv->ws2.WSACloseEvent(srv->ws_ev);
        srv->ws_ev = NULL;
    }
#endif
    cdp_close_sock(srv, srv->ws_sock);
    srv->ws_sock = CDP_INVALID_SOCK;
    srv->ws_active = 0;
    srv->ws_closing = 0;
    srv->ws_shutdown_sent = 0;
    srv->ws_close_deadline_ms = 0;
    srv->ws_in_frag = 0;
    srv->ws_frag_opcode = 0;
    srv->ws_rx.len = 0;
    srv->ws_tx.len = 0;
    srv->ws_frag.len = 0;
    cdp_enqueue_in(srv, CDP_IN_DISCONNECT, NULL, 0);
}

/* Strict RFC 3629 / RFC 6455 section 8.1 UTF-8 validator for complete WS text & close payloads. */
static int cdp_is_valid_utf8(const uint8_t *p, size_t len)
{
    size_t i = 0;
    while (i < len) {
        uint8_t b0 = p[i];
        if (b0 <= 0x7Fu) {
            i++;
        } else if (b0 >= 0xC2u && b0 <= 0xDFu) {
            if (i + 1 >= len)
                return 0;
            if ((p[i + 1] & 0xC0u) != 0x80u)
                return 0;
            i += 2;
        } else if (b0 == 0xE0u) {
            if (i + 2 >= len)
                return 0;
            if (p[i + 1] < 0xA0u || p[i + 1] > 0xBFu || (p[i + 2] & 0xC0u) != 0x80u)
                return 0;
            i += 3;
        } else if ((b0 >= 0xE1u && b0 <= 0xECu) || (b0 >= 0xEEu && b0 <= 0xEFu)) {
            if (i + 2 >= len)
                return 0;
            if ((p[i + 1] & 0xC0u) != 0x80u || (p[i + 2] & 0xC0u) != 0x80u)
                return 0;
            i += 3;
        } else if (b0 == 0xEDu) {
            /* Reject UTF-16 surrogates U+D800..U+DFFF (ED A0 80 .. ED BF BF). */
            if (i + 2 >= len)
                return 0;
            if (p[i + 1] < 0x80u || p[i + 1] > 0x9Fu || (p[i + 2] & 0xC0u) != 0x80u)
                return 0;
            i += 3;
        } else if (b0 == 0xF0u) {
            if (i + 3 >= len)
                return 0;
            if (p[i + 1] < 0x90u || p[i + 1] > 0xBFu || (p[i + 2] & 0xC0u) != 0x80u ||
                (p[i + 3] & 0xC0u) != 0x80u)
                return 0;
            i += 4;
        } else if (b0 >= 0xF1u && b0 <= 0xF3u) {
            if (i + 3 >= len)
                return 0;
            if ((p[i + 1] & 0xC0u) != 0x80u || (p[i + 2] & 0xC0u) != 0x80u ||
                (p[i + 3] & 0xC0u) != 0x80u)
                return 0;
            i += 4;
        } else if (b0 == 0xF4u) {
            /* Reject code points > U+10FFFF. */
            if (i + 3 >= len)
                return 0;
            if (p[i + 1] < 0x80u || p[i + 1] > 0x8Fu || (p[i + 2] & 0xC0u) != 0x80u ||
                (p[i + 3] & 0xC0u) != 0x80u)
                return 0;
            i += 4;
        } else {
            return 0;
        }
    }
    return 1;
}

static void cdp_ws_handle_text_message(QJSCdpServer *srv, const char *text, size_t len)
{
    char method[96];
    if (cdp_json_extract_top_method(text, len, method, sizeof(method))) {
        if (strcmp(method, "Debugger.pause") == 0) {
            cdp_lock_sig(srv);
            if (srv->sig)
                (void)QJS_DebugSignalPause(srv->sig);
            cdp_unlock_sig(srv);
        } else if (strcmp(method, "Runtime.terminateExecution") == 0) {
            cdp_lock_sig(srv);
            if (srv->sig)
                (void)QJS_DebugSignalAbortEval(srv->sig);
            cdp_unlock_sig(srv);
        }
    }
    cdp_enqueue_in(srv, CDP_IN_TEXT, text, len);
}

static void cdp_ws_process_rx(QJSCdpServer *srv)
{
    while (srv->ws_active && !srv->ws_closing && srv->ws_rx.len >= 2) {
        const uint8_t *buf = srv->ws_rx.data;
        size_t avail = srv->ws_rx.len;
        uint8_t b0 = buf[0];
        uint8_t b1 = buf[1];
        uint8_t fin = (b0 & 0x80u) != 0;
        uint8_t rsv = (b0 & 0x70u);
        uint8_t opcode = (b0 & 0x0Fu);
        uint8_t masked = (b1 & 0x80u) != 0;
        uint64_t plen = (b1 & 0x7Fu);
        size_t pos = 2;
        uint8_t mask_key[4];
        uint8_t *payload;
        size_t i;

        /* RFC 6455 §5.1/§5.2: RSV must be 0, client-to-server frames MUST be masked. */
        if (rsv != 0 || !masked) {
            cdp_ws_send_close(srv, 1002);
            return;
        }
        if (plen == 126u) {
            if (avail < 4)
                return;
            plen = ((uint64_t)buf[2] << 8) | (uint64_t)buf[3];
            pos = 4;
        } else if (plen == 127u) {
            if (avail < 10)
                return;
            if (buf[2] & 0x80u) {
                cdp_ws_send_close(srv, 1002);
                return;
            }
            plen = ((uint64_t)buf[2] << 56) | ((uint64_t)buf[3] << 48) | ((uint64_t)buf[4] << 40) |
                   ((uint64_t)buf[5] << 32) | ((uint64_t)buf[6] << 24) | ((uint64_t)buf[7] << 16) |
                   ((uint64_t)buf[8] << 8) | (uint64_t)buf[9];
            pos = 10;
        }

        if (plen > CDP_WS_MAX_MSG) {
            cdp_ws_send_close(srv, 1009);
            return;
        }

        /* Control frames (0x8..0xF) MUST NOT be fragmented and MUST have payload <= 125. */
        if (opcode >= 0x8u) {
            if (!fin || plen > 125u) {
                cdp_ws_send_close(srv, 1002);
                return;
            }
        }

        if (avail < pos + 4u + (size_t)plen)
            return; /* Wait for more bytes */

        memcpy(mask_key, buf + pos, 4);
        pos += 4;

        /* Unmask payload in place (safe because we own ws_rx.data). */
        payload = srv->ws_rx.data + pos;
        for (i = 0; i < (size_t)plen; i++)
            payload[i] ^= mask_key[i & 3u];

        if (opcode == 0x9u) {
            /* Ping (allowed interleaved inside fragmented data frames) -> immediate Pong! */
            if (cdp_ws_append_frame(&srv->ws_tx, 0xAu, payload, (size_t)plen) < 0 ||
                cdp_flush_tx(srv, srv->ws_sock, &srv->ws_tx) < 0) {
                cdp_ws_close_now(srv);
                return;
            }
        } else if (opcode == 0xAu) {
            /* Pong: ignore */
        } else if (opcode == 0x8u) {
            /* Close: validate RFC 6455 section 5.5.1 & 8.1 payload before echoing. */
            uint16_t code = 1000;
            if (plen == 1u) {
                code = 1002;
            } else if (plen >= 2u) {
                code = (uint16_t)(((uint16_t)payload[0] << 8) | payload[1]);
                if (plen > 2u && !cdp_is_valid_utf8(payload + 2, (size_t)plen - 2u))
                    code = 1007;
            }
            cdp_ws_send_close(srv, code);
            cdp_bb_consume(&srv->ws_rx, pos + (size_t)plen);
            return;
        } else if (opcode == 0x1u || opcode == 0x2u) {
            if (srv->ws_in_frag) {
                cdp_ws_send_close(srv, 1002);
                return;
            }
            if (fin) {
                if (opcode == 0x1u) {
                    if (!cdp_is_valid_utf8(payload, (size_t)plen)) {
                        cdp_ws_send_close(srv, 1007);
                        cdp_bb_consume(&srv->ws_rx, pos + (size_t)plen);
                        return;
                    }
                    cdp_ws_handle_text_message(srv, (const char *)payload, (size_t)plen);
                }
            } else {
                srv->ws_in_frag = 1;
                srv->ws_frag_opcode = opcode;
                srv->ws_frag.len = 0;
                if (cdp_bb_append(&srv->ws_frag, payload, (size_t)plen) < 0) {
                    cdp_ws_send_close(srv, 1011);
                    return;
                }
            }
        } else if (opcode == 0x0u) {
            if (!srv->ws_in_frag) {
                cdp_ws_send_close(srv, 1002);
                return;
            }
            if (srv->ws_frag.len + (size_t)plen > CDP_WS_MAX_MSG) {
                cdp_ws_send_close(srv, 1009);
                return;
            }
            if (cdp_bb_append(&srv->ws_frag, payload, (size_t)plen) < 0) {
                cdp_ws_send_close(srv, 1011);
                return;
            }
            if (fin) {
                if (srv->ws_frag_opcode == 0x1u) {
                    if (!cdp_is_valid_utf8(srv->ws_frag.data, srv->ws_frag.len)) {
                        srv->ws_in_frag = 0;
                        srv->ws_frag_opcode = 0;
                        srv->ws_frag.len = 0;
                        cdp_ws_send_close(srv, 1007);
                        cdp_bb_consume(&srv->ws_rx, pos + (size_t)plen);
                        return;
                    }
                    cdp_ws_handle_text_message(
                        srv, srv->ws_frag.data ? (const char *)srv->ws_frag.data : "",
                        srv->ws_frag.len);
                }
                srv->ws_in_frag = 0;
                srv->ws_frag_opcode = 0;
                srv->ws_frag.len = 0;
            }
        } else {
            cdp_ws_send_close(srv, 1002);
            return;
        }

        cdp_bb_consume(&srv->ws_rx, pos + (size_t)plen);
    }
}

/* --- HTTP Parsing, Security Whitelist (DNS Rebinding / CSWSH) & /json --- */

static int cdp_strncasecmp(const char *a, const char *b, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        int ca = tolower((unsigned char)a[i]);
        int cb = tolower((unsigned char)b[i]);
        if (ca != cb)
            return ca - cb;
        if (ca == '\0')
            return 0;
    }
    return 0;
}

static int cdp_strcasecmp(const char *a, const char *b)
{
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb)
            return ca - cb;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static int cdp_strcasestr_token(const char *hay, const char *needle)
{
    size_t nlen = strlen(needle);
    const char *p = hay;
    if (!hay || !needle || nlen == 0)
        return 0;
    while (*p) {
        if (cdp_strncasecmp(p, needle, nlen) == 0)
            return 1;
        p++;
    }
    return 0;
}

static int cdp_ipv4_is_loopback_literal(const char *s)
{
    unsigned int octets[4];
    int part;
    const char *p = s;
    for (part = 0; part < 4; part++) {
        unsigned int val = 0;
        int digits = 0;
        if (*p < '0' || *p > '9')
            return 0;
        if (*p == '0' && p[1] >= '0' && p[1] <= '9')
            return 0; /* Reject ambiguous leading zeros */
        while (*p >= '0' && *p <= '9') {
            val = val * 10u + (unsigned int)(*p - '0');
            if (val > 255u)
                return 0;
            digits++;
            p++;
        }
        if (digits == 0)
            return 0;
        octets[part] = val;
        if (part < 3) {
            if (*p != '.')
                return 0;
            p++;
        }
    }
    if (*p != '\0')
        return 0;
    return octets[0] == 127u;
}

/* Anti-DNS-Rebinding: accept ONLY 127.0.0.0/8, localhost, or [::1] (with optional :port). */
static int cdp_host_header_is_loopback(const char *host)
{
    char hbuf[128];
    size_t hlen = 0;
    const char *p = host;

    if (!host || !host[0])
        return 0;
    while (*p == ' ' || *p == '\t')
        p++;

    if (*p == '[') {
        const char *rb = strchr(p, ']');
        if (!rb)
            return 0;
        hlen = (size_t)(rb - p + 1);
        if (hlen >= sizeof(hbuf))
            return 0;
        memcpy(hbuf, p, hlen);
        hbuf[hlen] = '\0';
        /* After ']' may only be end-of-string or ':port'. */
        p = rb + 1;
        if (*p != '\0') {
            if (*p != ':')
                return 0;
            p++;
            if (!*p)
                return 0;
            while (*p) {
                if (*p < '0' || *p > '9')
                    return 0;
                p++;
            }
        }
        return cdp_strcasecmp(hbuf, "[::1]") == 0;
    }

    while (*p && *p != ':' && *p != ' ' && *p != '\t') {
        if (hlen + 1 >= sizeof(hbuf))
            return 0;
        hbuf[hlen++] = *p++;
    }
    hbuf[hlen] = '\0';
    if (*p == ':') {
        p++;
        if (!*p)
            return 0;
        while (*p && *p != ' ' && *p != '\t') {
            if (*p < '0' || *p > '9')
                return 0;
            p++;
        }
    }
    while (*p == ' ' || *p == '\t')
        p++;
    if (*p != '\0')
        return 0;

    return (cdp_ipv4_is_loopback_literal(hbuf) || cdp_strcasecmp(hbuf, "localhost") == 0);
}

/* Anti-CSWSH: when an Origin header is present on loopback WS upgrades, allow ONLY
 * DevTools frontend origins (devtools:// or chrome-devtools://). Reject Origin: null,
 * http(s)://, file://, data:, etc. Non-browser clients omit Origin entirely. */
static int cdp_origin_is_forbidden(const char *origin)
{
    const char *p = origin;
    if (!origin)
        return 1;
    while (*p == ' ' || *p == '\t')
        p++;
    if (!*p)
        return 1;
    if (cdp_strncasecmp(p, "devtools://", 11) == 0 ||
        cdp_strncasecmp(p, "chrome-devtools://", 18) == 0)
        return 0;
    return 1;
}

static void cdp_http_queue_response(CdpHttpConn *c, const char *status, const char *content_type,
                                    const char *body, size_t body_len)
{
    CdpStrBuf resp;
    cdp_sb_init(&resp);
    cdp_sb_puts(&resp, "HTTP/1.1 ");
    cdp_sb_puts(&resp, status);
    cdp_sb_puts(&resp, "\r\nContent-Type: ");
    cdp_sb_puts(&resp, content_type);
    cdp_sb_puts(&resp, "\r\nCache-Control: no-cache\r\nConnection: close\r\nContent-Length: ");
    cdp_sb_put_u64(&resp, (uint64_t)body_len);
    cdp_sb_puts(&resp, "\r\n\r\n");
    if (body && body_len > 0)
        cdp_sb_put(&resp, body, body_len);
    if (!resp.err && resp.data)
        (void)cdp_bb_append(&c->tx, (const uint8_t *)resp.data, resp.len);
    cdp_sb_free(&resp);
    c->closing = 1;
}

static void cdp_http_close_slot(QJSCdpServer *srv, CdpHttpConn *c)
{
    if (c->sock == CDP_INVALID_SOCK)
        return;
    if (c->closing && c->tx.len == 0)
        cdp_shutdown_write(srv, c->sock);
    cdp_drain_sock_rx(srv, c->sock);
#if defined(_WIN32)
    if (c->ev) {
        srv->ws2.WSAEventSelect(c->sock, NULL, 0);
        srv->ws2.WSACloseEvent(c->ev);
        c->ev = NULL;
    }
#endif
    cdp_close_sock(srv, c->sock);
    c->sock = CDP_INVALID_SOCK;
    c->rx.len = 0;
    c->tx.len = 0;
    c->last_activity_ms = 0;
    c->closing = 0;
}

static void cdp_http_handle_request(QJSCdpServer *srv, CdpHttpConn *c, size_t header_end)
{
    const char *req = (const char *)c->rx.data;
    const char *line_end;
    char method[16];
    char path[256];
    char host_hdr[256];
    char upgrade_hdr[64];
    char conn_hdr[128];
    char ws_key[128];
    char origin_hdr[256];
    int host_seen = 0;
    int host_invalid = 0;
    int origin_seen = 0;
    int origin_invalid = 0;
    const char *p;
    size_t mlen = 0, plen = 0;

    if (memchr(req, '\0', header_end) != NULL) {
        cdp_http_queue_response(c, "400 Bad Request", "text/plain", "Bad Request", 11);
        return;
    }

    method[0] = '\0';
    path[0] = '\0';
    host_hdr[0] = '\0';
    upgrade_hdr[0] = '\0';
    conn_hdr[0] = '\0';
    ws_key[0] = '\0';
    origin_hdr[0] = '\0';

    /* Parse request line: METHOD SP PATH SP HTTP/1.x */
    line_end = strstr(req, "\r\n");
    if (!line_end || (size_t)(line_end - req) >= header_end) {
        cdp_http_queue_response(c, "400 Bad Request", "text/plain", "Bad Request", 11);
        return;
    }
    p = req;
    while (p < line_end && *p != ' ' && mlen + 1 < sizeof(method))
        method[mlen++] = *p++;
    method[mlen] = '\0';
    while (p < line_end && *p == ' ')
        p++;
    while (p < line_end && *p != ' ' && plen + 1 < sizeof(path))
        path[plen++] = *p++;
    path[plen] = '\0';

    /* Parse headers */
    p = line_end + 2;
    while (p < req + header_end) {
        const char *eol = strstr(p, "\r\n");
        const char *colon;
        size_t klen;
        const char *vstart;
        size_t vlen;
        if (!eol || eol == p)
            break;
        colon = (const char *)memchr(p, ':', (size_t)(eol - p));
        if (colon) {
            klen = (size_t)(colon - p);
            vstart = colon + 1;
            while (vstart < eol && (*vstart == ' ' || *vstart == '\t'))
                vstart++;
            vlen = (size_t)(eol - vstart);
            while (vlen > 0 && (vstart[vlen - 1] == ' ' || vstart[vlen - 1] == '\t'))
                vlen--;

            if (klen == 4 && cdp_strncasecmp(p, "Host", 4) == 0) {
                if (host_seen || vlen == 0 || vlen >= sizeof(host_hdr)) {
                    host_invalid = 1;
                } else {
                    host_seen = 1;
                    memcpy(host_hdr, vstart, vlen);
                    host_hdr[vlen] = '\0';
                }
            } else if (klen == 7 && cdp_strncasecmp(p, "Upgrade", 7) == 0 &&
                       vlen < sizeof(upgrade_hdr)) {
                memcpy(upgrade_hdr, vstart, vlen);
                upgrade_hdr[vlen] = '\0';
            } else if (klen == 10 && cdp_strncasecmp(p, "Connection", 10) == 0 &&
                       vlen < sizeof(conn_hdr)) {
                memcpy(conn_hdr, vstart, vlen);
                conn_hdr[vlen] = '\0';
            } else if (klen == 17 && cdp_strncasecmp(p, "Sec-WebSocket-Key", 17) == 0 &&
                       vlen < sizeof(ws_key)) {
                memcpy(ws_key, vstart, vlen);
                ws_key[vlen] = '\0';
            } else if (klen == 6 && cdp_strncasecmp(p, "Origin", 6) == 0) {
                if (origin_seen || vlen == 0 || vlen >= sizeof(origin_hdr)) {
                    origin_invalid = 1;
                } else {
                    origin_seen = 1;
                    memcpy(origin_hdr, vstart, vlen);
                    origin_hdr[vlen] = '\0';
                }
            }
        }
        p = eol + 2;
    }

    if (strcmp(method, "GET") != 0) {
        cdp_http_queue_response(c, "405 Method Not Allowed", "text/plain", "Method Not Allowed",
                                18);
        return;
    }

    if (host_invalid) {
        cdp_http_queue_response(c, "400 Bad Request", "text/plain", "Invalid Host", 12);
        return;
    }

    /* Anti-DNS-Rebinding Host whitelist when bound to loopback. */
    if (srv->is_loopback && !cdp_host_header_is_loopback(host_hdr)) {
        cdp_http_queue_response(c, "403 Forbidden", "text/plain", "Forbidden Host", 14);
        return;
    }

    /* Check WebSocket upgrade request. */
    if (cdp_strcasestr_token(upgrade_hdr, "websocket") &&
        cdp_strcasestr_token(conn_hdr, "upgrade") && ws_key[0] != '\0') {
        char expected_path[48];
        char concat[200];
        uint8_t digest[20];
        char accept_b64[32];
        CdpStrBuf resp;
        size_t extra_len;

        /* Anti-CSWSH Origin check on loopback binding. */
        if (srv->is_loopback &&
            (origin_invalid || (origin_seen && cdp_origin_is_forbidden(origin_hdr)))) {
            cdp_http_queue_response(c, "403 Forbidden", "text/plain", "Forbidden Origin", 16);
            return;
        }

        snprintf(expected_path, sizeof(expected_path), "/%s", srv->uuid);
        if (strcmp(path, expected_path) != 0) {
            cdp_http_queue_response(c, "404 Not Found", "text/plain", "Not Found", 9);
            return;
        }

        if (srv->ws_active) {
            cdp_http_queue_response(c, "400 Bad Request", "text/plain",
                                    "WebSockets client already attached", 34);
            return;
        }

        snprintf(concat, sizeof(concat), "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", ws_key);
        cdp_sha1((const uint8_t *)concat, strlen(concat), digest);
        cdp_base64_encode(digest, 20, accept_b64);

        cdp_sb_init(&resp);
        cdp_sb_puts(&resp, "HTTP/1.1 101 Switching Protocols\r\n"
                           "Upgrade: websocket\r\n"
                           "Connection: Upgrade\r\n"
                           "Sec-WebSocket-Accept: ");
        cdp_sb_puts(&resp, accept_b64);
        cdp_sb_puts(&resp, "\r\n\r\n");

        /* Promote HTTP slot to active WebSocket connection. */
        srv->ws_sock = c->sock;
#if defined(_WIN32)
        srv->ws_ev = c->ev;
        c->ev = NULL;
#endif
        c->sock = CDP_INVALID_SOCK;
        srv->ws_active = 1;
        srv->ws_closing = 0;
        srv->ws_in_frag = 0;
        srv->ws_frag.len = 0;
        srv->ws_rx.len = 0;
        srv->ws_tx.len = 0;

        if (resp.err || !resp.data ||
            cdp_bb_append(&srv->ws_tx, (const uint8_t *)resp.data, resp.len) < 0) {
            cdp_sb_free(&resp);
            c->rx.len = 0;
            c->tx.len = 0;
            c->last_activity_ms = 0;
            c->closing = 0;
            cdp_ws_close_now(srv);
            return;
        }
        cdp_sb_free(&resp);

        /* Preserve any pipelined WebSocket bytes already received after \r\n\r\n. */
        extra_len = c->rx.len - header_end;
        if (extra_len > 0 && cdp_bb_append(&srv->ws_rx, c->rx.data + header_end, extra_len) < 0) {
            c->rx.len = 0;
            c->tx.len = 0;
            c->last_activity_ms = 0;
            c->closing = 0;
            cdp_ws_close_now(srv);
            return;
        }
        c->rx.len = 0;
        c->tx.len = 0;
        c->last_activity_ms = 0;
        c->closing = 0;

        (void)cdp_flush_tx(srv, srv->ws_sock, &srv->ws_tx);
        cdp_enqueue_in(srv, CDP_IN_CONNECT, NULL, 0);
        if (srv->ws_rx.len > 0)
            cdp_ws_process_rx(srv);
        return;
    }

    /* Strip query string for HTTP discovery routes. */
    {
        char *q = strchr(path, '?');
        if (q)
            *q = '\0';
    }

    if (strcmp(path, "/json/version") == 0) {
        const char *ver = "{\"Browser\":\"quickjs-turbo/0.18.0\",\"Protocol-Version\":\"1.3\"}";
        cdp_http_queue_response(c, "200 OK", "application/json; charset=UTF-8", ver, strlen(ver));
    } else if (strcmp(path, "/json") == 0 || strcmp(path, "/json/list") == 0) {
        CdpStrBuf body;
        int first = 1;
        char ws_host_port[192];
        char fe_url[320];

        if (strchr(srv->host_display, ':') != NULL)
            snprintf(ws_host_port, sizeof(ws_host_port), "[%s]:%" PRIu16 "/%s", srv->host_display,
                     srv->bound_port, srv->uuid);
        else
            snprintf(ws_host_port, sizeof(ws_host_port), "%s:%" PRIu16 "/%s", srv->host_display,
                     srv->bound_port, srv->uuid);
        snprintf(fe_url, sizeof(fe_url),
                 "devtools://devtools/bundled/js_app.html?experiments=true&v8only=true&ws=%s",
                 ws_host_port);

        cdp_sb_init(&body);
        cdp_sb_puts(&body, "[{");
        cdp_sb_key(&body, "description", &first);
        cdp_sb_json_cstr(&body, "quickjs-turbo instance");
        if (!srv->ws_active) {
            cdp_sb_key(&body, "devtoolsFrontendUrl", &first);
            cdp_sb_json_cstr(&body, fe_url);
        }
        cdp_sb_key(&body, "id", &first);
        cdp_sb_json_cstr(&body, srv->uuid);
        cdp_sb_key(&body, "title", &first);
        cdp_sb_json_cstr(&body, srv->target_title);
        cdp_sb_key(&body, "type", &first);
        cdp_sb_json_cstr(&body, "node");
        cdp_sb_key(&body, "url", &first);
        cdp_sb_json_cstr(&body, srv->target_url);
        if (!srv->ws_active) {
            cdp_sb_key(&body, "webSocketDebuggerUrl", &first);
            cdp_sb_json_cstr(&body, srv->ws_url);
        }
        cdp_sb_puts(&body, "}]");
        cdp_http_queue_response(c, "200 OK", "application/json; charset=UTF-8",
                                body.data ? body.data : "[]", body.data ? body.len : 2);
        cdp_sb_free(&body);
    } else if (strcmp(path, "/json/protocol") == 0) {
        const char *proto = "{\"version\":{\"major\":\"1\",\"minor\":\"3\"},\"domains\":[]}";
        cdp_http_queue_response(c, "200 OK", "application/json; charset=UTF-8", proto,
                                strlen(proto));
    } else {
        cdp_http_queue_response(c, "404 Not Found", "text/plain", "Not Found", 9);
    }
}

static size_t cdp_find_header_end(const uint8_t *buf, size_t len)
{
    size_t i;
    if (len < 4)
        return 0;
    for (i = 0; i + 3 < len; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n')
            return i + 4;
    }
    return 0;
}

static void cdp_accept_pending(QJSCdpServer *srv, cdp_sock_t lsock)
{
    for (;;) {
        cdp_sock_t cs;
        int slot = -1;
        int i;

#if defined(_WIN32)
        cs = srv->ws2.accept(lsock, NULL, NULL);
#else
        cs = accept(lsock, NULL, NULL);
#endif
        if (cs == CDP_INVALID_SOCK)
            break;
        if (cdp_set_nonblock_and_nodelay(srv, cs) < 0) {
            cdp_close_sock(srv, cs);
            continue;
        }
        for (i = 0; i < CDP_MAX_HTTP_CONNS; i++) {
            if (srv->http_conns[i].sock == CDP_INVALID_SOCK) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            uint64_t now_ms = cdp_monotonic_ms();
            for (i = 0; i < CDP_MAX_HTTP_CONNS; i++) {
                CdpHttpConn *hc = &srv->http_conns[i];
                if (hc->sock != CDP_INVALID_SOCK && now_ms >= hc->last_activity_ms &&
                    now_ms - hc->last_activity_ms >= CDP_HTTP_IDLE_TIMEOUT_MS) {
                    cdp_http_close_slot(srv, hc);
                    slot = i;
                    break;
                }
            }
        }
        if (slot < 0) {
            cdp_close_sock(srv, cs);
            continue;
        }
        srv->http_conns[slot].sock = cs;
        srv->http_conns[slot].rx.len = 0;
        srv->http_conns[slot].tx.len = 0;
        srv->http_conns[slot].last_activity_ms = cdp_monotonic_ms();
        srv->http_conns[slot].closing = 0;
#if defined(_WIN32)
        srv->http_conns[slot].ev = srv->ws2.WSACreateEvent();
        if (!srv->http_conns[slot].ev) {
            cdp_http_close_slot(srv, &srv->http_conns[slot]);
            continue;
        }
        (void)srv->ws2.WSAEventSelect(cs, srv->http_conns[slot].ev, FD_READ | FD_WRITE | FD_CLOSE);
#endif
    }
}

static void cdp_drain_outbox_to_ws(QJSCdpServer *srv)
{
    CdpOutMsg *list;
    cdp_lock_out(srv);
    list = srv->out_head;
    srv->out_head = NULL;
    srv->out_tail = NULL;
    cdp_unlock_out(srv);

    while (list) {
        CdpOutMsg *next = list->next;
        if (srv->ws_active && !srv->ws_closing) {
            if (cdp_ws_append_frame(&srv->ws_tx, list->opcode, list->data, list->len) < 0)
                cdp_ws_close_now(srv);
        }
        free(list->data);
        free(list);
        list = next;
    }
    if (srv->ws_active && srv->ws_tx.len > 0) {
        if (cdp_flush_tx(srv, srv->ws_sock, &srv->ws_tx) < 0)
            cdp_ws_close_now(srv);
    }
}

static void cdp_service_http_conn(QJSCdpServer *srv, CdpHttpConn *c)
{
    if (c->sock == CDP_INVALID_SOCK)
        return;
    if (!c->closing) {
        uint8_t tmp[4096];
        for (;;) {
            int n = cdp_sock_recv_nb(srv, c->sock, tmp, sizeof(tmp));
            if (n > 0) {
                size_t hend;
                c->last_activity_ms = cdp_monotonic_ms();
                if (c->rx.len + (size_t)n > CDP_HTTP_MAX_REQ) {
                    cdp_http_queue_response(c, "431 Request Header Fields Too Large", "text/plain",
                                            "Headers Too Large", 17);
                    break;
                }
                if (cdp_bb_append(&c->rx, tmp, (size_t)n) < 0) {
                    cdp_http_close_slot(srv, c);
                    return;
                }
                hend = cdp_find_header_end(c->rx.data, c->rx.len);
                if (hend > 0) {
                    /* Ensure NUL termination for header scanning. */
                    uint8_t z = 0;
                    if (cdp_bb_append(&c->rx, &z, 1) < 0) {
                        cdp_http_close_slot(srv, c);
                        return;
                    }
                    c->rx.len--;
                    cdp_http_handle_request(srv, c, hend);
                    if (c->sock == CDP_INVALID_SOCK)
                        return; /* Promoted to WebSocket */
                    break;
                }
            } else if (n == 0) {
                cdp_http_close_slot(srv, c);
                return;
            } else {
                if (cdp_sock_would_block(srv))
                    break;
                cdp_http_close_slot(srv, c);
                return;
            }
        }
    }
    if (c->tx.len > 0) {
        size_t tx_before = c->tx.len;
        if (cdp_flush_tx(srv, c->sock, &c->tx) < 0) {
            cdp_http_close_slot(srv, c);
            return;
        }
        if (c->tx.len < tx_before)
            c->last_activity_ms = cdp_monotonic_ms();
    }
    if (c->closing && c->tx.len == 0)
        cdp_http_close_slot(srv, c);
}

static void cdp_service_ws_conn(QJSCdpServer *srv)
{
    uint8_t tmp[8192];
    if (!srv->ws_active)
        return;
    for (;;) {
        int n = cdp_sock_recv_nb(srv, srv->ws_sock, tmp, sizeof(tmp));
        if (n > 0) {
            if (srv->ws_closing)
                continue; /* Drain peer bytes while awaiting clean FIN after Close frame. */
            if (cdp_bb_append(&srv->ws_rx, tmp, (size_t)n) < 0) {
                cdp_ws_close_now(srv);
                return;
            }
            cdp_ws_process_rx(srv);
            if (!srv->ws_active)
                return;
            if (srv->ws_closing)
                continue;
        } else if (n == 0) {
            cdp_ws_close_now(srv);
            return;
        } else {
            if (cdp_sock_would_block(srv))
                break;
            cdp_ws_close_now(srv);
            return;
        }
    }
    if (srv->ws_tx.len > 0) {
        if (cdp_flush_tx(srv, srv->ws_sock, &srv->ws_tx) < 0) {
            cdp_ws_close_now(srv);
            return;
        }
    }
    if (srv->ws_closing && srv->ws_tx.len == 0 && !srv->ws_shutdown_sent) {
        cdp_shutdown_write(srv, srv->ws_sock);
        srv->ws_shutdown_sent = 1;
    }
}

/* --- Main I/O Thread Loop --- */

static void cdp_io_loop(QJSCdpServer *srv)
{
    int i;
    int close_sent_for_stop = 0;
    uint64_t next_sample_us = 0;

    for (;;) {
        int stopping = 0;
        uint64_t deadline = 0;
        int has_outbox = 0;
        int sampling_active = 0;
        uint32_t sample_wait_ms = 0;

        cdp_drain_outbox_to_ws(srv);

        cdp_lock_sig(srv);
        if (srv->sampling_active && srv->sig != NULL && srv->ws_active) {
            uint32_t interval_us = srv->sample_interval_us ? srv->sample_interval_us : 1000u;
            uint64_t now_us = cdp_monotonic_us();
            sampling_active = 1;
            if (next_sample_us == 0) {
                (void)QJS_DebugSignalSample(srv->sig);
                next_sample_us = now_us + interval_us;
            } else if (now_us >= next_sample_us) {
                (void)QJS_DebugSignalSample(srv->sig);
                next_sample_us += interval_us;
                if (next_sample_us <= now_us)
                    next_sample_us = now_us + interval_us;
            }
            {
                uint64_t rem_us = (next_sample_us > now_us) ? (next_sample_us - now_us) : 0;
                uint64_t rem_ms = (rem_us + 999u) / 1000u;
                if (rem_ms < 1u)
                    rem_ms = 1u;
                if (rem_ms > 100u)
                    rem_ms = 100u;
                sample_wait_ms = (uint32_t)rem_ms;
            }
        } else {
            next_sample_us = 0;
        }
        cdp_unlock_sig(srv);

        cdp_lock_out(srv);
        stopping = srv->stopping;
        deadline = srv->drain_deadline_ms;
        has_outbox = (srv->out_head != NULL);
        cdp_unlock_out(srv);

        if (srv->ws_active && srv->ws_closing && srv->ws_shutdown_sent &&
            cdp_monotonic_ms() >= srv->ws_close_deadline_ms) {
            cdp_ws_close_now(srv);
        }

        {
            uint64_t now_ms = cdp_monotonic_ms();
            for (i = 0; i < CDP_MAX_HTTP_CONNS; i++) {
                CdpHttpConn *hc = &srv->http_conns[i];
                if (hc->sock != CDP_INVALID_SOCK && now_ms >= hc->last_activity_ms &&
                    now_ms - hc->last_activity_ms >= CDP_HTTP_IDLE_TIMEOUT_MS) {
                    cdp_http_close_slot(srv, hc);
                }
            }
        }

        if (stopping) {
            uint64_t now = cdp_monotonic_ms();
            if (!srv->ws_active)
                break;
            if (!close_sent_for_stop && !has_outbox && srv->ws_tx.len == 0) {
                cdp_ws_send_close(srv, 1000);
                close_sent_for_stop = 1;
            }
            if ((close_sent_for_stop && srv->ws_tx.len == 0) || now >= deadline) {
                cdp_ws_close_now(srv);
                break;
            }
        }

#if defined(_WIN32)
        {
            WSAEVENT evs[1 + 2 + 1 + CDP_MAX_HTTP_CONNS];
            int ev_kind[1 + 2 + 1 + CDP_MAX_HTTP_CONNS];
            int ev_idx[1 + 2 + 1 + CDP_MAX_HTTP_CONNS];
            DWORD count = 0;
            DWORD wait_ms = (stopping || srv->ws_closing) ? 15 : 100;
            DWORD res;
            if (sampling_active && sample_wait_ms < wait_ms)
                wait_ms = (DWORD)sample_wait_ms;

            evs[count] = srv->io_wake_ev;
            ev_kind[count] = 0;
            ev_idx[count] = 0;
            count++;

            for (i = 0; i < srv->listen_count; i++) {
                evs[count] = srv->listen_evs[i];
                ev_kind[count] = 1;
                ev_idx[count] = i;
                count++;
            }
            if (srv->ws_active && srv->ws_ev) {
                evs[count] = srv->ws_ev;
                ev_kind[count] = 2;
                ev_idx[count] = 0;
                count++;
            }
            for (i = 0; i < CDP_MAX_HTTP_CONNS; i++) {
                if (srv->http_conns[i].sock != CDP_INVALID_SOCK && srv->http_conns[i].ev) {
                    evs[count] = srv->http_conns[i].ev;
                    ev_kind[count] = 3;
                    ev_idx[count] = i;
                    count++;
                }
            }

            res = srv->ws2.WSAWaitForMultipleEvents(count, evs, FALSE, wait_ms, FALSE);
            if (res != WSA_WAIT_TIMEOUT && res != WSA_WAIT_FAILED &&
                res < WSA_WAIT_EVENT_0 + count) {
                DWORD k = res - WSA_WAIT_EVENT_0;
                if (ev_kind[k] == 0) {
                    srv->ws2.WSAResetEvent(srv->io_wake_ev);
                } else if (ev_kind[k] == 1) {
                    WSANETWORKEVENTS ne;
                    int li = ev_idx[k];
                    (void)srv->ws2.WSAEnumNetworkEvents(srv->listen_socks[li], srv->listen_evs[li],
                                                        &ne);
                    cdp_accept_pending(srv, srv->listen_socks[li]);
                } else if (ev_kind[k] == 2) {
                    WSANETWORKEVENTS ne;
                    (void)srv->ws2.WSAEnumNetworkEvents(srv->ws_sock, srv->ws_ev, &ne);
                    cdp_service_ws_conn(srv);
                    if (srv->ws_active && (ne.lNetworkEvents & FD_CLOSE))
                        cdp_ws_close_now(srv);
                } else if (ev_kind[k] == 3) {
                    WSANETWORKEVENTS ne;
                    int hi = ev_idx[k];
                    CdpHttpConn *hc = &srv->http_conns[hi];
                    if (hc->sock != CDP_INVALID_SOCK) {
                        (void)srv->ws2.WSAEnumNetworkEvents(hc->sock, hc->ev, &ne);
                        cdp_service_http_conn(srv, hc);
                        if (hc->sock != CDP_INVALID_SOCK && (ne.lNetworkEvents & FD_CLOSE) &&
                            hc->tx.len == 0)
                            cdp_http_close_slot(srv, hc);
                    }
                }
            }
            /* Also opportunistically flush any pending TX buffers on timeout/wake. */
            if (srv->ws_active && srv->ws_tx.len > 0) {
                if (cdp_flush_tx(srv, srv->ws_sock, &srv->ws_tx) < 0)
                    cdp_ws_close_now(srv);
                else if (srv->ws_closing && srv->ws_tx.len == 0 && !srv->ws_shutdown_sent) {
                    cdp_shutdown_write(srv, srv->ws_sock);
                    srv->ws_shutdown_sent = 1;
                }
            }
            for (i = 0; i < CDP_MAX_HTTP_CONNS; i++) {
                if (srv->http_conns[i].sock != CDP_INVALID_SOCK && srv->http_conns[i].tx.len > 0)
                    cdp_service_http_conn(srv, &srv->http_conns[i]);
            }
        }
#else
        {
            struct pollfd pfds[1 + 2 + 1 + CDP_MAX_HTTP_CONNS];
            int p_kind[1 + 2 + 1 + CDP_MAX_HTTP_CONNS];
            int p_idx[1 + 2 + 1 + CDP_MAX_HTTP_CONNS];
            nfds_t nfds = 0;
            int wait_ms = (stopping || srv->ws_closing) ? 15 : 100;
            int rc;
            if (sampling_active && (int)sample_wait_ms < wait_ms)
                wait_ms = (int)sample_wait_ms;

            pfds[nfds].fd = srv->io_wake_pipe[0];
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            p_kind[nfds] = 0;
            p_idx[nfds] = 0;
            nfds++;

            for (i = 0; i < srv->listen_count; i++) {
                pfds[nfds].fd = srv->listen_socks[i];
                pfds[nfds].events = POLLIN;
                pfds[nfds].revents = 0;
                p_kind[nfds] = 1;
                p_idx[nfds] = i;
                nfds++;
            }
            if (srv->ws_active) {
                pfds[nfds].fd = srv->ws_sock;
                pfds[nfds].events = (short)(POLLIN | (srv->ws_tx.len > 0 ? POLLOUT : 0));
                pfds[nfds].revents = 0;
                p_kind[nfds] = 2;
                p_idx[nfds] = 0;
                nfds++;
            }
            for (i = 0; i < CDP_MAX_HTTP_CONNS; i++) {
                if (srv->http_conns[i].sock != CDP_INVALID_SOCK) {
                    pfds[nfds].fd = srv->http_conns[i].sock;
                    pfds[nfds].events = (short)((srv->http_conns[i].closing ? 0 : POLLIN) |
                                                (srv->http_conns[i].tx.len > 0 ? POLLOUT : 0));
                    pfds[nfds].revents = 0;
                    p_kind[nfds] = 3;
                    p_idx[nfds] = i;
                    nfds++;
                }
            }

            rc = poll(pfds, nfds, wait_ms);
            if (rc > 0) {
                nfds_t k;
                for (k = 0; k < nfds; k++) {
                    if (pfds[k].revents == 0)
                        continue;
                    if (p_kind[k] == 0) {
                        uint8_t drain[64];
                        while (read(srv->io_wake_pipe[0], drain, sizeof(drain)) > 0) {}
                    } else if (p_kind[k] == 1) {
                        cdp_accept_pending(srv, srv->listen_socks[p_idx[k]]);
                    } else if (p_kind[k] == 2) {
                        if (pfds[k].revents & (POLLERR | POLLNVAL))
                            cdp_ws_close_now(srv);
                        else
                            cdp_service_ws_conn(srv);
                    } else if (p_kind[k] == 3) {
                        CdpHttpConn *hc = &srv->http_conns[p_idx[k]];
                        if (pfds[k].revents & (POLLERR | POLLNVAL))
                            cdp_http_close_slot(srv, hc);
                        else
                            cdp_service_http_conn(srv, hc);
                    }
                }
            }
        }
#endif
    }

    for (i = 0; i < CDP_MAX_HTTP_CONNS; i++)
        cdp_http_close_slot(srv, &srv->http_conns[i]);
    cdp_ws_close_now(srv);
}

#if defined(_WIN32)
static DWORD WINAPI cdp_io_thread_main(LPVOID arg)
{
    cdp_io_loop((QJSCdpServer *)arg);
    return 0;
}
#else
static void *cdp_io_thread_main(void *arg)
{
    cdp_io_loop((QJSCdpServer *)arg);
    return NULL;
}
#endif

/* --- Listener Binding (direct inet_pton + dual-stack localhost, NO getaddrinfo) --- */

static cdp_sock_t cdp_bind_v4(QJSCdpServer *srv, const char *ip_str, uint16_t port,
                              uint16_t *out_port)
{
    struct sockaddr_in addr;
    cdp_sock_t s;
    int one = 1;

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = cdp_htons(port);
#if defined(_WIN32)
    if (srv->ws2.inet_pton(AF_INET, ip_str, &addr.sin_addr) != 1)
        return CDP_INVALID_SOCK;
    s = srv->ws2.socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#else
    if (inet_pton(AF_INET, ip_str, &addr.sin_addr) != 1)
        return CDP_INVALID_SOCK;
    s = socket(AF_INET, SOCK_STREAM, 0);
#endif
    if (s == CDP_INVALID_SOCK)
        return CDP_INVALID_SOCK;

#if defined(_WIN32)
    (void)srv->ws2.setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&one,
                              (int)sizeof(one));
    if (srv->ws2.bind(s, (const struct sockaddr *)&addr, (int)sizeof(addr)) != 0 ||
        srv->ws2.listen(s, 16) != 0) {
        cdp_close_sock(srv, s);
        return CDP_INVALID_SOCK;
    }
    if (out_port) {
        int slen = (int)sizeof(addr);
        if (srv->ws2.getsockname(s, (struct sockaddr *)&addr, &slen) == 0)
            *out_port = cdp_ntohs(addr.sin_port);
    }
#else
    (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (bind(s, (const struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(s, 16) != 0) {
        cdp_close_sock(srv, s);
        return CDP_INVALID_SOCK;
    }
    if (out_port) {
        socklen_t alen = (socklen_t)sizeof(addr);
        if (getsockname(s, (struct sockaddr *)&addr, &alen) == 0)
            *out_port = cdp_ntohs(addr.sin_port);
    }
#endif
    (void)cdp_set_nonblock_and_nodelay(srv, s);
    return s;
}

static cdp_sock_t cdp_bind_v6(QJSCdpServer *srv, const char *ip_str, uint16_t port,
                              uint16_t *out_port)
{
    struct sockaddr_in6 addr;
    cdp_sock_t s;
    int one = 1;

    memset(&addr, 0, sizeof(addr));
    addr.sin6_family = AF_INET6;
    addr.sin6_port = cdp_htons(port);
#if defined(_WIN32)
    if (srv->ws2.inet_pton(AF_INET6, ip_str, &addr.sin6_addr) != 1)
        return CDP_INVALID_SOCK;
    s = srv->ws2.socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
#else
    if (inet_pton(AF_INET6, ip_str, &addr.sin6_addr) != 1)
        return CDP_INVALID_SOCK;
    s = socket(AF_INET6, SOCK_STREAM, 0);
#endif
    if (s == CDP_INVALID_SOCK)
        return CDP_INVALID_SOCK;

#if defined(_WIN32)
    (void)srv->ws2.setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&one, (int)sizeof(one));
    (void)srv->ws2.setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&one,
                              (int)sizeof(one));
    if (srv->ws2.bind(s, (const struct sockaddr *)&addr, (int)sizeof(addr)) != 0 ||
        srv->ws2.listen(s, 16) != 0) {
        cdp_close_sock(srv, s);
        return CDP_INVALID_SOCK;
    }
    if (out_port) {
        int slen = (int)sizeof(addr);
        if (srv->ws2.getsockname(s, (struct sockaddr *)&addr, &slen) == 0)
            *out_port = cdp_ntohs(addr.sin6_port);
    }
#else
    (void)setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof(one));
    (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (bind(s, (const struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(s, 16) != 0) {
        cdp_close_sock(srv, s);
        return CDP_INVALID_SOCK;
    }
    if (out_port) {
        socklen_t alen = (socklen_t)sizeof(addr);
        if (getsockname(s, (struct sockaddr *)&addr, &alen) == 0)
            *out_port = cdp_ntohs(addr.sin6_port);
    }
#endif
    (void)cdp_set_nonblock_and_nodelay(srv, s);
    return s;
}

static int cdp_bind_listeners(QJSCdpServer *srv, const char *host_in, uint16_t port)
{
    char hclean[128];
    size_t hlen;
    uint16_t bound = port;

    if (!host_in || !host_in[0])
        host_in = "127.0.0.1";
    hlen = strlen(host_in);
    if (hlen >= sizeof(hclean))
        return -1;
    /* Strip optional brackets around IPv6 literal, e.g. "[::1]". */
    if (hlen >= 2 && host_in[0] == '[' && host_in[hlen - 1] == ']') {
        memcpy(hclean, host_in + 1, hlen - 2);
        hclean[hlen - 2] = '\0';
    } else {
        memcpy(hclean, host_in, hlen + 1);
    }

    if (cdp_strcasecmp(hclean, "localhost") == 0) {
        cdp_sock_t s4 = cdp_bind_v4(srv, "127.0.0.1", port, &bound);
        cdp_sock_t s6 = CDP_INVALID_SOCK;
        if (s4 != CDP_INVALID_SOCK) {
            srv->listen_socks[srv->listen_count++] = s4;
            /* Best-effort dual-stack ::1 on the exact same port. */
            s6 = cdp_bind_v6(srv, "::1", bound, NULL);
            if (s6 != CDP_INVALID_SOCK)
                srv->listen_socks[srv->listen_count++] = s6;
        } else {
            s6 = cdp_bind_v6(srv, "::1", port, &bound);
            if (s6 != CDP_INVALID_SOCK)
                srv->listen_socks[srv->listen_count++] = s6;
        }
        if (srv->listen_count == 0)
            return -1;
        srv->is_loopback = 1;
        snprintf(srv->host_display, sizeof(srv->host_display), "localhost");
        srv->bound_port = bound;
        return 0;
    }

    /* Try IPv4 literal first, then IPv6 literal. */
    {
        struct in_addr v4;
        struct in6_addr v6;
#if defined(_WIN32)
        int is_v4 = (srv->ws2.inet_pton(AF_INET, hclean, &v4) == 1);
        int is_v6 = (!is_v4 && srv->ws2.inet_pton(AF_INET6, hclean, &v6) == 1);
#else
        int is_v4 = (inet_pton(AF_INET, hclean, &v4) == 1);
        int is_v6 = (!is_v4 && inet_pton(AF_INET6, hclean, &v6) == 1);
#endif
        if (is_v4) {
            cdp_sock_t s4 = cdp_bind_v4(srv, hclean, port, &bound);
            if (s4 == CDP_INVALID_SOCK)
                return -1;
            srv->listen_socks[srv->listen_count++] = s4;
            srv->is_loopback = (((const uint8_t *)&v4)[0] == 127u) ? 1 : 0;
            snprintf(srv->host_display, sizeof(srv->host_display), "%s", hclean);
            srv->bound_port = bound;
            return 0;
        }
        if (is_v6) {
            static const uint8_t lo6[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
            cdp_sock_t s6 = cdp_bind_v6(srv, hclean, port, &bound);
            if (s6 == CDP_INVALID_SOCK)
                return -1;
            srv->listen_socks[srv->listen_count++] = s6;
            srv->is_loopback = (memcmp(&v6, lo6, 16) == 0) ? 1 : 0;
            snprintf(srv->host_display, sizeof(srv->host_display), "%s", hclean);
            srv->bound_port = bound;
            return 0;
        }
    }
    return -1;
}

/* --- Transport Callbacks for Layer 2 Session --- */

static void cdp_server_send_cb(const char *json, size_t len, void *opaque)
{
    QJSCdpServer *srv = (QJSCdpServer *)opaque;
    if (!srv || !json || len == 0)
        return;
    cdp_enqueue_out(srv, 0x1u, (const uint8_t *)json, len);
}

/* Pop and dispatch AT MOST ONE message so nested pauses (e.g. Runtime.evaluate hitting
 * debugger;) can still read subsequent queued messages (like Debugger.resume) without deadlock! */
static int cdp_server_pump_one(QJSCdpServer *srv, int wait_ms)
{
    CdpInMsg *m = NULL;

    cdp_lock_in(srv);
    if (!srv->in_head && wait_ms != 0) {
#if defined(_WIN32)
        DWORD w = (wait_ms < 0) ? INFINITE : (DWORD)wait_ms;
        (void)SleepConditionVariableCS(&srv->in_cv, &srv->in_mu, w);
#else
        if (wait_ms < 0) {
            pthread_cond_wait(&srv->in_cv, &srv->in_mu);
        } else {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec += wait_ms / 1000;
            ts.tv_nsec += (long)(wait_ms % 1000) * 1000000L;
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec += 1;
                ts.tv_nsec -= 1000000000L;
            }
            (void)pthread_cond_timedwait(&srv->in_cv, &srv->in_mu, &ts);
        }
#endif
    }
    m = srv->in_head;
    if (m) {
        srv->in_head = m->next;
        if (!srv->in_head)
            srv->in_tail = NULL;
    }
    if (!srv->in_head)
        cdp_drain_js_wake(srv);
    cdp_unlock_in(srv);

    if (!m)
        return 0;

    if (m->kind == CDP_IN_CONNECT) {
        (void)QJS_CdpOnClientConnected(srv->session);
    } else if (m->kind == CDP_IN_TEXT) {
        (void)QJS_CdpDispatch(srv->session, m->data ? m->data : "", m->len);
    } else if (m->kind == CDP_IN_DISCONNECT) {
        QJS_CdpOnClientDisconnected(srv->session);
    }
    free(m->data);
    free(m);
    return 1;
}

static int cdp_server_pump_cb(QJSCdpSession *session, int wait_ms, void *opaque)
{
    QJSCdpServer *srv = (QJSCdpServer *)opaque;
    int stopping;
    (void)session;
    if (!srv)
        return -1;
    cdp_lock_out(srv);
    stopping = srv->stopping;
    cdp_unlock_out(srv);
    if (stopping)
        return -1;
    (void)cdp_server_pump_one(srv, wait_ms);
    return session->client_connected ? 0 : -1;
}

/* --- Public Layer 3 Server API --- */

QJS_CDP_EXTERN void QJS_CdpServerOptionsInit(QJSCdpServerOptions *opts)
{
    if (!opts)
        return;
    memset(opts, 0, sizeof(*opts));
    opts->struct_size = (uint32_t)sizeof(*opts);
    opts->host = "127.0.0.1";
    opts->port = 9229;
    opts->console_flags = QJS_CDP_CONSOLE_DEFAULT;
    opts->target_title = "quickjs-turbo";
    opts->target_url = "";
    opts->shutdown_drain_ms = 350;
}

static void cdp_server_cleanup_partial(QJSCdpServer *srv)
{
    int i;
    CdpInMsg *im;
    CdpOutMsg *om;

    for (i = 0; i < srv->listen_count; i++) {
#if defined(_WIN32)
        if (srv->listen_evs[i]) {
            srv->ws2.WSAEventSelect(srv->listen_socks[i], NULL, 0);
            srv->ws2.WSACloseEvent(srv->listen_evs[i]);
        }
#endif
        cdp_close_sock(srv, srv->listen_socks[i]);
    }
    for (i = 0; i < CDP_MAX_HTTP_CONNS; i++) {
        cdp_http_close_slot(srv, &srv->http_conns[i]);
        cdp_bb_free(&srv->http_conns[i].rx);
        cdp_bb_free(&srv->http_conns[i].tx);
    }
    cdp_bb_free(&srv->ws_rx);
    cdp_bb_free(&srv->ws_tx);
    cdp_bb_free(&srv->ws_frag);

    im = srv->in_head;
    while (im) {
        CdpInMsg *nx = im->next;
        free(im->data);
        free(im);
        im = nx;
    }
    om = srv->out_head;
    while (om) {
        CdpOutMsg *nx = om->next;
        free(om->data);
        free(om);
        om = nx;
    }
    if (srv->sig) {
        QJS_DebugReleaseSignal(srv->sig);
        srv->sig = NULL;
    }
#if defined(_WIN32)
    if (srv->io_wake_ev)
        srv->ws2.WSACloseEvent(srv->io_wake_ev);
    if (srv->js_wake_ev)
        CloseHandle(srv->js_wake_ev);
    DeleteCriticalSection(&srv->in_mu);
    DeleteCriticalSection(&srv->out_mu);
    DeleteCriticalSection(&srv->sig_mu);
    cdp_ws2_unload(&srv->ws2);
#else
    if (srv->io_wake_pipe[0] >= 0)
        close(srv->io_wake_pipe[0]);
    if (srv->io_wake_pipe[1] >= 0)
        close(srv->io_wake_pipe[1]);
    if (srv->js_wake_pipe[0] >= 0)
        close(srv->js_wake_pipe[0]);
    if (srv->js_wake_pipe[1] >= 0)
        close(srv->js_wake_pipe[1]);
    pthread_cond_destroy(&srv->in_cv);
    pthread_mutex_destroy(&srv->in_mu);
    pthread_mutex_destroy(&srv->out_mu);
    pthread_mutex_destroy(&srv->sig_mu);
#endif
    free(srv);
}

static void cdp_server_interrupt_cb(JSContext *ctx, void *opaque);

static void cdp_server_stop_internal(QJSCdpSession *session)
{
    QJSCdpServer *srv;
    if (!session)
        return;
    srv = session->server;
    if (!srv) {
        QJS_CdpDestroy(session);
        return;
    }

    cdp_lock_out(srv);
    srv->stopping = 1;
    srv->drain_deadline_ms = cdp_monotonic_ms() + (uint64_t)srv->shutdown_drain_ms;
    cdp_unlock_out(srv);
    cdp_wake_io(srv);

    if (srv->thread_started) {
#if defined(_WIN32)
        WaitForSingleObject(srv->io_thread, INFINITE);
        CloseHandle(srv->io_thread);
        srv->io_thread = NULL;
#else
        (void)pthread_join(srv->io_thread, NULL);
#endif
        srv->thread_started = 0;
    }

    (void)QJS_DebugClearInterruptCallbackIfOwner(session->rt, cdp_server_interrupt_cb, srv);
    QJS_CdpSetEmbedderHooks(session, NULL, NULL);
    session->server = NULL;
    QJS_CdpDestroy(session);
    cdp_server_cleanup_partial(srv);
}

static int cdp_is_interrupt_safe_method(const char *text, size_t len)
{
    char method[96];
    if (!text || !cdp_json_extract_top_method(text, len, method, sizeof(method)))
        return 0;
    return strcmp(method, "Runtime.evaluate") != 0 &&
           strcmp(method, "Runtime.callFunctionOn") != 0 &&
           strcmp(method, "Runtime.runScript") != 0 && strcmp(method, "Runtime.compileScript") != 0;
}

static void cdp_server_interrupt_cb(JSContext *ctx, void *opaque)
{
    QJSCdpServer *srv = (QJSCdpServer *)opaque;
    (void)ctx;
    if (!srv || !srv->session)
        return;

    /* Drain connect/disconnect and non-eval inspector control commands
     * immediately (even behind queued Runtime.evaluate requests) so hot
     * first-attach, Debugger.enable and Debugger.pause take effect mid-loop
     * while preserving JS run-to-completion for deferred eval requests. */
    for (;;) {
        CdpInMsg *prev = NULL;
        CdpInMsg *cur = NULL;

        cdp_lock_in(srv);
        cur = srv->in_head;
        while (cur) {
            if (cur->kind == CDP_IN_TEXT && cdp_is_interrupt_safe_method(cur->data, cur->len))
                break;
            if (prev == NULL && cur->kind != CDP_IN_TEXT) {
                /* Head is CDP_IN_CONNECT / CDP_IN_DISCONNECT: process in order. */
                break;
            }
            if (cur->kind != CDP_IN_TEXT) {
                /* Never reorder connect/disconnect ahead of earlier queued messages. */
                cur = NULL;
                break;
            }
            prev = cur;
            cur = cur->next;
        }
        if (cur) {
            if (prev)
                prev->next = cur->next;
            else
                srv->in_head = cur->next;
            if (cur == srv->in_tail)
                srv->in_tail = prev;
            cur->next = NULL;
            if (!srv->in_head)
                cdp_drain_js_wake(srv);
        } else if (!srv->in_head) {
            cdp_drain_js_wake(srv);
        }
        cdp_unlock_in(srv);

        if (!cur)
            break;

        if (cur->kind == CDP_IN_CONNECT) {
            (void)QJS_CdpOnClientConnected(srv->session);
        } else if (cur->kind == CDP_IN_TEXT) {
            (void)QJS_CdpDispatch(srv->session, cur->data ? cur->data : "", cur->len);
        } else if (cur->kind == CDP_IN_DISCONNECT) {
            QJS_CdpOnClientDisconnected(srv->session);
        }
        free(cur->data);
        free(cur);
    }
}

static void cdp_server_runtime_cleanup(JSRuntime *rt, void *opaque)
{
    QJSCdpSession *session = (QJSCdpSession *)opaque;
    (void)rt;
    cdp_server_stop_internal(session);
}

QJS_CDP_EXTERN QJSCdpSession *QJS_CdpStartServer(JSContext *ctx, const QJSCdpServerOptions *opts)
{
    QJSCdpServerOptions def;
    QJSCdpServer *srv;
    QJSCdpSession *sess;
    int i;

    if (!ctx)
        return NULL;
    QJS_CdpServerOptionsInit(&def);
    if (opts) {
        if (opts->struct_size != 0 && opts->struct_size != sizeof(*opts))
            return NULL;
        def = *opts;
        if (!def.host || !def.host[0])
            def.host = "127.0.0.1";
        if (!def.target_title)
            def.target_title = "quickjs-turbo";
        if (!def.target_url)
            def.target_url = "";
        if (def.shutdown_drain_ms == 0)
            def.shutdown_drain_ms = 350;
    }

    srv = (QJSCdpServer *)calloc(1, sizeof(*srv));
    if (!srv)
        return NULL;
    srv->ws_sock = CDP_INVALID_SOCK;
    for (i = 0; i < 2; i++)
        srv->listen_socks[i] = CDP_INVALID_SOCK;
    for (i = 0; i < CDP_MAX_HTTP_CONNS; i++)
        srv->http_conns[i].sock = CDP_INVALID_SOCK;
    srv->wait_for_disconnect = def.wait_for_disconnect ? 1 : 0;
    srv->shutdown_drain_ms = def.shutdown_drain_ms;
    snprintf(srv->target_title, sizeof(srv->target_title), "%s", def.target_title);
    snprintf(srv->target_url, sizeof(srv->target_url), "%s", def.target_url);

#if defined(_WIN32)
    InitializeCriticalSection(&srv->in_mu);
    InitializeConditionVariable(&srv->in_cv);
    InitializeCriticalSection(&srv->out_mu);
    InitializeCriticalSection(&srv->sig_mu);
    if (cdp_ws2_load(&srv->ws2) < 0) {
        cdp_server_cleanup_partial(srv);
        return NULL;
    }
    srv->io_wake_ev = srv->ws2.WSACreateEvent();
    srv->js_wake_ev = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (!srv->io_wake_ev || !srv->js_wake_ev) {
        cdp_server_cleanup_partial(srv);
        return NULL;
    }
#else
    srv->io_wake_pipe[0] = srv->io_wake_pipe[1] = -1;
    srv->js_wake_pipe[0] = srv->js_wake_pipe[1] = -1;
    pthread_mutex_init(&srv->in_mu, NULL);
    pthread_cond_init(&srv->in_cv, NULL);
    pthread_mutex_init(&srv->out_mu, NULL);
    pthread_mutex_init(&srv->sig_mu, NULL);
    if (pipe(srv->io_wake_pipe) != 0 || pipe(srv->js_wake_pipe) != 0) {
        cdp_server_cleanup_partial(srv);
        return NULL;
    }
    for (i = 0; i < 2; i++) {
        (void)fcntl(srv->io_wake_pipe[i], F_SETFL, O_NONBLOCK);
        (void)fcntl(srv->js_wake_pipe[i], F_SETFL, O_NONBLOCK);
    }
#endif

    if (cdp_bind_listeners(srv, def.host, def.port) < 0) {
        cdp_server_cleanup_partial(srv);
        return NULL;
    }

#if defined(_WIN32)
    for (i = 0; i < srv->listen_count; i++) {
        srv->listen_evs[i] = srv->ws2.WSACreateEvent();
        if (!srv->listen_evs[i] ||
            srv->ws2.WSAEventSelect(srv->listen_socks[i], srv->listen_evs[i], FD_ACCEPT) != 0) {
            cdp_server_cleanup_partial(srv);
            return NULL;
        }
    }
#endif

    if (cdp_generate_uuid_v4(srv->uuid) < 0) {
        cdp_server_cleanup_partial(srv);
        return NULL;
    }
    if (strchr(srv->host_display, ':') != NULL)
        snprintf(srv->ws_url, sizeof(srv->ws_url), "ws://[%s]:%" PRIu16 "/%s", srv->host_display,
                 srv->bound_port, srv->uuid);
    else
        snprintf(srv->ws_url, sizeof(srv->ws_url), "ws://%s:%" PRIu16 "/%s", srv->host_display,
                 srv->bound_port, srv->uuid);

    sess = QJS_CdpCreate(ctx, cdp_server_send_cb, cdp_server_pump_cb, srv);
    if (!sess) {
        cdp_server_cleanup_partial(srv);
        return NULL;
    }
    {
        QJSCdpEmbedderHooks hooks;
        memset(&hooks, 0, sizeof(hooks));
        hooks.struct_size = (uint32_t)sizeof(hooks);
        hooks.on_signal_update = cdp_server_update_signal_cb;
        hooks.on_sampling_change = cdp_server_set_sampling_cb;
        QJS_CdpSetEmbedderHooks(sess, &hooks, srv);
    }
    sess->server = srv;
    srv->session = sess;
    srv->rt = JS_GetRuntime(ctx);
    if (def.break_on_start)
        QJS_CdpSetBreakOnStart(sess, 1);
    if (def.console_flags != 0)
        (void)QJS_CdpInstallConsoleHooks(sess, def.console_flags);

    if (QJS_DebugSetRuntimeCleanup(srv->rt, ctx, cdp_server_runtime_cleanup, sess) < 0) {
        sess->server = NULL;
        QJS_CdpDestroy(sess);
        cdp_server_cleanup_partial(srv);
        return NULL;
    }
    if (QJS_DebugSetInterruptCallback(srv->rt, cdp_server_interrupt_cb, srv) < 0) {
        (void)QJS_DebugSetRuntimeCleanup(srv->rt, NULL, NULL, NULL);
        sess->server = NULL;
        QJS_CdpDestroy(sess);
        cdp_server_cleanup_partial(srv);
        return NULL;
    }

#if defined(_WIN32)
    srv->io_thread = CreateThread(NULL, 0, cdp_io_thread_main, srv, 0, NULL);
    if (!srv->io_thread) {
        (void)QJS_DebugClearInterruptCallbackIfOwner(srv->rt, cdp_server_interrupt_cb, srv);
        (void)QJS_DebugSetRuntimeCleanup(srv->rt, NULL, NULL, NULL);
        sess->server = NULL;
        QJS_CdpDestroy(sess);
        cdp_server_cleanup_partial(srv);
        return NULL;
    }
#else
    if (pthread_create(&srv->io_thread, NULL, cdp_io_thread_main, srv) != 0) {
        (void)QJS_DebugClearInterruptCallbackIfOwner(srv->rt, cdp_server_interrupt_cb, srv);
        (void)QJS_DebugSetRuntimeCleanup(srv->rt, NULL, NULL, NULL);
        sess->server = NULL;
        QJS_CdpDestroy(sess);
        cdp_server_cleanup_partial(srv);
        return NULL;
    }
#endif
    srv->thread_started = 1;

    if (!def.silent_banner) {
        fprintf(stderr, "Debugger listening on %s\n", srv->ws_url);
        fprintf(stderr, "For help, see: https://nodejs.org/en/docs/inspector\n");
        fflush(stderr);
    }
    return sess;
}

/* Parse host:port, [::1]:port, :port, port, or "1"/"true" for QJS_INSPECT[_BRK]. */
static int cdp_parse_host_port(const char *val, char *host_buf, size_t host_cap, uint16_t *out_port)
{
    const char *colon;
    unsigned long pval;
    char *endp = NULL;

    snprintf(host_buf, host_cap, "127.0.0.1");
    *out_port = 9229;

    if (!val || !val[0])
        return 0;
    if (strcmp(val, "1") == 0 || cdp_strcasecmp(val, "true") == 0)
        return 1;
    if (strcmp(val, "0") == 0 || cdp_strcasecmp(val, "false") == 0)
        return 0;

    if (val[0] == '[') {
        const char *rb = strchr(val, ']');
        size_t hlen;
        if (!rb)
            return -1;
        hlen = (size_t)(rb - val - 1);
        if (hlen == 0 || hlen >= host_cap)
            return -1;
        memcpy(host_buf, val + 1, hlen);
        host_buf[hlen] = '\0';
        if (rb[1] == '\0')
            return 1;
        if (rb[1] != ':' || rb[2] == '\0' || rb[2] < '0' || rb[2] > '9')
            return -1;
        pval = strtoul(rb + 2, &endp, 10);
        if (!endp || *endp != '\0' || pval > 65535ul)
            return -1;
        *out_port = (uint16_t)pval;
        return 1;
    }

    colon = strrchr(val, ':');
    if (colon) {
        size_t hlen = (size_t)(colon - val);
        if (strchr(val, ':') != colon)
            return -1;
        if (colon[1] == '\0' || colon[1] < '0' || colon[1] > '9')
            return -1;
        if (hlen > 0) {
            if (hlen >= host_cap)
                return -1;
            memcpy(host_buf, val, hlen);
            host_buf[hlen] = '\0';
        }
        pval = strtoul(colon + 1, &endp, 10);
        if (!endp || *endp != '\0' || pval > 65535ul)
            return -1;
        *out_port = (uint16_t)pval;
        return 1;
    }

    /* Digits only -> port; otherwise hostname with default port 9229. */
    if (val[0] >= '0' && val[0] <= '9') {
        pval = strtoul(val, &endp, 10);
        if (endp && *endp == '\0') {
            if (pval > 65535ul)
                return -1;
            *out_port = (uint16_t)pval;
            return 1;
        }
    }
    if (strlen(val) >= host_cap)
        return -1;
    snprintf(host_buf, host_cap, "%s", val);
    return 1;
}

static int cdp_env_is_active(const char *val)
{
    return val && val[0] && strcmp(val, "0") != 0 && cdp_strcasecmp(val, "false") != 0;
}

QJS_CDP_EXTERN QJSCdpSession *QJS_CdpStartFromEnv(JSContext *ctx)
{
    const char *env_brk = getenv("QJS_INSPECT_BRK");
    const char *env_ins = getenv("QJS_INSPECT");
    const char *spec = NULL;
    int brk = 0;
    char host_buf[128];
    uint16_t port = 9229;
    QJSCdpServerOptions opts;

    if (!ctx)
        return NULL;
    if (cdp_env_is_active(env_brk)) {
        spec = env_brk;
        brk = 1;
    } else if (cdp_env_is_active(env_ins)) {
        spec = env_ins;
        brk = 0;
    } else {
        return NULL;
    }

    if (cdp_parse_host_port(spec, host_buf, sizeof(host_buf), &port) <= 0)
        return NULL;

    QJS_CdpServerOptionsInit(&opts);
    opts.host = host_buf;
    opts.port = port;
    opts.break_on_start = brk;
    return QJS_CdpStartServer(ctx, &opts);
}

QJS_CDP_EXTERN uint16_t QJS_CdpGetBoundPort(const QJSCdpSession *session)
{
    return (session && session->server) ? session->server->bound_port : 0;
}

QJS_CDP_EXTERN const char *QJS_CdpGetWsUrl(const QJSCdpSession *session)
{
    return (session && session->server) ? session->server->ws_url : "";
}

QJS_CDP_EXTERN const char *QJS_CdpGetUuid(const QJSCdpSession *session)
{
    return (session && session->server) ? session->server->uuid : "";
}

QJS_CDP_EXTERN int QJS_CdpPoll(QJSCdpSession *session)
{
    int count = 0;
    if (!session || !session->server)
        return 0;
    while (cdp_server_pump_one(session->server, 0) > 0)
        count++;
    return count;
}

QJS_CDP_EXTERN int QJS_CdpWaitForAttach(QJSCdpSession *session, int timeout_ms)
{
    uint64_t deadline = 0;
    int wait_for_run;

    if (!session || !session->server)
        return -1;
    if (timeout_ms > 0)
        deadline = cdp_monotonic_ms() + (uint64_t)timeout_ms;

    wait_for_run = (session->waiting_for_debugger != 0);
    for (;;) {
        int stopping;
        int wait_slice = 50;

        if (wait_for_run) {
            if (!session->waiting_for_debugger)
                return 0;
        } else {
            if (session->client_connected)
                return 0;
        }

        cdp_lock_out(session->server);
        stopping = session->server->stopping;
        cdp_unlock_out(session->server);
        if (stopping)
            return -1;

        if (timeout_ms == 0)
            return -1;
        if (timeout_ms > 0) {
            uint64_t now = cdp_monotonic_ms();
            if (now >= deadline)
                return -1;
            if ((uint64_t)wait_slice > deadline - now)
                wait_slice = (int)(deadline - now);
        }
        (void)cdp_server_pump_one(session->server, wait_slice);
    }
}

QJS_CDP_EXTERN void QJS_CdpStopServer(QJSCdpSession *session)
{
    if (!session)
        return;
    (void)QJS_DebugSetRuntimeCleanup(session->rt, NULL, NULL, NULL);
    cdp_server_stop_internal(session);
}

QJS_CDP_EXTERN intptr_t QJS_CdpGetWakeupHandle(const QJSCdpSession *session)
{
    if (!session || !session->server)
        return -1;
#if defined(_WIN32)
    return (intptr_t)session->server->js_wake_ev;
#else
    return (intptr_t)session->server->js_wake_pipe[0];
#endif
}

QJS_CDP_EXTERN int QJS_CdpShouldKeepAlive(const QJSCdpSession *session)
{
    QJSCdpServer *srv;
    int stopping;
    if (!session || !session->server)
        return 0;
    srv = session->server;
    cdp_lock_out(srv);
    stopping = srv->stopping;
    cdp_unlock_out(srv);
    if (stopping)
        return 0;
    if (session->waiting_for_debugger || session->is_paused)
        return 1;
    if (srv->wait_for_disconnect && session->client_connected)
        return 1;
    return 0;
}

#endif /* !__EMSCRIPTEN__ && !__wasi__ */
