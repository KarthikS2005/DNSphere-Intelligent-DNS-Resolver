/* platform.h - small portability layer.
 * The application targets Windows (Winsock2 / Win32). The POSIX branch exists only so the
 * resolver logic, cache, logger and health monitor can be unit-tested on Linux/macOS.
 * Include this header BEFORE any other header that pulls in <windows.h>. */
#ifndef PLATFORM_H
#define PLATFORM_H

#include <stdint.h>
#include <stddef.h>
#include <time.h>

#ifdef _WIN32
  #ifndef _WIN32_WINNT
  #define _WIN32_WINNT 0x0601
  #endif
  #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
  #endif
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <windows.h>
  typedef CRITICAL_SECTION PLock;
  #define plock_init(l)    InitializeCriticalSection(l)
  #define plock_destroy(l) DeleteCriticalSection(l)
  #define plock_enter(l)   EnterCriticalSection(l)
  #define plock_leave(l)   LeaveCriticalSection(l)
  typedef int plat_socklen_t;
  #define plat_close_socket closesocket
  #define PLAT_PATH_SEP '\\'
  typedef HANDLE PThread;
#else
  #define _GNU_SOURCE
  #include <pthread.h>
  #include <unistd.h>
  #include <errno.h>
  #include <sys/socket.h>
  #include <sys/stat.h>
  #include <sys/time.h>
  #include <netinet/in.h>
  #include <arpa/inet.h>
  typedef pthread_mutex_t PLock;
  #define plock_init(l)    pthread_mutex_init((l), NULL)
  #define plock_destroy(l) pthread_mutex_destroy(l)
  #define plock_enter(l)   pthread_mutex_lock(l)
  #define plock_leave(l)   pthread_mutex_unlock(l)
  typedef int SOCKET;
  typedef socklen_t plat_socklen_t;
  #define INVALID_SOCKET (-1)
  #define SOCKET_ERROR   (-1)
  #define plat_close_socket close
  #define PLAT_PATH_SEP '/'
  typedef pthread_t PThread;
#endif

/* ---- time ---- */
uint64_t platform_tick_ms(void);   /* monotonic ms (GetTickCount64) - used for TTL expiry   */
double   platform_now_ms(void);    /* high-resolution monotonic ms (QueryPerformanceCounter) */
void     platform_sleep_ms(unsigned ms);
int      platform_localtime(time_t t, struct tm *out);      /* thread-safe localtime */

/* ---- sockets ---- */
int  plat_net_init(void);                                   /* WSAStartup on Windows */
void plat_net_cleanup(void);
void plat_set_recv_timeout(SOCKET s, unsigned ms);
int  plat_last_net_error(void);
int  plat_is_timeout(int err);

/* ---- threads ---- */
typedef void (*PThreadFn)(void *);
int  plat_thread_start(PThread *t, PThreadFn fn, void *arg);   /* 1 on success */
void plat_thread_join(PThread t);                              /* waits + releases handle */

/* ---- filesystem ---- */
int  platform_exe_dir(char *out, size_t size);              /* directory of the running exe */
int  platform_mkdir(const char *path);                      /* 1 if created or already exists */

#endif
