/*
 * ttn_pdf.h — Заполнение AcroForm-полей ТТН в PDF (MuPDF).
 *
 * Ядро умеет работать как с файлами (CLI), так и с буферами в памяти
 * (веб-сервер: PDF приходит в теле HTTP-запроса, ответ уходит байтами).
 *
 * Все функции, работающие с буферами, thread-safe: каждая создаёт собственный
 * fz_context, поэтому их можно вызывать из разных потоков одновременно.
 */

#ifndef TTN_PDF_H
#define TTN_PDF_H

#include <stddef.h>

#include "ttn_config.h"

/* Коды возврата ttn_pdf_process_* */
#define TTN_PDF_OK 0
#define TTN_PDF_ERR_ARGS (-1)   /* некорректные аргументы */
#define TTN_PDF_ERR_INPUT (-2)  /* входной PDF не читается / не PDF */
#define TTN_PDF_ERR_MEMORY (-3) /* не хватило памяти */
#define TTN_PDF_ERR_MUPDF (-4)  /* ошибка MuPDF при обработке */
#define TTN_PDF_ERR_TIME (-5)   /* документ слишком тяжёлый/долгий */

/* Описание стандартного поля ТТН. */
typedef struct {
    const char *name; /* имя поля AcroForm (/T) */
    const char *key;  /* ASCII-ключ для форм веб-сервера */
    float x;          /* левая координата (от левого края страницы) */
    float y;          /* верхняя координата (от верхнего края страницы) */
    float w;          /* ширина */
    float h;          /* высота */
} ttn_field_t;

/* Список стандартных полей ТТН. Возвращает указатель на статический массив. */
const ttn_field_t *ttn_fields(size_t *count);

/* Значение поля по умолчанию (пустое, если не переопределено). */
const char *ttn_default_value(const char *field);

/* Найти ASCII-ключ поля по имени поля (или NULL). */
const char *ttn_field_key_by_name(const char *name);

/* Найти имя поля по ASCII-ключу (или NULL). */
const char *ttn_field_name_by_key(const char *key);

/*
 * Добавить 5 стандартных полей ТТН в PDF, находящийся в памяти.
 *
 * in/in_len     — входной PDF;
 * cfg           — значения полей (может быть NULL — тогда значения пустые);
 * out/out_len   — результат: malloc-буфер, который освобождает вызывающий
 *                 через free(); *out = NULL при ошибке;
 * err/err_len   — человекочитаемое описание ошибки (UTF-8, может быть NULL).
 *
 * Возвращает TTN_PDF_OK или отрицательный код TTN_PDF_ERR_*.
 */
int ttn_pdf_process_buffer(const unsigned char *in, size_t in_len,
                           const ttn_config_t *cfg,
                           unsigned char **out, size_t *out_len,
                           char *err, size_t err_len);

/*
 * Добавить одно поле с произвольными координатами (в точках, Y от верхнего края).
 * Семантика возврата и владения буфером — как у ttn_pdf_process_buffer().
 */
int ttn_pdf_process_buffer_single(const unsigned char *in, size_t in_len,
                                  const char *field_name, const char *field_value,
                                  float x0, float y0, float x1, float y1,
                                  unsigned char **out, size_t *out_len,
                                  char *err, size_t err_len);

/* Файловые обёртки (CLI). Возвращают TTN_PDF_OK или отрицательный код. */
int ttn_pdf_process_file(const char *in_path, const char *out_path,
                         const ttn_config_t *cfg, char *err, size_t err_len);

int ttn_pdf_process_file_single(const char *in_path, const char *out_path,
                                const char *field_name, const char *field_value,
                                float x0, float y0, float x1, float y1,
                                char *err, size_t err_len);

#endif /* TTN_PDF_H */
