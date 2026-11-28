/*
 * ttn_compat.h — Тонкий слой совместимости: сокеты, потоки, файлы, атомарные
 * счётчики.
 *
 * Задача — чтобы один и тот же код собирался и работал:
 *   - на POSIX (Linux/macOS) — для разработки и Docker;
 *   - на Windows 7 (MinGW-w64, x86 и x64) — целевая платформа веб-сервера.
 *
 * Для Windows 7 важно:
 *   - `_WIN32_WINNT=0x0601` (Windows 7), иначе mingw подсовывает API Win8+;
 *   - winsock2.h подключается ДО windows.h (иначе тянется winsock 1.1);
 *   - никаких C11 threads.h (на старых mingw его нет) — только Win32 threads;
 *   - файлы с кириллицей в пути открываются через _wfopen (UTF-8 -> UTF-16).
 */

#ifndef TTN_COMPAT_H
#define TTN_COMPAT_H

/* Потоки POSIX нужны и для macOS/Linux. Для Windows этот макрос безвреден. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stddef.h>
#include <stdio.h>

#if defined(_WIN32)

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601 /* Windows 7 */
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef WINVER
#define WINVER 0x0601
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <process.h>

typedef SOCKET ttn_socket_t;
#define TTN_INVALID_SOCKET INVALID_SOCKET

#else /* POSIX */

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>

typedef int ttn_socket_t;
#define TTN_INVALID_SOCKET (-1)

#endif /* _WIN32 */

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------------- */
/* Сеть (winsock / BSD sockets)                                            */
/* ---------------------------------------------------------------------- */

/* Инициализация/очистка подсистемы сокетов (WSAStartup на Windows). 0 = успех. */
int ttn_net_init(void);
void ttn_net_cleanup(void);

/* Закрыть сокет. */
void ttn_sock_close(ttn_socket_t s);

/* Последняя ошибка сокета в терминах платформы. */
int ttn_sock_last_error(void);

/* Текст ошибки сокета. Возвращает статическую/TSD-строку. */
const char *ttn_sock_error_text(int err);

/* Таймауты приёма/передачи в миллисекундах (0 — без таймаута). 0 = успех. */
int ttn_sock_set_timeouts(ttn_socket_t s, int recv_ms, int send_ms);

/* Отправить все байты. 0 = успех, -1 = ошибка (в т.ч. таймаут). */
int ttn_sock_send_all(ttn_socket_t s, const void *buf, size_t len);

/*
 * Принять до len байт.
 * > 0 — принято, 0 — соединение закрыто, -1 — ошибка/таймаут.
 */
long ttn_sock_recv(ttn_socket_t s, void *buf, size_t len);

/* 1 — если ошибка означает таймаут (EAGAIN/ETIMEDOUT/WSAETIMEDOUT...). */
int ttn_sock_is_timeout(int err);

/* 1 — если ошибка означает «пока нет данных» (неблокирующий режим). */
int ttn_sock_is_retry(int err);

/* ---------------------------------------------------------------------- */
/* Потоки                                                                  */
/* ---------------------------------------------------------------------- */

/*
 * Запустить функцию fn(arg) в отдельном отсоединённом (detached) потоке.
 * Память под аргументы выделяется внутри. 0 = успех, -1 = ошибка.
 */
int ttn_thread_start_detached(void (*fn)(void *), void *arg);

/* ---------------------------------------------------------------------- */
/* Атомарные счётчики (для ограничения числа одновременных соединений)     */
/* ---------------------------------------------------------------------- */

long ttn_atomic_inc(volatile long *value);
long ttn_atomic_dec(volatile long *value);

/* ---------------------------------------------------------------------- */
/* Файлы и консоль                                                         */
/* ---------------------------------------------------------------------- */

/*
 * fopen с путём в UTF-8. На Windows использует _wfopen (кириллица в путях),
 * с откатом на системную ANSI-кодировку, если путь не является корректным UTF-8
 * (так приходят аргументы командной строки на Windows).
 */
FILE *ttn_fopen_utf8(const char *path, const char *mode);

/* Переключить консоль Windows на UTF-8 и включить VT-последовательности. */
void ttn_console_init(void);

/* Задержка, миллисекунды. */
void ttn_sleep_ms(unsigned ms);

/* Монотонное время в миллисекундах (для логов/замеров). */
long long ttn_now_ms(void);

/* ---------------------------------------------------------------------- */
/* Логирование (консоль или файл — в фоне/службе консоли нет)             */
/* ---------------------------------------------------------------------- */

/*
 * ttn_log_open — направить лог в файл (append). Если path == NULL или файл
 * не открылся — лог идёт в stdout/stderr. Возвращает 0 при успехе.
 * Дополнительно stdout/stderr перенаправляются в тот же файл, чтобы в лог
 * попадали и сообщения MuPDF.
 */
int ttn_log_open(const char *path);
void ttn_log_close(void);

/* 1 — лог пишется в файл, 0 — в консоль. */
int ttn_log_is_file(void);

/* Имя файла лога ("" если консоль). */
const char *ttn_log_path(void);

/*
 * ttn_logf — строка лога с меткой времени "[2025-11-28 10:15:03] ".
 * Всегда добавляет перевод строки и сбрасывает буфер.
 */
void ttn_logf(const char *fmt, ...);

/* Путь к каталогу исполняемого файла (без завершающего разделителя).
 * При ошибке возвращает 0 и пустую строку. Буфер должен быть >= 1024 байт. */
void ttn_exe_dir(char *buf, size_t buf_len);

#ifdef __cplusplus
}
#endif

#endif /* TTN_COMPAT_H */
