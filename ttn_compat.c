/*
 * ttn_compat.c — реализация слоя совместимости POSIX / Windows 7.
 */

#include "ttn_compat.h"

#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <time.h>

#if defined(_WIN32)
#include <io.h>
#include <fcntl.h>
#endif

/* ======================================================================= */
/* Сеть                                                                    */
/* ======================================================================= */

#if defined(_WIN32)

int ttn_net_init(void)
{
    WSADATA wsa;
    int rc = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (rc != 0)
        return -1;
    /* Нам нужен именно Winsock 2.x. */
    if (LOBYTE(wsa.wVersion) != 2) {
        WSACleanup();
        return -1;
    }
    return 0;
}

void ttn_net_cleanup(void)
{
    WSACleanup();
}

void ttn_sock_close(ttn_socket_t s)
{
    if (s != TTN_INVALID_SOCKET)
        closesocket(s);
}

int ttn_sock_last_error(void)
{
    return WSAGetLastError();
}

static __thread char g_errbuf[256];

const char *ttn_sock_error_text(int err)
{
    DWORD n;

    g_errbuf[0] = '\0';
    n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       NULL, (DWORD)err, 0, g_errbuf, (DWORD)sizeof(g_errbuf), NULL);
    if (n == 0) {
        sprintf(g_errbuf, "socket error %d", err);
        return g_errbuf;
    }
    /* Убираем завершающие переводы строк, которые добавляет FormatMessage. */
    while (n > 0 && (g_errbuf[n - 1] == '\r' || g_errbuf[n - 1] == '\n' ||
                     g_errbuf[n - 1] == ' '))
        g_errbuf[--n] = '\0';
    return g_errbuf;
}

int ttn_sock_set_timeouts(ttn_socket_t s, int recv_ms, int send_ms)
{
    int ok = 0;
    int val;

    if (recv_ms > 0) {
        val = recv_ms;
        if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&val, sizeof(val)) == 0)
            ok = 1;
    }
    if (send_ms > 0) {
        val = send_ms;
        if (setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&val, sizeof(val)) == 0)
            ok = 1;
    }
    return ok ? 0 : -1;
}

int ttn_sock_send_all(ttn_socket_t s, const void *buf, size_t len)
{
    const char *p = (const char *)buf;

    while (len > 0) {
        int chunk = (len > 65536) ? 65536 : (int)len;
        int n = send(s, p, chunk, 0);
        if (n <= 0)
            return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

long ttn_sock_recv(ttn_socket_t s, void *buf, size_t len)
{
    int chunk = (len > 65536) ? 65536 : (int)len;
    int n = recv(s, (char *)buf, chunk, 0);
    if (n < 0)
        return -1;
    return (long)n;
}

int ttn_sock_is_timeout(int err)
{
    return err == WSAETIMEDOUT || err == WSAEWOULDBLOCK || err == WSAEINTR;
}

int ttn_sock_is_retry(int err)
{
    return err == WSAEWOULDBLOCK;
}

#else /* POSIX */

int ttn_net_init(void)
{
    return 0;
}

void ttn_net_cleanup(void)
{
}

void ttn_sock_close(ttn_socket_t s)
{
    if (s != TTN_INVALID_SOCKET)
        close(s);
}

int ttn_sock_last_error(void)
{
    return errno;
}

static __thread char g_errbuf[256];

const char *ttn_sock_error_text(int err)
{
    const char *msg = strerror(err);
    if (!msg)
        msg = "unknown error";
    snprintf(g_errbuf, sizeof(g_errbuf), "%s", msg);
    return g_errbuf;
}

int ttn_sock_set_timeouts(ttn_socket_t s, int recv_ms, int send_ms)
{
    struct timeval tv;
    int ok = 0;

    if (recv_ms > 0) {
        tv.tv_sec = recv_ms / 1000;
        tv.tv_usec = (recv_ms % 1000) * 1000;
        if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0)
            ok = 1;
    }
    if (send_ms > 0) {
        tv.tv_sec = send_ms / 1000;
        tv.tv_usec = (send_ms % 1000) * 1000;
        if (setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) == 0)
            ok = 1;
    }
#ifdef SO_NOSIGPIPE
    {
        int one = 1;
        setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
    }
#endif
    return ok ? 0 : -1;
}

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

int ttn_sock_send_all(ttn_socket_t s, const void *buf, size_t len)
{
    const char *p = (const char *)buf;

    while (len > 0) {
        ssize_t n = send(s, p, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (n == 0)
            return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

long ttn_sock_recv(ttn_socket_t s, void *buf, size_t len)
{
    for (;;) {
        ssize_t n = recv(s, buf, len, 0);

        if (n < 0) {
            if (errno == EINTR)
                continue; /* сигнал прервал вызов — повторяем */
            return -1;
        }
        return (long)n;
    }
}

int ttn_sock_is_timeout(int err)
{
    return err == EAGAIN || err == EWOULDBLOCK || err == ETIMEDOUT;
}

int ttn_sock_is_retry(int err)
{
    return err == EAGAIN || err == EWOULDBLOCK;
}

#endif /* _WIN32 */

/* ======================================================================= */
/* Потоки                                                                  */
/* ======================================================================= */

typedef struct ttn_thread_args {
    void (*fn)(void *);
    void *arg;
} ttn_thread_args_t;

#if defined(_WIN32)

static DWORD WINAPI ttn_thread_trampoline(LPVOID param)
{
    ttn_thread_args_t args = *(ttn_thread_args_t *)param;
    free(param);
    args.fn(args.arg);
    return 0;
}

int ttn_thread_start_detached(void (*fn)(void *), void *arg)
{
    ttn_thread_args_t *args;
    HANDLE h;

    args = (ttn_thread_args_t *)malloc(sizeof(*args));
    if (!args)
        return -1;
    args->fn = fn;
    args->arg = arg;

    /* MuPDF в рабочем потоке требует запаса по стеку. */
    h = CreateThread(NULL, 1024 * 1024, ttn_thread_trampoline, args, 0, NULL);
    if (h == NULL) {
        free(args);
        return -1;
    }
    CloseHandle(h); /* поток отсоединён, дескриптор больше не нужен */
    return 0;
}

#else

static void *ttn_thread_trampoline(void *param)
{
    ttn_thread_args_t args = *(ttn_thread_args_t *)param;
    free(param);
    args.fn(args.arg);
    return NULL;
}

int ttn_thread_start_detached(void (*fn)(void *), void *arg)
{
    ttn_thread_args_t *args;
    pthread_t tid;
    pthread_attr_t attr;
    int rc;

    args = (ttn_thread_args_t *)malloc(sizeof(*args));
    if (!args)
        return -1;
    args->fn = fn;
    args->arg = arg;

    if (pthread_attr_init(&attr) != 0) {
        free(args);
        return -1;
    }
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 1024 * 1024);

    rc = pthread_create(&tid, &attr, ttn_thread_trampoline, args);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        free(args);
        return -1;
    }
    return 0;
}

#endif /* _WIN32 */

long ttn_atomic_inc(volatile long *value)
{
#if defined(_WIN32)
    return (long)InterlockedIncrement((volatile LONG *)value);
#else
    return __sync_add_and_fetch(value, 1);
#endif
}

long ttn_atomic_dec(volatile long *value)
{
#if defined(_WIN32)
    return (long)InterlockedDecrement((volatile LONG *)value);
#else
    return __sync_sub_and_fetch(value, 1);
#endif
}

/* ======================================================================= */
/* Файлы, консоль, утилиты                                                 */
/* ======================================================================= */

#if defined(_WIN32)

static int utf8_to_wide(const char *src, wchar_t *dst, int dst_len)
{
    /* Сначала строгий UTF-8, затем системная ANSI-кодировка (так приходит argv). */
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, src, -1, dst, dst_len) > 0)
        return 0;
    if (MultiByteToWideChar(CP_ACP, 0, src, -1, dst, dst_len) > 0)
        return 0;
    return -1;
}

FILE *ttn_fopen_utf8(const char *path, const char *mode)
{
    wchar_t wpath[1024];
    wchar_t wmode[16];

    if (!path || !mode)
        return NULL;
    if (utf8_to_wide(path, wpath, (int)(sizeof(wpath) / sizeof(wpath[0]))) != 0)
        return NULL;
    if (utf8_to_wide(mode, wmode, (int)(sizeof(wmode) / sizeof(wmode[0]))) != 0)
        return NULL;
    return _wfopen(wpath, wmode);
}

void ttn_console_init(void)
{
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    SetConsoleTitleA("TTN web server");
}

void ttn_sleep_ms(unsigned ms)
{
    Sleep((DWORD)ms);
}

long long ttn_now_ms(void)
{
    return (long long)GetTickCount64();
}

/* ---- Логирование (Windows) ---- */

static FILE *g_log_file = NULL;
static char g_log_path[1024] = "";

int ttn_log_open(const char *path)
{
    FILE *fp;

    ttn_log_close();
    if (!path || !path[0])
        return -1;

    fp = ttn_fopen_utf8(path, "a");
    if (!fp)
        return -1;

    g_log_file = fp;
    snprintf(g_log_path, sizeof(g_log_path), "%s", path);

    /* Перенаправляем stdout/stderr: туда пишут MuPDF и остальной код. */
    _dup2(_fileno(fp), _fileno(stdout));
    _dup2(_fileno(fp), _fileno(stderr));
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IOLBF, 0);
    return 0;
}

void ttn_log_close(void)
{
    if (g_log_file) {
        fflush(g_log_file);
        fclose(g_log_file);
        g_log_file = NULL;
    }
    g_log_path[0] = '\0';
}

int ttn_log_is_file(void)
{
    return g_log_file != NULL;
}

const char *ttn_log_path(void)
{
    return g_log_path;
}

void ttn_exe_dir(char *buf, size_t buf_len)
{
    wchar_t wpath[1024];
    DWORD n;
    int written;

    if (!buf || buf_len == 0)
        return;
    buf[0] = '\0';

    n = GetModuleFileNameW(NULL, wpath, (DWORD)(sizeof(wpath) / sizeof(wpath[0])));
    if (n == 0 || n >= (DWORD)(sizeof(wpath) / sizeof(wpath[0])))
        return;

    /* Обрезаем по последнему разделителю. */
    while (n > 0 && wpath[n - 1] != L'\\' && wpath[n - 1] != L'/')
        n--;
    if (n > 0)
        n--; /* убираем сам разделитель */

    /* WideCharToMultiByte с явной длиной не добавляет завершающий ноль. */
    written = WideCharToMultiByte(CP_UTF8, 0, wpath, (int)n, buf,
                                  (int)buf_len - 1, NULL, NULL);
    if (written <= 0)
        buf[0] = '\0';
    else
        buf[written] = '\0';
}

#else /* POSIX */

FILE *ttn_fopen_utf8(const char *path, const char *mode)
{
    return fopen(path, mode);
}

void ttn_console_init(void)
{
}

void ttn_sleep_ms(unsigned ms)
{
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

long long ttn_now_ms(void)
{
    struct timespec ts;
#ifdef CLOCK_MONOTONIC
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
        return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000L;
#endif
    ts.tv_sec = time(NULL);
    ts.tv_nsec = 0;
    return (long long)ts.tv_sec * 1000LL;
}

/* ---- Логирование (POSIX) ---- */

static FILE *g_log_file = NULL;
static char g_log_path[1024] = "";

int ttn_log_open(const char *path)
{
    FILE *fp;

    ttn_log_close();
    if (!path || !path[0])
        return -1;

    fp = ttn_fopen_utf8(path, "a");
    if (!fp)
        return -1;

    g_log_file = fp;
    snprintf(g_log_path, sizeof(g_log_path), "%s", path);

    fflush(stdout);
    fflush(stderr);
    dup2(fileno(fp), fileno(stdout));
    dup2(fileno(fp), fileno(stderr));
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IOLBF, 0);
    return 0;
}

void ttn_log_close(void)
{
    if (g_log_file) {
        fflush(g_log_file);
        fclose(g_log_file);
        g_log_file = NULL;
    }
    g_log_path[0] = '\0';
}

int ttn_log_is_file(void)
{
    return g_log_file != NULL;
}

const char *ttn_log_path(void)
{
    return g_log_path;
}

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

void ttn_exe_dir(char *buf, size_t buf_len)
{
    char path[2048];

    if (!buf || buf_len == 0)
        return;
    buf[0] = '\0';
    path[0] = '\0';

#if defined(__APPLE__)
    {
        uint32_t size = (uint32_t)sizeof(path);
        if (_NSGetExecutablePath(path, &size) != 0)
            path[0] = '\0';
    }
#elif defined(__linux__)
    {
        ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1);
        if (n <= 0)
            path[0] = '\0';
        else
            path[n] = '\0';
    }
#endif

    if (path[0]) {
        char *slash = strrchr(path, '/');
        if (slash)
            *slash = '\0';
        snprintf(buf, buf_len, "%s", path);
    }
}

#endif /* _WIN32 */

/* ---------------------------------------------------------------------- */
/* Логирование: метка времени + запись в файл или консоль                  */
/* ---------------------------------------------------------------------- */

void ttn_logf(const char *fmt, ...)
{
    char stamp[32];
    time_t now = time(NULL);
    struct tm tmv;
    va_list ap;
    FILE *out = g_log_file ? g_log_file : stdout;

    stamp[0] = '\0';
#if defined(_WIN32)
    {
        struct tm *lt = localtime(&now);
        if (lt) {
            tmv = *lt;
            strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tmv);
        }
    }
#else
    if (localtime_r(&now, &tmv))
        strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tmv);
#endif

    fprintf(out, "[%s] ", stamp);
    va_start(ap, fmt);
    vfprintf(out, fmt, ap);
    va_end(ap);
    fputc('\n', out);
    fflush(out);
}
