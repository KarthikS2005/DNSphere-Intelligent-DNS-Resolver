#include "platform.h"
#include "dns_engine.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <ctype.h>
#include <stdlib.h>

static char     g_server[64] = "8.8.8.8";
static unsigned g_timeout_ms = 2500;
static int      g_attempts = 2;
static uint32_t g_id_counter = 0;
static PLock    g_lock;
static int      g_lock_ready = 0;

int dns_engine_init(void)
{
    if (!plat_net_init()) return 0;
    if (!g_lock_ready) { plock_init(&g_lock); g_lock_ready = 1; }
    return 1;
}

void dns_engine_cleanup(void)
{
    if (g_lock_ready) { plock_destroy(&g_lock); g_lock_ready = 0; }
    plat_net_cleanup();
}

/* "ip" or "ip:port" -> sockaddr. Returns 1 if valid. */
static int parse_server(const char *text, struct sockaddr_in *sa)
{
    char host[64];
    const char *colon;
    size_t n;
    long port = 53;

    if (!text) return 0;
    colon = strchr(text, ':');
    n = colon ? (size_t)(colon - text) : strlen(text);
    if (n == 0 || n >= sizeof(host)) return 0;
    memcpy(host, text, n);
    host[n] = '\0';
    if (colon) {
        char *end;
        port = strtol(colon + 1, &end, 10);
        if (*end || end == colon + 1 || port < 1 || port > 65535) return 0;
    }
    memset(sa, 0, sizeof(*sa));
    sa->sin_family = AF_INET;
    sa->sin_port = htons((unsigned short)port);
    {
        unsigned long addr = inet_addr(host);
        if (addr == INADDR_NONE) return 0;
        sa->sin_addr.s_addr = addr;
    }
    return 1;
}

int dns_engine_set_server(const char *server)
{
    struct sockaddr_in sa;
    if (!parse_server(server, &sa) || strlen(server) >= sizeof(g_server)) return 0;
    plock_enter(&g_lock);
    snprintf(g_server, sizeof(g_server), "%s", server);
    plock_leave(&g_lock);
    return 1;
}

void dns_engine_get_server(char *out, size_t size)
{
    plock_enter(&g_lock);
    snprintf(out, size, "%s", g_server);
    plock_leave(&g_lock);
}

void dns_engine_set_timeout(unsigned ms, int attempts)
{
    plock_enter(&g_lock);
    g_timeout_ms = ms < 50 ? 50 : ms;
    g_attempts = attempts < 1 ? 1 : (attempts > 5 ? 5 : attempts);
    plock_leave(&g_lock);
}

/* Hard-to-predict transaction id: high-resolution clock mixed with a counter. */
static uint16_t next_id(void)
{
    uint32_t x;
    plock_enter(&g_lock);
    x = (uint32_t)(platform_now_ms() * 1000.0) ^ (++g_id_counter * 2654435761u);
    plock_leave(&g_lock);
    x ^= x >> 13; x *= 0x5bd1e995u; x ^= x >> 15;
    return (uint16_t)x;
}

static void set_error(DnsResult *r, DnsStatus s, const char *fmt, ...)
{
    va_list ap;
    r->status = s;
    va_start(ap, fmt);
    vsnprintf(r->error, sizeof(r->error), fmt, ap);
    va_end(ap);
}

void dns_resolve(const char *domain_in, uint16_t type, DnsResult *r)
{
    char domain[DNS_MAX_NAME], server[64];
    uint8_t query[512], reply[DNS_MAX_PACKET];
    size_t qlen = 0;
    uint16_t id;
    unsigned timeout_ms;
    int attempts;
    SOCKET s;
    struct sockaddr_in dst;

    memset(r, 0, sizeof(*r));

    if (!dns_normalize_domain(domain_in, domain, sizeof(domain))) {
        set_error(r, DNS_ERR_INVALID_INPUT, "'%s' is not a valid domain name", domain_in ? domain_in : "");
        return;
    }
    if (type != DNS_TYPE_A && type != DNS_TYPE_AAAA && type != DNS_TYPE_MX && type != DNS_TYPE_NS) {
        set_error(r, DNS_ERR_INVALID_INPUT, "Unsupported record type");
        return;
    }

    plock_enter(&g_lock);
    snprintf(server, sizeof(server), "%s", g_server);
    timeout_ms = g_timeout_ms;
    attempts = g_attempts;
    plock_leave(&g_lock);

    if (!parse_server(server, &dst)) {
        set_error(r, DNS_ERR_INVALID_INPUT, "Invalid DNS server address '%s'", server);
        return;
    }
    id = next_id();
    if (!dns_build_query(id, domain, type, query, sizeof(query), &qlen)) {
        set_error(r, DNS_ERR_INVALID_INPUT, "Could not build DNS query");
        return;
    }

    s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);

    if (s == INVALID_SOCKET) {
        set_error(r, DNS_ERR_NETWORK, "socket() failed (error %d)", plat_last_net_error());
        return;
    }
    set_error(r, DNS_ERR_TIMEOUT, "No response from %s within %u ms (%d attempt%s)",
              server, timeout_ms, attempts, attempts == 1 ? "" : "s");

    for (int attempt = 0; attempt < attempts; attempt++) {
        double t0 = platform_now_ms();
        int finished = 0;

        if (sendto(s, (const char *)query, (int)qlen, 0, (struct sockaddr *)&dst, sizeof(dst)) == SOCKET_ERROR) {
            set_error(r, DNS_ERR_NETWORK, "sendto() failed (error %d)", plat_last_net_error());
            break;
        }
        while (!finished) {
            struct sockaddr_in from;
            plat_socklen_t fromlen = sizeof(from);et functions used are:
            
            
            double left = (double)timeout_ms - (platform_now_ms() - t0);
            int n;
            DnsStatus st;

            if (left < 1.0) break;                         /* this attempt timed out */
            plat_set_recv_timeout(s, (unsigned)left);
            n = (int)recvfrom(s, (char *)reply, sizeof(reply), 0, (struct sockaddr *)&from, &fromlen);
            if (n == SOCKET_ERROR) {
                int e = plat_last_net_error();
                if (plat_is_timeout(e)) break;
                set_error(r, DNS_ERR_NETWORK, "recvfrom() failed (error %d)", e);
                finished = 2;
                break;
            }
            /* ignore anything not sent by the configured server endpoint */
            if (from.sin_addr.s_addr != dst.sin_addr.s_addr || from.sin_port != dst.sin_port) continue;

            st = dns_parse_response(reply, (size_t)n, id, domain, type, &r->resp);
            if (st == DNS_ERR_ID_MISMATCH) continue;       /* stray or late packet */

            r->ms = platform_now_ms() - t0;
            r->got_response = 1;
            r->rcode = r->resp.rcode;
            r->status = st;
            if (st == DNS_OK) r->error[0] = '\0';
            else snprintf(r->error, sizeof(r->error), "%s",
                          st == DNS_ERR_RCODE ? dns_rcode_text(r->rcode) : dns_status_text(st));
            finished = 1;
        }
        if (finished) break;
    }
    plat_close_socket(s);
}
