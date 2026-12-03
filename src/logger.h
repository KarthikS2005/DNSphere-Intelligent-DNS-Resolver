/* logger.h - query history: CSV file (data/query_logs.csv) + bounded in-memory list. */
#ifndef LOGGER_H
#define LOGGER_H

#include <stddef.h>
#include <stdint.h>

#define LOG_HISTORY_MAX 200

typedef struct {
    char     time[24];        /* "YYYY-MM-DD HH:MM:SS" */
    char     domain[256];
    uint16_t type;            /* DNS_TYPE_* */
    char     result[200];     /* "OK: 1.2.3.4" or error text */
    int      cache_hit;       /* 1 = HIT, 0 = MISS */
    double   ms;
    long     ttl;             /* seconds, -1 when not available */
} LogEntry;

/* path == NULL -> "<exe folder>/data/query_logs.csv". Creates the folder, loads
 * the newest LOG_HISTORY_MAX rows of an existing file. Returns 1 if the file is usable. */
int  logger_init(const char *path);
void logger_shutdown(void);

void logger_fill_time(LogEntry *e);                 /* stamps the current local time */
int  logger_append(const LogEntry *e);              /* always stored in memory; 1 if also written to disk */
int  logger_recent(LogEntry *out, int max);         /* newest first, returns count */
int  logger_file_ok(void);                          /* 0 after a write failure */
const char *logger_path(void);

/* exposed for unit tests */
size_t csv_escape(const char *in, char *out, size_t out_size);
int    csv_parse_line(char *line, char **fields, int max_fields);   /* in-place; returns field count */

#endif
