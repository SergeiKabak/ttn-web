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
#include <direct.h> /* _getcwd */
#endif

#include "ttn_config.h"
#include "ttn_pdf.h"
#include "ttn_service.h"
#include "ttn_http.h"
#include "ttn_multipart.h"

#include "ttn_web_html.h" /* сгенерирован из web/index.html */

#ifndef TTN_WEB_VERSION
#define TTN_WEB_VERSION "1.1.0"
#endif
#define TTN_WEB_DEF_PORT  8080
#define TTN_WEB_DEF_UPLOAD_MB 32
#define TTN_WEB_MAX_PARTS 24

/* Настройки, заданные в командной строке. */
typedef struct {
    int port;
    char bind_addr[64];
    char config_path[1024];
    int have_config;
    int max_upload_mb;
    int workers;
    int do_open;
    int background;         /* --background: уйти в фон без окна */
    int daemon_child;       /* внутренний флаг потомка/службы */
    int service;            /* --service: работа под SCM */
    int install_service;    /* --install-service */
    int uninstall_service;  /* --uninstall-service */
    int stop;               /* --stop: остановить работающий экземпляр */
    int show_status;        /* --service-status */
    char service_name[64];
    char log_path[1024];
    char pid_path[1024];
} ttn_options_t;

static ttn_config_t g_cfg;             /* значения полей по умолчанию (INI) */
static int g_cfg_loaded = 0;
static ttn_options_t g_opts;           /* настройки запуска */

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
            snprintf(num, sizeof(num), "%d", g_opts.max_upload_mb);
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
/* Настройки, пути, pid-файл                                               */
/* ---------------------------------------------------------------------- */

static volatile int g_stop_requested = 0;

#if defined(_WIN32)
#define TTN_PATH_SEP "\\"
#else
#define TTN_PATH_SEP "/"
#endif

#define TTN_SERVICE_NAME_DEFAULT "ttn-web"
#define TTN_SERVICE_DISPLAY      "TTN Web (заполнение ТТН)"

static void on_signal(int sig)
{
    (void)sig;
    g_stop_requested = 1;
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
        "  --open              открыть браузер с http://127.0.0.1:<порт>\n"
        "\n"
        "Фоновый режим (без окна консоли):\n"
        "  --background        запустить копию в фоне и выйти из консоли\n"
        "  --log FILE          файл лога (по умолчанию ttn_web.log рядом с exe)\n"
        "  --pid-file FILE     файл с PID (по умолчанию ttn_web.pid рядом с exe)\n"
        "  --stop              остановить фоновый экземпляр по pid-файлу\n"
        "\n"
        "Служба Windows (автозапуск при загрузке, без входа пользователя):\n"
        "  --install-service   установить службу (нужны права администратора)\n"
        "  --uninstall-service остановить и удалить службу\n"
        "  --service-status    показать состояние службы\n"
        "  --service           внутренний режим: работа под управлением SCM\n"
        "  --service-name NAME имя службы (по умолчанию " TTN_SERVICE_NAME_DEFAULT ")\n"
        "\n"
        "  --help, --version\n\n"
        "Примеры:\n"
        "  %s --port 8080 --config settings.ini\n"
        "  %s --background --port 8080        (в фоне, лог в ttn_web.log)\n"
        "  %s --install-service --port 8080   (служба с автозапуском)\n"
        "  %s --stop                          (остановить фоновый)\n",
        TTN_WEB_VERSION, prog, TTN_WEB_DEF_PORT, TTN_WEB_DEF_UPLOAD_MB, prog, prog, prog, prog);
}

static void open_browser(const char *url)
{
#if defined(_WIN32)
    ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
#else
    ttn_logf("Откройте в браузере: %s", url);
#endif
}

static int file_readable(const char *path)
{
    FILE *fp;

    if (!path || !path[0])
        return 0;
    fp = ttn_fopen_utf8(path, "rb");
    if (!fp)
        return 0;
    fclose(fp);
    return 1;
}

/* Каталог exe + имя файла. */
static void path_beside_exe(char *out, size_t out_len, const char *name)
{
    char dir[512];
    char joined[1024];

    ttn_exe_dir(dir, sizeof(dir));
    if (dir[0])
        snprintf(joined, sizeof(joined), "%s" TTN_PATH_SEP "%s", dir, name);
    else
        snprintf(joined, sizeof(joined), "%s", name);
    snprintf(out, out_len, "%s", joined);
}

/* Подставить пути по умолчанию для фона/службы и найти settings.ini. */
static void resolve_paths(ttn_options_t *o)
{
    if (!o->have_config) {
        char near_exe[sizeof(o->config_path)];

        if (file_readable("settings.ini")) {
            snprintf(o->config_path, sizeof(o->config_path), "settings.ini");
            o->have_config = 1;
        } else {
            path_beside_exe(near_exe, sizeof(near_exe), "settings.ini");
            if (file_readable(near_exe)) {
                snprintf(o->config_path, sizeof(o->config_path), "%s", near_exe);
                o->have_config = 1;
            }
        }
    }

    if ((o->background || o->daemon_child || o->service || o->stop ||
         o->install_service) && !o->pid_path[0])
        path_beside_exe(o->pid_path, sizeof(o->pid_path), "ttn_web.pid");

    if ((o->background || o->daemon_child || o->service || o->install_service) &&
        !o->log_path[0])
        path_beside_exe(o->log_path, sizeof(o->log_path), "ttn_web.log");
}

/* ---- pid-файл ---- */

static int write_pid_file(const char *path)
{
    FILE *fp;
    long pid;

    if (!path || !path[0])
        return -1;
#if defined(_WIN32)
    pid = (long)GetCurrentProcessId();
#else
    pid = (long)getpid();
#endif
    fp = ttn_fopen_utf8(path, "w");
    if (!fp)
        return -1;
    fprintf(fp, "%ld\n", pid);
    fclose(fp);
    return 0;
}

/* Сделать путь абсолютным (не требует существования файла). */
static void make_absolute(const char *in, char *out, size_t out_len)
{
    char cwd[1024];

    if (!in || !in[0]) {
        out[0] = '\0';
        return;
    }
#if defined(_WIN32)
    if (in[0] == '\\' || (in[0] && in[1] == ':'))
#else
    if (in[0] == '/')
#endif
    {
        snprintf(out, out_len, "%s", in);
        return;
    }

#if defined(_WIN32)
    if (!_getcwd(cwd, (int)sizeof(cwd)))
        cwd[0] = '\0';
#else
    if (!getcwd(cwd, sizeof(cwd)))
        cwd[0] = '\0';
#endif

    /* Копируем вручную: snprintf("%s/%s") даёт -Wformat-truncation на GCC. */
    {
        const char *parts[3];
        size_t used = 0;
        int k;

        parts[0] = cwd[0] ? cwd : NULL;
        parts[1] = TTN_PATH_SEP;
        parts[2] = in;

        for (k = 0; k < 3; k++) {
            size_t j;

            if (!parts[k])
                continue;
            for (j = 0; parts[k][j] && used + 1 < out_len; j++)
                out[used++] = parts[k][j];
        }
        out[used] = '\0';
    }
}

/* Жив ли процесс (для «уже запущен» и для --stop). */
static int is_pid_alive(long pid)
{
    if (pid <= 0)
        return 0;
#if defined(_WIN32)
    {
        HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
                              FALSE, (DWORD)pid);
        DWORD code = 0;

        if (!h)
            return 0;
        if (GetExitCodeProcess(h, &code)) {
            CloseHandle(h);
            return code == STILL_ACTIVE;
        }
        CloseHandle(h);
        return 0;
    }
#else
    return kill((pid_t)pid, 0) == 0;
#endif
}

static long read_pid_file(const char *path)
{
    FILE *fp;
    long pid = -1;

    if (!path || !path[0])
        return -1;
    fp = ttn_fopen_utf8(path, "r");
    if (!fp)
        return -1;
    if (fscanf(fp, "%ld", &pid) != 1)
        pid = -1;
    fclose(fp);
    return pid;
}

/* ---- именованное событие остановки (Windows, мягкая остановка) ---- */

#if defined(_WIN32)
static HANDLE g_stop_event = NULL;

static void stop_event_name(char *out, size_t out_len)
{
    long pid = (long)GetCurrentProcessId();
    snprintf(out, out_len, "Local\\ttn_web_stop_%ld", pid);
}

static void stop_event_create(void)
{
    char name[128];

    stop_event_name(name, sizeof(name));
    g_stop_event = CreateEventA(NULL, TRUE, FALSE, name);
}

static int stop_event_signalled(void *userdata)
{
    (void)userdata;
    if (!g_stop_event)
        return 0;
    return WaitForSingleObject(g_stop_event, 0) == WAIT_OBJECT_0;
}
#endif

/*
 * Остановить работающий экземпляр по pid-файлу.
 * Windows: сначала пробуем мягко — именованное событие; если не вышло
 * (старая версия/чужой процесс), завершаем TerminateProcess.
 * POSIX: SIGTERM (обрабатывается в on_signal → ttn_http_stop).
 */
static int stop_running_instance(const char *pid_path)
{
    long pid = read_pid_file(pid_path);

    if (pid <= 0) {
        ttn_logf("Не найден pid-файл '%s' — фоновый сервер не запущен?", pid_path);
        return 1;
    }

#if defined(_WIN32)
    {
        char name[128];
        HANDLE ev;
        HANDLE proc;

        snprintf(name, sizeof(name), "Local\\ttn_web_stop_%ld", pid);
        ev = OpenEventA(EVENT_MODIFY_STATE, FALSE, name);
        if (ev) {
            SetEvent(ev);
            CloseHandle(ev);
            ttn_logf("Отправлен сигнал остановки процессу %ld", pid);
        }

        proc = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION,
                           FALSE, (DWORD)pid);
        if (!proc) {
            ttn_logf("Процесс %ld не найден — возможно, уже остановлен", pid);
            DeleteFileA(pid_path);
            return 0;
        }

        /* Ждём мягкой остановки до 10 секунд. */
        if (WaitForSingleObject(proc, 10000) != WAIT_OBJECT_0) {
            ttn_logf("Мягкая остановка не удалась — завершаю процесс %ld принудительно", pid);
            TerminateProcess(proc, 0);
            WaitForSingleObject(proc, 5000);
        }
        CloseHandle(proc);
        DeleteFileA(pid_path);
        ttn_logf("Сервер остановлен (pid %ld)", pid);
        return 0;
    }
#else
    if (kill((pid_t)pid, SIGTERM) != 0) {
        ttn_logf("Не удалось отправить SIGTERM процессу %ld: %s", pid,
                 strerror(errno));
        return 1;
    }
    ttn_logf("Отправлен SIGTERM процессу %ld", pid);
    unlink(pid_path);
    return 0;
#endif
}

/* ---------------------------------------------------------------------- */
/* Запуск сервера                                                          */
/* ---------------------------------------------------------------------- */

static int g_pid_written = 0;

static void on_server_ready(void *userdata)
{
    const ttn_options_t *o = (const ttn_options_t *)userdata;

    if (o->pid_path[0] && write_pid_file(o->pid_path) == 0) {
        g_pid_written = 1;
        ttn_logf("PID-файл: %s", o->pid_path);
    }
}

static int run_server(void)
{
    ttn_http_server_t srv;

    memset(&srv, 0, sizeof(srv));
    srv.bind_addr = g_opts.bind_addr;
    srv.port = g_opts.port;
    srv.max_body = (size_t)g_opts.max_upload_mb * 1024u * 1024u + 65536u;
    srv.max_workers = g_opts.workers;
    srv.recv_timeout_ms = 120000;
    srv.send_timeout_ms = 300000;
    srv.handler = handle_connection;
    srv.userdata = &g_opts;
    srv.on_ready = on_server_ready;
#if defined(_WIN32)
    srv.should_stop = stop_event_signalled;
    srv.userdata = &g_opts;
#endif

    if (ttn_http_run(&srv) != 0) {
        ttn_logf("Не удалось запустить сервер на %s:%d", g_opts.bind_addr, g_opts.port);
        ttn_logf("Проверьте, не занят ли порт (--port ДРУГОЙ) и права.");
        return EXIT_FAILURE;
    }

    if (g_pid_written) {
#if defined(_WIN32)
        DeleteFileA(g_opts.pid_path);
#else
        unlink(g_opts.pid_path);
#endif
        g_pid_written = 0;
    }
    ttn_logf("Сервер остановлен.");
    return EXIT_SUCCESS;
}

/* ---------------------------------------------------------------------- */
/* Фоновый режим                                                           */
/* ---------------------------------------------------------------------- */

#if defined(_WIN32)

/*
 * Запустить копию себя без консоли (DETACHED_PROCESS) и выйти.
 * Аргументы передаются как есть, вместо --background подставляется
 * --daemon-child (чтобы потомок не уходил в фон повторно).
 */
static int spawn_background(int argc, char **argv)
{
    char exe[1024];
    char cmdline[8192];
    size_t used = 0;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char exe_dir[1024];
    long running = read_pid_file(g_opts.pid_path);
    int i;

    if (is_pid_alive(running)) {
        ttn_logf("Сервер уже запущен (PID %ld) — второй экземпляр не нужен.", running);
        ttn_logf("Адрес: http://%s:%d/",
                 strcmp(g_opts.bind_addr, "0.0.0.0") == 0 ? "127.0.0.1" : g_opts.bind_addr,
                 g_opts.port);
        ttn_logf("Остановить: ttn_web.exe --stop");
        return EXIT_SUCCESS;
    }

    if (!GetModuleFileNameA(NULL, exe, (DWORD)sizeof(exe))) {
        ttn_logf("Не удалось определить путь к exe");
        return EXIT_FAILURE;
    }

    used += (size_t)snprintf(cmdline + used, sizeof(cmdline) - used, "\"%s\"", exe);

    for (i = 1; i < argc && used + 64 < sizeof(cmdline); i++) {
        if (strcmp(argv[i], "--background") == 0)
            continue; /* потомок не должен снова уходить в фон */
        used += (size_t)snprintf(cmdline + used, sizeof(cmdline) - used,
                                 " \"%s\"", argv[i]);
    }
    if (used + 32 < sizeof(cmdline))
        snprintf(cmdline + used, sizeof(cmdline) - used, " --daemon-child");

    ttn_exe_dir(exe_dir, sizeof(exe_dir));

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    memset(&pi, 0, sizeof(pi));
    if (!CreateProcessA(NULL, cmdline, NULL, NULL, FALSE,
                        DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
                        NULL, exe_dir[0] ? exe_dir : NULL, &si, &pi)) {
        ttn_logf("Не удалось запустить фоновый процесс (код %lu)",
                 (unsigned long)GetLastError());
        return EXIT_FAILURE;
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    ttn_logf("Сервер запущен в фоне, PID %lu", (unsigned long)pi.dwProcessId);
    ttn_logf("Адрес: http://%s:%d/",
             strcmp(g_opts.bind_addr, "0.0.0.0") == 0 ? "127.0.0.1" : g_opts.bind_addr,
             g_opts.port);
    ttn_logf("Лог: %s", g_opts.log_path[0] ? g_opts.log_path : "(не задан)");
    ttn_logf("Остановить: ttn_web.exe --stop");
    return EXIT_SUCCESS;
}

#else /* POSIX: fork + setsid */

/* Возврат из spawn_background: «я потомок, продолжаю как сервер». */
#define TTN_BG_CHILD_CONTINUE 2

static int spawn_background(int argc, char **argv)
{
    pid_t pid;

    (void)argc;
    (void)argv;

    {
        long running = read_pid_file(g_opts.pid_path);

        if (is_pid_alive(running)) {
            printf("Сервер уже запущен (PID %ld) — второй экземпляр не нужен.\n", running);
            printf("Адрес: http://%s:%d/\n",
                   strcmp(g_opts.bind_addr, "0.0.0.0") == 0 ? "127.0.0.1"
                                                             : g_opts.bind_addr,
                   g_opts.port);
            printf("Остановить: ttn_web --stop\n");
            return EXIT_SUCCESS;
        }
    }

    pid = fork();
    if (pid < 0) {
        fprintf(stderr, "Не удалось создать фоновый процесс: %s\n", strerror(errno));
        return EXIT_FAILURE;
    }
    if (pid > 0) {
        /* Родитель: сообщаем PID/лог и выходим. */
        printf("Сервер запущен в фоне, PID %ld\n", (long)pid);
        printf("Адрес: http://%s:%d/\n",
               strcmp(g_opts.bind_addr, "0.0.0.0") == 0 ? "127.0.0.1" : g_opts.bind_addr,
               g_opts.port);
        if (g_opts.log_path[0])
            printf("Лог: %s\n", g_opts.log_path);
        printf("Остановить: ttn_web --stop\n");
        return EXIT_SUCCESS;
    }

    /* Потомок: новая сессия, без управляющего терминала. */
    setsid();
    return TTN_BG_CHILD_CONTINUE;
}

#endif

/* ---------------------------------------------------------------------- */
/* Служба Windows: аргументы для binPath                                   */
/* ---------------------------------------------------------------------- */

static void build_service_args(char *out, size_t out_len)
{
    char cfg[1200];
    char abs_path[1024];
    char abs_pid[1024];
    char abs_log[1024];

    cfg[0] = '\0';
    if (g_opts.have_config) {
        /* Служба стартует с рабочим каталогом System32 — пути только абсолютные. */
        make_absolute(g_opts.config_path, abs_path, sizeof(abs_path));
        snprintf(cfg, sizeof(cfg), " --config \"%s\"", abs_path);
    }

    make_absolute(g_opts.pid_path, abs_pid, sizeof(abs_pid));
    make_absolute(g_opts.log_path, abs_log, sizeof(abs_log));

    snprintf(out, out_len,
             "--service --service-name \"%s\" --port %d --host %s%s "
             "--pid-file \"%s\" --log \"%s\"",
             g_opts.service_name, g_opts.port, g_opts.bind_addr, cfg,
             abs_pid, abs_log);
}

static int install_service(void)
{
    char args[2600];
    char err[512];
    int rc;

    build_service_args(args, sizeof(args));
    ttn_logf("Параметры службы: ttn_web.exe %s", args);
    rc = ttn_service_install(g_opts.service_name, TTN_SERVICE_DISPLAY, args, 1);
    if (rc != 0) {
        ttn_service_error_text(rc, err, sizeof(err));
        ttn_logf("Не удалось установить службу: %s", err);
        if (rc == 5 /* ERROR_ACCESS_DENIED */)
            ttn_logf("Запустите установку от имени администратора "
                     "(правый клик → «Запуск от имени администратора»).");
        return EXIT_FAILURE;
    }

    ttn_logf("Служба «%s» установлена: автозапуск при загрузке Windows",
             g_opts.service_name);
    ttn_logf("Адрес: http://%s:%d/",
             strcmp(g_opts.bind_addr, "0.0.0.0") == 0 ? "127.0.0.1" : g_opts.bind_addr,
             g_opts.port);
#if defined(_WIN32)
    ttn_logf("Лог: %s", g_opts.log_path);
#endif
    ttn_logf("Управление: services.msc, или: sc query %s / sc stop %s",
             g_opts.service_name, g_opts.service_name);
    return EXIT_SUCCESS;
}

static int uninstall_service(void)
{
    char err[512];
    int rc = ttn_service_uninstall(g_opts.service_name);

    if (rc != 0) {
        ttn_service_error_text(rc, err, sizeof(err));
        ttn_logf("Не удалось удалить службу: %s", err);
        if (rc == 5)
            ttn_logf("Нужны права администратора.");
        return EXIT_FAILURE;
    }
    ttn_logf("Служба «%s» остановлена и удалена.", g_opts.service_name);
    return EXIT_SUCCESS;
}

static int show_service_status(void)
{
    int exists = ttn_service_exists(g_opts.service_name);

    if (exists == 1) {
        ttn_logf("Служба «%s» установлена. Состояние: sc query %s",
                 g_opts.service_name, g_opts.service_name);
        return EXIT_SUCCESS;
    }
    if (exists == 0) {
        ttn_logf("Служба «%s» не установлена.", g_opts.service_name);
        return EXIT_FAILURE;
    }
    ttn_logf("Не удалось опросить SCM (нужны права администратора?).");
    return EXIT_FAILURE;
}

/* ---------------------------------------------------------------------- */
/* main                                                                    */
/* ---------------------------------------------------------------------- */

int main(int argc, char **argv)
{
    const char *config_path = NULL;
    int port_from_arg = 0;
    int i;
    int rc;

    ttn_console_init();
    memset(&g_opts, 0, sizeof(g_opts));
    g_cfg_loaded = 0;
    memset(&g_cfg, 0, sizeof(g_cfg));

    g_opts.port = TTN_WEB_DEF_PORT;
    snprintf(g_opts.bind_addr, sizeof(g_opts.bind_addr), "0.0.0.0");
    g_opts.max_upload_mb = TTN_WEB_DEF_UPLOAD_MB;
    g_opts.workers = 4;
    snprintf(g_opts.service_name, sizeof(g_opts.service_name),
             TTN_SERVICE_NAME_DEFAULT);

    for (i = 1; i < argc; i++) {
        const char *arg = argv[i];
        const char *next = (i + 1 < argc) ? argv[i + 1] : NULL;

        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            print_usage(argv[0]);
            return EXIT_SUCCESS;
        } else if (strcmp(arg, "--version") == 0 || strcmp(arg, "-V") == 0) {
            printf("ttn_web %s (TTN web filler)\n", TTN_WEB_VERSION);
            return EXIT_SUCCESS;
        } else if (strcmp(arg, "--port") == 0 && next) {
            g_opts.port = atoi(next);
            port_from_arg = 1;
            i++;
        } else if (strcmp(arg, "--host") == 0 && next) {
            snprintf(g_opts.bind_addr, sizeof(g_opts.bind_addr), "%s", next);
            i++;
        } else if (strcmp(arg, "--config") == 0 && next) {
            config_path = next;
            i++;
        } else if (strcmp(arg, "--max-upload") == 0 && next) {
            g_opts.max_upload_mb = atoi(next);
            i++;
        } else if (strcmp(arg, "--workers") == 0 && next) {
            g_opts.workers = atoi(next);
            i++;
        } else if (strcmp(arg, "--log") == 0 && next) {
            snprintf(g_opts.log_path, sizeof(g_opts.log_path), "%s", next);
            i++;
        } else if (strcmp(arg, "--pid-file") == 0 && next) {
            snprintf(g_opts.pid_path, sizeof(g_opts.pid_path), "%s", next);
            i++;
        } else if (strcmp(arg, "--service-name") == 0 && next) {
            snprintf(g_opts.service_name, sizeof(g_opts.service_name), "%s", next);
            i++;
        } else if (strcmp(arg, "--open") == 0) {
            g_opts.do_open = 1;
        } else if (strcmp(arg, "--background") == 0) {
            g_opts.background = 1;
        } else if (strcmp(arg, "--daemon-child") == 0) {
            g_opts.daemon_child = 1;
        } else if (strcmp(arg, "--service") == 0) {
            g_opts.service = 1;
        } else if (strcmp(arg, "--install-service") == 0) {
            g_opts.install_service = 1;
        } else if (strcmp(arg, "--uninstall-service") == 0) {
            g_opts.uninstall_service = 1;
        } else if (strcmp(arg, "--service-status") == 0) {
            g_opts.show_status = 1;
        } else if (strcmp(arg, "--stop") == 0) {
            g_opts.stop = 1;
        } else {
            fprintf(stderr, "Неизвестный аргумент: %s\n\n", arg);
            print_usage(argv[0]);
            return EXIT_FAILURE;
        }
    }

    if (config_path) {
        snprintf(g_opts.config_path, sizeof(g_opts.config_path), "%s", config_path);
        g_opts.have_config = 1;
    }

    /* Переменная окружения PORT (хостинг/контейнеры); явный --port важнее. */
    if (!port_from_arg) {
        const char *env_port = getenv("PORT");
        if (env_port && env_port[0]) {
            int p = atoi(env_port);
            if (p > 0 && p <= 65535)
                g_opts.port = p;
        }
    }

    if (g_opts.port <= 0 || g_opts.port > 65535) {
        fprintf(stderr, "Некорректный порт: %d\n", g_opts.port);
        return EXIT_FAILURE;
    }
    if (g_opts.max_upload_mb <= 0 || g_opts.max_upload_mb > 1024) {
        fprintf(stderr, "Некорректный --max-upload: %d МБ\n", g_opts.max_upload_mb);
        return EXIT_FAILURE;
    }
    if (g_opts.workers <= 0 || g_opts.workers > 64)
        g_opts.workers = 4;

    /* Имя службы: только безопасные символы (попадает в binPath и в SCM). */
    {
        size_t k;
        int bad = 0;

        if (!g_opts.service_name[0] || strlen(g_opts.service_name) > 200)
            bad = 1;
        for (k = 0; !bad && g_opts.service_name[k]; k++) {
            char c = g_opts.service_name[k];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.'))
                bad = 1;
        }
        if (bad) {
            fprintf(stderr, "Некорректное --service-name: '%s' "
                            "(разрешены буквы, цифры, '-', '_', '.')\n",
                    g_opts.service_name);
            return EXIT_FAILURE;
        }
    }

    resolve_paths(&g_opts);

    /* ---- фоновый запуск: порождаем копию без консоли и выходим ---- */
    if (g_opts.background) {
        rc = spawn_background(argc, argv);
#if !defined(_WIN32)
        if (rc == TTN_BG_CHILD_CONTINUE) {
            /* Мы — потомок: дальше работаем как обычный сервер, но без консоли. */
            g_opts.background = 0;
            g_opts.daemon_child = 1;
        } else
#endif
        {
            return rc;
        }
    }

    /*
     * Лог в файл — только когда консоли нет (фон/служба).
     * Установка/удаление службы и --stop выполняются интерактивно,
     * их сообщения должны быть видны в окне.
     */
    if (g_opts.log_path[0] && !g_opts.install_service && !g_opts.uninstall_service &&
        !g_opts.show_status && !g_opts.stop)
        ttn_log_open(g_opts.log_path);

    /* ---- остановка фонового экземпляра ---- */
    if (g_opts.stop) {
        return stop_running_instance(g_opts.pid_path) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    /* ---- служба Windows ---- */
    if (g_opts.install_service) {
        if (ttn_service_supported() != 0) {
            fprintf(stderr, "Установка службы поддерживается только в Windows.\n");
            return EXIT_FAILURE;
        }
        return install_service();
    }
    if (g_opts.uninstall_service) {
        if (ttn_service_supported() != 0) {
            fprintf(stderr, "Удаление службы поддерживается только в Windows.\n");
            return EXIT_FAILURE;
        }
        return uninstall_service();
    }
    if (g_opts.show_status) {
        if (ttn_service_supported() != 0) {
            fprintf(stderr, "Состояние службы доступно только в Windows.\n");
            return EXIT_FAILURE;
        }
        return show_service_status();
    }
    /* Конфигурация и событие мягкой остановки нужны и обычному запуску,
     * и службе Windows. */
#if defined(_WIN32)
    stop_event_create();
#endif

    {
        ttn_config_t *cfg = &g_cfg;

        if (g_opts.have_config) {
            if (parse_ini(g_opts.config_path, cfg) == 0) {
                g_cfg_loaded = 1;
                ttn_logf("Конфигурация: %s (%d полей)", g_opts.config_path, cfg->count);
            } else {
                ttn_logf("Внимание: не удалось прочитать '%s', "
                         "значения по умолчанию не загружены", g_opts.config_path);
            }
        } else {
            ttn_logf("Конфигурация не найдена — поля пустые "
                     "(укажите --config settings.ini)");
        }
    }

    if (g_opts.service) {
        if (ttn_service_supported() != 0) {
            fprintf(stderr, "Режим --service поддерживается только в Windows.\n");
            return EXIT_FAILURE;
        }
        rc = ttn_service_dispatch(run_server, g_opts.service_name);
#if defined(_WIN32)
        if (rc == ERROR_FAILED_SERVICE_CONTROLLER_CONNECT)
            ttn_logf("Запуск не из SCM: используйте --install-service "
                     "или обычный запуск без --service");
#endif
        if (rc != 0)
            ttn_logf("Служба завершилась с кодом %d", rc);
        return rc == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    /* ---- обычный запуск ---- */

    if (!g_opts.daemon_child && !g_opts.service) {
        ttn_logf("ТТН веб-сервер %s", TTN_WEB_VERSION);
        ttn_logf("Адрес: http://%s:%d/",
                 strcmp(g_opts.bind_addr, "0.0.0.0") == 0 ? "127.0.0.1" : g_opts.bind_addr,
                 g_opts.port);
        ttn_logf("Лимит: %d МБ, одновременных обработок: %d",
                 g_opts.max_upload_mb, g_opts.workers);
        ttn_logf("Остановка: Ctrl+C");
        if (g_opts.log_path[0])
            ttn_logf("Лог: %s", g_opts.log_path);
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    if (g_opts.do_open && !g_opts.service) {
        char url[128];
        snprintf(url, sizeof(url), "http://%s:%d/",
                 strcmp(g_opts.bind_addr, "0.0.0.0") == 0 ? "127.0.0.1" : g_opts.bind_addr,
                 g_opts.port);
        open_browser(url);
    }

    return run_server();
}
