/* analytics.h - thread-safe query statistics and bounded sample history. */
#ifndef ANALYTICS_H
#define ANALYTICS_H

#include <stdint.h>

#define ANALYTICS_SAMPLES 60

typedef enum {
    OUTCOME_OK,          /* valid answer received */
    OUTCOME_DNS_ERROR,   /* server replied with error (NXDOMAIN, NODATA...) */
    OUTCOME_TIMEOUT,     /* no reply */
    OUTCOME_NET_ERROR    /* socket/malformed/other */
} QueryOutcome;

typedef enum { SAMPLE_HIT, SAMPLE_UPSTREAM, SAMPLE_TIMEOUT, SAMPLE_ERROR } SampleKind;

typedef struct { double ms; SampleKind kind; } Sample;

typedef struct {
    uint64_t total, hits, misses, timeouts, errors, upstream_responses;
    double   hit_ratio, miss_ratio;                /* percent */
    double   avg_ms, min_ms, max_ms;               /* upstream response time */
    double   avg_cache_ms;                         /* cache lookup time */
    int      sample_count;
    Sample   samples[ANALYTICS_SAMPLES];           /* oldest first */
} AnalyticsSnapshot;

void analytics_init(void);
void analytics_shutdown(void);
void analytics_reset(void);

/* lookup_ms: time spent searching the cache for a hit */
void analytics_record_hit(double lookup_ms);
/* ms: upstream round-trip (ignored for timeout / net error) */
void analytics_record_miss(QueryOutcome outcome, double ms);

void analytics_snapshot(AnalyticsSnapshot *out);

#endif
