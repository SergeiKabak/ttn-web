/*
 * ttn_multipart.c — разбор multipart/form-data (файл + текстовые поля).
 *
 * Реализовано «вручную», без внешних библиотек: нужно только вытащить части
 * из тела запроса. Данные не копируются — части указывают внутрь буфера тела.
 */

#include "ttn_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ttn_multipart.h"

/* ---------------------------------------------------------------------- */
/* Вспомогательные функции                                                 */
/* ---------------------------------------------------------------------- */

static int ci_equal_prefix(const char *s, const char *prefix)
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

static void copy_limited(char *dst, size_t cap, const char *src, size_t len)
{
    size_t i = 0;

    if (cap == 0)
        return;
    while (i < len && i + 1 < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

/* Поиск подстроки начиная с позиции from. Возвращает индекс или -1. */
static long find_bytes(const unsigned char *hay, size_t hay_len,
                       const unsigned char *needle, size_t needle_len,
                       size_t from)
{
    size_t i;

    if (needle_len == 0 || hay_len < needle_len)
        return -1;

    for (i = from; i + needle_len <= hay_len; i++) {
        if (hay[i] == needle[0] && memcmp(hay + i, needle, needle_len) == 0)
            return (long)i;
    }
    return -1;
}

static int hex_value(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/* Декодирование %XX на месте (для filename* RFC 2231). */
static void percent_decode(char *s)
{
    char *src = s;
    char *dst = s;

    while (*src) {
        if (*src == '%' && hex_value((unsigned char)src[1]) >= 0 &&
            hex_value((unsigned char)src[2]) >= 0) {
            int hi = hex_value((unsigned char)src[1]);
            int lo = hex_value((unsigned char)src[2]);
            *dst++ = (char)((hi << 4) | lo);
            src += 3;
        } else {
            *dst++ = *src++;
        }
    }
    *dst = '\0';
}

/* Извлекает значение параметра (name=... / filename=...) из строки заголовка.
 * Поддерживает кавычки и filename*=UTF-8''... */
static void extract_param(const char *header, const char *param,
                          char *out, size_t out_len)
{
    size_t plen = strlen(param);
    const char *p = header;

    out[0] = '\0';

    while ((p = strchr(p, ';')) != NULL) {
        const char *value;
        const char *end;
        int extended = 0;

        p++;
        while (*p == ' ' || *p == '\t')
            p++;

        if (ci_equal_prefix(p, param)) {
            value = p + plen;
            if (*value == '*') { /* filename*=UTF-8''... */
                extended = 1;
                value++;
            }
            while (*value == ' ' || *value == '\t')
                value++;
            if (*value != '=')
                continue;
            value++;
            while (*value == ' ' || *value == '\t')
                value++;

            if (*value == '"') {
                value++;
                end = strchr(value, '"');
            } else {
                end = value;
                while (*end && *end != ';' && *end != ' ')
                    end++;
            }
            if (!end)
                return;

            if (extended) {
                /* Пропускаем "UTF-8''" (charset'language'). */
                const char *q = value;
                int quotes = 0;
                while (q < end && quotes < 2) {
                    if (*q == '\'')
                        quotes++;
                    q++;
                }
                if (quotes == 2)
                    value = q;
            }

            copy_limited(out, out_len, value, (size_t)(end - value));
            if (extended)
                percent_decode(out);
            return;
        }
    }
}

/* ---------------------------------------------------------------------- */
/* Основной разбор                                                         */
/* ---------------------------------------------------------------------- */

/* Извлекает boundary из Content-Type. 0 — успех. */
static int extract_boundary(const char *content_type, char *out, size_t out_len)
{
    const char *p;

    out[0] = '\0';
    if (!content_type || !ci_equal_prefix(content_type, "multipart/form-data"))
        return -1;

    p = content_type;
    while ((p = strchr(p, ';')) != NULL) {
        p++;
        while (*p == ' ' || *p == '\t')
            p++;
        if (ci_equal_prefix(p, "boundary")) {
            const char *value = p + 8;
            const char *end;

            while (*value == ' ' || *value == '\t')
                value++;
            if (*value != '=')
                continue;
            value++;
            while (*value == ' ' || *value == '\t')
                value++;

            if (*value == '"') {
                value++;
                end = strchr(value, '"');
            } else {
                end = value;
                while (*end && *end != ';' && *end != ' ' && *end != '\t')
                    end++;
            }
            if (!end || end == value)
                return -1;
            copy_limited(out, out_len, value, (size_t)(end - value));
            return out[0] ? 0 : -1;
        }
    }
    return -1;
}

/* Разбирает блок заголовков части (до пустой строки). */
static void parse_part_headers(const unsigned char *headers, size_t headers_len,
                               ttn_multipart_part_t *part)
{
    size_t i = 0;

    part->name[0] = '\0';
    part->filename[0] = '\0';
    part->content_type[0] = '\0';

    while (i < headers_len) {
        size_t line_start = i;
        size_t line_len;
        char line[512];

        while (i < headers_len && !(headers[i] == '\r' && i + 1 < headers_len &&
                                    headers[i + 1] == '\n'))
            i++;
        line_len = i - line_start;
        i += 2; /* пропускаем CRLF */

        copy_limited(line, sizeof(line), (const char *)(headers + line_start),
                     line_len);

        if (ci_equal_prefix(line, "Content-Disposition:")) {
            extract_param(line, "name", part->name, sizeof(part->name));
            extract_param(line, "filename", part->filename, sizeof(part->filename));
        } else if (ci_equal_prefix(line, "Content-Type:")) {
            const char *value = line + strlen("Content-Type:");
            size_t k = 0;
            while (*value == ' ' || *value == '\t')
                value++;
            while (value[k] && value[k] != ';' && value[k] != '\r' &&
                   value[k] != '\n' && k + 1 < sizeof(part->content_type))
                k++;
            copy_limited(part->content_type, sizeof(part->content_type), value, k);
        }
    }
}

int ttn_multipart_parse(const char *content_type,
                        const unsigned char *body, size_t body_len,
                        ttn_multipart_part_t *parts, int max_parts,
                        int *out_count)
{
    char boundary[128];
    char delimiter[160];
    size_t delim_len;
    long pos;
    int count = 0;

    if (out_count)
        *out_count = 0;
    if (!body || body_len == 0 || !parts || max_parts <= 0)
        return -1;
    if (extract_boundary(content_type, boundary, sizeof(boundary)) != 0)
        return -1;

    delim_len = strlen(boundary) + 2;
    if (delim_len + 1 > sizeof(delimiter))
        return -1;
    delimiter[0] = '-';
    delimiter[1] = '-';
    memcpy(delimiter + 2, boundary, strlen(boundary) + 1);

    pos = find_bytes(body, body_len, (const unsigned char *)delimiter, delim_len, 0);
    if (pos < 0)
        return -1;
    pos += (long)delim_len;

    for (;;) {
        size_t part_start, data_start, data_end;
        long headers_end, next_delim;
        unsigned char crlf_delim[168];
        ttn_multipart_part_t *part;

        /* Конец multipart: "--" сразу после разделителя. */
        if ((size_t)pos + 1 < body_len && body[pos] == '-' && body[pos + 1] == '-')
            break;

        /* Пропускаем CRLF после разделителя. */
        while ((size_t)pos < body_len && (body[pos] == '\r' || body[pos] == '\n'))
            pos++;
        if ((size_t)pos >= body_len)
            break;

        if (count >= max_parts)
            return -2;

        part_start = (size_t)pos;
        headers_end = find_bytes(body, body_len,
                                 (const unsigned char *)"\r\n\r\n", 4,
                                 part_start);
        if (headers_end < 0)
            return -1;

        data_start = (size_t)headers_end + 4;

        /* Конец данных части: CRLF + "--boundary". */
        memcpy(crlf_delim, "\r\n", 2);
        memcpy(crlf_delim + 2, delimiter, delim_len);
        next_delim = find_bytes(body, body_len, crlf_delim, delim_len + 2, data_start);
        if (next_delim < 0) {
            /* Последняя часть без закрывающего разделителя. */
            data_end = body_len;
            if (data_end > data_start && body[data_end - 1] == '\n')
                data_end--;
            if (data_end > data_start && body[data_end - 1] == '\r')
                data_end--;
            pos = (long)body_len;
        } else {
            data_end = (size_t)next_delim;
            pos = next_delim + 2 + (long)delim_len;
        }
        if (data_end < data_start)
            data_end = data_start;

        part = &parts[count];
        memset(part, 0, sizeof(*part));
        parse_part_headers(body + part_start,
                           (size_t)(headers_end - (long)part_start), part);
        part->data = body + data_start;
        part->len = data_end - data_start;
        count++;

        if ((size_t)pos >= body_len)
            break;
    }

    if (out_count)
        *out_count = count;
    return count > 0 ? 0 : -1;
}
