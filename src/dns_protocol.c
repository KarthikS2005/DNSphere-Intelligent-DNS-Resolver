#include "dns_protocol.h"
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>

#ifdef _WIN32
#define strcasecmp _stricmp
#endif

/* ---------- helpers ---------- */

static uint16_t rd16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t rd32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }

uint16_t dns_type_from_name(const char *n)
{
    if (!n) return 0;
    if (!strcasecmp(n, "A"))    return DNS_TYPE_A;
    if (!strcasecmp(n, "NS"))   return DNS_TYPE_NS;
    if (!strcasecmp(n, "MX"))   return DNS_TYPE_MX;
    if (!strcasecmp(n, "AAAA")) return DNS_TYPE_AAAA;
    return 0;
}

const char *dns_type_name(uint16_t t)
{
    switch (t) {
    case DNS_TYPE_A:     return "A";
    case DNS_TYPE_NS:    return "NS";
    case DNS_TYPE_CNAME: return "CNAME";
    case DNS_TYPE_MX:    return "MX";
    case DNS_TYPE_AAAA:  return "AAAA";
    default:             return "?";
    }
}

const char *dns_status_text(DnsStatus s)
{
    switch (s) {
    case DNS_OK:               return "OK";
    case DNS_ERR_INVALID_INPUT:return "Invalid domain name";
    case DNS_ERR_TIMEOUT:      return "Timeout (no response from DNS server)";
    case DNS_ERR_NETWORK:      return "Network error";
    case DNS_ERR_MALFORMED:    return "Malformed DNS response";
    case DNS_ERR_ID_MISMATCH:  return "Transaction ID mismatch";
    case DNS_ERR_TRUNCATED:    return "Response truncated (TCP fallback not supported)";
    case DNS_ERR_RCODE:        return "DNS server returned an error";
    case DNS_ERR_NODATA:       return "No records of that type";
    }
    return "Unknown error";
}

const char *dns_rcode_text(int rc)
{
    switch (rc) {
    case 0: return "NOERROR";
    case 1: return "FORMERR (format error)";
    case 2: return "SERVFAIL (server failure)";
    case 3: return "NXDOMAIN (domain does not exist)";
    case 4: return "NOTIMP (not implemented)";
    case 5: return "REFUSED";
    default: return "Other RCODE";
    }
}

/* ---------- domain validation ---------- */

int dns_normalize_domain(const char *in, char *out, size_t out_size)
{
    size_t n, i, label_len = 0;
    const char *s, *e;

    if (!in || !out || out_size < 2) return 0;
    s = in;
    while (*s && isspace((unsigned char)*s)) s++;
    e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) e--;
    if (e > s && e[-1] == '.') e--;                 /* single trailing dot */
    n = (size_t)(e - s);
    if (n == 0 || n > 253 || n >= out_size) return 0;

    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '.') {
            if (label_len == 0 || s[i - 1] == '-') return 0;
            label_len = 0;
            out[i] = '.';
            continue;
        }
        if (!(isalnum(c) || c == '-' || c == '_')) return 0;
        if (label_len == 0 && c == '-') return 0;
        if (++label_len > 63) return 0;
        out[i] = (char)tolower(c);
    }
    if (label_len == 0 || s[n - 1] == '-') return 0;
    out[n] = '\0';
    return 1;
}

/* ---------- query builder ---------- */

int dns_build_query(uint16_t id, const char *domain, uint16_t type,
                    uint8_t *buf, size_t cap, size_t *out_len)
{
    size_t pos = 12;
    const char *p = domain;

    if (!domain || !buf || !out_len || !*domain) return 0;
    if (cap < 12 + strlen(domain) + 2 + 4) return 0;

    memset(buf, 0, 12);
    wr16(buf, id);
    wr16(buf + 2, 0x0100);          /* RD (recursion desired) */
    wr16(buf + 4, 1);               /* QDCOUNT */

    while (*p) {
        const char *dot = strchr(p, '.');
        size_t l = dot ? (size_t)(dot - p) : strlen(p);
        if (l == 0 || l > 63) return 0;
        buf[pos++] = (uint8_t)l;
        memcpy(buf + pos, p, l);
        pos += l;
        p += l;
        if (*p == '.') p++;
    }
    buf[pos++] = 0;
    wr16(buf + pos, type);      pos += 2;
    wr16(buf + pos, 1);         pos += 2;   /* class IN */
    *out_len = pos;
    return 1;
}

/* ---------- name decoding (with compression) ---------- */

/* Returns 0 on success; *next = offset just past the name at its original place. */
static int read_name(const uint8_t *b, size_t len, size_t off,
                     char *out, size_t outsz, size_t *next)
{
    size_t pos = off, o = 0, end = 0;
    int jumped = 0, hops = 0;

    for (;;) {
        uint8_t c;
        if (pos >= len) return -1;
        c = b[pos];
        if ((c & 0xC0) == 0xC0) {                 /* compression pointer */
            size_t ptr;
            if (pos + 1 >= len) return -1;
            ptr = (size_t)(((c & 0x3F) << 8) | b[pos + 1]);
            if (!jumped) { end = pos + 2; jumped = 1; }
            if (++hops > 16) return -1;           /* pointer loop guard */
            if (ptr >= len) return -1;
            pos = ptr;
            continue;
        }
        if (c & 0xC0) return -1;                  /* reserved label types */
        if (c == 0) {
            if (!jumped) end = pos + 1;
            break;
        }
        pos++;
        if (pos + c > len) return -1;
        if (o + (o ? 1 : 0) + c + 1 > outsz) return -1;
        if (o) out[o++] = '.';
        for (size_t k = 0; k < c; k++) {
            unsigned char ch = b[pos + k];
            out[o++] = (ch >= 0x20 && ch < 0x7F) ? (char)ch : '?';
        }
        pos += c;
    }
    if (o == 0) { if (outsz < 2) return -1; out[o++] = '.'; }
    out[o] = '\0';
    *next = end;
    return 0;
}

static void fmt_ipv6(const uint8_t *p, char *out, size_t sz)
{
    uint16_t g[8];
    int best = -1, best_len = 0, cur = -1, cur_len = 0, i;
    size_t o = 0;

    for (i = 0; i < 8; i++) g[i] = rd16(p + i * 2);
    for (i = 0; i < 8; i++) {
        if (g[i] == 0) {
            if (cur < 0) { cur = i; cur_len = 0; }
            if (++cur_len > best_len) { best = cur; best_len = cur_len; }
        } else cur = -1;
    }
    if (best_len < 2) best = -1;
    out[0] = '\0';
    for (i = 0; i < 8 && o + 8 < sz; i++) {
        if (i == best) {
            o += (size_t)snprintf(out + o, sz - o, "::");
            i += best_len - 1;
            continue;
        }
        if (o > 0 && out[o - 1] != ':') o += (size_t)snprintf(out + o, sz - o, ":");
        o += (size_t)snprintf(out + o, sz - o, "%x", g[i]);
    }
}

/* ---------- response parser ---------- */

DnsStatus dns_parse_response(const uint8_t *b, size_t len, uint16_t id,
                             const char *domain, uint16_t qtype,
                             DnsResponse *out)
{
    uint16_t flags, qd, an;
    size_t off = 12;
    char qname[DNS_MAX_NAME];

    memset(out, 0, sizeof(*out));
    if (!b || len < 12) return DNS_ERR_MALFORMED;
    if (rd16(b) != id) return DNS_ERR_ID_MISMATCH;

    flags = rd16(b + 2);
    if (!(flags & 0x8000)) return DNS_ERR_MALFORMED;          /* not a response */
    if (((flags >> 11) & 0xF) != 0) return DNS_ERR_MALFORMED; /* opcode != QUERY */
    if (flags & 0x0200) return DNS_ERR_TRUNCATED;
    out->rcode = flags & 0xF;

    qd = rd16(b + 4);
    an = rd16(b + 6);
    if (qd != 1) return DNS_ERR_MALFORMED;

    /* question section must echo what we asked */
    {
        size_t next;
        if (read_name(b, len, off, qname, sizeof(qname), &next)) return DNS_ERR_MALFORMED;
        off = next;
        if (off + 4 > len) return DNS_ERR_MALFORMED;
        if (rd16(b + off) != qtype || rd16(b + off + 2) != 1) return DNS_ERR_MALFORMED;
        off += 4;
        if (domain && strcasecmp(qname, domain) != 0) return DNS_ERR_ID_MISMATCH;
    }

    if (out->rcode != 0) return DNS_ERR_RCODE;

    out->min_ttl = 0xFFFFFFFFu;
    for (uint16_t i = 0; i < an; i++) {
        char name[DNS_MAX_NAME], data[DNS_MAX_NAME];
        size_t next, rdata;
        uint16_t type, cls, rdlen;
        uint32_t ttl;
        int keep = 0;

        if (read_name(b, len, off, name, sizeof(name), &next)) return DNS_ERR_MALFORMED;
        off = next;
        if (off + 10 > len) return DNS_ERR_MALFORMED;
        type  = rd16(b + off);
        cls   = rd16(b + off + 2);
        ttl   = rd32(b + off + 4);
        rdlen = rd16(b + off + 8);
        off += 10;
        if (off + rdlen > len) return DNS_ERR_MALFORMED;
        rdata = off;
        off += rdlen;
        if (cls != 1) continue;
        if (ttl & 0x80000000u) ttl = 0;      /* RFC 2181: treat as zero */

        data[0] = '\0';
        switch (type) {
        case DNS_TYPE_A:
            if (rdlen != 4) return DNS_ERR_MALFORMED;
            snprintf(data, sizeof(data), "%u.%u.%u.%u",
                     b[rdata], b[rdata + 1], b[rdata + 2], b[rdata + 3]);
            keep = 1;
            break;
        case DNS_TYPE_AAAA:
            if (rdlen != 16) return DNS_ERR_MALFORMED;
            fmt_ipv6(b + rdata, data, sizeof(data));
            keep = 1;
            break;
        case DNS_TYPE_NS:
        case DNS_TYPE_CNAME:
            if (rdlen < 1 || read_name(b, off, rdata, data, sizeof(data), &next))
                return DNS_ERR_MALFORMED;
            keep = 1;
            break;
        case DNS_TYPE_MX: {
            char host[DNS_MAX_NAME];
            if (rdlen < 3 || read_name(b, off, rdata + 2, host, sizeof(host), &next))
                return DNS_ERR_MALFORMED;
            snprintf(data, sizeof(data), "%u %.240s", rd16(b + rdata), host);
            keep = 1;
            break;
        }
        default:
            break;                            /* unsupported type: skip */
        }

        /* keep requested type + CNAMEs that lead to it */
        if (keep && (type == qtype || type == DNS_TYPE_CNAME) &&
            out->count < DNS_MAX_RECORDS) {
            DnsRecord *r = &out->rec[out->count++];
            r->type = type;
            r->ttl = ttl;
            snprintf(r->data, sizeof(r->data), "%s", data);
            if (ttl < out->min_ttl) out->min_ttl = ttl;
        }
    }

    {
        int matching = 0;
        for (int i = 0; i < out->count; i++)
            if (out->rec[i].type == qtype) matching++;
        if (!matching) { out->min_ttl = 0; return DNS_ERR_NODATA; }
    }
    return DNS_OK;
}
