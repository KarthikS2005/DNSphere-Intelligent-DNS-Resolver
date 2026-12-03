#include "platform.h"
#include "dns_cache.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

typedef struct {
    int         valid;
    char        domain[DNS_MAX_NAME];
    uint16_t    type;
    DnsResponse resp;
    uint32_t    ttl;
    uint64_t    stored_ms;
    uint64_t    expires_ms;
    uint64_t    last_used;     /* LRU counter value */
} Entry;

static Entry    g_entries[CACHE_CAPACITY];
static int      g_cap = 16;
static uint64_t g_use_counter = 0;
static uint64_t g_evictions = 0;
static uint64_t g_skew = 0;
static PLock    g_lock;
static int      g_ready = 0;

static uint64_t now(void) { return platform_tick_ms() + g_skew; }

void cache_init(int capacity)
{
    if (!g_ready) { plock_init(&g_lock); g_ready = 1; }
    plock_enter(&g_lock);
    g_cap = capacity < 1 ? 1 : (capacity > CACHE_CAPACITY ? CACHE_CAPACITY : capacity);
    memset(g_entries, 0, sizeof(g_entries));
    g_use_counter = g_evictions = g_skew = 0;
    plock_leave(&g_lock);
}

void cache_shutdown(void)
{
    if (g_ready) { plock_destroy(&g_lock); g_ready = 0; }
}

void cache_clear(void)
{
    plock_enter(&g_lock);
    memset(g_entries, 0, sizeof(g_entries));
    plock_leave(&g_lock);
}

void cache_advance_clock_for_testing(uint64_t ms) { g_skew += ms; }

static Entry *find(const char *domain, uint16_t type)
{
    for (int i = 0; i < g_cap; i++)
        if (g_entries[i].valid && g_entries[i].type == type &&
            strcmp(g_entries[i].domain, domain) == 0)
            return &g_entries[i];
    return NULL;
}

int cache_lookup(const char *domain, uint16_t type, DnsResponse *out)
{
    char key[DNS_MAX_NAME];
    int hit = 0;
    Entry *e;

    if (!dns_normalize_domain(domain, key, sizeof(key))) return 0;
    plock_enter(&g_lock);
    e = find(key, type);
    if (e) {
        uint64_t t = now();
        if (t >= e->expires_ms) {
            e->valid = 0;                         /* expired: drop it */
        } else {
            uint32_t remaining = (uint32_t)((e->expires_ms - t + 999) / 1000);
            e->last_used = ++g_use_counter;       /* LRU update */
            *out = e->resp;
            for (int i = 0; i < out->count; i++)
                if (out->rec[i].ttl > remaining) out->rec[i].ttl = remaining;
            if (out->min_ttl > remaining) out->min_ttl = remaining;
            hit = 1;
        }
    }
    plock_leave(&g_lock);
    return hit;
}

void cache_store(const char *domain, uint16_t type, const DnsResponse *resp)
{
    char key[DNS_MAX_NAME];
    Entry *slot = NULL;
    uint64_t t;

    if (!resp || resp->count <= 0 || resp->min_ttl == 0) return;
    if (!dns_normalize_domain(domain, key, sizeof(key))) return;

    plock_enter(&g_lock);
    t = now();
    slot = find(key, type);                        /* refresh same key */
    for (int i = 0; !slot && i < g_cap; i++)       /* free slot */
        if (!g_entries[i].valid) slot = &g_entries[i];
    for (int i = 0; !slot && i < g_cap; i++)       /* expired slot */
        if (t >= g_entries[i].expires_ms) slot = &g_entries[i];
    if (!slot) {                                   /* evict LRU */
        slot = &g_entries[0];
        for (int i = 1; i < g_cap; i++)
            if (g_entries[i].last_used < slot->last_used) slot = &g_entries[i];
        g_evictions++;
    }
    memset(slot, 0, sizeof(*slot));
    slot->valid = 1;
    snprintf(slot->domain, sizeof(slot->domain), "%s", key);
    slot->type = type;
    slot->resp = *resp;
    slot->ttl = resp->min_ttl;
    slot->stored_ms = t;
    slot->expires_ms = t + (uint64_t)resp->min_ttl * 1000u;
    slot->last_used = ++g_use_counter;
    plock_leave(&g_lock);
}

static int cmp_used_desc(const void *a, const void *b)
{
    const Entry *x = *(Entry *const *)a, *y = *(Entry *const *)b;
    return (x->last_used < y->last_used) - (x->last_used > y->last_used);
}

int cache_snapshot(CacheInfo *out, int max)
{
    Entry *list[CACHE_CAPACITY];
    int n = 0;
    uint64_t t;

    plock_enter(&g_lock);
    t = now();
    for (int i = 0; i < g_cap; i++)
        if (g_entries[i].valid && t < g_entries[i].expires_ms)
            list[n++] = &g_entries[i];
    qsort(list, (size_t)n, sizeof(list[0]), cmp_used_desc);
    if (n > max) n = max;
    for (int i = 0; i < n; i++) {
        snprintf(out[i].domain, sizeof(out[i].domain), "%s", list[i]->domain);
        out[i].type = list[i]->type;
        out[i].ttl_original = list[i]->ttl;
        out[i].ttl_remaining = (uint32_t)((list[i]->expires_ms - t + 999) / 1000);
        out[i].lru_rank = i + 1;
        out[i].count = list[i]->resp.count;
    }
    plock_leave(&g_lock);
    return n;
}

uint64_t cache_evictions(void)
{
    uint64_t v;
    plock_enter(&g_lock);
    v = g_evictions;
    plock_leave(&g_lock);
    return v;
}
