# 🌐 Mini DNS Resolution System

> A real DNS resolver written in **C** for **Windows** — hand-built DNS packets over **Winsock UDP**, a **TTL + LRU cache**, live **performance analytics**, **CSV query history**, **server health monitoring**, and a native **Win32/GDI dashboard**.

No `gethostbyname()` / `getaddrinfo()`, no simulated records: every answer comes from a real UDP packet exchange with an upstream DNS server (default **8.8.8.8:53**).

---

## ✨ Features

| | Feature | Details |
|---|---|---|
| 📦 | **Real DNS packets** | Query builder + parser written from scratch (name compression, pointer-loop protection, bounds checks) |
| 🔎 | **Record types** | `A`, `AAAA`, `MX`, `NS` (+ `CNAME` chains are followed and shown) |
| ⚡ | **Smart cache** | Key = domain + record type · TTL expiry (`GetTickCount64`) · **LRU eviction** · thread-safe (`CRITICAL_SECTION`) |
| 📊 | **Analytics** | Total / hits / misses · hit & miss ratio · avg / min / max upstream time · cache-lookup time · timeouts · errors · 60-sample history |
| 📈 | **Live chart** | GDI response-time chart drawn only from real measurements |
| 🧾 | **Query history** | Every lookup appended to `data/query_logs.csv` (safe CSV escaping, survives restarts, bounded in-memory view) |
| 🩺 | **Health monitor** | Background thread checks the upstream server every 30 s: status, latency, last success, failure / timeout counters |
| ⚙️ | **Configurable server** | Change the upstream DNS server at runtime from the GUI (`1.1.1.1`, `192.168.1.1`, `127.0.0.1:5353` …) |
| 🧵 | **Responsive GUI** | Lookups run on a worker thread and report back with `WM_APP + 1` — the window never freezes |
| 🛡️ | **Safe by design** | Transaction-ID + source-address validation, TC (truncated) handling, malformed-packet rejection, failed results are never cached, log-file errors never crash the resolver |

---

## 📋 Requirements

| Requirement | Version / Notes |
|---|---|
| 🪟 **Operating system** | Windows 7 or newer (Windows 10/11 recommended) |
| 🛠️ **Compiler** | **MinGW-w64 GCC** (e.g. via [MSYS2](https://www.msys2.org/) or [WinLibs](https://winlibs.com/)) — GCC 8+ |
| 🌍 **Network** | Outbound **UDP port 53** to your DNS server (some corporate / campus / hotel networks block it — see Troubleshooting) |
| 🔗 **Libraries** | Nothing to install: `ws2_32`, `gdi32`, `user32` ship with Windows / MinGW |
| 🐧 *(optional)* **Linux / macOS / WSL** | Only to run the offline test-suite (`gcc` + `pthread`); the GUI itself is Windows-only |

### Installing the compiler (one time)

1. Install **MSYS2** from <https://www.msys2.org/>.
2. Open **MSYS2 UCRT64** and run:
   ```bash
   pacman -S --needed mingw-w64-ucrt-x86_64-gcc
   ```
3. Add `C:\msys64\ucrt64\bin` to your Windows **PATH**.
4. Verify in PowerShell: `gcc --version`

---

## 🔨 How to Build

Open **PowerShell** (or CMD) in the project folder and run:

```powershell
.\build.bat
```

This creates four programs in the project folder:

| Output | Purpose |
|---|---|
| `dns_dashboard.exe` | 🖥️ The GUI application |
| `dns_test.exe` | 🌍 Real-network DNS test (A / AAAA / MX / NS, CNAME, NXDOMAIN, invalid input) |
| `unit_tests.exe` | 🧪 Parser · fuzz · cache (TTL + LRU) · analytics · CSV logger tests |
| `engine_test.exe` | 🔌 UDP engine + health monitor tested against a local mock DNS server |

<details>
<summary>🔧 Manual compile commands (what <code>build.bat</code> does)</summary>

```powershell
gcc -Isrc src\main.c src\dns_protocol.c src\dns_engine.c src\dns_cache.c src\analytics.c src\logger.c src\health_monitor.c src\platform.c -o dns_dashboard.exe -mwindows -lws2_32 -lgdi32 -luser32

gcc -Isrc tests\dns_test.c src\dns_protocol.c src\dns_engine.c src\dns_cache.c src\analytics.c src\logger.c src\health_monitor.c src\platform.c -o dns_test.exe -lws2_32
```

(`unit_tests.c` and `engine_test.c` are built the same way as `dns_test.c`.)
</details>

---

## ▶️ How to Run

### 1️⃣ Check the resolver from the console first (recommended)

```powershell
.\dns_test.exe              # uses 8.8.8.8
.\dns_test.exe 1.1.1.1      # use another DNS server
```

You should see real answers, TTLs and response times for `google.com` (A, AAAA, MX, NS), a CNAME chain (`www.github.com`), an `NXDOMAIN`, and a rejected invalid name.

### 2️⃣ Launch the dashboard

```powershell
.\dns_dashboard.exe
```

### 3️⃣ Suggested demo (≈ 2 minutes)

1. 🔍 **DNS Lookup** → type `google.com`, choose **A**, press **RESOLVE** → real answer + upstream time.
2. ⚡ Press **RESOLVE** again → **CACHE HIT** (microseconds instead of milliseconds).
3. 🔁 Query **AAAA**, **MX**, **NS** → each type is its own cache entry.
4. 🗄️ **Cache Manager** → entries, TTL remaining (counting down), LRU order (MRU / LRU markers). **CLEAR CACHE** empties it.
5. 📊 **Analytics** → hit ratio bar, avg / min / max, timeouts, response-time chart.
6. 🧾 **Query History** → recent lookups (also saved in `data\query_logs.csv`).
7. 🩺 **Server Monitor** → latest health check; change the server and press **APPLY**, or **CHECK NOW**.

### 🗺️ Dashboard pages

| Page | What it shows |
|---|---|
| **Dashboard** | Total queries, hits, misses, avg upstream time, live chart, server status |
| **DNS Lookup** | Domain box, record-type selector, full answer text (type, data, TTL) |
| **Cache Manager** | Cached domains, record types, TTL remaining / original, LRU rank |
| **Analytics** | Hit ratio, miss ratio, avg/min/max, cache-lookup time, timeouts, errors, chart |
| **Query History** | Time · domain · type · HIT/MISS · ms · TTL · result |
| **Server Monitor** | ONLINE / UNREACHABLE, last check, last success, latency, counters, server settings |

---

## 🧪 Testing

```powershell
.\build.bat test          # builds and runs the offline tests
```

or on Linux / macOS / WSL:

```bash
sh run_tests.sh
```

| Suite | Checks | Needs internet? |
|---|---|---|
| `unit_tests` | 63 — domain validation, packet build/parse (CNAME, AAAA, MX, compression, NXDOMAIN, truncation, pointer loops), 20 000-case fuzz, cache TTL + LRU + key separation, analytics math, CSV escape / reload / write-failure | ❌ |
| `engine_test` | 24 — real UDP sockets vs. a local mock server: success, wrong transaction-ID, spoofed source, NXDOMAIN, no-data, truncated, garbage, timeouts + retries, invalid input, bad server config, health monitor up/down | ❌ |
| `dns_test` | real queries to the configured DNS server | ✅ |

The offline suites also pass under **AddressSanitizer + UBSan**. Full test cases and results: [`docs/project_report.md`](docs/project_report.md).

---

## 📁 Project Structure

```text
Mini_DNS_Project/
├── src/
│   ├── main.c              🖥️ Win32/GDI GUI, worker thread, chart, pages
│   ├── dns_protocol.c/h    📦 query builder, response parser, domain validation
│   ├── dns_engine.c/h      🔌 UDP resolver (timeout, retry, ID + source checks, timing)
│   ├── dns_cache.c/h       ⚡ TTL cache + LRU eviction (thread-safe)
│   ├── analytics.c/h       📊 counters, averages, bounded sample history
│   ├── logger.c/h          🧾 CSV logging + in-memory history
│   ├── health_monitor.c/h  🩺 background upstream health checks
│   └── platform.c/h        🧰 clocks, locks, threads, sockets glue (Windows + POSIX for tests)
├── tests/
│   ├── dns_test.c          🌍 real-network console test
│   ├── unit_tests.c        🧪 offline unit + fuzz tests
│   └── engine_test.c       🔌 engine + health monitor vs. mock server
├── data/                   🗂️ query_logs.csv is created here at runtime
├── docs/
│   └── project_report.md   📝 report, diagrams, test cases and results
├── build.bat               🔨 Windows build (+ `build.bat test`)
├── run_tests.sh            🐧 offline tests on Linux / macOS / WSL
└── README.md
```

### 🏗️ Architecture

```text
┌──────────────────────── Win32 GUI (main.c) ─────────────────────────┐
│ Dashboard │ Lookup │ Cache │ Analytics │ History │ Server Monitor    │
└───────────────┬───────────────────────────────────┬──────────────────┘
        WM_APP+1 │ worker thread                     │ health thread (every 30 s)
                ▼                                    ▼
        ┌───────────────┐   miss   ┌──────────────────────────────┐
        │  DNS Cache    │ ───────► │  DNS Engine (UDP, Winsock)   │ ──► 8.8.8.8:53
        │  TTL + LRU    │ ◄─store─ │  build → send → validate →   │
        └───────────────┘          │  parse (dns_protocol)        │
                │                  └──────────────────────────────┘
                ▼
        ┌───────────────┐   ┌──────────────────────┐
        │  Analytics    │   │  Logger → data/*.csv │
        └───────────────┘   └──────────────────────┘
```

---

## 🧯 Troubleshooting

| Problem | Fix |
|---|---|
| ⏱️ **"Timeout (no response from DNS server)"** | Your network may block UDP/53 to public resolvers. Use your router / ISP DNS (`ipconfig /all`) in **Server Monitor → APPLY**, or `dns_test.exe <ip>`. |
| ❌ `gcc` is not recognized | Add the MinGW `bin` folder to **PATH**, then reopen the terminal. |
| 📄 CSV not created | The app creates `data\` next to the executable; run it from a writable folder. The History page shows a red warning if writing fails (the app keeps working). |
| ✋ **TRUNCATED** response | UDP reply exceeded its size; TCP fallback is on the roadmap (below). |
| 🔴 Server Monitor says UNREACHABLE | Same causes as timeouts; resolving still works from cache for already-known names. |

> ℹ️ A successful DNS answer only proves a name resolves — it does **not** prove that the website itself is reachable.

---

## 🚀 Future Enhancements

- 🔁 **TCP fallback** for truncated (TC) responses, plus **EDNS0** for larger UDP replies
- 🔐 **DNS over HTTPS / TLS** and **DNSSEC** validation
- 🚫 **Negative caching** (RFC 2308) for NXDOMAIN / NODATA using SOA minimum TTL
- 🧬 More record types: `TXT`, `SOA`, `PTR`, `SRV`, `CAA`; full CNAME-chain resolution when the server omits the target
- 🌍 **IPv6 transport** and multiple upstream servers with automatic **failover** / fastest-server selection
- 💾 **Persistent cache** and settings (server, cache size, TTL cap) saved between runs
- ⌨️ UX: press **Enter** to resolve, resizable / DPI-aware layout, light theme, copy-to-clipboard, batch lookups from a file
- 📤 Export history/analytics to CSV/PNG, history search & filters, sortable cache table, manual cache entry deletion
- 🔔 Alerts when the server goes down (tray notification), configurable health-check interval and domain
- 🔄 **Prefetching** of entries about to expire, and serve-stale (RFC 8767) when upstream is down
- 🧪 CI pipeline (GitHub Actions) running the offline tests on every push, and a GUI test harness
- 🛰️ Run as a small **local DNS forwarder/server** (listen on UDP/53 for other devices)

---

## 📜 License / Credits

Educational project demonstrating DNS at packet level: C, Winsock2, Win32 API, GDI.
