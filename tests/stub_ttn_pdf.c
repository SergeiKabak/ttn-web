/*
 * stub_ttn_pdf.c — ЗАГЛУШКА PDF-ядра. Только для тестов!
 *
 * Нужна, чтобы проверить платформенный слой веб-сервера (Winsock, потоки,
 * select, разбор HTTP) под Windows/Wine без сборки MuPDF под MinGW.
 * В поставку не входит: настоящий сервер собирается с ttn_pdf.c + MuPDF.
 *
 * Сборка (см. tests/test_mingw.sh):
 *   x86_64-w64-mingw32-gcc -DTTN_WEB_STUB ... ttn_web.c ttn_http.c \
 *       ttn_multipart.c ttn_config.c ttn_compat.c tests/stub_ttn_pdf.c
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "ttn_pdf.h"

static const ttn_field_t STUB_FIELDS[] = {
    {"Автомобиль",              "car",         65.0f, 160.0f, 200.0f, 10.0f},
    {"Водитель",                "driver",      55.0f, 187.5f, 200.0f, 10.0f},
    {"Отпуск разрешил",         "released_by", 20.0f, 451.0f, 200.0f, 10.0f},
    {"Сдал грузоотправитель",   "handed_by",   20.0f, 473.0f, 200.0f, 10.0f},
    {"Товар к перевозке принял","accepted_by",307.5f, 451.0f, 200.0f, 10.0f},
};

#define STUB_COUNT (sizeof(STUB_FIELDS) / sizeof(STUB_FIELDS[0]))

static const char STUB_PDF[] =
    "%PDF-1.4\n"
    "% Stub PDF: настоящий сервер собирается с ttn_pdf.c (MuPDF)\n"
    "1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj\n"
    "2 0 obj<</Type/Pages/Kids[3 0 R]/Count 1>>endobj\n"
    "3 0 obj<</Type/Page/Parent 2 0 R/MediaBox[0 0 595 842]>>endobj\n"
    "trailer<</Root 1 0 R>>\n"
    "%%EOF\n";

const ttn_field_t *ttn_fields(size_t *count)
{
    if (count)
        *count = STUB_COUNT;
    return STUB_FIELDS;
}

const char *ttn_default_value(const char *field)
{
    (void)field;
    return "";
}

const char *ttn_field_key_by_name(const char *name)
{
    size_t i;

    for (i = 0; i < STUB_COUNT; i++) {
        if (strcmp(STUB_FIELDS[i].name, name) == 0)
            return STUB_FIELDS[i].key;
    }
    return NULL;
}

const char *ttn_field_name_by_key(const char *key)
{
    size_t i;

    for (i = 0; i < STUB_COUNT; i++) {
        if (strcmp(STUB_FIELDS[i].key, key) == 0)
            return STUB_FIELDS[i].name;
    }
    return NULL;
}

static int stub_out(const unsigned char *in, size_t in_len,
                    unsigned char **out, size_t *out_len,
                    char *err, size_t err_len)
{
    size_t n = sizeof(STUB_PDF) - 1;
    unsigned char *buf;

    if (err && err_len)
        err[0] = '\0';

    if (!in || in_len < 4 || memcmp(in, "%PDF", 4) != 0) {
        if (err && err_len)
            snprintf(err, err_len, "stub: на входе не PDF");
        return TTN_PDF_ERR_INPUT;
    }

    buf = (unsigned char *)malloc(n);
    if (!buf)
        return TTN_PDF_ERR_MEMORY;
    memcpy(buf, STUB_PDF, n);
    *out = buf;
    *out_len = n;
    return TTN_PDF_OK;
}

int ttn_pdf_process_buffer(const unsigned char *in, size_t in_len,
                           const ttn_config_t *cfg,
                           unsigned char **out, size_t *out_len,
                           char *err, size_t err_len)
{
    (void)cfg;
    return stub_out(in, in_len, out, out_len, err, err_len);
}

int ttn_pdf_process_buffer_single(const unsigned char *in, size_t in_len,
                                  const char *field_name, const char *field_value,
                                  float x0, float y0, float x1, float y1,
                                  unsigned char **out, size_t *out_len,
                                  char *err, size_t err_len)
{
    (void)field_name; (void)field_value;
    (void)x0; (void)y0; (void)x1; (void)y1;
    return stub_out(in, in_len, out, out_len, err, err_len);
}

int ttn_pdf_process_file(const char *in_path, const char *out_path,
                         const ttn_config_t *cfg, char *err, size_t err_len)
{
    (void)in_path; (void)out_path; (void)cfg; (void)err; (void)err_len;
    return TTN_PDF_ERR_ARGS;
}

int ttn_pdf_process_file_single(const char *in_path, const char *out_path,
                                const char *field_name, const char *field_value,
                                float x0, float y0, float x1, float y1,
                                char *err, size_t err_len)
{
    (void)in_path; (void)out_path; (void)field_name; (void)field_value;
    (void)x0; (void)y0; (void)x1; (void)y1; (void)err; (void)err_len;
    return TTN_PDF_ERR_ARGS;
}
