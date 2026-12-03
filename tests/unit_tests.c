/* unit_tests.c - parser, cache (TTL + LRU), analytics and CSV logger. No network needed. */
#include "platform.h"
#include "dns_cache.h"
#include "analytics.h"
#include "logger.h"
#include <stdio.h>
#include <string.h>

static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static DnsResponse mk(const char *ip, uint32_t ttl)
{
    DnsResponse r; memset(&r, 0, sizeof(r));
    r.count = 1; r.rec[0].type = DNS_TYPE_A; r.rec[0].ttl = ttl; r.min_ttl = ttl;
    snprintf(r.rec[0].data, sizeof(r.rec[0].data), "%s", ip);
    return r;
}

static void test_domain(void)
{
    char o[256];
    CHECK(dns_normalize_domain("  Google.COM. ", o, sizeof(o)) && !strcmp(o, "google.com"));
    CHECK(!dns_normalize_domain("", o, sizeof(o)));
    CHECK(!dns_normalize_domain("bad..domain", o, sizeof(o)));
    CHECK(!dns_normalize_domain("-bad.com", o, sizeof(o)));
    CHECK(!dns_normalize_domain("has space.com", o, sizeof(o)));
    CHECK(!dns_normalize_domain(".com", o, sizeof(o)));
}

static void test_parser(void)
{
    uint8_t q[512];
    size_t ql;
    DnsResponse out;

    CHECK(dns_build_query(0x1234, "example.com", DNS_TYPE_A, q, sizeof(q), &ql));
    CHECK(ql == 12 + 13 + 4 && q[2] == 0x01 && q[3] == 0x00 && q[12] == 7);

    /* response: CNAME www.example.com -> example.com (via pointer), then A */
    {
        const uint8_t *p;
        DnsResponse o2;
        uint8_t pkt[] = {
            0x12,0x34, 0x81,0x80, 0,1, 0,2, 0,0, 0,0,
            3,'w','w','w',7,'e','x','a','m','p','l','e',3,'c','o','m',0, 0,1, 0,1,
            0xC0,12, 0,5, 0,1, 0,0,0,60, 0,2, 0xC0,16,           /* CNAME -> example.com */
            0xC0,16, 0,1, 0,1, 0,0,1,0x2C, 0,4, 93,184,216,34 };  /* A */
        p = pkt;
        CHECK(dns_parse_response(p, sizeof(pkt), 0x1234, "www.example.com", DNS_TYPE_A, &o2) == DNS_OK);
        CHECK(o2.count == 2 && o2.rec[0].type == DNS_TYPE_CNAME);
        CHECK(!strcmp(o2.rec[0].data, "example.com"));
        CHECK(!strcmp(o2.rec[1].data, "93.184.216.34") && o2.rec[1].ttl == 300);
        CHECK(o2.min_ttl == 60);
        CHECK(dns_parse_response(p, sizeof(pkt), 0x9999, "www.example.com", DNS_TYPE_A, &o2) == DNS_ERR_ID_MISMATCH);
        CHECK(dns_parse_response(p, sizeof(pkt) - 3, 0x1234, "www.example.com", DNS_TYPE_A, &o2) == DNS_ERR_MALFORMED);
        CHECK(dns_parse_response(p, 5, 0x1234, "www.example.com", DNS_TYPE_A, &o2) == DNS_ERR_MALFORMED);
    }

    /* AAAA formatting with zero compression */
    {
        uint8_t pkt[] = {
            0x00,0x01, 0x81,0x80, 0,1, 0,1, 0,0, 0,0,
            1,'a',0, 0,28, 0,1,
            0xC0,12, 0,28, 0,1, 0,0,0,10, 0,16,
            0x26,0x07,0xf8,0xb0, 0x40,0x04, 0x08,0x0c, 0,0,0,0,0,0, 0x20,0x0e };
        CHECK(dns_parse_response(pkt, sizeof(pkt), 1, "a", DNS_TYPE_AAAA, &out) == DNS_OK);
        CHECK(!strcmp(out.rec[0].data, "2607:f8b0:4004:80c::200e"));
    }

    /* MX */
    {
        uint8_t pkt[] = {
            0x00,0x02, 0x81,0x80, 0,1, 0,1, 0,0, 0,0,
            1,'a',0, 0,15, 0,1,
            0xC0,12, 0,15, 0,1, 0,0,0,20, 0,9, 0,10, 4,'m','a','i','l',0xC0,12 };
        CHECK(dns_parse_response(pkt, sizeof(pkt), 2, "a", DNS_TYPE_MX, &out) == DNS_OK);
        CHECK(!strcmp(out.rec[0].data, "10 mail.a"));
    }

    /* NXDOMAIN, truncated flag, compression-pointer loop */
    {
        uint8_t nx[] = { 0,3, 0x81,0x83, 0,1, 0,0, 0,0, 0,0, 1,'a',0, 0,1, 0,1 };
        uint8_t tc[] = { 0,4, 0x83,0x80, 0,1, 0,0, 0,0, 0,0, 1,'a',0, 0,1, 0,1 };
        uint8_t lp[] = { 0,5, 0x81,0x80, 0,1, 0,1, 0,0, 0,0, 1,'a',0, 0,1, 0,1,
                         0xC0,19, 0,1, 0,1, 0,0,0,5, 0,4, 1,2,3,4 }; /* pointer to itself */
        CHECK(dns_parse_response(nx, sizeof(nx), 3, "a", DNS_TYPE_A, &out) == DNS_ERR_RCODE && out.rcode == 3);
        CHECK(dns_parse_response(tc, sizeof(tc), 4, "a", DNS_TYPE_A, &out) == DNS_ERR_TRUNCATED);
        CHECK(dns_parse_response(lp, sizeof(lp), 5, "a", DNS_TYPE_A, &out) == DNS_ERR_MALFORMED);
    }
}

static void test_cache(void)
{
    DnsResponse out, a = mk("1.1.1.1", 30);
    CacheInfo info[CACHE_CAPACITY];

    cache_init(3);
    CHECK(!cache_lookup("a.com", DNS_TYPE_A, &out));              /* first lookup = miss */
    cache_store("a.com", DNS_TYPE_A, &a);
    CHECK(cache_lookup("A.com.", DNS_TYPE_A, &out));              /* normalized hit */
    CHECK(!strcmp(out.rec[0].data, "1.1.1.1"));
    CHECK(!cache_lookup("a.com", DNS_TYPE_AAAA, &out));           /* type is part of key */

    cache_advance_clock_for_testing(10000);
    CHECK(cache_lookup("a.com", DNS_TYPE_A, &out) && out.rec[0].ttl <= 20);  /* TTL decays */
    cache_advance_clock_for_testing(21000);
    CHECK(!cache_lookup("a.com", DNS_TYPE_A, &out));              /* expired */
    CHECK(cache_snapshot(info, CACHE_CAPACITY) == 0);

    /* LRU eviction */
    cache_init(3);
    a = mk("1.1.1.1", 300);
    cache_store("a.com", DNS_TYPE_A, &a);
    cache_store("b.com", DNS_TYPE_A, &a);
    cache_store("c.com", DNS_TYPE_A, &a);
    CHECK(cache_lookup("a.com", DNS_TYPE_A, &out));               /* a becomes MRU; b is LRU */
    cache_store("d.com", DNS_TYPE_A, &a);                         /* evicts b */
    CHECK(cache_evictions() == 1);
    CHECK(!cache_lookup("b.com", DNS_TYPE_A, &out));
    CHECK(cache_lookup("a.com", DNS_TYPE_A, &out));
    CHECK(cache_lookup("c.com", DNS_TYPE_A, &out));
    CHECK(cache_lookup("d.com", DNS_TYPE_A, &out));
    CHECK(cache_snapshot(info, CACHE_CAPACITY) == 3 && info[0].lru_rank == 1);

    /* never cache zero TTL or empty responses */
    cache_init(3);
    a = mk("9.9.9.9", 0);
    cache_store("z.com", DNS_TYPE_A, &a);
    memset(&a, 0, sizeof(a));
    cache_store("z.com", DNS_TYPE_A, &a);
    CHECK(cache_snapshot(info, CACHE_CAPACITY) == 0);
}

static void test_analytics(void)
{
    AnalyticsSnapshot s;
    analytics_init();
    analytics_snapshot(&s);
    CHECK(s.total == 0 && s.hit_ratio == 0.0 && s.avg_ms == 0.0);   /* no div by zero */

    analytics_record_miss(OUTCOME_OK, 20.0);
    analytics_record_miss(OUTCOME_OK, 40.0);
    analytics_record_hit(0.01);
    analytics_record_miss(OUTCOME_TIMEOUT, 2500.0);
    analytics_record_miss(OUTCOME_DNS_ERROR, 30.0);
    analytics_snapshot(&s);
    CHECK(s.total == 5 && s.hits == 1 && s.misses == 4);
    CHECK(s.hit_ratio == 20.0 && s.miss_ratio == 80.0);
    CHECK(s.timeouts == 1 && s.errors == 1 && s.upstream_responses == 3);
    CHECK(s.min_ms == 20.0 && s.max_ms == 40.0 && s.avg_ms == 30.0);
    CHECK(s.sample_count == 5 && s.samples[2].kind == SAMPLE_HIT);

    for (int i = 0; i < 200; i++) analytics_record_hit(0.01);
    analytics_snapshot(&s);
    CHECK(s.sample_count == ANALYTICS_SAMPLES);                      /* bounded */
    analytics_shutdown();
}


static void rmdir_test_data(void)
{
#ifdef _WIN32
    RemoveDirectoryA("test_data");
#else
    rmdir("test_data");
#endif
}

static void test_logger(void)
{
    const char *path = "test_data/query_logs.csv";
    LogEntry e, got[10];
    char out[300], line[300];
    char *f[8];

    /* CSV escaping */
    csv_escape("plain", out, sizeof(out));            CHECK(!strcmp(out, "plain"));
    csv_escape("a,b", out, sizeof(out));              CHECK(!strcmp(out, "\"a,b\""));
    csv_escape("say \"hi\"", out, sizeof(out));       CHECK(!strcmp(out, "\"say \"\"hi\"\"\""));
    csv_escape("=SUM(A1)", out, sizeof(out));         CHECK(!strcmp(out, "\"'=SUM(A1)\""));
    snprintf(line, sizeof(line), "%s", "x,\"a,b\",\"q\"\"q\",");
    CHECK(csv_parse_line(line, f, 8) == 4 && !strcmp(f[1], "a,b") && !strcmp(f[2], "q\"q") && !strcmp(f[3], ""));

    /* write + reload from disk */
    remove(path);
    CHECK(logger_init(path));
    memset(&e, 0, sizeof(e));
    logger_fill_time(&e);
    snprintf(e.domain, sizeof(e.domain), "google.com");
    e.type = DNS_TYPE_MX;
    snprintf(e.result, sizeof(e.result), "OK: 10 smtp.google.com, extra");
    e.ms = 12.5; e.ttl = 300; e.cache_hit = 0;
    CHECK(logger_append(&e));
    e.cache_hit = 1; e.ms = 0.004; e.ttl = 290; e.type = DNS_TYPE_A;
    CHECK(logger_append(&e));
    CHECK(logger_recent(got, 10) == 2 && got[0].cache_hit == 1 && got[1].type == DNS_TYPE_MX);   /* newest first */
    logger_shutdown();

    CHECK(logger_init(path));                                   /* simulate restart */
    CHECK(logger_recent(got, 10) == 2);
    CHECK(!strcmp(got[1].result, "OK: 10 smtp.google.com, extra") && got[1].ttl == 300);
    CHECK(got[0].cache_hit == 1 && got[0].type == DNS_TYPE_A);

    for (int i = 0; i < 300; i++) logger_append(&e);            /* bounded history */
    CHECK(logger_recent(got, 10) == 10);
    logger_shutdown();

    /* failure path: parent is a regular file -> cannot create folder / file */
    {
        FILE *t = fopen("test_data/blocker", "w");
        if (t) fclose(t);
        CHECK(!logger_init("test_data/blocker/sub/log.csv"));
        CHECK(!logger_append(&e));                              /* must not crash, reports failure */
        CHECK(!logger_file_ok());
        logger_recent(got, 10);                                 /* history still works in memory */
        logger_shutdown();
        remove("test_data/blocker");
    }
    remove(path);
}

/* Robustness: random corruption / truncation of a valid packet must never crash or over-read
 * (run under -fsanitize=address,undefined for the strongest guarantee). */
static void test_fuzz(void)
{
    static const uint8_t base[] = {
        0x12,0x34, 0x81,0x80, 0,1, 0,3, 0,0, 0,0,
        3,'w','w','w',7,'e','x','a','m','p','l','e',3,'c','o','m',0, 0,1, 0,1,
        0xC0,12, 0,5, 0,1, 0,0,0,60, 0,2, 0xC0,16,
        0xC0,16, 0,1, 0,1, 0,0,1,0x2C, 0,4, 93,184,216,34,
        0xC0,16, 0,15, 0,1, 0,0,0,9, 0,4, 0,5, 0xC0,16 };
    uint32_t seed = 12345;
    int survived = 0;

    for (int it = 0; it < 20000; it++) {
        uint8_t pkt[sizeof(base)];
        DnsResponse out;
        size_t len = sizeof(base);
        memcpy(pkt, base, sizeof(base));
        seed = seed * 1664525u + 1013904223u;
        for (int k = 0, n = 1 + (int)(seed >> 28); k < n; k++) {
            seed = seed * 1664525u + 1013904223u;
            pkt[(seed >> 8) % sizeof(base)] = (uint8_t)(seed >> 3);
        }
        seed = seed * 1664525u + 1013904223u;
        if (seed & 1) len = (seed >> 4) % (sizeof(base) + 1);
        (void)dns_parse_response(pkt, len, 0x1234, "www.example.com", DNS_TYPE_A, &out);
        survived++;
    }
    CHECK(survived == 20000);
}

int main(void)
{
    test_domain();
    test_parser();
    test_fuzz();
    test_cache();
    test_analytics();
    platform_mkdir("test_data");
    test_logger();
    cache_shutdown();
    rmdir_test_data();
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
