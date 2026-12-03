/* dns_test.c - Phase 2 standalone test: real DNS queries over UDP.
 * Build: see build.bat
 * Usage: dns_test.exe [dns_server_ip] */
#include "platform.h"
#include "dns_engine.h"
#include <stdio.h>

static void run(const char *domain, uint16_t type)
{
    DnsResult r;
    dns_resolve(domain, type, &r);
    printf("\n== %s  %s ==\n", domain, dns_type_name(type));
    printf("status : %s", dns_status_text(r.status));
    if (r.error[0]) printf(" - %s", r.error);
    printf("\n");
    if (r.got_response)
        printf("rcode  : %d (%s)\ntime   : %.2f ms\n", r.rcode, dns_rcode_text(r.rcode), r.ms);
    for (int i = 0; i < r.resp.count; i++)
        printf("  %-5s %-45s TTL %u\n", dns_type_name(r.resp.rec[i].type),
               r.resp.rec[i].data, r.resp.rec[i].ttl);
}

int main(int argc, char **argv)
{
    char srv[64];
    if (!dns_engine_init()) { printf("WSAStartup failed\n"); return 1; }
    if (argc > 1 && !dns_engine_set_server(argv[1])) {
        printf("Invalid DNS server IP: %s\n", argv[1]);
        dns_engine_cleanup();
        return 1;
    }
    dns_engine_get_server(srv, sizeof(srv));
    printf("Upstream DNS server: %s:53\n", srv);

    run("google.com", DNS_TYPE_A);
    run("google.com", DNS_TYPE_AAAA);
    run("google.com", DNS_TYPE_MX);
    run("google.com", DNS_TYPE_NS);
    run("www.github.com", DNS_TYPE_A);                       /* CNAME chain */
    run("this-name-does-not-exist-98765.com", DNS_TYPE_A);   /* NXDOMAIN */
    run("bad..domain", DNS_TYPE_A);                          /* invalid input */

    dns_engine_cleanup();
    return 0;
}
