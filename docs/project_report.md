# Project Report — Mini DNS Resolution System with Caching and Query Response Time Analysis

**Language:** C (C11) · **Platform:** Windows · **Compiler:** MinGW-w64 GCC · **API:** Winsock2 (UDP/53), Win32, GDI

## 1. Objective
Build a DNS resolver that sends real DNS packets, parses real answers, caches them with TTL + LRU, measures performance, logs history, monitors the upstream server and presents everything in a native Windows dashboard. No simulated records and no `gethostbyname`/`getaddrinfo`.

## 2. System architecture
```mermaid
flowchart TD
    GUI[Win32 GUI - main.c<br/>Dashboard · Lookup · Cache · Analytics · History · Server]
    GUI -- Resolve click --> W[Worker thread]
    W -- hit? --> C[(DNS Cache<br/>TTL + LRU)]
    W -- miss --> E[DNS Engine<br/>UDP / Winsock]
    E <--> P[dns_protocol<br/>build / parse]
    E <--> U[(Upstream DNS<br/>8.8.8.8:53)]
    W --> A[Analytics]
    W --> L[Logger -> data/query_logs.csv]
    W -- WM_APP+1 --> GUI
    H[Health thread<br/>every 30 s] --> E
    H --> GUI
```

## 3. Request / response workflow
```mermaid
sequenceDiagram
    participant UI as GUI thread
    participant W as Worker thread
    participant C as Cache
    participant N as Engine (UDP)
    participant S as DNS server
    UI->>UI: validate + normalize domain
    UI->>W: start job (UI button disabled)
    W->>C: lookup(domain,type)
    alt unexpired entry
        C-->>W: HIT (TTL reduced to remaining)
    else miss / expired
        W->>N: dns_resolve()
        N->>S: UDP query (ID, RD=1)
        S-->>N: UDP response
        N->>N: check source, ID, flags, question, bounds
        N-->>W: parsed records / error
        W->>C: store (only successful, TTL>0)
    end
    W->>W: analytics + CSV log
    W-->>UI: PostMessage(WM_APP+1, result)
    UI->>UI: show answer, re-enable button
```

## 4. Module overview
| Module | Responsibility |
|---|---|
| `dns_protocol` | Domain validation/normalization; query packet builder; response parser (compression with hop limit, bounds checks, A/AAAA/NS/MX/CNAME, RCODE, TC, ID/question verification) |
| `dns_engine` | UDP socket, timeout + retry, source-endpoint and ID validation, `QueryPerformanceCounter` timing, runtime server/timeout config |
| `dns_cache` | Key = normalized domain + type; TTL via monotonic tick count; LRU counter; eviction when full; `CRITICAL_SECTION` |
| `analytics` | Totals, hit/miss ratio, avg/min/max upstream time, cache-lookup time, timeouts, errors, 60-sample ring buffer |
| `logger` | CSV append with escaping and formula-injection guard; reload on start; bounded in-memory history; failure tolerant |
| `health_monitor` | Background thread, periodic + on-demand checks, independent of cache/analytics |
| `platform` | Clocks, locks, threads, socket glue (Windows; POSIX branch only for portable testing) |
| `main` | GUI, worker thread, message passing, GDI chart/pages |

## 5. Key design decisions
* **Statistics definitions:** *miss* = lookup that needed an upstream query. Upstream response time is recorded only when a reply arrived (OK or DNS error); timeouts/socket errors are counted separately and never skew the average. Cache-hit lookup time is tracked separately.
* **Cache correctness:** failed answers, empty answers and TTL 0 are never cached. Returned TTLs are reduced to the remaining lifetime. Expired entries are removed on access or reused on insert.
* **Security/robustness:** every offset/length is bounds-checked; compression pointers are limited (loop guard); replies from other endpoints and with wrong IDs are ignored; TC replies are reported, not parsed as complete; CSV fields neutralize `= + - @` prefixes.
* **GUI thread safety:** controls are touched only by the UI thread; worker results are heap-allocated and handed over with `PostMessage` (freed if the window is already gone); closing the window joins the worker and health threads.

## 6. Code cleanup performed (duplicate / redundant code)
| Before | After |
|---|---|
| Uploaded package: empty `dns_engine.c/.h`; a `build/` folder with stale, unrelated files (second `dns_cache.c`, `dns_client.c`, `dns_server.c`, `cache_manager.c`, `performance.c`, `analytics.c`, old `.exe`s) | Removed; one module per responsibility under `src/` |
| Three copies of the `CreateFont` call, repeated `CreateWindow`+`WM_SETFONT` blocks | `make_font()`, `make_control()` |
| ~40 `snprintf` + `text_at` pairs, separate card/placeholder helpers | `textf()`, `stat_card()` |
| Hard-coded Winsock/QPC/atomic calls in the engine | One `platform` layer (also made the engine testable) |
| Two separate "dashboard" and "analytics" chart implementations | Single `draw_chart()` |
| Separate Makefile + batch + notes | `build.bat` (Windows) and `run_tests.sh` (offline tests) |
| Unused variables / unnecessary casts in tests | Removed; build is warning-free with `-Wall -Wextra` |

## 7. Test plan and results

### 7.1 Automated, offline (executed during development)
Compiler warnings: none (`-Wall -Wextra`, MinGW cross-compile and native GCC). Sanitizers: AddressSanitizer + UBSan clean.

| ID | Area | Case | Result |
|---|---|---|---|
| U1 | Validation | `"  Google.COM. "` → `google.com`; empty, `bad..domain`, `-bad.com`, space, `.com` rejected | ✅ pass |
| U2 | Parser | CNAME + A response with compression pointers → 2 records, TTLs 60/300, min TTL 60 | ✅ pass |
| U3 | Parser | AAAA formatting with zero-run compression (`2607:f8b0:4004:80c::200e`) | ✅ pass |
| U4 | Parser | MX → `"10 mail.a"` | ✅ pass |
| U5 | Parser | NXDOMAIN → `DNS_ERR_RCODE`, TC flag → `DNS_ERR_TRUNCATED` | ✅ pass |
| U6 | Parser | Self-referencing compression pointer → `DNS_ERR_MALFORMED` (no hang) | ✅ pass |
| U7 | Parser | Wrong ID, short packet, cut-off packet | ✅ pass |
| U8 | Fuzz | 20 000 randomly corrupted/truncated packets, no crash / over-read | ✅ pass |
| U9 | Cache | First lookup miss; second hit; domain normalised; type is part of key | ✅ pass |
| U10 | Cache | TTL decays; entry expires after TTL (simulated clock) | ✅ pass |
| U11 | Cache | Capacity 3: touching `a` then inserting `d` evicts `b` (LRU); eviction counter = 1 | ✅ pass |
| U12 | Cache | TTL 0 / empty responses never cached | ✅ pass |
| U13 | Analytics | Zero queries → no division by zero; 2 upstream + 1 hit + 1 timeout + 1 DNS error → hit 20 %, miss 80 %, avg 30, min 20, max 40 ms | ✅ pass |
| U14 | Analytics | History bounded to 60 samples | ✅ pass |
| U15 | Logger | Escaping of `,` `"` `=`; parse round trip; write → restart → reload; 300 rows bounded; unwritable path returns failure without crashing | ✅ pass |
| E1 | Engine (mock server, real UDP) | Valid answer, TTL, timing | ✅ pass |
| E2 | Engine | Wrong-ID packet followed by correct one → accepted | ✅ pass |
| E3 | Engine | NXDOMAIN, NODATA, truncated, malformed reply handled | ✅ pass |
| E4 | Engine | Silent server → TIMEOUT after exactly 2 attempts; reply from wrong port ignored | ✅ pass |
| E5 | Engine | Invalid domain/type sends **no** packet; bad server strings rejected | ✅ pass |
| E6 | Engine | Closed port → no hang / crash | ✅ pass |
| E7 | Health | Check → UP with latency; server silent → DOWN with timeout counted; queries unaffected; clean stop | ✅ pass |

Totals: `unit_tests` 63 checks, `engine_test` 24 checks — **0 failures**.

### 7.2 Manual tests to perform on Windows (record your own observations)
These need a Windows desktop and internet, so they were **not** executed in the development sandbox. Fill the last column when you run them (and add screenshots to `docs/screenshots/`).

| ID | Test | Expected | Observed |
|---|---|---|---|
| M1 | `dns_test.exe` google.com A/AAAA/MX/NS | real records, ms timings | |
| M2 | `dns_test.exe` www.github.com A | CNAME + A shown | |
| M3 | Non-existent domain | `NXDOMAIN` message | |
| M4 | Invalid input `bad..domain` | rejected, no network traffic | |
| M5 | Set server to an unreachable IP (e.g. `10.255.255.1`) | Timeout message; Server Monitor → UNREACHABLE | |
| M6 | GUI stays responsive while a query is in flight (drag window) | no freeze | |
| M7 | Double-click RESOLVE rapidly | only one query runs | |
| M8 | Resolve same name twice | second shows CACHE HIT, microsecond lookup | |
| M9 | Wait past TTL, resolve again | upstream query again | |
| M10 | Fill >32 distinct names | oldest-used entries evicted, Evictions counter rises | |
| M11 | Close window during a query | exits cleanly, no crash | |
| M12 | Run app from a read-only folder | History shows red warning, app works | |

### 7.3 Cache hit vs upstream performance (to measure on your network)
Resolve 10 different domains, then repeat each. Read **Analytics**: *Upstream avg* (typically tens of ms) vs *Cache lookup avg* (typically a few microseconds). Record: upstream avg ____ ms, cache avg ____ ms, speed-up ____×.

## 8. Known limitations
UDP only (truncated replies are reported, not retried over TCP); IPv4 transport only; CNAME chains are shown but not chased when the server omits the target; no negative caching; settings are not persisted; fixed-size window layout.

## 9. Conclusion
All nine phases of the plan are implemented. The protocol, cache, analytics, logger, engine and health monitor are verified by automated tests (including a real-socket mock-server suite and sanitizer runs); the Windows GUI compiles warning-free and follows the same tested modules, with the manual checklist above to complete the acceptance testing on a Windows machine.
