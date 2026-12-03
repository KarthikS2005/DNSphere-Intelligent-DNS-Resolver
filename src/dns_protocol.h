/* dns_protocol.h - DNS wire format: building queries and parsing responses.
 * Pure C, no sockets, so it can be unit-tested without a network. */
#ifndef DNS_PROTOCOL_H
#define DNS_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#define DNS_TYPE_A      1
#define DNS_TYPE_NS     2
#define DNS_TYPE_CNAME  5
#define DNS_TYPE_MX     15
#define DNS_TYPE_AAAA   28

#define DNS_MAX_RECORDS 16
#define DNS_MAX_NAME    256
#define DNS_MAX_PACKET  4096

typedef enum {
    DNS_OK = 0,
    DNS_ERR_INVALID_INPUT,
    DNS_ERR_TIMEOUT,
    DNS_ERR_NETWORK,
    DNS_ERR_MALFORMED,
    DNS_ERR_ID_MISMATCH,
    DNS_ERR_TRUNCATED,
    DNS_ERR_RCODE,     /* server answered with a non-zero RCODE (e.g. NXDOMAIN) */
    DNS_ERR_NODATA     /* RCODE 0 but no record of the requested type */
} DnsStatus;

typedef struct {
    uint16_t type;                 /* DNS_TYPE_* */
    uint32_t ttl;                  /* seconds */
    char     data[DNS_MAX_NAME];   /* printable form: IP, host name, "pref host" */
} DnsRecord;

typedef struct {
    int       rcode;
    int       count;
    uint32_t  min_ttl;             /* smallest TTL among stored records */
    DnsRecord rec[DNS_MAX_RECORDS];
} DnsResponse;

/* Validate + normalize a domain (trim, lowercase, no trailing dot).
 * Returns 1 on success, 0 if the name is not a valid host name. */
int dns_normalize_domain(const char *in, char *out, size_t out_size);

/* Build a recursive query packet. Returns 1 on success. */
int dns_build_query(uint16_t id, const char *domain, uint16_t type,
                    uint8_t *buf, size_t cap, size_t *out_len);

/* Parse + validate a response against the request that produced it.
 * `domain` must already be normalized. */
DnsStatus dns_parse_response(const uint8_t *buf, size_t len, uint16_t id,
                             const char *domain, uint16_t qtype,
                             DnsResponse *out);

uint16_t    dns_type_from_name(const char *name);   /* 0 if unsupported */
const char *dns_type_name(uint16_t type);
const char *dns_status_text(DnsStatus s);
const char *dns_rcode_text(int rcode);

#endif
