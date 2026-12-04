#include "platform.h"
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winerror.h>
#endif

typedef struct { PThreadFn fn; void *arg; } Tramp;

#ifdef _WIN32
static DWORD WINAPI tramp_proc(LPVOID p)
{
    Tramp t = *(Tramp *)p;
    free(p);
    t.fn(t.arg);
    return 0;
}

uint64_t platform_tick_ms(void) { return (uint64_t)GetTickCount(); }

double platform_now_ms(void)
{
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart * 1000.0 / (double)freq.QuadPart;
}

void platform_sleep_ms(unsigned ms) { Sleep(ms); }
int platform_localtime(time_t t, struct tm *out)
{
    static CRITICAL_SECTION lock;
    static volatile LONG lock_ready = 0;
    struct tm *converted;
    if (InterlockedCompareExchange(&lock_ready, 1, 0) == 0) {
        InitializeCriticalSection(&lock);
        lock_ready = 2;
    }
    while (lock_ready == 1) Sleep(0);
    EnterCriticalSection(&lock);
    converted = localtime(&t);
    if (converted) memcpy(out, converted, sizeof(*out));
    LeaveCriticalSection(&lock);
    return converted != NULL;
}

int  plat_net_init(void) { WSADATA w; return WSAStartup(MAKEWORD(2, 2), &w) == 0; }
void plat_net_cleanup(void) { WSACleanup(); }
void plat_set_recv_timeout(SOCKET s, unsigned ms)
{
    DWORD d = ms;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&d, sizeof(d));
}
int plat_last_net_error(void) { return WSAGetLastError(); }
int plat_is_timeout(int e) { return e == WSAETIMEDOUT; }

int plat_thread_start(PThread *t, PThreadFn fn, void *arg)
{
    Tramp *tr = (Tramp *)malloc(sizeof(*tr));
    if (!tr) return 0;
    tr->fn = fn; tr->arg = arg;
    *t = CreateThread(NULL, 0, tramp_proc, tr, 0, NULL);
    if (!*t) { free(tr); return 0; }
    return 1;
}
void plat_thread_join(PThread t)
{
    if (!t) return;
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
}

int platform_exe_dir(char *out, size_t size)
{
    DWORD n = GetModuleFileNameA(NULL, out, (DWORD)size);
    char *p;
    if (n == 0 || n >= size) return 0;
    p = strrchr(out, '\\');
    if (!p) return 0;
    *p = '\0';
    return 1;
}
int platform_mkdir(const char *path)
{
    if (CreateDirectoryA(path, NULL)) return 1;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}
#else
static void *tramp_proc(void *p)
{
    Tramp t = *(Tramp *)p;
    free(p);
    t.fn(t.arg);
    return NULL;
}

uint64_t platform_tick_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}
double platform_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}
void platform_sleep_ms(unsigned ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}
int platform_localtime(time_t t, struct tm *out) { return localtime_r(&t, out) != NULL; }

int  plat_net_init(void) { return 1; }
void plat_net_cleanup(void) {}
void plat_set_recv_timeout(SOCKET s, unsigned ms)
{
    struct timeval tv;
    tv.tv_sec = (time_t)(ms / 1000);
    tv.tv_usec = (suseconds_t)(ms % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
}
int plat_last_net_error(void) { return errno; }
int plat_is_timeout(int e) { return e == EAGAIN || e == EWOULDBLOCK || e == ETIMEDOUT; }

int plat_thread_start(PThread *t, PThreadFn fn, void *arg)
{
    Tramp *tr = (Tramp *)malloc(sizeof(*tr));
    if (!tr) return 0;
    tr->fn = fn; tr->arg = arg;
    if (pthread_create(t, NULL, tramp_proc, tr) != 0) { free(tr); return 0; }
    return 1;
}
void plat_thread_join(PThread t) { pthread_join(t, NULL); }

int platform_exe_dir(char *out, size_t size)
{
    (void)size;
    return getcwd(out, size) != NULL;
}
int platform_mkdir(const char *path)
{
    struct stat st;
    if (mkdir(path, 0755) == 0) return 1;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}
#endif
