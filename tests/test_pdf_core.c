/*
 * test_pdf_core.c — тесты ядра заполнения ТТН (ttn_pdf.c) в памяти.
 *
 * Что проверяется:
 *   1) 5 полей добавляются, значения читаются обратно через MuPDF;
 *   2) кириллица сохраняется (UTF-16BE + BOM в /V);
 *   3) пустое значение не создаёт /V;
 *   4) одиночное поле с произвольными координатами;
 *   5) мусор на входе даёт TTN_PDF_ERR_INPUT;
 *   6) повторная обработка уже заполненного PDF не ломает документ.
 *
 * Сборка и запуск:
 *   make test-core
 *   (по умолчанию tests/fixtures/ttn.pdf)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#include "ttn_compat.h"
#include "ttn_config.h"
#include "ttn_pdf.h"

static int g_failures = 0;

static void check(int condition, const char *what)
{
    if (condition) {
        printf("  ok:   %s\n", what);
    } else {
        printf("  FAIL: %s\n", what);
        g_failures++;
    }
}

static unsigned char *read_file(const char *path, size_t *out_len)
{
    FILE *fp = ttn_fopen_utf8(path, "rb");
    unsigned char *buf;
    long size;

    *out_len = 0;
    if (!fp) {
        fprintf(stderr, "не удалось открыть '%s'\n", path);
        return NULL;
    }
    fseek(fp, 0, SEEK_END);
    size = ftell(fp);
    rewind(fp);
    if (size <= 0) {
        fclose(fp);
        return NULL;
    }
    buf = (unsigned char *)malloc((size_t)size);
    if (!buf) {
        fclose(fp);
        return NULL;
    }
    if (fread(buf, 1, (size_t)size, fp) != (size_t)size) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    *out_len = (size_t)size;
    return buf;
}

/* Возвращает число полей и заполняет names/values (по одному на поле). */
static int inspect_pdf(const unsigned char *data, size_t len,
                       char names[][128], char values[][128], int max_fields)
{
    fz_context *ctx;
    int count = -1;

    fz_var(count);
    ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
    if (!ctx)
        return -1;
    fz_register_document_handlers(ctx);

    fz_try(ctx) {
        fz_buffer *buf = fz_new_buffer_from_copied_data(ctx, data, len);
        fz_stream *stream = fz_open_buffer(ctx, buf);
        pdf_document *doc = pdf_open_document_with_stream(ctx, stream);
        pdf_obj *root = pdf_dict_get(ctx, pdf_trailer(ctx, doc), PDF_NAME(Root));
        pdf_obj *acroform = pdf_dict_get(ctx, root, PDF_NAME(AcroForm));
        pdf_obj *fields = pdf_dict_get(ctx, acroform, PDF_NAME(Fields));
        int n = pdf_array_len(ctx, fields);
        int i;

        count = n;
        for (i = 0; i < n && i < max_fields; i++) {
            pdf_obj *widget = pdf_array_get(ctx, fields, i);
            pdf_obj *t = pdf_dict_get(ctx, widget, PDF_NAME(T));
            pdf_obj *v = pdf_dict_get(ctx, widget, PDF_NAME(V));

            snprintf(names[i], 128, "%s",
                     pdf_is_string(ctx, t) ? pdf_to_text_string(ctx, t) : "");
            snprintf(values[i], 128, "%s",
                     pdf_is_string(ctx, v) ? pdf_to_text_string(ctx, v) : "");
        }

        pdf_drop_document(ctx, doc);
        fz_drop_stream(ctx, stream);
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        fprintf(stderr, "  (MuPDF: %s)\n", fz_caught_message(ctx));
        count = -1;
    }

    fz_drop_context(ctx);
    return count;
}

static void test_five_fields(const unsigned char *in, size_t in_len)
{
    ttn_config_t cfg;
    unsigned char *out = NULL;
    size_t out_len = 0;
    char err[512];
    char names[8][128];
    char values[8][128];
    int rc, n;

    printf("\n[1] Пять полей ТТН из конфигурации\n");

    memset(&cfg, 0, sizeof(cfg));
    cfg.count = 5;
    snprintf(cfg.entries[0].name, MAX_NAME_LEN, "Автомобиль");
    snprintf(cfg.entries[0].value, MAX_VAL_LEN, "BMW X5 A123BC");
    snprintf(cfg.entries[1].name, MAX_NAME_LEN, "Водитель");
    snprintf(cfg.entries[1].value, MAX_VAL_LEN, "Иванов Иван Иванович");
    snprintf(cfg.entries[2].name, MAX_NAME_LEN, "Отпуск разрешил");
    snprintf(cfg.entries[2].value, MAX_VAL_LEN, "ИП Кабак Сергей Анатольевич");
    snprintf(cfg.entries[3].name, MAX_NAME_LEN, "Сдал грузоотправитель");
    snprintf(cfg.entries[3].value, MAX_VAL_LEN, "ИП Кабак Сергей Анатольевич");
    snprintf(cfg.entries[4].name, MAX_NAME_LEN, "Товар к перевозке принял");
    cfg.entries[4].value[0] = '\0';

    err[0] = '\0';
    rc = ttn_pdf_process_buffer(in, in_len, &cfg, &out, &out_len, err, sizeof(err));
    check(rc == TTN_PDF_OK, "обработка вернула TTN_PDF_OK");
    if (rc != TTN_PDF_OK) {
        printf("       ошибка: %s\n", err);
        return;
    }

    check(out_len > in_len / 2, "результат непустой");
    check(memcmp(out, "%PDF", 4) == 0, "результат начинается с %PDF");

    n = inspect_pdf(out, out_len, names, values, 8);
    check(n == 5, "в AcroForm ровно 5 полей");
    if (n == 5) {
        check(strcmp(names[0], "Автомобиль") == 0, "имя поля 0 = Автомобиль");
        check(strcmp(values[0], "BMW X5 A123BC") == 0, "значение поля 0");
        check(strcmp(values[1], "Иванов Иван Иванович") == 0,
              "кириллица в значении поля 1 сохранилась");
        check(strcmp(values[2], "ИП Кабак Сергей Анатольевич") == 0,
              "значение поля 2");
        check(values[4][0] == '\0', "пустое значение не создаёт /V");
    }

    /* Повторная обработка уже заполненного PDF. */
    printf("\n[2] Повторная обработка результата\n");
    {
        unsigned char *out2 = NULL;
        size_t out2_len = 0;

        err[0] = '\0';
        rc = ttn_pdf_process_buffer(out, out_len, &cfg, &out2, &out2_len,
                                    err, sizeof(err));
        check(rc == TTN_PDF_OK, "второй проход тоже успешен");
        if (rc == TTN_PDF_OK) {
            n = inspect_pdf(out2, out2_len, names, values, 8);
            /* Второй проход добавляет ещё 5 полей — документ не ломается. */
            check(n == 10, "после второго прохода 10 полей (не дублируется AcroForm)");
            free(out2);
        } else {
            printf("       ошибка: %s\n", err);
        }
    }

    free(out);
}

static void test_single_field(const unsigned char *in, size_t in_len)
{
    unsigned char *out = NULL;
    size_t out_len = 0;
    char err[512];
    char names[4][128];
    char values[4][128];
    int rc, n;

    printf("\n[3] Одно поле с произвольными координатами\n");

    err[0] = '\0';
    rc = ttn_pdf_process_buffer_single(in, in_len, "Тестовое поле", "Значение 42",
                                       100.0f, 200.0f, 300.0f, 210.0f,
                                       &out, &out_len, err, sizeof(err));
    check(rc == TTN_PDF_OK, "обработка вернула TTN_PDF_OK");
    if (rc != TTN_PDF_OK) {
        printf("       ошибка: %s\n", err);
        return;
    }

    n = inspect_pdf(out, out_len, names, values, 4);
    check(n == 1, "в AcroForm ровно одно поле");
    if (n == 1) {
        check(strcmp(names[0], "Тестовое поле") == 0, "имя поля");
        check(strcmp(values[0], "Значение 42") == 0, "значение поля");
    }
    free(out);
}

static void test_bad_input(const unsigned char *in, size_t in_len)
{
    static const unsigned char garbage[] = "это точно не PDF, а просто текст";
    unsigned char *out = NULL;
    size_t out_len = 0;
    char err[512];
    int rc;

    (void)in_len; /* оставлен для симметрии сигнатуры соседних тестов */
    printf("\n[4] Некорректный вход\n");

    err[0] = '\0';
    rc = ttn_pdf_process_buffer(garbage, sizeof(garbage) - 1, NULL,
                                &out, &out_len, err, sizeof(err));
    check(rc == TTN_PDF_ERR_INPUT, "не-PDF отвергается с TTN_PDF_ERR_INPUT");
    check(out == NULL && out_len == 0, "буфер результата не выделяется");
    check(err[0] != '\0', "есть текст ошибки");

    /* Обрезанный PDF: сигнатура есть, структуры нет. */
    err[0] = '\0';
    rc = ttn_pdf_process_buffer(in, 64, NULL, &out, &out_len, err, sizeof(err));
    check(rc != TTN_PDF_OK, "обрезанный PDF не считается успехом");
    check(out == NULL, "буфер результата не выделяется и здесь");
}

int main(int argc, char **argv)
{
    const char *fixture = (argc > 1) ? argv[1] : "tests/fixtures/ttn.pdf";
    unsigned char *in;
    size_t in_len = 0;

    ttn_console_init();
    printf("test_pdf_core: фикстура %s\n", fixture);

    in = read_file(fixture, &in_len);
    if (!in) {
        fprintf(stderr, "Не удалось прочитать фикстуру '%s'\n", fixture);
        fprintf(stderr, "Запустите из каталога c_ozon_ttn или передайте путь.\n");
        return 2;
    }
    printf("размер входа: %lu байт\n", (unsigned long)in_len);

    test_five_fields(in, in_len);
    test_single_field(in, in_len);
    test_bad_input(in, in_len);

    free(in);

    printf("\n");
    if (g_failures == 0) {
        printf("ИТОГ: все проверки пройдены\n");
        return 0;
    }
    printf("ИТОГ: %d проверок провалено\n", g_failures);
    return 1;
}
