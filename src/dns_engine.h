/* dns_engine.h - real DNS resolution over UDP (Winsock on Windows). */
#ifndef DNS_ENGINE_H
#define DNS_ENGINE_H

#include "dns_protocol.h"

typedef struct {
    DnsStatus   status;
    int         rcode;
    DnsResponse resp;
    double      ms;            /* request -> response time; 0 if no response */
    int         got_response;  /* 1 if a valid packet arrived from the server */
    char        error[160];    /* human-readable detail */
} DnsResult;

int  dns_engine_init(void);                         /* WSAStartup + locks; 1 on success */
void dns_engine_cleanup(void);

/* Server as "a.b.c.d" or "a.b.c.d:port" (default port 53). Returns 1 if valid. */
int  dns_engine_set_server(const char *server);
void dns_engine_get_server(char *out, size_t size);

/* Per-attempt timeout (ms) and number of attempts. Defaults 2500 ms x 2. */
void dns_engine_set_timeout(unsigned timeout_ms, int attempts);

/* Blocking resolve; thread-safe (call from worker threads). */
void dns_resolve(const char *domain, uint16_t type, DnsResult *result);

#endif
