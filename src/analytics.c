#include "platform.h"
#include "analytics.h"
#include <stdio.h>
#include <string.h>

static struct {
    uint64_t hits, misses, timeouts, errors, upstream;
    double   up_sum, up_min, up_max, cache_sum;
    Sample   ring[ANALYTICS_SAMPLES];
    int      head, count;
} g;
static PLock g_lock;
static int   g_ready = 0;

void analytics_init(void)
{
    if (!g_ready) { plock_init(&g_lock); g_ready = 1; }
    analytics_reset();
}

void analytics_shutdown(void)
{
    if (g_ready) { plock_destroy(&g_lock); g_ready = 0; }
}

void analytics_reset(void)
{
    plock_enter(&g_lock);
    memset(&g, 0, sizeof(g));
    plock_leave(&g_lock);
}

static void push(SampleKind k, double ms)      /* caller holds lock */
{
    g.ring[g.head].kind = k;
    g.ring[g.head].ms = ms;
    g.head = (g.head + 1) % ANALYTICS_SAMPLES;
    if (g.count < ANALYTICS_SAMPLES) g.count++;
}

void analytics_record_hit(double lookup_ms)
{
    plock_enter(&g_lock);
    g.hits++;
    g.cache_sum += lookup_ms;
    push(SAMPLE_HIT, lookup_ms);
    plock_leave(&g_lock);
}

void analytics_record_miss(QueryOutcome o, double ms)
{
    plock_enter(&g_lock);
    g.misses++;
    if (o == OUTCOME_OK || o == OUTCOME_DNS_ERROR) {   /* a reply did arrive */
        if (g.upstream == 0 || ms < g.up_min) g.up_min = ms;
        if (ms > g.up_max) g.up_max = ms;
        g.up_sum += ms;
        g.upstream++;
    }
    switch (o) {
    case OUTCOME_OK:        push(SAMPLE_UPSTREAM, ms); break;
    case OUTCOME_DNS_ERROR: g.errors++;   push(SAMPLE_UPSTREAM, ms); break;
    case OUTCOME_TIMEOUT:   g.timeouts++; push(SAMPLE_TIMEOUT, 0);   break;
    case OUTCOME_NET_ERROR: g.errors++;   push(SAMPLE_ERROR, 0);     break;
    }
    plock_leave(&g_lock);
}

void analytics_snapshot(AnalyticsSnapshot *s)
{
    memset(s, 0, sizeof(*s));
    plock_enter(&g_lock);
    s->hits = g.hits;
    s->misses = g.misses;
    s->total = g.hits + g.misses;
    s->timeouts = g.timeouts;
    s->errors = g.errors;
    s->upstream_responses = g.upstream;
    if (s->total) {
        s->hit_ratio  = 100.0 * (double)g.hits   / (double)s->total;
        s->miss_ratio = 100.0 * (double)g.misses / (double)s->total;
    }
    if (g.upstream) {
        s->avg_ms = g.up_sum / (double)g.upstream;
        s->min_ms = g.up_min;
        s->max_ms = g.up_max;
    }
    if (g.hits) s->avg_cache_ms = g.cache_sum / (double)g.hits;
    s->sample_count = g.count;
    for (int i = 0; i < g.count; i++)
        s->samples[i] = g.ring[(g.head - g.count + i + ANALYTICS_SAMPLES) % ANALYTICS_SAMPLES];
    plock_leave(&g_lock);
}
