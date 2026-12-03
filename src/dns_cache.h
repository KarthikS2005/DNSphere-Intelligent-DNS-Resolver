/* dns_cache.h - TTL cache with LRU eviction. Thread-safe. */
#ifndef DNS_CACHE_H
#define DNS_CACHE_H

#include "dns_protocol.h"

#define CACHE_CAPACITY 32

typedef struct {
    char     domain[DNS_MAX_NAME];
    uint16_t type;
    uint32_t ttl_remaining;   /* seconds */
    uint32_t ttl_original;
    int      lru_rank;        /* 1 = most recently used */
    int      count;           /* number of records */
} CacheInfo;

void     cache_init(int capacity);          /* 1..CACHE_CAPACITY */
void     cache_shutdown(void);
void     cache_clear(void);

/* Returns 1 on hit (unexpired). Records get their TTL reduced to what remains.
 * Expired entries are removed and reported as a miss. */
int      cache_lookup(const char *domain, uint16_t type, DnsResponse *out);

/* Stores a successful response; ignored if it has no records or TTL == 0. */
void     cache_store(const char *domain, uint16_t type, const DnsResponse *resp);

int      cache_snapshot(CacheInfo *out, int max);   /* returns entry count */
uint64_t cache_evictions(void);

/* Testing hook: pretend `ms` extra milliseconds have passed. */
void     cache_advance_clock_for_testing(uint64_t ms);

#endif
