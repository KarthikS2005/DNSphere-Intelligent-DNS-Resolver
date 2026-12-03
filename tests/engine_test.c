/* engine_test.c - exercises the REAL UDP engine and health monitor against a local mock DNS
 * server on 127.0.0.1 (no internet needed). Covers: success, wrong-ID packets, spoofed source,
 * NXDOMAIN, truncation, malformed replies, timeout, invalid input, server config, health checks. */
#include "platform.h"
#include "dns_engine.h"
#include "health_monitor.h"
#include <stdio.h>
#include <string.h>

enum { M_NORMAL, M_WRONG_ID_FIRST, M_SILENT, M_TRUNCATED, M_NXDOMAIN, M_GARBAGE, M_SPOOF_ONLY, M_NODATA };

static volatile int g_mode = M_NORMAL;
static volatile int g_quit = 0;
static volatile int g_requests = 0;
static SOCKET g_srv = INVALID_SOCKET, g_spoof = INVALID_SOCKET;
static unsigned short g_port;
static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

/* build "reply" from query bytes: copy header+question, set flags, optionally append an A record */
static size_t make_reply(const uint8_t *q, size_t qlen, uint16_t flags, int with_answer, uint8_t *out, uint16_t id)
{
    size_t n = qlen;
    memcpy(out, q, qlen);
    out[0] = (uint8_t)(id >> 8); out[1] = (uint8_t)id;
    out[2] = (uint8_t)(flags >> 8); out[3] = (uint8_t)flags;
    out[6] = 0; out[7] = (uint8_t)(with_answer ? 1 : 0);
    if (with_answer) {
        static const uint8_t ans[] = { 0xC0,12, 0,1, 0,1, 0,0,0x01,0x2C, 0,4, 10,20,30,40 };
        memcpy(out + n, ans, sizeof(ans));
        n += sizeof(ans);
    }
    return n;
}

static void server_loop(void *arg)
{
    uint8_t q[512], r[600];
    (void)arg;
    while (!g_quit) {
        struct sockaddr_in from;
        plat_socklen_t fl = sizeof(from);
        int n = (int)recvfrom(g_srv, (char *)q, sizeof(q), 0, (struct sockaddr *)&from, &fl);
        size_t rl;
        uint16_t id;
        if (n < 12) continue;                         /* receive timeout (100 ms) -> re-check quit */
        g_requests++;
        id = (uint16_t)((q[0] << 8) | q[1]);
        switch (g_mode) {
        case M_NORMAL:
            rl = make_reply(q, (size_t)n, 0x8180, 1, r, id);
            sendto(g_srv, (char *)r, (int)rl, 0, (struct sockaddr *)&from, fl);
            break;
        case M_WRONG_ID_FIRST:
            rl = make_reply(q, (size_t)n, 0x8180, 1, r, (uint16_t)(id ^ 0x5555));
            sendto(g_srv, (char *)r, (int)rl, 0, (struct sockaddr *)&from, fl);
            rl = make_reply(q, (size_t)n, 0x8180, 1, r, id);
            sendto(g_srv, (char *)r, (int)rl, 0, (struct sockaddr *)&from, fl);
            break;
        case M_TRUNCATED:
            rl = make_reply(q, (size_t)n, 0x8380, 0, r, id);
            sendto(g_srv, (char *)r, (int)rl, 0, (struct sockaddr *)&from, fl);
            break;
        case M_NXDOMAIN:
            rl = make_reply(q, (size_t)n, 0x8183, 0, r, id);
            sendto(g_srv, (char *)r, (int)rl, 0, (struct sockaddr *)&from, fl);
            break;
        case M_NODATA:
            rl = make_reply(q, (size_t)n, 0x8180, 0, r, id);
            sendto(g_srv, (char *)r, (int)rl, 0, (struct sockaddr *)&from, fl);
            break;
        case M_GARBAGE: {
            uint8_t junk[20];
            memset(junk, 0xAB, sizeof(junk));
            junk[0] = q[0]; junk[1] = q[1]; junk[2] = 0x81; junk[3] = 0x80;
            sendto(g_srv, (char *)junk, sizeof(junk), 0, (struct sockaddr *)&from, fl);
            break;
        }
        case M_SPOOF_ONLY: {                          /* valid reply, but from the WRONG port */
            rl = make_reply(q, (size_t)n, 0x8180, 1, r, id);
            sendto(g_spoof, (char *)r, (int)rl, 0, (struct sockaddr *)&from, fl);
            break;
        }
        default: break;                               /* M_SILENT: never answer */
        }
    }
}

static SOCKET udp_socket(unsigned short *port_out)
{
    struct sockaddr_in a;
    plat_socklen_t l = sizeof(a);
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    bind(s, (struct sockaddr *)&a, sizeof(a));
    getsockname(s, (struct sockaddr *)&a, &l);
    if (port_out) *port_out = ntohs(a.sin_port);
    return s;
}

static DnsResult res(const char *d, uint16_t t)
{
    DnsResult r;
    dns_resolve(d, t, &r);
    return r;
}

int main(void)
{
    PThread th;
    char srv[64];
    DnsResult r;

    if (!dns_engine_init()) { printf("init failed\n"); return 1; }
    g_srv = udp_socket(&g_port);
    g_spoof = udp_socket(NULL);
    plat_set_recv_timeout(g_srv, 100);
    plat_thread_start(&th, server_loop, NULL);

    snprintf(srv, sizeof(srv), "127.0.0.1:%u", g_port);
    CHECK(dns_engine_set_server(srv));
    CHECK(!dns_engine_set_server("999.1.1.1"));
    CHECK(!dns_engine_set_server("1.1.1.1:0"));
    CHECK(!dns_engine_set_server("not-an-ip"));
    CHECK(dns_engine_set_server(srv));
    dns_engine_set_timeout(400, 2);

    /* success: answer comes from the socket, with TTL + timing */
    g_mode = M_NORMAL;
    r = res("Example.COM", DNS_TYPE_A);
    CHECK(r.status == DNS_OK && r.got_response && r.resp.count == 1);
    CHECK(!strcmp(r.resp.rec[0].data, "10.20.30.40") && r.resp.rec[0].ttl == 300 && r.ms > 0 && r.ms < 400);

    /* a packet with the wrong transaction id is ignored, the right one is accepted */
    g_mode = M_WRONG_ID_FIRST;
    r = res("example.com", DNS_TYPE_A);
    CHECK(r.status == DNS_OK && !strcmp(r.resp.rec[0].data, "10.20.30.40"));

    /* error / edge responses */
    g_mode = M_NXDOMAIN;
    r = res("nope.example", DNS_TYPE_A);
    CHECK(r.status == DNS_ERR_RCODE && r.rcode == 3 && r.got_response);
    g_mode = M_NODATA;
    r = res("example.com", DNS_TYPE_A);
    CHECK(r.status == DNS_ERR_NODATA);
    g_mode = M_TRUNCATED;
    r = res("example.com", DNS_TYPE_A);
    CHECK(r.status == DNS_ERR_TRUNCATED);
    g_mode = M_GARBAGE;
    r = res("example.com", DNS_TYPE_A);
    CHECK(r.status == DNS_ERR_MALFORMED);

    /* silence -> timeout after 2 attempts; spoofed source is ignored -> also timeout */
    g_mode = M_SILENT; g_requests = 0;
    r = res("example.com", DNS_TYPE_A);
    CHECK(r.status == DNS_ERR_TIMEOUT && !r.got_response && g_requests == 2);
    g_mode = M_SPOOF_ONLY;
    r = res("example.com", DNS_TYPE_A);
    CHECK(r.status == DNS_ERR_TIMEOUT);

    /* invalid input never touches the network */
    g_requests = 0;
    CHECK(res("bad..name", DNS_TYPE_A).status == DNS_ERR_INVALID_INPUT);
    CHECK(res("", DNS_TYPE_A).status == DNS_ERR_INVALID_INPUT);
    CHECK(res("example.com", DNS_TYPE_CNAME).status == DNS_ERR_INVALID_INPUT);
    CHECK(g_requests == 0);

    /* unreachable server port (nothing listening on a closed UDP port) must not hang or crash */
    dns_engine_set_server("127.0.0.1:9");
    r = res("example.com", DNS_TYPE_A);
    CHECK(r.status == DNS_ERR_TIMEOUT || r.status == DNS_ERR_NETWORK);
    dns_engine_set_server(srv);

    /* health monitor: runs on its own thread, tracks up and down, never blocks queries */
    {
        HealthSnapshot h;
        g_mode = M_NORMAL;
        CHECK(health_start(5));
        for (int i = 0; i < 40; i++) { platform_sleep_ms(50); health_snapshot(&h); if (h.checks >= 1) break; }
        CHECK(h.checks >= 1 && h.state == HEALTH_UP && h.successes >= 1 && h.last_ms > 0);
        CHECK(h.last_success[0] != '\0');

        g_mode = M_SILENT;
        health_check_now();
        for (int i = 0; i < 80; i++) { platform_sleep_ms(50); health_snapshot(&h); if (h.failures >= 1) break; }
        CHECK(h.state == HEALTH_DOWN && h.timeouts >= 1 && h.failures >= 1);

        g_mode = M_NORMAL;                         /* queries still work while a check ran */
        r = res("example.com", DNS_TYPE_A);
        CHECK(r.status == DNS_OK);
        health_stop();
    }

    g_quit = 1;
    plat_thread_join(th);
    plat_close_socket(g_srv);
    plat_close_socket(g_spoof);
    dns_engine_cleanup();
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
