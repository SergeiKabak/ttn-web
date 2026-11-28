/*
 * ttn_http.h — Минимальный HTTP/1.1-сервер (без внешних зависимостей).
 *
 * Рассчитан на работу в Windows 7 (Winsock 2) и POSIX (BSD sockets).
 * Один поток на соединение, ограничение числа одновременных соединений,
 * таймауты чтения/записи, поддержка multipart/form-data и chunked-тел.
 *
 * Особенности:
 *   - никаких внешних библиотек (только libc + winsock);
 *   - ответ всегда с "Connection: close" (один запрос на соединение);
 *   - поддерживается "Expect: 100-continue" (его посылает IE при больших POST);
 *   - тело запроса читается в память с ограничением размера.
 */

#ifndef TTN_HTTP_H
#define TTN_HTTP_H

#include <stddef.h>

#include "ttn_compat.h"

/* Разобранный запрос. Поля указывают в буферы внутри запроса. */
typedef struct {
    char method[16];       /* GET / POST / HEAD */
    char path[512];        /* путь без query-строки */
    char query[512];       /* строка после '?' (может быть пустой) */
    char content_type[200];/* заголовок Content-Type целиком */
    int chunked;           /* тело пришло в Transfer-Encoding: chunked */
    unsigned char *body;   /* тело запроса (malloc), NULL если тела нет */
    size_t body_len;
} ttn_http_request_t;

typedef struct ttn_http_conn {
    ttn_socket_t sock;
    char peer[64];       /* адрес клиента для логов */
    int head_only;       /* запрос HEAD: тело ответа не отправляется */
    int responded;       /* обработчик уже отправил ответ */
    int status;          /* код отправленного ответа (для лога) */
    size_t bytes_sent;   /* размер отправленного тела (для лога) */
    void *server;        /* ttn_http_server_t*, для внутренних нужд */
} ttn_http_conn_t;

typedef void (*ttn_http_handler_fn)(ttn_http_conn_t *conn,
                                    ttn_http_request_t *request,
                                    void *userdata);

typedef struct {
    const char *bind_addr;     /* "0.0.0.0" или "127.0.0.1" */
    int port;                  /* TCP-порт */
    size_t max_body;           /* максимум тела запроса, байт */
    int max_workers;           /* одновременно обрабатываемых соединений */
    int recv_timeout_ms;       /* таймаут чтения */
    int send_timeout_ms;       /* таймаут записи */
    ttn_http_handler_fn handler;
    void *userdata;

    /*
     * Вызывается, когда порт успешно занят и сервер готов принимать запросы
     * (удобно, чтобы записать pid-файл именно в момент реальной готовности).
     */
    void (*on_ready)(void *userdata);

    /*
     * Необязательная проверка «пора остановиться» (опрос каждые ~400 мс).
     * Нужна для мягкой остановки фонового экземпляра (--stop в Windows).
     * Возврат 1 — сервер завершает работу.
     */
    int (*should_stop)(void *userdata);
} ttn_http_server_t;

/*
 * Запустить сервер. Блокируется до ttn_http_stop() (например, из обработчика
 * Ctrl+C). Возвращает 0 при нормальном завершении, -1 при ошибке старта.
 */
int ttn_http_run(ttn_http_server_t *srv);

/* Попросить сервер остановиться после текущего accept-цикла. */
void ttn_http_stop(void);

/* ---------------------------------------------------------------------- */
/* Ответы                                                                  */
/* ---------------------------------------------------------------------- */

/* Отправить произвольный ответ. extra_headers — строки с \r\n, или NULL. */
void ttn_http_send(ttn_http_conn_t *conn, int status, const char *content_type,
                   const void *body, size_t body_len, const char *extra_headers);

/* Отправить текстовый ответ (text/plain; charset=utf-8). */
void ttn_http_send_text(ttn_http_conn_t *conn, int status, const char *text);

/* Отправить HTML-ответ. */
void ttn_http_send_html(ttn_http_conn_t *conn, int status, const char *html,
                        size_t html_len);

/* Отправить ответ без тела (например, 204 или 304). */
void ttn_http_send_empty(ttn_http_conn_t *conn, int status);

/* Стандартная фраза для кода состояния ("OK", "Not Found", ...). */
const char *ttn_http_reason(int status);

/* HTML-escape в буфер dst (всегда завершает нулём). Возвращает длину. */
size_t ttn_html_escape(char *dst, size_t dst_len, const char *src);

#endif /* TTN_HTTP_H */
