#include "platform.h"
#include "logger.h"
#include "dns_protocol.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static PLock    g_lock;
static int      g_ready = 0;
static int      g_file_ok = 0;
static char     g_path[512];
static LogEntry g_ring[LOG_HISTORY_MAX];
static int      g_head = 0, g_count = 0;

static const char *HEADER = "timestamp,domain,type,result,cache,response_ms,ttl\n";

/* ---------- CSV helpers ---------- */

/* Quotes fields containing , " CR LF; neutralises spreadsheet formulas (= + - @). */
size_t csv_escape(const char *in, char *out, size_t size)
{
    size_t o = 0;
    int quote = 0, formula = (in[0] == '=' || in[0] == '+' || in[0] == '-' || in[0] == '@');

    for (const char *p = in; *p; p++)
        if (*p == ',' || *p == '"' || *p == '\n' || *p == '\r') quote = 1;
    if (formula) quote = 1;

    if (size == 0) return 0;
    #define PUT(c) do { if (o + 1 < size) out[o] = (char)(c); o++; } while (0)
    if (quote) PUT('"');
    if (formula) PUT('\'');
    for (const char *p = in; *p; p++) {
        if (*p == '\r' || *p == '\n') { PUT(' '); continue; }
        if (*p == '"') PUT('"');
        PUT(*p);
    }
    if (quote) PUT('"');
    #undef PUT
    out[o < size ? o : size - 1] = '\0';
    return o;
}

int csv_parse_line(char *line, char **fields, int max_fields)
{
    int n = 0;
    char *p = line;

    while (n < max_fields) {
        char *w;
        if (*p == '"') {                       /* quoted field */
            p++;
            fields[n++] = w = p;
            for (;;) {
                if (*p == '\0') break;
                if (*p == '"') {
                    if (p[1] == '"') { *w++ = '"'; p += 2; continue; }
                    p++;
                    break;
                }
                *w++ = *p++;
            }
            *w = '\0';
            if (*p == ',') { p++; continue; }
            break;
        }
        fields[n++] = p;
        while (*p && *p != ',') p++;
        if (*p == ',') { *p++ = '\0'; continue; }
        break;
    }
    return n;
}

/* ---------- ring buffer ---------- */

static void ring_push(const LogEntry *e)         /* caller holds lock */
{
    g_ring[g_head] = *e;
    g_head = (g_head + 1) % LOG_HISTORY_MAX;
    if (g_count < LOG_HISTORY_MAX) g_count++;
}

static void load_existing(void)                  /* caller holds lock */
{
    FILE *f = fopen(g_path, "r");
    char line[1024];
    if (!f) return;
    if (!fgets(line, sizeof(line), f)) { fclose(f); return; }          /* header */
    while (fgets(line, sizeof(line), f)) {
        char *fld[8];
        LogEntry e;
        line[strcspn(line, "\r\n")] = '\0';
        if (csv_parse_line(line, fld, 8) != 7) continue;               /* skip damaged rows */
        memset(&e, 0, sizeof(e));
        snprintf(e.time, sizeof(e.time), "%s", fld[0]);
        snprintf(e.domain, sizeof(e.domain), "%s", fld[1]);
        e.type = dns_type_from_name(fld[2]);
        snprintf(e.result, sizeof(e.result), "%s", fld[3]);
        e.cache_hit = strcmp(fld[4], "HIT") == 0;
        e.ms = atof(fld[5]);
        e.ttl = fld[6][0] ? atol(fld[6]) : -1;
        ring_push(&e);
    }
    fclose(f);
}

/* ---------- public API ---------- */

int logger_init(const char *path)
{
    char dir[512];
    FILE *f;

    if (!g_ready) { plock_init(&g_lock); g_ready = 1; }
    plock_enter(&g_lock);
    g_head = g_count = 0;
    g_file_ok = 0;

    if (path) {
        snprintf(g_path, sizeof(g_path), "%s", path);
    } else {
        char base[400];
        if (!platform_exe_dir(base, sizeof(base))) snprintf(base, sizeof(base), ".");
        snprintf(g_path, sizeof(g_path), "%s%cdata%cquery_logs.csv", base, PLAT_PATH_SEP, PLAT_PATH_SEP);
    }

    /* create the parent directory (one level, as in the plan: data/) */
    snprintf(dir, sizeof(dir), "%s", g_path);
    {
        char *sep = strrchr(dir, PLAT_PATH_SEP);
        if (sep) { *sep = '\0'; if (dir[0] && !platform_mkdir(dir)) { plock_leave(&g_lock); return 0; } }
    }
    f = fopen(g_path, "ab");
    if (!f) { plock_leave(&g_lock); return 0; }
    fseek(f, 0, SEEK_END);
    if (ftell(f) == 0) fputs(HEADER, f);
    fclose(f);
    g_file_ok = 1;
    load_existing();
    plock_leave(&g_lock);
    return 1;
}

void logger_shutdown(void)
{
    if (g_ready) { plock_destroy(&g_lock); g_ready = 0; }
}

void logger_fill_time(LogEntry *e)
{
    struct tm tmv;
    time_t now = time(NULL);
    if (platform_localtime(now, &tmv)) strftime(e->time, sizeof(e->time), "%Y-%m-%d %H:%M:%S", &tmv);
    else snprintf(e->time, sizeof(e->time), "unknown");
}

int logger_append(const LogEntry *e)
{
    char c_time[64], c_dom[600], c_res[600], line[1800];
    int ok = 0;

    plock_enter(&g_lock);
    ring_push(e);
    if (g_path[0]) {
        FILE *f;
        csv_escape(e->time, c_time, sizeof(c_time));
        csv_escape(e->domain, c_dom, sizeof(c_dom));
        csv_escape(e->result, c_res, sizeof(c_res));
        if (e->ttl >= 0)
            snprintf(line, sizeof(line), "%s,%s,%s,%s,%s,%.3f,%ld\n", c_time, c_dom,
                     dns_type_name(e->type), c_res, e->cache_hit ? "HIT" : "MISS", e->ms, e->ttl);
        else
            snprintf(line, sizeof(line), "%s,%s,%s,%s,%s,%.3f,\n", c_time, c_dom,
                     dns_type_name(e->type), c_res, e->cache_hit ? "HIT" : "MISS", e->ms);
        f = fopen(g_path, "ab");
        if (f) {
            ok = fputs(line, f) >= 0 && fflush(f) == 0;
            fclose(f);
        }
    }
    g_file_ok = ok;            /* a write failure never crashes the resolver */
    plock_leave(&g_lock);
    return ok;
}

int logger_recent(LogEntry *out, int max)
{
    int n;
    plock_enter(&g_lock);
    n = g_count < max ? g_count : max;
    for (int i = 0; i < n; i++)
        out[i] = g_ring[(g_head - 1 - i + LOG_HISTORY_MAX) % LOG_HISTORY_MAX];
    plock_leave(&g_lock);
    return n;
}

int logger_file_ok(void)
{
    int v;
    plock_enter(&g_lock);
    v = g_file_ok;
    plock_leave(&g_lock);
    return v;
}

const char *logger_path(void) { return g_path; }
