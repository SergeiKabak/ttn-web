/*
 * ttn_web.c — веб-сервер заполнения ТТН для Windows 7 (и POSIX).
 *
 * Маршруты:
 *   GET  /          — HTML-страница с формой (значения по умолчанию из INI);
 *   POST /process   — PDF в multipart/form-data (или в теле как application/pdf);
 *                     ответ — готовый PDF (Content-Disposition: attachment);
 *   GET  /healthz   — "ok" для мониторинга;
 *   GET  /favicon.ico — 204 (чтобы не засорять лог).
 *
 * Сборка/запуск — см. README.md и WINDOWS7.md.
 *
 * Важно для Windows 7: сервер не использует TLS, поэтому страница и API
 * доступны по http://. Для локальной работы (один компьютер) это нормально;
 * при выносе в сеть ставьте перед сервером обратный прокси с HTTPS.
 */

#include "ttn_compat.h" /* первым: задаёт _POSIX_C_SOURCE до системных заголовков */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <limits.h>

#if defined(_WIN32)
#include <shellapi.h>
#endif

#include "ttn_config.h"
#include "ttn_pdf.h"
#include "ttn_http.h"
#include "ttn_multipart.h"

#include "ttn_web_html.h" /* сгенерирован из web/index.html */

#ifndef TTN_WEB_VERSION
#define TTN_WEB_VERSION "1.0"
#endif
#define TTN_WEB_DEF_PORT  8080
#define TTN_WEB_DEF_UPLOAD_MB 32
#define TTN_WEB_MAX_PARTS 24

/* Настройки, заданные в командной строке. */
static ttn_config_t g_cfg;             /* значения полей по умолчанию (INI) */
static int g_cfg_loaded = 0;
static int g_max_upload_mb = TTN_WEB_DEF_UPLOAD_MB;
static int g_port = TTN_WEB_DEF_PORT;
static char g_bind_addr[64] = "0.0.0.0";

/* ---------------------------------------------------------------------- */
/* Динамический буфер строки                                               */
/* ---------------------------------------------------------------------- */

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} strbuf_t;

static int sb_reserve(strbuf_t *sb, size_t extra)
{
    if (sb->len + extra + 1 <= sb->cap)
        return 0;

    {
        size_t cap = sb->cap ? sb->cap : 4096;
        char *grown;

        while (cap < sb->len + extra + 1)
            cap *= 2;
        grown = (char *)realloc(sb->data, cap);
        if (!grown)
            return -1;
        sb->data = grown;
        sb->cap = cap;
    }
    return 0;
}

static int sb_add(strbuf_t *sb, const char *s, size_t n)
{
    if (n == 0 || !s)
        return 0;
    if (sb_reserve(sb, n) != 0 || !sb->data)
        return -1;
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
    return 0;
}

static int sb_adds(strbuf_t *sb, const char *s)
{
    return sb_add(sb, s, strlen(s));
}

static int sb_add_escaped(strbuf_t *sb, const char *s)
{
    char item[8];

    for (; s && *s; s++) {
        switch (*s) {
        case '&':  if (sb_adds(sb, "&amp;") != 0) return -1; break;
        case '<':  if (sb_adds(sb, "&lt;") != 0) return -1; break;
        case '>':  if (sb_adds(sb, "&gt;") != 0) return -1; break;
        case '"':  if (sb_adds(sb, "&quot;") != 0) return -1; break;
        case '\'': if (sb_adds(sb, "&#39;") != 0) return -1; break;
        default:
            item[0] = *s;
            item[1] = '\0';
            if (sb_add(sb, item, 1) != 0)
                return -1;
            break;
        }
    }
    return 0;
}

static void sb_free(strbuf_t *sb)
{
    free(sb->data);
    sb->data = NULL;
    sb->len = sb->cap = 0;
}

/* ---------------------------------------------------------------------- */
/* Конфигурация полей                                                      */
/* ---------------------------------------------------------------------- */

/* Значение поля по умолчанию: из INI, иначе пустая строка. */
static const char *cfg_value(const char *field_name)
{
    const char *v = g_cfg_loaded ? config_get_value(&g_cfg, field_name) : NULL;
    return v ? v : ttn_default_value(field_name);
}

/*
 * Записать значение в копию конфигурации. Пустое значение — тоже значение
 * (пользователь очистил поле), поэтому has_value = 1.
 */
static void cfg_set(ttn_config_t *cfg, const char *name, const char *value)
{
    int i;

    for (i = 0; i < cfg->count; i++) {
        if (strcmp(cfg->entries[i].name, name) == 0) {
            snprintf(cfg->entries[i].value, sizeof(cfg->entries[i].value), "%s", value);
            cfg->entries[i].has_value = 1;
            return;
        }
    }
    if (cfg->count < MAX_FIELDS && strlen(name) < MAX_NAME_LEN) {
        ttn_field_entry_t *e = &cfg->entries[cfg->count];
        snprintf(e->name, sizeof(e->name), "%s", name);
        snprintf(e->value, sizeof(e->value), "%s", value);
        e->has_value = 1;
        cfg->count++;
    }
}

/* Имя поля по ключу формы: "car" (ASCII) или "Автомобиль" (имя поля). */
static const char *field_name_for_form_key(const char *key)
{
    const char *name;

    if (!key || !key[0])
        return NULL;

    name = ttn_field_name_by_key(key);
    if (name)
        return name;

    if (ttn_field_key_by_name(key) != NULL)
        return key;

    return NULL;
}

/* ---------------------------------------------------------------------- */
/* Рендеринг страницы                                                      */
/* ---------------------------------------------------------------------- */

/*
 * Подставляет в шаблон:
 *   {{FIELD:<key>}}     — текущее значение поля (HTML-экранированное);
 *   {{MAX_UPLOAD_MB}}   — лимит размера файла;
 *   {{VERSION}}         — версия сервера.
 */
static int render_index(strbuf_t *out)
{
    const char *tpl = TTN_WEB_INDEX_HTML;
    const char *p = tpl;

    while (*p) {
        const char *open = strstr(p, "{{");
        const char *close;
        size_t key_len;

        if (!open) {
            if (sb_adds(out, p) != 0)
                return -1;
            break;
        }
        if (open > p && sb_add(out, p, (size_t)(open - p)) != 0)
            return -1;

        close = strstr(open + 2, "}}");
        if (!close) {
            if (sb_adds(out, open) != 0)
                return -1;
            break;
        }

        key_len = (size_t)(close - (open + 2));

        if (key_len > 6 && strncmp(open + 2, "FIELD:", 6) == 0) {
            char key[64];
            const char *name;
            size_t n = key_len - 6;

            if (n >= sizeof(key))
                n = sizeof(key) - 1;
            memcpy(key, open + 2 + 6, n);
            key[n] = '\0';

            name = field_name_for_form_key(key);
            if (sb_add_escaped(out, name ? cfg_value(name) : "") != 0)
                return -1;
        } else if (key_len == 13 && strncmp(open + 2, "MAX_UPLOAD_MB", 13) == 0) {
            char num[16];
            snprintf(num, sizeof(num), "%d", g_max_upload_mb);
            if (sb_adds(out, num) != 0)
                return -1;
        } else if (key_len == 7 && strncmp(open + 2, "VERSION", 7) == 0) {
            if (sb_adds(out, TTN_WEB_VERSION) != 0)
                return -1;
        } else {
            /* Неизвестный маркер — оставляем как есть. */
            if (sb_add(out, open, (size_t)(close + 2 - open)) != 0)
                return -1;
        }

        p = close + 2;
    }
    return 0;
}

static void send_error_page(ttn_http_conn_t *conn, int status, const char *title,
                            const char *details)
{
    strbuf_t html;
    char head[256];

    memset(&html, 0, sizeof(html));

    snprintf(head, sizeof(head), "%d", status);

    if (sb_adds(&html, "<!DOCTYPE html>\n<html lang=\"ru\"><head><meta charset=\"utf-8\">"
                        "<meta http-equiv=\"X-UA-Compatible\" content=\"IE=edge\">"
                        "<title>Ошибка ") != 0 ||
        sb_adds(&html, head) != 0 ||
        sb_adds(&html, "</title><style>body{font:15px/1.45 \"Segoe UI\",Tahoma,Arial,sans-serif;"
                        "max-width:640px;margin:40px auto;padding:0 20px;color:#1d2733}"
                        "h1{font-size:20px;color:#8c2b2b}"
                        "pre{white-space:pre-wrap;background:#f6f8fa;border:1px solid #d5dce5;"
                        "border-radius:4px;padding:10px 12px}"
                        "a{color:#2b6cb0}</style></head><body><h1>") != 0 ||
        sb_add_escaped(&html, title) != 0 ||
        sb_adds(&html, "</h1><pre>") != 0 ||
        sb_add_escaped(&html, details ? details : "") != 0 ||
        sb_adds(&html, "</pre><p><a href=\"/\">← Вернуться к форме</a></p></body></html>") != 0) {
        sb_free(&html);
        ttn_http_send_text(conn, status, title);
        return;
    }

    ttn_http_send_html(conn, status, html.data, html.len);
    sb_free(&html);
}

/* ---------------------------------------------------------------------- */
/* Обработчики маршрутов                                                   */
/* ---------------------------------------------------------------------- */

static int ci_prefix(const char *s, const char *prefix)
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

/* Найти сигнатуру %PDF ... %%EOF в произвольном теле (фолбэк для «странных» клиентов). */
static int find_pdf_in_body(const unsigned char *body, size_t body_len,
                            const unsigned char **out, size_t *out_len)
{
    size_t i;
    long start = -1;
    long end = -1;

    if (!body || body_len < 8)
        return -1;

    for (i = 0; i + 4 <= body_len; i++) {
        if (body[i] == '%' && body[i + 1] == 'P' && body[i + 2] == 'D' &&
            body[i + 3] == 'F') {
            start = (long)i;
            break;
        }
    }
    if (start < 0)
        return -1;

    for (i = body_len; i >= 5; i--) {
        if (body[i - 5] == '%' && body[i - 4] == '%' && body[i - 3] == 'E' &&
            body[i - 2] == 'O' && body[i - 1] == 'F') {
            end = (long)i;
            break;
        }
    }
    if (end <= start)
        end = (long)body_len;

    *out = body + start;
    *out_len = (size_t)(end - start);
    return 0;
}

static void handle_index(ttn_http_conn_t *conn)
{
    strbuf_t html;

    memset(&html, 0, sizeof(html));
    if (render_index(&html) != 0) {
        sb_free(&html);
        ttn_http_send_text(conn, 500, "Не удалось сформировать страницу\n");
        return;
    }
    ttn_http_send_html(conn, 200, html.data, html.len);
    sb_free(&html);
}

static void handle_process(ttn_http_conn_t *conn, ttn_http_request_t *req)
{
    const unsigned char *pdf = NULL;
    size_t pdf_len = 0;
    char filename[128] = "";
    ttn_config_t cfg;
    char err[512];
    unsigned char *out = NULL;
    size_t out_len = 0;
    char disp[220];
    char stamp[32];
    time_t now;
    struct tm tmv;
    int rc;
    int i;
    int have_wrong_file = 0;

    memcpy(&cfg, &g_cfg, sizeof(cfg));
    if (!g_cfg_loaded) {
        memset(&cfg, 0, sizeof(cfg));
    }
    err[0] = '\0';

    if (req->content_type[0] && ci_prefix(req->content_type, "multipart/form-data")) {
        ttn_multipart_part_t parts[TTN_WEB_MAX_PARTS];
        int count = 0;

        if (ttn_multipart_parse(req->content_type, req->body, req->body_len,
                                parts, TTN_WEB_MAX_PARTS, &count) != 0) {
            send_error_page(conn, 400, "Не удалось разобрать форму",
                            "Тело запроса не похоже на multipart/form-data. "
                            "Если вы отправляете файл из скрипта, передайте PDF "
                            "в теле запроса с Content-Type: application/pdf.");
            return;
        }

        for (i = 0; i < count; i++) {
            ttn_multipart_part_t *part = &parts[i];
            const char *field_name;

            if (part->filename[0]) {
                /* Файл. Берём первый PDF-подобный. */
                if (!pdf) {
                    const char *base = part->filename;
                    const char *slash = strrchr(base, '\\');
                    const char *fwd = strrchr(base, '/');

                    if (fwd && (!slash || fwd > slash))
                        slash = fwd;
                    if (slash)
                        base = slash + 1;
                    snprintf(filename, sizeof(filename), "%s", base);

                    if (part->len >= 5 && memcmp(part->data, "%PDF", 4) == 0) {
                        pdf = part->data;
                        pdf_len = part->len;
                    } else {
                        have_wrong_file = 1;
                        continue;
                    }
                }
                continue;
            }

            field_name = field_name_for_form_key(part->name);
            if (field_name) {
                char value[MAX_VAL_LEN];
                size_t n = part->len;

                if (n >= sizeof(value))
                    n = sizeof(value) - 1; /* обрезаем до MaxLen поля в PDF */
                memcpy(value, part->data, n);
                value[n] = '\0';
                cfg_set(&cfg, field_name, value);
            }
        }
    } else if (req->content_type[0] && ci_prefix(req->content_type, "application/pdf")) {
        pdf = req->body;
        pdf_len = req->body_len;
    } else if (find_pdf_in_body(req->body, req->body_len, &pdf, &pdf_len) == 0) {
        /* Фолбэк: ищем %PDF ... %%EOF в теле. */
    }

    if (!pdf || pdf_len == 0) {
        if (have_wrong_file) {
            char detail[768];
            snprintf(detail, sizeof(detail),
                     "Файл «%s» не является PDF. Нужен файл с расширением .pdf "
                     "(сигнатура %%PDF в начале).", filename);
            send_error_page(conn, 415, "Это не PDF-файл", detail);
        } else {
            send_error_page(conn, 400, "PDF-файл не получен",
                            "В запросе нет PDF. Выберите файл в форме или отправьте "
                            "PDF в теле запроса с Content-Type: application/pdf.");
        }
        return;
    }

    rc = ttn_pdf_process_buffer(pdf, pdf_len, &cfg, &out, &out_len, err, sizeof(err));
    if (rc != TTN_PDF_OK) {
        send_error_page(conn, 422, "Не удалось обработать PDF",
                        err[0] ? err : "MuPDF вернул ошибку без описания.");
        free(out);
        return;
    }

    /* Имя файла результата: ttn_2025-11-28_1015.pdf (только ASCII). */
    now = time(NULL);
#if defined(_WIN32)
    {
        struct tm *lt = localtime(&now);
        if (lt)
            tmv = *lt;
        else
            memset(&tmv, 0, sizeof(tmv));
    }
#else
    if (!localtime_r(&now, &tmv))
        memset(&tmv, 0, sizeof(tmv));
#endif
    strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H%M", &tmv);
    snprintf(disp, sizeof(disp),
             "Content-Disposition: attachment; filename=\"ttn_%s.pdf\"; "
             "filename*=UTF-8''ttn_%s.pdf\r\n",
             stamp, stamp);

    ttn_http_send(conn, 200, "application/pdf", out, out_len, disp);
    free(out);
}

static void handle_connection(ttn_http_conn_t *conn, ttn_http_request_t *req,
                              void *userdata)
{
    (void)userdata;

    if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "POST") != 0) {
        ttn_http_send_text(conn, 405, "Метод не поддерживается\n");
        return;
    }

    if (strcmp(req->path, "/") == 0 || strcmp(req->path, "/index.html") == 0) {
        if (strcmp(req->method, "POST") == 0) {
            handle_process(conn, req);
            return;
        }
        handle_index(conn);
        return;
    }

    if (strcmp(req->path, "/process") == 0) {
        if (strcmp(req->method, "POST") != 0) {
            ttn_http_send_text(conn, 405, "Используйте POST /process\n");
            return;
        }
        handle_process(conn, req);
        return;
    }

    if (strcmp(req->path, "/healthz") == 0 || strcmp(req->path, "/health") == 0) {
        ttn_http_send_text(conn, 200, "ok\n");
        return;
    }

    if (strcmp(req->path, "/favicon.ico") == 0) {
        ttn_http_send_empty(conn, 204);
        return;
    }

    send_error_page(conn, 404, "Страница не найдена",
                    "Доступны: GET / и POST /process.");
}

/* ---------------------------------------------------------------------- */
/* Запуск                                                                  */
/* ---------------------------------------------------------------------- */

static void on_signal(int sig)
{
    (void)sig;
    ttn_http_stop();
}

static void print_usage(const char *prog)
{
    printf(
        "ttn_web %s — веб-сервер заполнения ТТН (Windows 7 / Linux / macOS)\n\n"
        "Использование:\n"
        "  %s [параметры]\n\n"
        "Параметры:\n"
        "  --port N            TCP-порт (по умолчанию %d, или переменная env PORT)\n"
        "  --host ADDR         адрес прослушивания (по умолчанию 0.0.0.0;\n"
        "                      используйте 127.0.0.1, чтобы закрыть доступ из сети)\n"
        "  --config FILE       INI-файл со значениями по умолчанию (settings.ini)\n"
        "  --max-upload MB     максимальный размер PDF, МБ (по умолчанию %d)\n"
        "  --workers N         одновременных обработок PDF (по умолчанию 4)\n"
        "  --open              открыть браузер с http://127.0.0.1:<порт> (Windows)\n"
        "  --help, --version\n\n"
        "Примеры:\n"
        "  %s --port 8080 --config settings.ini\n"
        "  %s --host 127.0.0.1 --port 8080\n",
        TTN_WEB_VERSION, prog, TTN_WEB_DEF_PORT, TTN_WEB_DEF_UPLOAD_MB, prog, prog);
}

static void open_browser(const char *url)
{
#if defined(_WIN32)
    ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
#else
    printf("Откройте в браузере: %s\n", url);
#endif
}

/* Есть ли файл (без шумных сообщений parse_ini). */
static int file_readable(const char *path)
{
    FILE *fp = ttn_fopen_utf8(path, "rb");

    if (!fp)
        return 0;
    fclose(fp);
    return 1;
}

/* Ищет settings.ini рядом с exe и в текущем каталоге. */
static int load_default_config(void)
{
    static const char *candidates[] = {"settings.ini", "settings.example.ini", NULL};
    char exe_dir[1024];
    int i;

    ttn_exe_dir(exe_dir, sizeof(exe_dir));

    for (i = 0; candidates[i]; i++) {
        char path[1200];

        if (file_readable(candidates[i]) && parse_ini(candidates[i], &g_cfg) == 0) {
            printf("Конфигурация: %s (%d полей)\n", candidates[i], g_cfg.count);
            g_cfg_loaded = 1;
            return 0;
        }
        if (exe_dir[0]) {
            snprintf(path, sizeof(path), "%s/%s", exe_dir, candidates[i]);
            if (file_readable(path) && parse_ini(path, &g_cfg) == 0) {
                printf("Конфигурация: %s (%d полей)\n", path, g_cfg.count);
                g_cfg_loaded = 1;
                return 0;
            }
        }
    }
    printf("Конфигурация не найдена — все поля пустые "
           "(укажите --config settings.ini, чтобы задать значения по умолчанию)\n");
    return -1;
}

int main(int argc, char **argv)
{
    ttn_http_server_t srv;
    const char *config_path = NULL;
    int workers = 4;
    int do_open = 0;
    int port_from_arg = 0;
    int i;

    ttn_console_init();
    g_cfg_loaded = 0;
    memset(&g_cfg, 0, sizeof(g_cfg));

    for (i = 1; i < argc; i++) {
        const char *arg = argv[i];

        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            print_usage(argv[0]);
            return EXIT_SUCCESS;
        } else if (strcmp(arg, "--version") == 0 || strcmp(arg, "-V") == 0) {
            printf("ttn_web %s (TTN web filler)\n", TTN_WEB_VERSION);
            return EXIT_SUCCESS;
        } else if (strcmp(arg, "--port") == 0 && i + 1 < argc) {
            g_port = atoi(argv[++i]);
            port_from_arg = 1;
        } else if (strcmp(arg, "--host") == 0 && i + 1 < argc) {
            snprintf(g_bind_addr, sizeof(g_bind_addr), "%s", argv[++i]);
        } else if (strcmp(arg, "--config") == 0 && i + 1 < argc) {
            config_path = argv[++i];
        } else if (strcmp(arg, "--max-upload") == 0 && i + 1 < argc) {
            g_max_upload_mb = atoi(argv[++i]);
        } else if (strcmp(arg, "--workers") == 0 && i + 1 < argc) {
            workers = atoi(argv[++i]);
        } else if (strcmp(arg, "--open") == 0) {
            do_open = 1;
        } else {
            fprintf(stderr, "Неизвестный аргумент: %s\n\n", arg);
            print_usage(argv[0]);
            return EXIT_FAILURE;
        }
    }

    if (g_port <= 0 || g_port > 65535) {
        fprintf(stderr, "Некорректный порт: %d\n", g_port);
        return EXIT_FAILURE;
    }
    if (g_max_upload_mb <= 0 || g_max_upload_mb > 1024) {
        fprintf(stderr, "Некорректный --max-upload: %d МБ\n", g_max_upload_mb);
        return EXIT_FAILURE;
    }
    if (workers <= 0 || workers > 64)
        workers = 4;

    /* Переменная окружения PORT — удобно для хостинга/контейнеров.
     * Явный --port всегда важнее. */
    if (!port_from_arg) {
        const char *env_port = getenv("PORT");
        if (env_port && env_port[0]) {
            int p = atoi(env_port);
            if (p > 0 && p <= 65535)
                g_port = p;
        }
    }

    if (config_path) {
        if (parse_ini(config_path, &g_cfg) == 0) {
            g_cfg_loaded = 1;
            printf("Конфигурация: %s (%d полей)\n", config_path, g_cfg.count);
        } else {
            fprintf(stderr, "Внимание: не удалось прочитать '%s', "
                            "значения по умолчанию не загружены\n", config_path);
        }
    } else {
        load_default_config();
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    printf("\n");
    printf("  ТТН веб-сервер %s\n", TTN_WEB_VERSION);
    printf("  Адрес:   http://%s:%d/\n",
           strcmp(g_bind_addr, "0.0.0.0") == 0 ? "127.0.0.1" : g_bind_addr, g_port);
    printf("  Лимит:   %d МБ, одновременных обработок: %d\n", g_max_upload_mb, workers);
    printf("  Стоп:    Ctrl+C\n\n");
    fflush(stdout);

    if (do_open) {
        char url[128];
        snprintf(url, sizeof(url), "http://%s:%d/",
                 strcmp(g_bind_addr, "0.0.0.0") == 0 ? "127.0.0.1" : g_bind_addr,
                 g_port);
        open_browser(url);
    }

    memset(&srv, 0, sizeof(srv));
    srv.bind_addr = g_bind_addr;
    srv.port = g_port;
    srv.max_body = (size_t)g_max_upload_mb * 1024u * 1024u + 65536u;
    srv.max_workers = workers;
    srv.recv_timeout_ms = 120000;
    srv.send_timeout_ms = 300000;
    srv.handler = handle_connection;
    srv.userdata = NULL;

    if (ttn_http_run(&srv) != 0) {
        fprintf(stderr, "\nНе удалось запустить сервер на %s:%d\n",
                g_bind_addr, g_port);
        fprintf(stderr, "Проверьте, не занят ли порт (--port ДРУГОЙ) и права.\n");
        return EXIT_FAILURE;
    }

    printf("Сервер остановлен.\n");
    return EXIT_SUCCESS;
}
