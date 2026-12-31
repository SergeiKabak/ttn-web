/*
 * ttn_http.c — минимальный HTTP/1.1-сервер для Windows 7 / POSIX.
 *
 * Структура:
 *   1) буферизованное чтение из сокета;
 *   2) разбор запроса (строка запроса, заголовки, тело);
 *   3) формирование ответа;
 *   4) цикл accept + поток на соединение.
 *
 * Никаких внешних зависимостей: только libc, winsock2 (Windows) или
 * BSD sockets (POSIX).
 */

#include "ttn_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ttn_http.h"

#define HTTP_READ_BUF     8192
#define HTTP_MAX_LINE     4096
#define HTTP_MAX_HEADERS  100
#define HTTP_ACCEPT_TICK  400 /* мс, шаг опроса listen-сокета */

static volatile int g_http_stop = 0;
static volatile long g_http_active = 0;

typedef struct {
    ttn_http_server_t cfg;
    ttn_socket_t listen_sock;
} http_server_state_t;

void ttn_http_stop(void)
{
    g_http_stop = 1;
}

const char *ttn_http_reason(int status)
{
    switch (status) {
    case 200: return "OK";
    case 201: return "Created";
    case 202: return "Accepted";
    case 204: return "No Content";
    case 301: return "Moved Permanently";
    case 302: return "Found";
    case 303: return "See Other";
    case 304: return "Not Modified";
    case 307: return "Temporary Redirect";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 411: return "Length Required";
    case 413: return "Payload Too Large";
    case 414: return "URI Too Long";
    case 415: return "Unsupported Media Type";
    case 422: return "Unprocessable Entity";
    case 429: return "Too Many Requests";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    case 503: return "Service Unavailable";
    case 505: return "HTTP Version Not Supported";
    default:  return "Unknown";
    }
}

/* ---------------------------------------------------------------------- */
/* Мелкие строковые утилиты (без POSIX-расширений — их нет в C11/MinGW)    */
/* ---------------------------------------------------------------------- */

static int str_prefix_nocase(const char *s, const char *prefix)
{
    size_t i;

    for (i = 0; prefix[i]; i++) {
        unsigned char a = (unsigned char)s[i];
        unsigned char b = (unsigned char)prefix[i];

        if (a >= 'A' && a <= 'Z')
            a = (unsigned char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z')
            b = (unsigned char)(b - 'A' + 'a');
        if (a != b)
            return 0;
    }
    return 1;
}

static int str_equal_nocase_prefix(const char *s, const char *prefix, size_t len)
{
    size_t i;

    for (i = 0; i < len; i++) {
        unsigned char a = (unsigned char)s[i];
        unsigned char b = (unsigned char)prefix[i];

        if (a >= 'A' && a <= 'Z')
            a = (unsigned char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z')
            b = (unsigned char)(b - 'A' + 'a');
        if (a != b)
            return 0;
    }
    return 1;
}

static void copy_limited(char *dst, size_t cap, const char *src)
{
    size_t i = 0;

    if (cap == 0)
        return;
    if (src) {
        while (src[i] && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

/* Заголовок вида "Name: value" — сравнение имени без учёта регистра. */
static int header_match(const char *line, const char *name, const char **value_out)
{
    size_t n = strlen(name);

    if (!str_equal_nocase_prefix(line, name, n) || line[n] != ':')
        return 0;

    line += n + 1;
    while (*line == ' ' || *line == '\t')
        line++;
    if (value_out)
        *value_out = line;
    return 1;
}

/* ---------------------------------------------------------------------- */
/* Буферизованное чтение из сокета                                         */
/* ---------------------------------------------------------------------- */

typedef struct {
    ttn_socket_t sock;
    unsigned char buf[HTTP_READ_BUF];
    size_t pos;
    size_t len;
} http_reader_t;

static int rd_fill(http_reader_t *r)
{
    long n = ttn_sock_recv(r->sock, r->buf, sizeof(r->buf));

    if (n <= 0)
        return -1;
    r->pos = 0;
    r->len = (size_t)n;
    return 0;
}

static int rd_getc(http_reader_t *r)
{
    if (r->pos >= r->len) {
        if (rd_fill(r) != 0)
            return -1;
    }
    return (int)r->buf[r->pos++];
}

/* Прочитать до n байт. Возвращает реально прочитанное количество. */
static size_t rd_read(http_reader_t *r, void *dst, size_t n)
{
    unsigned char *p = (unsigned char *)dst;
    size_t got = 0;

    while (got < n) {
        size_t avail, take;

        if (r->pos >= r->len) {
            if (rd_fill(r) != 0)
                break;
        }
        avail = r->len - r->pos;
        take = (n - got < avail) ? (n - got) : avail;
        memcpy(p + got, r->buf + r->pos, take);
        r->pos += take;
        got += take;
    }
    return got;
}

/* Строка до '\n' (без завершающих '\r\n').
 * 0 — успех, -1 — обрыв/ошибка, -2 — строка не влезла в буфер. */
static int rd_line(http_reader_t *r, char *dst, size_t cap)
{
    size_t n = 0;

    for (;;) {
        int c = rd_getc(r);

        if (c < 0) {
            if (cap > 0)
                dst[n < cap ? n : cap - 1] = '\0';
            return -1;
        }
        if (c == '\n')
            break;
        if (n + 1 >= cap) {
            while ((c = rd_getc(r)) >= 0 && c != '\n')
                ; /* дочитываем строку, чтобы не ломать поток */
            dst[cap - 1] = '\0';
            return -2;
        }
        dst[n++] = (char)c;
    }

    if (n > 0 && dst[n - 1] == '\r')
        n--;
    dst[n] = '\0';
    return 0;
}

/* ---------------------------------------------------------------------- */
/* Формирование ответа                                                     */
/* ---------------------------------------------------------------------- */

static size_t append_str(char *dst, size_t cap, size_t pos, const char *s)
{
    while (s && *s && pos + 1 < cap)
        dst[pos++] = *s++;
    if (cap > 0)
        dst[pos] = '\0';
    return pos;
}

static size_t append_uint(char *dst, size_t cap, size_t pos, unsigned long value)
{
    char tmp[24];
    size_t i = 0;

    if (value == 0) {
        tmp[i++] = '0';
    } else {
        while (value > 0 && i < sizeof(tmp)) {
            tmp[i++] = (char)('0' + (value % 10));
            value /= 10;
        }
    }
    while (i > 0 && pos + 1 < cap)
        dst[pos++] = tmp[--i];
    if (cap > 0)
        dst[pos] = '\0';
    return pos;
}

static void http_date(char *out, size_t out_len)
{
    time_t now = time(NULL);
    struct tm tmv;

    out[0] = '\0';
#if defined(_WIN32)
    {
        struct tm *gt = gmtime(&now);
        if (!gt)
            return;
        tmv = *gt;
    }
#else
    if (!gmtime_r(&now, &tmv))
        return;
#endif
    strftime(out, out_len, "%a, %d %b %Y %H:%M:%S GMT", &tmv);
}

void ttn_http_send(ttn_http_conn_t *conn, int status, const char *content_type,
                   const void *body, size_t body_len, const char *extra_headers)
{
    char head[1536];
    char date[64];
    size_t pos = 0;

    if (!conn || conn->responded)
        return;

    http_date(date, sizeof(date));

    pos = append_str(head, sizeof(head), pos, "HTTP/1.1 ");
    pos = append_uint(head, sizeof(head), pos, (unsigned long)status);
    pos = append_str(head, sizeof(head), pos, " ");
    pos = append_str(head, sizeof(head), pos, ttn_http_reason(status));
    pos = append_str(head, sizeof(head), pos, "\r\n");
    if (date[0]) {
        pos = append_str(head, sizeof(head), pos, "Date: ");
        pos = append_str(head, sizeof(head), pos, date);
        pos = append_str(head, sizeof(head), pos, "\r\n");
    }
    pos = append_str(head, sizeof(head), pos, "Server: ttn_web/1.0\r\n");
    if (content_type && content_type[0]) {
        pos = append_str(head, sizeof(head), pos, "Content-Type: ");
        pos = append_str(head, sizeof(head), pos, content_type);
        pos = append_str(head, sizeof(head), pos, "\r\n");
    }
    pos = append_str(head, sizeof(head), pos, "Content-Length: ");
    pos = append_uint(head, sizeof(head), pos, (unsigned long)body_len);
    pos = append_str(head, sizeof(head), pos, "\r\n");
    pos = append_str(head, sizeof(head), pos, "Cache-Control: no-store\r\n");
    pos = append_str(head, sizeof(head), pos, "X-Content-Type-Options: nosniff\r\n");
    pos = append_str(head, sizeof(head), pos, "Connection: close\r\n");
    if (extra_headers)
        pos = append_str(head, sizeof(head), pos, extra_headers);
    pos = append_str(head, sizeof(head), pos, "\r\n");

    conn->responded = 1;
    conn->status = status;
    conn->bytes_sent = body_len;

    if (ttn_sock_send_all(conn->sock, head, pos) != 0)
        return;
    if (!conn->head_only && body && body_len > 0)
        ttn_sock_send_all(conn->sock, body, body_len);
}

void ttn_http_send_text(ttn_http_conn_t *conn, int status, const char *text)
{
    if (!text)
        text = "";
    ttn_http_send(conn, status, "text/plain; charset=utf-8", text, strlen(text), NULL);
}

void ttn_http_send_html(ttn_http_conn_t *conn, int status, const char *html,
                        size_t html_len)
{
    ttn_http_send(conn, status, "text/html; charset=utf-8", html, html_len, NULL);
}

void ttn_http_send_empty(ttn_http_conn_t *conn, int status)
{
    ttn_http_send(conn, status, NULL, NULL, 0, NULL);
}

size_t ttn_html_escape(char *dst, size_t dst_len, const char *src)
{
    size_t used = 0;

    if (!dst || dst_len == 0)
        return 0;
    if (!src)
        src = "";

    while (*src) {
        const char *rep = NULL;

        switch (*src) {
        case '&':  rep = "&amp;";  break;
        case '<':  rep = "&lt;";   break;
        case '>':  rep = "&gt;";   break;
        case '"':  rep = "&quot;"; break;
        case '\'': rep = "&#39;";  break;
        default: break;
        }

        if (rep) {
            size_t n = strlen(rep);
            if (used + n + 1 > dst_len)
                break;
            memcpy(dst + used, rep, n);
            used += n;
        } else {
            if (used + 2 > dst_len)
                break;
            dst[used++] = *src;
        }
        src++;
    }
    if (dst_len > 0)
        dst[used] = '\0';
    return used;
}

/* ---------------------------------------------------------------------- */
/* Разбор запроса                                                          */
/* ---------------------------------------------------------------------- */

/* Разбирает строку "GET /path?query HTTP/1.1" (или HEAD/POST).
 * 0 — успех, -1 — некорректный запрос, -2 — слишком длинный путь. */
static int parse_request_line(char *line, ttn_http_request_t *req)
{
    char *space1;
    char *space2;
    char *target;
    size_t target_len;
    char *q;

    space1 = strchr(line, ' ');
    if (!space1 || space1 == line)
        return -1;
    target = space1 + 1;
    space2 = strchr(target, ' ');
    if (!space2 || space2 == target)
        return -1;

    *space1 = '\0';
    *space2 = '\0';
    if (strlen(line) >= sizeof(req->method))
        return -1;
    copy_limited(req->method, sizeof(req->method), line);

    /* Абсолютный URI (proxy-стиль) — оставляем только путь. */
    if (str_prefix_nocase(target, "http://")) {
        char *slash = strchr(target + 7, '/');
        target = slash ? slash : target + 7;
    }

    target_len = strlen(target);
    if (target_len == 0)
        return -1;

    q = strchr(target, '?');
    if (q) {
        *q = '\0';
        copy_limited(req->query, sizeof(req->query), q + 1);
    } else {
        req->query[0] = '\0';
    }

    if (strlen(target) >= sizeof(req->path))
        return -2;
    copy_limited(req->path, sizeof(req->path), target);
    return 0;
}

/* Тело фиксированной длины. 0 — успех; при ошибке *status — код ответа. */
static int read_body_fixed(http_reader_t *r, size_t length, size_t max_body,
                           ttn_http_request_t *req, int *status)
{
    unsigned char *buf;
    size_t got;

    *status = 200;
    if (length == 0)
        return 0;
    if (length > max_body) {
        *status = 413;
        return -1;
    }

    buf = (unsigned char *)malloc(length);
    if (!buf) {
        *status = 500;
        return -1;
    }
    got = rd_read(r, buf, length);
    if (got != length) {
        free(buf);
        *status = 400;
        return -1;
    }
    req->body = buf;
    req->body_len = length;
    return 0;
}

/* Тело Transfer-Encoding: chunked. */
static int read_body_chunked(http_reader_t *r, size_t max_body,
                             ttn_http_request_t *req, int *status)
{
    unsigned char *buf = NULL;
    size_t len = 0;
    char line[HTTP_MAX_LINE];

    *status = 200;

    for (;;) {
        char *end = NULL;
        unsigned long chunk_size;
        unsigned char *grown;

        if (rd_line(r, line, sizeof(line)) != 0) {
            *status = 400;
            free(buf);
            return -1;
        }
        chunk_size = strtoul(line, &end, 16);
        if (end == line) {
            *status = 400;
            free(buf);
            return -1;
        }
        if (chunk_size == 0)
            break;

        /* Проверка через вычитание: len + chunk_size может переполнить size_t. */
        if ((size_t)chunk_size > max_body - len) {
            *status = 413;
            free(buf);
            return -1;
        }
        grown = (unsigned char *)realloc(buf, len + (size_t)chunk_size);
        if (!grown) {
            *status = 500;
            free(buf);
            return -1;
        }
        buf = grown;
        if (rd_read(r, buf + len, (size_t)chunk_size) != (size_t)chunk_size) {
            *status = 400;
            free(buf);
            return -1;
        }
        len += (size_t)chunk_size;

        if (rd_line(r, line, sizeof(line)) != 0) {
            *status = 400;
            free(buf);
            return -1;
        }
    }

    /* Трейлеры после последнего чанка — до пустой строки. */
    for (;;) {
        if (rd_line(r, line, sizeof(line)) != 0)
            break;
        if (line[0] == '\0')
            break;
    }

    req->body = buf;
    req->body_len = len;
    req->chunked = 1;
    return 0;
}

/* ---------------------------------------------------------------------- */
/* Обработка соединения                                                    */
/* ---------------------------------------------------------------------- */

static void fill_peer(const struct sockaddr_in *addr, char *out, size_t out_len)
{
    unsigned long ip = ntohl(addr->sin_addr.s_addr);
    unsigned port = (unsigned)ntohs(addr->sin_port);

    snprintf(out, out_len, "%lu.%lu.%lu.%lu:%u",
             (ip >> 24) & 0xFFUL, (ip >> 16) & 0xFFUL, (ip >> 8) & 0xFFUL,
             ip & 0xFFUL, port);
}

static void http_worker(void *arg);

static void connection_loop(ttn_http_conn_t *conn, http_server_state_t *state)
{
    http_reader_t reader;
    ttn_http_request_t req;
    char line[HTTP_MAX_LINE];
    long long started = ttn_now_ms();
    int rc;

    memset(&req, 0, sizeof(req));
    memset(&reader, 0, sizeof(reader));
    reader.sock = conn->sock;

    /* 1. Строка запроса. */
    rc = rd_line(&reader, line, sizeof(line));
    if (rc != 0) {
        ttn_http_send_text(conn, 400, "Некорректный HTTP-запрос\n");
        return;
    }
    if (line[0] == '\0') {
        /* Сканеры портов иногда открывают соединение и молчат. */
        ttn_http_send_empty(conn, 400);
        return;
    }
    rc = parse_request_line(line, &req);
    if (rc == -2) {
        ttn_http_send_text(conn, 414, "Слишком длинный путь запроса\n");
        return;
    }
    if (rc != 0) {
        ttn_http_send_text(conn, 400, "Некорректный HTTP-запрос\n");
        return;
    }

    /* 2. Заголовки и тело. */
    {
        int count = 0;
        long content_length = -1;
        int expect_continue = 0;
        int chunked = 0;

        for (;;) {
            const char *value = NULL;

            rc = rd_line(&reader, line, sizeof(line));
            if (rc != 0) {
                ttn_http_send_text(conn, 400, "Обрыв соединения при чтении заголовков\n");
                return;
            }
            if (line[0] == '\0')
                break;
            if (++count > HTTP_MAX_HEADERS) {
                ttn_http_send_text(conn, 431, "Слишком много заголовков\n");
                return;
            }
            if (line[0] == ' ' || line[0] == '\t')
                continue; /* продолжение заголовка — устарело, игнорируем */

            if (header_match(line, "Content-Length", &value)) {
                content_length = strtol(value, NULL, 10);
                if (content_length < 0)
                    content_length = -1;
            } else if (header_match(line, "Content-Type", &value)) {
                copy_limited(req.content_type, sizeof(req.content_type), value);
            } else if (header_match(line, "Transfer-Encoding", &value)) {
                if (str_prefix_nocase(value, "chunked") || strstr(value, "chunked"))
                    chunked = 1;
            } else if (header_match(line, "Expect", &value)) {
                if (str_prefix_nocase(value, "100-continue"))
                    expect_continue = 1;
            }
        }

        if (content_length >= 0 && (size_t)content_length > state->cfg.max_body) {
            ttn_http_send_text(conn, 413,
                               "Файл слишком большой. Увеличьте лимит (--max-upload).\n");
            return;
        }

        /* 100 Continue нужно отправить до чтения тела (так делает IE11). */
        if (expect_continue && (chunked || content_length > 0)) {
            static const char cont[] = "HTTP/1.1 100 Continue\r\n\r\n";
            if (ttn_sock_send_all(conn->sock, cont, sizeof(cont) - 1) != 0)
                return;
        }

        if (chunked) {
            int status = 200;
            if (read_body_chunked(&reader, state->cfg.max_body, &req, &status) != 0) {
                ttn_http_send_text(conn, status, "Не удалось прочитать тело запроса\n");
                return;
            }
        } else if (content_length > 0) {
            int status = 200;
            if (read_body_fixed(&reader, (size_t)content_length, state->cfg.max_body,
                                &req, &status) != 0) {
                ttn_http_send_text(conn, status, "Не удалось прочитать тело запроса\n");
                return;
            }
        }
    }

    /* 3. HEAD обрабатываем как GET (ответ без тела формирует ttn_http_send). */
    if (strcmp(req.method, "HEAD") == 0) {
        conn->head_only = 1;
        copy_limited(req.method, sizeof(req.method), "GET");
    }

    /* 4. Обработчик обязан отправить ответ сам. */
    state->cfg.handler(conn, &req, state->cfg.userdata);
    if (!conn->responded)
        ttn_http_send_text(conn, 500, "Внутренняя ошибка: обработчик не ответил\n");

    ttn_logf("%s %s %s -> %d (%lu B, %lld ms)",
             conn->peer, req.method, req.path,
             conn->status, (unsigned long)conn->bytes_sent,
             ttn_now_ms() - started);

    free(req.body);
}

static void http_worker(void *arg)
{
    ttn_http_conn_t *conn = (ttn_http_conn_t *)arg;
    http_server_state_t *state = (http_server_state_t *)conn->server;

    connection_loop(conn, state);

    ttn_sock_close(conn->sock);
    ttn_atomic_dec(&g_http_active);
    free(conn);
}

/* ---------------------------------------------------------------------- */
/* Цикл accept                                                             */
/* ---------------------------------------------------------------------- */

static void http_busy_reply(ttn_socket_t client)
{
    static const char busy_body[] =
        "Сервер занят, попробуйте ещё раз через пару секунд.\n";
    char head[256];
    int n;

    n = snprintf(head, sizeof(head),
                 "HTTP/1.1 503 Service Unavailable\r\n"
                 "Content-Type: text/plain; charset=utf-8\r\n"
                 "Content-Length: %lu\r\n"
                 "Connection: close\r\n"
                 "Retry-After: 2\r\n"
                 "\r\n",
                 (unsigned long)(sizeof(busy_body) - 1));
    if (n > 0 && (size_t)n < sizeof(head))
        ttn_sock_send_all(client, head, (size_t)n);
    ttn_sock_send_all(client, busy_body, sizeof(busy_body) - 1);
}

int ttn_http_run(ttn_http_server_t *srv)
{
    http_server_state_t *state;
    ttn_socket_t lsock;
    struct sockaddr_in addr;

    if (!srv || !srv->handler || srv->port <= 0)
        return -1;

    state = (http_server_state_t *)calloc(1, sizeof(*state));
    if (!state) {
        ttn_logf("http: не хватило памяти");
        return -1;
    }
    state->cfg = *srv;
    state->listen_sock = TTN_INVALID_SOCKET;
    if (state->cfg.max_workers <= 0)
        state->cfg.max_workers = 4;
    if (state->cfg.max_body == 0)
        state->cfg.max_body = (size_t)32 * 1024 * 1024;
    if (state->cfg.recv_timeout_ms <= 0)
        state->cfg.recv_timeout_ms = 60000;
    if (state->cfg.send_timeout_ms <= 0)
        state->cfg.send_timeout_ms = 120000;

    if (ttn_net_init() != 0) {
        ttn_logf("http: не удалось инициализировать сокеты");
        free(state);
        return -1;
    }

    lsock = socket(AF_INET, SOCK_STREAM, 0);
    if (lsock == TTN_INVALID_SOCKET) {
        ttn_logf("http: socket() не удался: %s",
                 ttn_sock_error_text(ttn_sock_last_error()));
        ttn_net_cleanup();
        free(state);
        return -1;
    }

#if !defined(_WIN32)
    {
        int one = 1;
        setsockopt(lsock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    }
#endif

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((unsigned short)state->cfg.port);
    if (!state->cfg.bind_addr || strcmp(state->cfg.bind_addr, "0.0.0.0") == 0) {
        addr.sin_addr.s_addr = htonl(0UL); /* INADDR_ANY */
    } else if (strcmp(state->cfg.bind_addr, "localhost") == 0) {
        addr.sin_addr.s_addr = htonl(0x7F000001UL); /* 127.0.0.1 */
    } else {
        addr.sin_addr.s_addr = inet_addr(state->cfg.bind_addr);
        if ((unsigned long)addr.sin_addr.s_addr == 0xFFFFFFFFUL) {
            ttn_logf("http: некорректный адрес '%s'", state->cfg.bind_addr);
            ttn_sock_close(lsock);
            ttn_net_cleanup();
            free(state);
            return -1;
        }
    }

    if (bind(lsock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        ttn_logf("http: не удалось занять порт %d: %s", state->cfg.port,
                 ttn_sock_error_text(ttn_sock_last_error()));
        ttn_sock_close(lsock);
        ttn_net_cleanup();
        free(state);
        return -1;
    }

    if (listen(lsock, 64) != 0) {
        ttn_logf("http: listen() не удался: %s",
                 ttn_sock_error_text(ttn_sock_last_error()));
        ttn_sock_close(lsock);
        ttn_net_cleanup();
        free(state);
        return -1;
    }

    state->listen_sock = lsock;

    if (state->cfg.on_ready)
        state->cfg.on_ready(state->cfg.userdata);

    while (!g_http_stop &&
           !(state->cfg.should_stop && state->cfg.should_stop(state->cfg.userdata))) {
        fd_set readfds;
        struct timeval tv;
        struct sockaddr_in peer_addr;
        socklen_t peer_len = (socklen_t)sizeof(peer_addr);
        ttn_socket_t client;
        ttn_http_conn_t *conn;
        int ready;

        FD_ZERO(&readfds);
        FD_SET(lsock, &readfds);
        tv.tv_sec = 0;
        tv.tv_usec = HTTP_ACCEPT_TICK * 1000;
#if defined(_WIN32)
        ready = select(0, &readfds, NULL, NULL, &tv); /* nfds в Winsock игнорируется */
#else
        ready = select((int)(lsock) + 1, &readfds, NULL, NULL, &tv);
#endif
        if (ready < 0) {
            if (ttn_sock_is_timeout(ttn_sock_last_error()))
                continue;
            ttn_sleep_ms(50);
            continue;
        }
        if (ready == 0)
            continue;

        memset(&peer_addr, 0, sizeof(peer_addr));
        client = accept(lsock, (struct sockaddr *)&peer_addr, &peer_len);
        if (client == TTN_INVALID_SOCKET) {
            if (!g_http_stop)
                ttn_sleep_ms(20);
            continue;
        }

        if (ttn_atomic_inc(&g_http_active) > (long)state->cfg.max_workers) {
            http_busy_reply(client);
            ttn_sock_close(client);
            ttn_atomic_dec(&g_http_active);
            continue;
        }

        ttn_sock_set_timeouts(client, state->cfg.recv_timeout_ms,
                              state->cfg.send_timeout_ms);

        conn = (ttn_http_conn_t *)calloc(1, sizeof(*conn));
        if (!conn) {
            ttn_sock_close(client);
            ttn_atomic_dec(&g_http_active);
            continue;
        }
        conn->sock = client;
        conn->server = state;
        fill_peer(&peer_addr, conn->peer, sizeof(conn->peer));

        if (ttn_thread_start_detached(http_worker, conn) != 0) {
            /* Не удалось создать поток — обслужим в текущем потоке. */
            http_worker(conn);
        }
    }

    ttn_sock_close(lsock);
    state->listen_sock = TTN_INVALID_SOCKET;

    /* Даём активным соединениям время корректно завершиться. */
    {
        int i;
        for (i = 0; i < 50 && g_http_active > 0; i++)
            ttn_sleep_ms(100);
    }

    ttn_net_cleanup();
    free(state);
    return 0;
}
