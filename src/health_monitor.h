/* health_monitor.h - background upstream-DNS health checks (own thread, own socket). */
#ifndef HEALTH_MONITOR_H
#define HEALTH_MONITOR_H

#include <stdint.h>

#define HEALTH_DEFAULT_INTERVAL_S 30

typedef enum { HEALTH_UNKNOWN, HEALTH_UP, HEALTH_DOWN } HealthState;

typedef struct {
    char        server[64];
    HealthState state;
    char        detail[160];           /* last result text */
    double      last_ms;               /* latency of last check (0 if none) */
    char        last_check[24];        /* "HH:MM:SS" or "" */
    char        last_success[24];
    uint64_t    checks, successes, failures, timeouts, errors;
    int         interval_s;
    int         checking;              /* a check is running right now */
} HealthSnapshot;

/* Starts the worker thread. The first check runs immediately. Returns 1 on success. */
int  health_start(int interval_s);
void health_stop(void);                /* stops and joins the thread */
void health_check_now(void);           /* request an immediate check (non-blocking) */
void health_snapshot(HealthSnapshot *out);

#endif
