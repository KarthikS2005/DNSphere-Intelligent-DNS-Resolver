/* main.c - Mini DNS Resolution System: Win32 / GDI dashboard (all phases).
 * UI thread: painting + controls only. Network work: worker thread (lookups) and the
 * health-monitor thread. Results travel back via WM_APP+1. */
#include "platform.h"
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include "dns_engine.h"
#include "dns_cache.h"
#include "analytics.h"
#include "logger.h"
#include "health_monitor.h"

/* ---- control ids / messages ---- */
#define ID_DOMAIN 101
#define ID_TYPE 102
#define ID_LOOKUP 103
#define ID_RESULT 104
#define ID_STATUS 105
#define ID_CLEARCACHE 106
#define ID_SERVER_EDIT 107
#define ID_SERVER_APPLY 108
#define ID_CHECK_NOW 109
#define WM_DNS_DONE (WM_APP + 1)
#define TIMER_REFRESH 1

/* ---- colours ---- */
#define BG_COLOR   RGB(15, 23, 42)
#define SIDE_COLOR RGB(17, 24, 39)
#define CARD_COLOR RGB(30, 41, 59)
#define TEXT_COLOR RGB(226, 232, 240)
#define MUTED      RGB(148, 163, 184)
#define GREEN      RGB(34, 197, 94)
#define BLUE       RGB(59, 130, 246)
#define YELLOW     RGB(234, 179, 8)
#define RED        RGB(239, 68, 68)

enum { PAGE_DASH, PAGE_LOOKUP, PAGE_CACHE, PAGE_ANALYTICS, PAGE_HISTORY, PAGE_SERVER, PAGE_COUNT };
static const char *PAGE_NAMES[PAGE_COUNT] = {
    "Dashboard", "DNS Lookup", "Cache Manager", "Analytics", "Query History", "Server Monitor" };

typedef struct { HWND hwnd; char domain[DNS_MAX_NAME]; uint16_t type; } Job;          /* UI -> worker */

typedef struct {                                                                       /* worker -> UI */
    char domain[DNS_MAX_NAME];
    uint16_t type;
    int from_cache;
    DnsStatus status;
    int rcode;
    double ms;
    char error[160];
    DnsResponse resp;
} LookupResult;

static HWND g_domain, g_type, g_button, g_result, g_status, g_clear, g_srv_edit, g_srv_apply, g_check_now;
static HFONT g_font, g_title, g_big, g_mono;
static HBRUSH g_edit_brush;
static int g_page = PAGE_DASH;
static volatile LONG g_busy = 0;
static PThread g_thread;
static int g_thread_valid = 0;
static char g_last_summary[256] = "No lookups yet.";
static char g_srv_msg[160] = "";

/* ================================================================ worker */

/* first matching answer, for the history "result" column */
static void summarize(const LookupResult *r, char *out, size_t size)
{
    if (r->status == DNS_OK) {
        const char *first = "";
        int matching = 0;
        for (int i = 0; i < r->resp.count; i++)
            if (r->resp.rec[i].type == r->type) { if (!matching) first = r->resp.rec[i].data; matching++; }
        if (matching > 1) snprintf(out, size, "OK: %s (+%d more)", first, matching - 1);
        else snprintf(out, size, "OK: %s", first);
    } else {
        snprintf(out, size, "%s%s%s", dns_status_text(r->status), r->error[0] ? " - " : "", r->error);
    }
}

static void worker_proc(void *param)
{
    Job *job = (Job *)param;
    LookupResult *res = (LookupResult *)calloc(1, sizeof(*res));

    if (res) {
        LogEntry log;
        double t0 = platform_now_ms();
        int hit = cache_lookup(job->domain, job->type, &res->resp);
        double lookup_ms = platform_now_ms() - t0;

        snprintf(res->domain, sizeof(res->domain), "%s", job->domain);
        res->type = job->type;
        if (hit) {
            res->from_cache = 1;
            res->status = DNS_OK;
            res->ms = lookup_ms;
            analytics_record_hit(lookup_ms);
        } else {
            DnsResult dr;
            QueryOutcome oc;
            dns_resolve(job->domain, job->type, &dr);
            res->status = dr.status;
            res->rcode = dr.rcode;
            res->ms = dr.ms;
            res->resp = dr.resp;
            snprintf(res->error, sizeof(res->error), "%s", dr.error);
            switch (dr.status) {
            case DNS_OK:          oc = OUTCOME_OK; break;
            case DNS_ERR_RCODE:
            case DNS_ERR_NODATA:  oc = OUTCOME_DNS_ERROR; break;
            case DNS_ERR_TIMEOUT: oc = OUTCOME_TIMEOUT; break;
            default:              oc = OUTCOME_NET_ERROR; break;
            }
            analytics_record_miss(oc, dr.ms);
            if (dr.status == DNS_OK) cache_store(job->domain, job->type, &dr.resp);   /* failures are never cached */
        }

        memset(&log, 0, sizeof(log));
        logger_fill_time(&log);
        snprintf(log.domain, sizeof(log.domain), "%s", res->domain);
        log.type = res->type;
        log.cache_hit = res->from_cache;
        log.ms = res->ms;
        log.ttl = res->status == DNS_OK ? (long)res->resp.min_ttl : -1;
        summarize(res, log.result, sizeof(log.result));
        logger_append(&log);                       /* a disk failure only flags the History page */

        if (!PostMessageA(job->hwnd, WM_DNS_DONE, 0, (LPARAM)res)) free(res);   /* window already gone */
    } else {
        PostMessageA(job->hwnd, WM_DNS_DONE, 0, 0);
    }
    free(job);
}

static void start_lookup(HWND hwnd)
{
    char raw[300], norm[DNS_MAX_NAME], tname[16];
    int sel;
    uint16_t type;
    Job *job;

    if (InterlockedCompareExchange(&g_busy, 1, 0) != 0) return;          /* one query at a time */

    GetWindowTextA(g_domain, raw, sizeof(raw));
    sel = (int)SendMessageA(g_type, CB_GETCURSEL, 0, 0);
    if (sel == CB_ERR) sel = 0;
    SendMessageA(g_type, CB_GETLBTEXT, (WPARAM)sel, (LPARAM)tname);
    type = dns_type_from_name(tname);

    if (!dns_normalize_domain(raw, norm, sizeof(norm)) || !type) {
        SetWindowTextA(g_status, "Invalid domain. Use letters, digits, '-' and dots (e.g. google.com).");
        InterlockedExchange(&g_busy, 0);
        return;
    }
    job = (Job *)calloc(1, sizeof(*job));
    if (!job) { InterlockedExchange(&g_busy, 0); return; }
    job->hwnd = hwnd;
    job->type = type;
    snprintf(job->domain, sizeof(job->domain), "%s", norm);

    if (g_thread_valid) { plat_thread_join(g_thread); g_thread_valid = 0; }   /* previous one has finished */
    EnableWindow(g_button, FALSE);
    SetWindowTextA(g_status, "Resolving...");
    if (plat_thread_start(&g_thread, worker_proc, job)) {
        g_thread_valid = 1;
    } else {
        free(job);
        EnableWindow(g_button, TRUE);
        SetWindowTextA(g_status, "Could not start worker thread.");
        InterlockedExchange(&g_busy, 0);
    }
}

static void show_result(const LookupResult *r)
{
    char text[8192], srv[64];
    size_t n = 0;

    n += (size_t)snprintf(text + n, sizeof(text) - n, "Domain : %s\r\nType   : %s\r\nSource : ", r->domain, dns_type_name(r->type));
    if (r->from_cache) {
        n += (size_t)snprintf(text + n, sizeof(text) - n, "CACHE HIT (lookup %.4f ms)\r\n", r->ms);
    } else {
        dns_engine_get_server(srv, sizeof(srv));
        n += (size_t)snprintf(text + n, sizeof(text) - n, "UPSTREAM %s (cache miss)\r\n", srv);
        if (r->ms > 0) n += (size_t)snprintf(text + n, sizeof(text) - n, "Time   : %.2f ms\r\n", r->ms);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "Status : %s\r\n", dns_status_text(r->status));
    if (r->error[0]) n += (size_t)snprintf(text + n, sizeof(text) - n, "Detail : %s\r\n", r->error);
    if (r->status == DNS_OK) {
        n += (size_t)snprintf(text + n, sizeof(text) - n, "\r\nAnswers:\r\n");
        for (int i = 0; i < r->resp.count && n < sizeof(text) - 400; i++)
            n += (size_t)snprintf(text + n, sizeof(text) - n, "  %-5s %-48s TTL %u s\r\n",
                                  dns_type_name(r->resp.rec[i].type), r->resp.rec[i].data, r->resp.rec[i].ttl);
    }
    SetWindowTextA(g_result, text);

    summarize(r, text, sizeof(text));
    snprintf(g_last_summary, sizeof(g_last_summary), "%s %s -> %s  (%s, %.2f ms)", r->domain,
             dns_type_name(r->type), text, r->from_cache ? "cache hit" : "upstream", r->ms);
    SetWindowTextA(g_status, r->status == DNS_OK ? "Done." : dns_status_text(r->status));
}

static void apply_server(void)
{
    char buf[80];
    GetWindowTextA(g_srv_edit, buf, sizeof(buf));
    if (dns_engine_set_server(buf)) {
        snprintf(g_srv_msg, sizeof(g_srv_msg), "Upstream DNS server set to %s", buf);
        health_check_now();
    } else {
        snprintf(g_srv_msg, sizeof(g_srv_msg), "Invalid server. Use an IPv4 address, e.g. 8.8.8.8 or 1.1.1.1");
    }
}

/* ================================================================ drawing */

static void text_at(HDC dc, const char *s, int x, int y, COLORREF c, HFONT f)
{
    SetTextColor(dc, c);
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, f);
    TextOutA(dc, x, y, s, (int)strlen(s));
}

static void fill(HDC dc, int l, int t, int r, int b, COLORREF c)
{
    RECT rc = { l, t, r, b };
    HBRUSH br = CreateSolidBrush(c);
    FillRect(dc, &rc, br);
    DeleteObject(br);
}

/* printf-style text helper (removes dozens of snprintf+text_at pairs) */
static void textf(HDC dc, int x, int y, COLORREF c, HFONT f, const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    text_at(dc, buf, x, y, c, f);
}

static void stat_card(HDC dc, int x, int y, const char *title, COLORREF c, const char *fmt, ...)
{
    char buf[64];
    va_list ap;
    fill(dc, x, y, x + 220, y + 100, CARD_COLOR);
    text_at(dc, title, x + 15, y + 14, MUTED, g_font);
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    text_at(dc, buf, x + 15, y + 50, c, g_title);
}

/* Response-time chart from real samples: blue = upstream, green = cache hit, red = timeout/error */
static void draw_chart(HDC dc, int l, int t, int r, int b, const AnalyticsSnapshot *s)
{
    int pl = l + 55, pr = r - 15, pt = t + 15, pb = b - 30, have_prev = 0, step;
    double ymax = 10.0;
    HPEN grid = CreatePen(PS_SOLID, 1, RGB(51, 65, 85));
    HPEN line = CreatePen(PS_SOLID, 2, BLUE);
    HPEN old = (HPEN)SelectObject(dc, grid);

    for (int i = 0; i < s->sample_count; i++)
        if (s->samples[i].kind == SAMPLE_UPSTREAM && s->samples[i].ms > ymax) ymax = s->samples[i].ms;
    ymax *= 1.15;

    for (int g = 0; g <= 4; g++) {
        int y = pb - (pb - pt) * g / 4;
        MoveToEx(dc, pl, y, NULL);
        LineTo(dc, pr, y);
        textf(dc, l + 5, y - 9, MUTED, g_font, "%.0f ms", ymax * g / 4);
    }
    if (s->sample_count == 0) {
        text_at(dc, "No measurements yet - run a lookup.", pl + 20, (pt + pb) / 2 - 10, MUTED, g_font);
    } else {
        step = (pr - pl - 20) / ANALYTICS_SAMPLES;
        if (step < 2) step = 2;
        SelectObject(dc, line);
        for (int i = 0; i < s->sample_count; i++) {
            int x = pl + 10 + i * step;
            const Sample *sm = &s->samples[i];
            if (sm->kind == SAMPLE_UPSTREAM) {
                int y = pb - (int)((pb - pt) * sm->ms / ymax);
                if (have_prev) LineTo(dc, x, y); else MoveToEx(dc, x, y, NULL);
                have_prev = 1;
                fill(dc, x - 3, y - 3, x + 4, y + 4, BLUE);
            } else if (sm->kind == SAMPLE_HIT) {
                fill(dc, x - 3, pb - 8, x + 4, pb - 1, GREEN);
            } else {
                fill(dc, x - 3, pt, x + 4, pt + 7, RED);
            }
        }
        text_at(dc, "Upstream", pl + 10, b - 24, BLUE, g_font);
        text_at(dc, "Cache hit", pl + 110, b - 24, GREEN, g_font);
        text_at(dc, "Timeout / error", pl + 220, b - 24, RED, g_font);
    }
    SelectObject(dc, old);
    DeleteObject(grid);
    DeleteObject(line);
}

static COLORREF health_color(HealthState s) { return s == HEALTH_UP ? GREEN : (s == HEALTH_DOWN ? RED : YELLOW); }
static const char *health_text(HealthState s) { return s == HEALTH_UP ? "ONLINE" : (s == HEALTH_DOWN ? "UNREACHABLE" : "CHECKING..."); }

static void page_dashboard(HDC dc, const AnalyticsSnapshot *s)
{
    HealthSnapshot h;
    char srv[64];
    health_snapshot(&h);
    dns_engine_get_server(srv, sizeof(srv));

    stat_card(dc, 260, 100, "TOTAL DNS QUERIES", BLUE, "%llu", (unsigned long long)s->total);
    stat_card(dc, 500, 100, "CACHE HITS", GREEN, "%llu", (unsigned long long)s->hits);
    stat_card(dc, 740, 100, "CACHE MISSES", YELLOW, "%llu", (unsigned long long)s->misses);
    stat_card(dc, 980, 100, "AVG UPSTREAM TIME", TEXT_COLOR, "%.1f ms", s->avg_ms);

    fill(dc, 260, 225, 930, 540, CARD_COLOR);
    text_at(dc, "RESPONSE TIME (last 60 measurements)", 280, 235, TEXT_COLOR, g_font);
    draw_chart(dc, 270, 260, 920, 535, s);

    fill(dc, 950, 225, 1200, 540, CARD_COLOR);
    text_at(dc, "SERVER STATUS", 970, 235, TEXT_COLOR, g_font);
    textf(dc, 970, 275, health_color(h.state), g_font, "Upstream: %s", health_text(h.state));
    textf(dc, 970, 305, TEXT_COLOR, g_font, "Server: %.30s", srv);
    textf(dc, 970, 335, MUTED, g_font, "Last check: %s", h.last_check[0] ? h.last_check : "-");
    textf(dc, 970, 365, MUTED, g_font, "Latency: %.1f ms", h.last_ms);
    textf(dc, 970, 395, s->timeouts ? YELLOW : MUTED, g_font, "Timeouts: %llu", (unsigned long long)s->timeouts);
    textf(dc, 970, 425, s->errors ? YELLOW : MUTED, g_font, "DNS errors: %llu", (unsigned long long)s->errors);
    textf(dc, 970, 455, GREEN, g_font, "Hit ratio: %.1f %%", s->hit_ratio);
    textf(dc, 970, 485, MUTED, g_font, "Evictions: %llu", (unsigned long long)cache_evictions());

    fill(dc, 260, 560, 1200, 660, CARD_COLOR);
    text_at(dc, "LAST LOOKUP", 280, 570, MUTED, g_font);
    text_at(dc, g_last_summary, 280, 605, TEXT_COLOR, g_font);
}

static void page_cache(HDC dc)
{
    CacheInfo info[CACHE_CAPACITY];
    int n = cache_snapshot(info, CACHE_CAPACITY), y = 190;

    fill(dc, 260, 100, 1200, 650, CARD_COLOR);
    textf(dc, 280, 110, MUTED, g_font, "Entries: %d / %d     Evictions: %llu", n, CACHE_CAPACITY, (unsigned long long)cache_evictions());
    text_at(dc, "LRU #", 280, 150, YELLOW, g_font);
    text_at(dc, "DOMAIN", 370, 150, YELLOW, g_font);
    text_at(dc, "TYPE", 720, 150, YELLOW, g_font);
    text_at(dc, "RECORDS", 810, 150, YELLOW, g_font);
    text_at(dc, "TTL REMAINING / ORIGINAL", 920, 150, YELLOW, g_font);
    if (n == 0) text_at(dc, "Cache is empty. Resolve a domain to populate it.", 280, y, MUTED, g_font);
    for (int i = 0; i < n && y < 630; i++, y += 14) {
        COLORREF c = info[i].ttl_remaining < 10 ? YELLOW : TEXT_COLOR;
        textf(dc, 280, y, c, g_font, "%d%s", info[i].lru_rank, i == 0 ? " MRU" : (i == n - 1 && n > 1 ? " LRU" : ""));
        text_at(dc, info[i].domain, 370, y, c, g_font);
        text_at(dc, dns_type_name(info[i].type), 720, y, c, g_font);
        textf(dc, 810, y, c, g_font, "%d", info[i].count);
        textf(dc, 920, y, c, g_font, "%u s / %u s", info[i].ttl_remaining, info[i].ttl_original);
        y += 4;
    }
}

static void page_analytics(HDC dc, const AnalyticsSnapshot *s)
{
    fill(dc, 260, 100, 1200, 250, CARD_COLOR);
    text_at(dc, "CACHE HIT RATIO", 280, 112, MUTED, g_font);
    textf(dc, 280, 140, GREEN, g_big, "%.1f %%", s->hit_ratio);
    fill(dc, 280, 190, 680, 210, RGB(51, 65, 85));
    fill(dc, 280, 190, 280 + (int)(400 * s->hit_ratio / 100.0), 210, GREEN);
    textf(dc, 280, 218, TEXT_COLOR, g_font, "Hits %llu   Misses %llu   Total %llu   (miss ratio %.1f %%)",
          (unsigned long long)s->hits, (unsigned long long)s->misses, (unsigned long long)s->total, s->miss_ratio);
    textf(dc, 760, 115, TEXT_COLOR, g_font, "Upstream avg: %.2f ms", s->avg_ms);
    textf(dc, 760, 142, TEXT_COLOR, g_font, "Upstream min: %.2f ms", s->min_ms);
    textf(dc, 760, 169, TEXT_COLOR, g_font, "Upstream max: %.2f ms", s->max_ms);
    textf(dc, 760, 196, GREEN, g_font, "Cache lookup avg: %.4f ms", s->avg_cache_ms);
    textf(dc, 760, 223, YELLOW, g_font, "Timeouts: %llu   Errors: %llu", (unsigned long long)s->timeouts, (unsigned long long)s->errors);

    fill(dc, 260, 270, 1200, 650, CARD_COLOR);
    text_at(dc, "RESPONSE TIME HISTORY (measured)", 280, 280, TEXT_COLOR, g_font);
    draw_chart(dc, 270, 305, 1190, 645, s);
}

static void page_history(HDC dc)
{
    LogEntry rows[20];
    int n = logger_recent(rows, 20), y = 145;

    fill(dc, 260, 100, 1200, 650, CARD_COLOR);
    textf(dc, 280, 108, logger_file_ok() ? MUTED : RED, g_font, "%s",
          logger_file_ok() ? logger_path() : "WARNING: log file not writable - history is kept in memory only");
    text_at(dc, "TIME", 280, 140, YELLOW, g_font);
    text_at(dc, "DOMAIN", 410, 140, YELLOW, g_font);
    text_at(dc, "TYPE", 620, 140, YELLOW, g_font);
    text_at(dc, "CACHE", 690, 140, YELLOW, g_font);
    text_at(dc, "MS", 760, 140, YELLOW, g_font);
    text_at(dc, "TTL", 840, 140, YELLOW, g_font);
    text_at(dc, "RESULT", 900, 140, YELLOW, g_font);
    y = 172;
    if (n == 0) text_at(dc, "No queries recorded yet.", 280, y, MUTED, g_font);
    for (int i = 0; i < n; i++, y += 24) {
        COLORREF c = strncmp(rows[i].result, "OK", 2) == 0 ? TEXT_COLOR : YELLOW;
        text_at(dc, rows[i].time, 280, y, c, g_font);
        textf(dc, 410, y, c, g_font, "%.26s", rows[i].domain);
        text_at(dc, dns_type_name(rows[i].type), 620, y, c, g_font);
        text_at(dc, rows[i].cache_hit ? "HIT" : "MISS", 690, y, rows[i].cache_hit ? GREEN : BLUE, g_font);
        textf(dc, 760, y, c, g_font, "%.2f", rows[i].ms);
        if (rows[i].ttl >= 0) textf(dc, 840, y, c, g_font, "%ld", rows[i].ttl); else text_at(dc, "-", 840, y, c, g_font);
        textf(dc, 900, y, c, g_font, "%.36s", rows[i].result);
    }
}

static void page_server(HDC dc)
{
    HealthSnapshot h;
    char srv[64];
    health_snapshot(&h);
    dns_engine_get_server(srv, sizeof(srv));

    textf(dc, 260, 160, g_srv_msg[0] && strncmp(g_srv_msg, "Invalid", 7) == 0 ? RED : MUTED, g_font, "%s", g_srv_msg);
    fill(dc, 260, 190, 1200, 480, CARD_COLOR);
    textf(dc, 285, 205, health_color(h.state), g_big, "%s", health_text(h.state));
    textf(dc, 285, 265, TEXT_COLOR, g_font, "Configured server : %s", srv);
    textf(dc, 285, 295, TEXT_COLOR, g_font, "Last check        : %s", h.last_check[0] ? h.last_check : "-");
    textf(dc, 285, 325, TEXT_COLOR, g_font, "Last success      : %s", h.last_success[0] ? h.last_success : "never");
    textf(dc, 285, 355, TEXT_COLOR, g_font, "Check latency     : %.2f ms", h.last_ms);
    textf(dc, 285, 385, MUTED, g_font, "Result            : %.90s", h.detail[0] ? h.detail : "waiting for first check");
    textf(dc, 285, 415, MUTED, g_font, "Interval          : every %d s (background thread)%s", h.interval_s, h.checking ? "  - checking now..." : "");
    textf(dc, 760, 265, TEXT_COLOR, g_font, "Checks    : %llu", (unsigned long long)h.checks);
    textf(dc, 760, 295, GREEN, g_font, "Successes : %llu", (unsigned long long)h.successes);
    textf(dc, 760, 325, h.failures ? RED : MUTED, g_font, "Failures  : %llu", (unsigned long long)h.failures);
    textf(dc, 760, 355, h.timeouts ? YELLOW : MUTED, g_font, "Timeouts  : %llu", (unsigned long long)h.timeouts);
    textf(dc, 760, 385, h.errors ? YELLOW : MUTED, g_font, "Errors    : %llu", (unsigned long long)h.errors);
    text_at(dc, "Change the server above (IPv4, optional :port) and press APPLY.", 260, 500, MUTED, g_font);
}

static void paint(HWND hwnd, HDC dc)
{
    RECT rc;
    AnalyticsSnapshot s;
    GetClientRect(hwnd, &rc);

    fill(dc, 0, 0, rc.right, rc.bottom, BG_COLOR);
    fill(dc, 0, 0, 230, rc.bottom, SIDE_COLOR);
    text_at(dc, "DNS RESOLVER", 25, 30, GREEN, g_title);
    for (int i = 0; i < PAGE_COUNT; i++) {
        if (i == g_page) fill(dc, 0, 100 + i * 45 - 8, 230, 100 + i * 45 + 30, CARD_COLOR);
        text_at(dc, PAGE_NAMES[i], 25, 100 + i * 45, i == g_page ? GREEN : TEXT_COLOR, g_font);
    }
    text_at(dc, "DNS INTELLIGENCE MONITOR", 260, 25, TEXT_COLOR, g_title);
    text_at(dc, PAGE_NAMES[g_page], 260, 58, MUTED, g_font);

    analytics_snapshot(&s);
    switch (g_page) {
    case PAGE_DASH:      page_dashboard(dc, &s); break;
    case PAGE_CACHE:     page_cache(dc); break;
    case PAGE_ANALYTICS: page_analytics(dc, &s); break;
    case PAGE_HISTORY:   page_history(dc); break;
    case PAGE_SERVER:    page_server(dc); break;
    default: break;
    }
}

/* ================================================================ window */

static HFONT make_font(int height, int weight, const char *face, int fixed)
{
    return CreateFontA(height, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, fixed ? FIXED_PITCH : DEFAULT_PITCH, face);
}

static HWND make_control(HWND parent, const char *cls, const char *text, DWORD style,
                         int x, int y, int w, int h, int id, HFONT font)
{
    HWND c = CreateWindowA(cls, text, WS_CHILD | style, x, y, w, h, parent, (HMENU)(INT_PTR)id, NULL, NULL);
    SendMessageA(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

static void show_page_controls(void)
{
    int lookup = g_page == PAGE_LOOKUP, cache = g_page == PAGE_CACHE, server = g_page == PAGE_SERVER;
    HWND lk[] = { g_domain, g_type, g_button, g_result, g_status };
    for (int i = 0; i < 5; i++) ShowWindow(lk[i], lookup ? SW_SHOW : SW_HIDE);
    ShowWindow(g_clear, cache ? SW_SHOW : SW_HIDE);
    ShowWindow(g_srv_edit, server ? SW_SHOW : SW_HIDE);
    ShowWindow(g_srv_apply, server ? SW_SHOW : SW_HIDE);
    ShowWindow(g_check_now, server ? SW_SHOW : SW_HIDE);
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        char srv[64];
        g_font = make_font(18, FW_NORMAL, "Segoe UI", 0);
        g_title = make_font(23, FW_BOLD, "Segoe UI", 0);
        g_big = make_font(40, FW_BOLD, "Segoe UI", 0);
        g_mono = make_font(17, FW_NORMAL, "Consolas", 1);
        g_edit_brush = CreateSolidBrush(CARD_COLOR);

        g_domain = make_control(hwnd, "EDIT", "google.com", WS_BORDER | ES_AUTOHSCROLL, 260, 110, 380, 32, ID_DOMAIN, g_font);
        g_type = make_control(hwnd, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL, 660, 110, 110, 200, ID_TYPE, g_font);
        { const char *t[] = { "A", "AAAA", "MX", "NS" };
          for (int i = 0; i < 4; i++) SendMessageA(g_type, CB_ADDSTRING, 0, (LPARAM)t[i]); }
        SendMessageA(g_type, CB_SETCURSEL, 0, 0);
        g_button = make_control(hwnd, "BUTTON", "RESOLVE", BS_DEFPUSHBUTTON, 790, 110, 150, 32, ID_LOOKUP, g_font);
        g_status = make_control(hwnd, "STATIC", "Ready.", 0, 260, 155, 940, 24, ID_STATUS, g_font);
        g_result = make_control(hwnd, "EDIT", "", WS_BORDER | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
                                260, 190, 940, 450, ID_RESULT, g_mono);
        g_clear = make_control(hwnd, "BUTTON", "CLEAR CACHE", BS_PUSHBUTTON, 1050, 60, 150, 30, ID_CLEARCACHE, g_font);

        dns_engine_get_server(srv, sizeof(srv));
        g_srv_edit = make_control(hwnd, "EDIT", srv, WS_BORDER | ES_AUTOHSCROLL, 260, 110, 260, 32, ID_SERVER_EDIT, g_font);
        g_srv_apply = make_control(hwnd, "BUTTON", "APPLY", BS_PUSHBUTTON, 540, 110, 120, 32, ID_SERVER_APPLY, g_font);
        g_check_now = make_control(hwnd, "BUTTON", "CHECK NOW", BS_PUSHBUTTON, 680, 110, 140, 32, ID_CHECK_NOW, g_font);
        SendMessageA(g_domain, EM_SETLIMITTEXT, 253, 0);
        SendMessageA(g_srv_edit, EM_SETLIMITTEXT, 60, 0);
        show_page_controls();
        SetTimer(hwnd, TIMER_REFRESH, 1000, NULL);
        return 0;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORLISTBOX:
        SetTextColor((HDC)wp, TEXT_COLOR);
        SetBkColor((HDC)wp, CARD_COLOR);
        return (LRESULT)g_edit_brush;

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_LOOKUP:       start_lookup(hwnd); break;
        case ID_CLEARCACHE:   cache_clear(); break;
        case ID_SERVER_APPLY: apply_server(); break;
        case ID_CHECK_NOW:    health_check_now(); break;
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_DNS_DONE: {
        LookupResult *r = (LookupResult *)lp;
        if (r) { show_result(r); free(r); } else SetWindowTextA(g_status, "Out of memory.");
        EnableWindow(g_button, TRUE);
        InterlockedExchange(&g_busy, 0);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        int x = LOWORD(lp), y = HIWORD(lp);
        for (int i = 0; x < 230 && i < PAGE_COUNT; i++)
            if (y >= 100 + i * 45 - 8 && y < 100 + i * 45 + 30) {
                g_page = i;
                show_page_controls();
                InvalidateRect(hwnd, NULL, TRUE);
                if (i == PAGE_LOOKUP) SetFocus(g_domain);
                break;
            }
        return 0;
    }
    case WM_TIMER:
        if (g_page != PAGE_LOOKUP) InvalidateRect(hwnd, NULL, FALSE);   /* live TTLs, stats, health */
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {                                                    /* double-buffered: no flicker */
        PAINTSTRUCT ps;
        RECT rc;
        HDC dc = BeginPaint(hwnd, &ps), mem;
        HBITMAP bmp;
        HGDIOBJ old;
        GetClientRect(hwnd, &rc);
        mem = CreateCompatibleDC(dc);
        bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        old = SelectObject(mem, bmp);
        paint(hwnd, mem);
        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DESTROY:
        KillTimer(hwnd, TIMER_REFRESH);
        if (g_thread_valid) { plat_thread_join(g_thread); g_thread_valid = 0; }   /* finish in-flight query */
        health_stop();
        DeleteObject(g_font); DeleteObject(g_title); DeleteObject(g_big); DeleteObject(g_mono);
        DeleteObject(g_edit_brush);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    WNDCLASSA wc = { 0 };
    RECT rc = { 0, 0, 1240, 690 };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    HWND hwnd;
    MSG m;
    (void)prev; (void)cmd;

    if (!dns_engine_init()) {
        MessageBoxA(NULL, "Winsock initialization failed.", "Mini DNS", MB_ICONERROR);
        return 1;
    }
    cache_init(CACHE_CAPACITY);
    analytics_init();
    logger_init(NULL);                       /* failure is non-fatal: History page shows a warning */

    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.lpszClassName = "DNSDashboard";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    if (!RegisterClassA(&wc)) return 1;
    AdjustWindowRect(&rc, style, FALSE);
    hwnd = CreateWindowExA(0, wc.lpszClassName, "Mini DNS Resolution System", style, CW_USEDEFAULT, CW_USEDEFAULT,
                           rc.right - rc.left, rc.bottom - rc.top, NULL, NULL, inst, NULL);
    if (!hwnd) return 1;
    health_start(HEALTH_DEFAULT_INTERVAL_S);
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    while (GetMessageA(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
    logger_shutdown();
    analytics_shutdown();
    cache_shutdown();
    dns_engine_cleanup();
    return (int)m.wParam;
}
