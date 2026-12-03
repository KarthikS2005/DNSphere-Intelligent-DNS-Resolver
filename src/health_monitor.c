#include "platform.h"
#include "health_monitor.h"
#include "dns_engine.h"
#include <stdio.h>
#include <string.h>

/* A well-known, stable name queried only to see whether the server answers. */
#define HEALTH_DOMAIN "example.com"
#define POLL_MS 100

static PLock     g_lock;
static int       g_lock_ready = 0;
static PThread   g_thread;
static int       g_running = 0;
static int       g_stop = 0, g_now = 0;
static HealthSnapshot g_h;

static void stamp(char *out, size_t sz)
{
    struct tm tmv;
    if (platform_localtime(time(NULL), &tmv)) strftime(out, sz, "%H:%M:%S", &tmv);
    else snprintf(out, sz, "?");
}

static void run_check(void)
{
    DnsResult r;
    char srv[64], when[24];

    dns_engine_get_server(srv, sizeof(srv));
    plock_enter(&g_lock);
    g_h.checking = 1;
    snprintf(g_h.server, sizeof(g_h.server), "%s", srv);
    plock_leave(&g_lock);

    dns_resolve(HEALTH_DOMAIN, DNS_TYPE_A, &r);          /* no cache, no analytics: independent */
    stamp(when, sizeof(when));

    plock_enter(&g_lock);
    g_h.checking = 0;
    g_h.checks++;
    snprintf(g_h.last_check, sizeof(g_h.last_check), "%s", when);
    g_h.last_ms = r.got_response ? r.ms : 0;
    if (r.status == DNS_OK) {
        g_h.state = HEALTH_UP;
        g_h.successes++;
        snprintf(g_h.last_success, sizeof(g_h.last_success), "%s", when);
        snprintf(g_h.detail, sizeof(g_h.detail), "Server answered %s in %.1f ms", HEALTH_DOMAIN, r.ms);
    } else {
        g_h.state = HEALTH_DOWN;
        g_h.failures++;
        if (r.status == DNS_ERR_TIMEOUT) g_h.timeouts++; else g_h.errors++;
        snprintf(g_h.detail, sizeof(g_h.detail), "%s", r.error[0] ? r.error : dns_status_text(r.status));
    }
    plock_leave(&g_lock);
}

static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        unsigned waited = 0, interval;
        int stop;

        run_check();
        plock_enter(&g_lock);
        interval = (unsigned)g_h.interval_s * 1000u;
        plock_leave(&g_lock);

        for (;;) {                                         /* sleep in small steps */
            plock_enter(&g_lock);
            stop = g_stop;
            if (g_now) { g_now = 0; waited = interval; }
            plock_leave(&g_lock);
            if (stop) return;
            if (waited >= interval) break;
            platform_sleep_ms(POLL_MS);
            waited += POLL_MS;
        }
    }
}

int health_start(int interval_s)
{
    if (g_running) return 1;
    if (!g_lock_ready) { plock_init(&g_lock); g_lock_ready = 1; }
    plock_enter(&g_lock);
    memset(&g_h, 0, sizeof(g_h));
    g_h.interval_s = interval_s < 5 ? 5 : interval_s;      /* keep traffic low */
    g_stop = g_now = 0;
    plock_leave(&g_lock);
    if (!plat_thread_start(&g_thread, worker, NULL)) return 0;
    g_running = 1;
    return 1;
}

void health_stop(void)
{
    if (!g_running) return;
    plock_enter(&g_lock);
    g_stop = 1;
    plock_leave(&g_lock);
    plat_thread_join(g_thread);
    g_running = 0;
    plock_destroy(&g_lock);
    g_lock_ready = 0;
}

void health_check_now(void)
{
    if (!g_running) return;
    plock_enter(&g_lock);
    g_now = 1;
    plock_leave(&g_lock);
}

void health_snapshot(HealthSnapshot *out)
{
    memset(out, 0, sizeof(*out));
    if (!g_lock_ready) return;
    plock_enter(&g_lock);
    *out = g_h;
    plock_leave(&g_lock);
}
