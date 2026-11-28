/*
 * ttn_pdf.c — заполнение AcroForm-полей ТТН через MuPDF.
 *
 * Логика вынесена из ttn_add_field.c, чтобы её могли использовать сразу два
 * потребителя:
 *   - CLI ttn_add_field (файлы);
 *   - веб-сервер ttn_web (буферы в памяти, без временных файлов).
 *
 * Используемые функции MuPDF:
 *   fz_new_context / fz_drop_context   — контекст (создаётся на каждый вызов);
 *   fz_new_buffer_from_copied_data     — входной PDF в памяти;
 *   fz_open_buffer / fz_stream         — поток чтения из памяти;
 *   pdf_open_document_with_stream      — открыть PDF из потока;
 *   pdf_load_page                      — страница 0;
 *   pdf_create_annot_raw               — виджет (/Widget) на странице;
 *   pdf_new_output_with_buffer         — поток записи в память;
 *   pdf_write_document                 — сохранить PDF в буфер;
 *   fz_buffer_storage                  — получить байты результата.
 */

#include "ttn_compat.h" /* первым: задаёт _POSIX_C_SOURCE */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#include "ttn_pdf.h"

/* ---------------------------------------------------------------------- */
/* Константы полей ТТН (те же координаты, что в Rust-версии и в боте)      */
/* ---------------------------------------------------------------------- */

static const ttn_field_t TTF_FIELDS[] = {
    {"Автомобиль",              "car",         65.0f, 160.0f, 200.0f, 10.0f},
    {"Водитель",                "driver",      55.0f, 187.5f, 200.0f, 10.0f},
    {"Отпуск разрешил",         "released_by", 20.0f, 451.0f, 200.0f, 10.0f},
    {"Сдал грузоотправитель",   "handed_by",   20.0f, 473.0f, 200.0f, 10.0f},
    {"Товар к перевозке принял","accepted_by",307.5f, 451.0f, 200.0f, 10.0f},
};

#define NUM_TTF_FIELDS (sizeof(TTF_FIELDS) / sizeof(TTF_FIELDS[0]))

#define DA_STRING    "/Helvetica 6 Tf 0 0 0 rg"
#define FIELD_MAXLEN 40

const ttn_field_t *ttn_fields(size_t *count)
{
    if (count)
        *count = NUM_TTF_FIELDS;
    return TTF_FIELDS;
}

const char *ttn_default_value(const char *field)
{
    (void)field;
    return "";
}

const char *ttn_field_key_by_name(const char *name)
{
    size_t i;
    if (!name)
        return NULL;
    for (i = 0; i < NUM_TTF_FIELDS; i++) {
        if (strcmp(TTF_FIELDS[i].name, name) == 0)
            return TTF_FIELDS[i].key;
    }
    return NULL;
}

const char *ttn_field_name_by_key(const char *key)
{
    size_t i;
    if (!key)
        return NULL;
    for (i = 0; i < NUM_TTF_FIELDS; i++) {
        if (strcmp(TTF_FIELDS[i].key, key) == 0)
            return TTF_FIELDS[i].name;
    }
    return NULL;
}

/* ---------------------------------------------------------------------- */
/* Вспомогательные функции                                                 */
/* ---------------------------------------------------------------------- */

static void set_err(char *err, size_t err_len, const char *fmt, ...)
{
    va_list ap;
    if (!err || err_len == 0)
        return;
    va_start(ap, fmt);
    vsnprintf(err, err_len, fmt, ap);
    va_end(ap);
    err[err_len - 1] = '\0';
}

/*
 * utf8_to_utf16be_bom
 *
 * Конвертирует UTF-8 строку в UTF-16BE с BOM (0xFE 0xFF) в начале.
 * Именно такая кодировка нужна для PDF-строк с кириллицей.
 * Возвращает malloc-буфер (освобождать free()). NULL при ошибке.
 */
static unsigned char *utf8_to_utf16be_bom(const char *utf8, size_t *out_len)
{
    size_t src_len = strlen(utf8);
    unsigned char *buf = (unsigned char *)malloc(src_len * 4 + 2);
    size_t i = 0, j = 0;

    if (!buf)
        return NULL;

    buf[j++] = 0xFE; /* BOM */
    buf[j++] = 0xFF;

    while (i < src_len) {
        unsigned char c = (unsigned char)utf8[i];
        uint32_t cp;
        int seq_len, k;

        if (c < 0x80) {
            cp = c;
            seq_len = 1;
        } else if ((c & 0xE0) == 0xC0) {
            cp = c & 0x1F;
            seq_len = 2;
        } else if ((c & 0xF0) == 0xE0) {
            cp = c & 0x0F;
            seq_len = 3;
        } else if ((c & 0xF8) == 0xF0) {
            cp = c & 0x07;
            seq_len = 4;
        } else {
            free(buf);
            return NULL;
        }

        if (i + (size_t)seq_len > src_len) {
            free(buf);
            return NULL;
        }

        for (k = 1; k < seq_len; k++) {
            unsigned char cont = (unsigned char)utf8[i + (size_t)k];
            if ((cont & 0xC0) != 0x80) {
                free(buf);
                return NULL;
            }
            cp = (cp << 6) | (cont & 0x3F);
        }

        if (cp < 0x10000) {
            buf[j++] = (unsigned char)(cp >> 8);
            buf[j++] = (unsigned char)(cp & 0xFF);
        } else {
            uint32_t v = cp - 0x10000;
            uint16_t hi = (uint16_t)(0xD800 + (v >> 10));
            uint16_t lo = (uint16_t)(0xDC00 + (v & 0x3FF));
            buf[j++] = (unsigned char)(hi >> 8);
            buf[j++] = (unsigned char)(hi & 0xFF);
            buf[j++] = (unsigned char)(lo >> 8);
            buf[j++] = (unsigned char)(lo & 0xFF);
        }

        i += (size_t)seq_len;
    }

    *out_len = j;
    return buf;
}

/* Положить в словарь boolean по имени (имя создаётся и освобождается здесь). */
static void put_bool_by_name(fz_context *ctx, pdf_obj *dict, const char *key, int value)
{
    pdf_obj *name = pdf_new_name(ctx, key);
    pdf_dict_put_bool(ctx, dict, name, value);
    pdf_drop_obj(ctx, name);
}

/*
 * get_or_create_acroform
 *
 * Возвращает pdf_obj словаря /AcroForm (владение — за вызывающим, нужен
 * pdf_drop_obj). Если словаря нет — создаёт его с пустым /Fields.
 */
static pdf_obj *get_or_create_acroform(fz_context *ctx, pdf_document *doc,
                                       char *err, size_t err_len)
{
    pdf_obj *trailer, *root, *existing, *acroform = NULL, *fields = NULL;

    trailer = pdf_trailer(ctx, doc);
    if (!trailer) {
        set_err(err, err_len, "в PDF отсутствует trailer");
        return NULL;
    }

    root = pdf_dict_get(ctx, trailer, PDF_NAME(Root));
    if (!pdf_is_dict(ctx, root)) {
        set_err(err, err_len, "в PDF отсутствует каталог (/Root)");
        return NULL;
    }

    existing = pdf_dict_get(ctx, root, PDF_NAME(AcroForm));
    if (pdf_is_dict(ctx, existing))
        return pdf_keep_obj(ctx, existing);

    /* /AcroForm может быть косвенной ссылкой. */
    if (pdf_is_indirect(ctx, existing)) {
        pdf_obj *resolved = pdf_resolve_indirect(ctx, existing);
        if (pdf_is_dict(ctx, resolved))
            return pdf_keep_obj(ctx, resolved);
    }

    acroform = pdf_new_dict(ctx, doc, 4);
    if (!acroform) {
        set_err(err, err_len, "не хватило памяти под /AcroForm");
        return NULL;
    }

    fields = pdf_new_array(ctx, doc, 0);
    pdf_dict_puts_drop(ctx, acroform, "Fields", fields);
    put_bool_by_name(ctx, acroform, "NeedAppearances", 1);

    acroform = pdf_add_object_drop(ctx, doc, acroform); /* теперь косвенный объект */
    pdf_dict_put(ctx, root, PDF_NAME(AcroForm), acroform);

    return acroform;
}

/* Гарантировать наличие массива по ключу и вернуть его (взято взаймы). */
static pdf_obj *ensure_array(fz_context *ctx, pdf_document *doc, pdf_obj *dict,
                             pdf_obj *key)
{
    pdf_obj *arr = pdf_dict_get(ctx, dict, key);

    if (pdf_is_array(ctx, arr))
        return arr;

    arr = pdf_new_array(ctx, doc, 0);
    pdf_dict_put(ctx, dict, key, arr);
    pdf_drop_obj(ctx, arr);
    return pdf_dict_get(ctx, dict, key);
}

/*
 * get_page_geometry
 *
 * Возвращает /MediaBox страницы (с учётом наследования от /Pages) и /Rotate.
 * При отсутствии /MediaBox берётся A4 (595x842).
 */
typedef struct {
    float llx, lly, urx, ury;
    int rotate;
} ttn_page_geom_t;

static pdf_obj *get_inheritable(fz_context *ctx, pdf_obj *obj, pdf_obj *key)
{
    int depth = 0;

    while (obj && depth++ < 32) {
        pdf_obj *value = pdf_dict_get(ctx, obj, key);
        if (value)
            return value;
        obj = pdf_dict_get(ctx, obj, PDF_NAME(Parent));
        obj = pdf_resolve_indirect(ctx, obj);
    }
    return NULL;
}

static void get_page_geometry(fz_context *ctx, pdf_page *page, ttn_page_geom_t *geom)
{
    pdf_obj *mediabox;
    float a, b, c, d;

    geom->llx = 0.0f;
    geom->lly = 0.0f;
    geom->urx = 595.0f;
    geom->ury = 842.0f;
    geom->rotate = 0;

    mediabox = get_inheritable(ctx, page->obj, PDF_NAME(MediaBox));
    if (pdf_is_array(ctx, mediabox) && pdf_array_len(ctx, mediabox) >= 4) {
        a = pdf_to_real(ctx, pdf_array_get(ctx, mediabox, 0));
        b = pdf_to_real(ctx, pdf_array_get(ctx, mediabox, 1));
        c = pdf_to_real(ctx, pdf_array_get(ctx, mediabox, 2));
        d = pdf_to_real(ctx, pdf_array_get(ctx, mediabox, 3));
        if (c != a && d != b) {
            geom->llx = (a < c) ? a : c;
            geom->urx = (a < c) ? c : a;
            geom->lly = (b < d) ? b : d;
            geom->ury = (b < d) ? d : b;
        }
    }

    geom->rotate = pdf_to_int(ctx, get_inheritable(ctx, page->obj, PDF_NAME(Rotate)));
    geom->rotate = ((geom->rotate % 360) + 360) % 360;
    if (geom->rotate != 0 && geom->rotate != 90 && geom->rotate != 180 &&
        geom->rotate != 270)
        geom->rotate = 0;
}

/*
 * map_rect — пересчёт прямоугольника «от верхнего левого угла видимой страницы»
 * в систему координат PDF с учётом /Rotate.
 */
static fz_rect map_rect(const ttn_page_geom_t *g, float x0, float y0,
                        float x1, float y1)
{
    float ax, ay, bx, by;
    fz_rect r;

    switch (g->rotate) {
    case 90: /* страница повёрнута на 90° по часовой стрелке */
        ax = g->urx - y0;
        ay = g->lly + x0;
        bx = g->urx - y1;
        by = g->lly + x1;
        break;
    case 180:
        ax = g->urx - x0;
        ay = g->ury - y0;
        bx = g->urx - x1;
        by = g->ury - y1;
        break;
    case 270:
        ax = g->llx + y0;
        ay = g->ury - x0;
        bx = g->llx + y1;
        by = g->ury - x1;
        break;
    default: /* 0 */
        ax = g->llx + x0;
        ay = g->ury - y0;
        bx = g->llx + x1;
        by = g->ury - y1;
        break;
    }

    r.x0 = (ax < bx) ? ax : bx;
    r.x1 = (ax < bx) ? bx : ax;
    r.y0 = (ay < by) ? ay : by;
    r.y1 = (ay < by) ? by : ay;
    return r;
}

/*
 * add_text_field — добавить одно текстовое AcroForm-поле на страницу.
 */
static void add_text_field(fz_context *ctx, pdf_document *doc, pdf_page *page,
                           const ttn_page_geom_t *geom,
                           const char *name, const char *value,
                           float x0, float y0, float x1, float y1,
                           char *err, size_t err_len)
{
    pdf_obj *acroform = NULL;
    pdf_obj *fields_arr;
    pdf_obj *page_dict = page->obj;
    pdf_annot *widget = NULL;
    pdf_obj *annot;
    pdf_obj *v_obj = NULL;
    pdf_obj *page_ref = NULL;
    unsigned char *utf16 = NULL;
    size_t utf16_len = 0;

    fz_var(acroform);
    fz_var(widget);
    fz_var(v_obj);
    fz_var(page_ref);
    fz_var(utf16);

    fz_try(ctx) {
        acroform = get_or_create_acroform(ctx, doc, err, err_len);
        if (!acroform)
            fz_throw(ctx, FZ_ERROR_GENERIC, "не удалось создать словарь /AcroForm");

        fields_arr = ensure_array(ctx, doc, acroform, PDF_NAME(Fields));
        if (!fields_arr)
            fz_throw(ctx, FZ_ERROR_GENERIC, "не удалось создать /AcroForm /Fields");

        /* На странице тоже должен быть массив /Annots — его создаёт MuPDF,
         * но подстрахуемся для нестандартных документов. */
        ensure_array(ctx, doc, page_dict, PDF_NAME(Annots));

        /* Значение поля: UTF-16BE с BOM. */
        if (value && value[0] != '\0') {
            utf16 = utf8_to_utf16be_bom(value, &utf16_len);
            if (!utf16)
                fz_throw(ctx, FZ_ERROR_GENERIC,
                         "значение поля '%s' не является корректным UTF-8", name);
            v_obj = pdf_new_string(ctx, (const char *)utf16, utf16_len);
            free(utf16);
            utf16 = NULL;
        }

        widget = pdf_create_annot_raw(ctx, page, PDF_ANNOT_WIDGET);
        if (!widget)
            fz_throw(ctx, FZ_ERROR_GENERIC, "не удалось создать виджет поля");

        annot = pdf_annot_obj(ctx, widget);

        pdf_dict_put(ctx, annot, PDF_NAME(FT), PDF_NAME(Tx));
        pdf_dict_put_text_string(ctx, annot, PDF_NAME(T), name);
        if (v_obj) {
            pdf_dict_put(ctx, annot, PDF_NAME(V), v_obj);
            pdf_drop_obj(ctx, v_obj);
            v_obj = NULL;
        }
        pdf_dict_put_int(ctx, annot, PDF_NAME(F), 4); /* 4 = Print */
        pdf_dict_put_int(ctx, annot, PDF_NAME(Q), 0);
        pdf_dict_put_int(ctx, annot, PDF_NAME(MaxLen), FIELD_MAXLEN);
        pdf_dict_put_text_string(ctx, annot, PDF_NAME(DA), DA_STRING);
        pdf_dict_put_rect(ctx, annot, PDF_NAME(Rect),
                          map_rect(geom, x0, y0, x1, y1));

        /* /P — косвенная ссылка на страницу-владельца. */
        if (pdf_is_indirect(ctx, page_dict)) {
            page_ref = pdf_new_indirect(ctx, doc, pdf_to_num(ctx, page_dict),
                                        pdf_to_gen(ctx, page_dict));
            pdf_dict_put(ctx, annot, PDF_NAME(P), page_ref);
            pdf_drop_obj(ctx, page_ref);
            page_ref = NULL;
        }

        pdf_array_push(ctx, fields_arr, pdf_keep_obj(ctx, annot));

        /* NeedAppearances=true — просим просмотрщик построить появления (/AP)
         * из /DA и /V. Так делают и Rust-версия, и бот: для кириллицы это
         * надёжнее, чем наша собственная генерация /AP базовым Helvetica. */
        put_bool_by_name(ctx, acroform, "NeedAppearances", 1);
    }
    fz_always(ctx) {
        if (v_obj)
            pdf_drop_obj(ctx, v_obj);
        if (utf16)
            free(utf16);
        if (widget)
            pdf_drop_widget(ctx, widget);
        if (acroform)
            pdf_drop_obj(ctx, acroform);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

/* ---------------------------------------------------------------------- */
/* Обработка документа                                                     */
/* ---------------------------------------------------------------------- */

typedef struct {
    const ttn_config_t *cfg; /* значения 5 стандартных полей (может быть NULL) */
    int single;              /* 1 — добавляем одно поле с явными координатами */
    const char *name;
    const char *value;
    float x0, y0, x1, y1;
} ttn_fill_t;

static const char *resolve_value(const ttn_config_t *cfg, const char *field)
{
    if (cfg) {
        const char *v = config_get_value(cfg, field);
        if (v != NULL)
            return v;
    }
    return ttn_default_value(field);
}

static void fill_page(fz_context *ctx, pdf_document *doc, pdf_page *page,
                      const ttn_fill_t *fill, char *err, size_t err_len)
{
    ttn_page_geom_t geom;

    get_page_geometry(ctx, page, &geom);

    if (fill->single) {
        add_text_field(ctx, doc, page, &geom,
                       fill->name ? fill->name : "Field",
                       fill->value ? fill->value : "",
                       fill->x0, fill->y0, fill->x1, fill->y1,
                       err, err_len);
        return;
    }

    {
        size_t i;
        for (i = 0; i < NUM_TTF_FIELDS; i++) {
            const ttn_field_t *f = &TTF_FIELDS[i];
            const char *value = resolve_value(fill->cfg, f->name);

            add_text_field(ctx, doc, page, &geom, f->name, value,
                           f->x, f->y, f->x + f->w, f->y + f->h,
                           err, err_len);
        }
    }
}

static int run_pdf(const unsigned char *in, size_t in_len, const ttn_fill_t *fill,
                   unsigned char **out, size_t *out_len,
                   char *err, size_t err_len)
{
    fz_context *ctx;
    fz_buffer *inbuf = NULL;
    fz_buffer *outbuf = NULL;
    fz_stream *stream = NULL;
    fz_output *fzout = NULL;
    pdf_document *doc = NULL;
    pdf_page *page = NULL;
    unsigned char *result = NULL;
    size_t result_len = 0;
    int rc = TTN_PDF_OK;

    /* fz_var: переменные должны пережить longjmp из fz_throw. */
    fz_var(inbuf);
    fz_var(outbuf);
    fz_var(stream);
    fz_var(fzout);
    fz_var(doc);
    fz_var(page);
    fz_var(result);
    fz_var(result_len);
    fz_var(rc);

    if (out)
        *out = NULL;
    if (out_len)
        *out_len = 0;
    if (!in || in_len == 0 || !out || !out_len) {
        set_err(err, err_len, "некорректные аргументы обработки PDF");
        return TTN_PDF_ERR_ARGS;
    }
    if (in_len < 8 || memcmp(in, "%PDF", 4) != 0) {
        set_err(err, err_len, "это не PDF-файл (нет сигнатуры %%PDF)");
        return TTN_PDF_ERR_INPUT;
    }

    ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
    if (!ctx) {
        set_err(err, err_len, "не удалось создать контекст MuPDF");
        return TTN_PDF_ERR_MEMORY;
    }
    fz_register_document_handlers(ctx);

    fz_try(ctx) {
        inbuf = fz_new_buffer_from_copied_data(ctx, in, in_len);
        stream = fz_open_buffer(ctx, inbuf);
        doc = pdf_open_document_with_stream(ctx, stream);
        if (!doc)
            fz_throw(ctx, FZ_ERROR_GENERIC, "не удалось открыть PDF");

        if (pdf_count_pages(ctx, doc) < 1)
            fz_throw(ctx, FZ_ERROR_GENERIC, "в PDF нет страниц");

        page = pdf_load_page(ctx, doc, 0);
        if (!page)
            fz_throw(ctx, FZ_ERROR_GENERIC, "не удалось загрузить первую страницу");

        fill_page(ctx, doc, page, fill, err, err_len);

        outbuf = fz_new_buffer(ctx, in_len + 16384);
        fzout = fz_new_output_with_buffer(ctx, outbuf);
        {
            pdf_write_options opts = pdf_default_write_options;
            /* Появления (/AP) намеренно не пересоздаём: у нас поля с кириллицей
             * и базовым Helvetica, а просмотрщик построит /AP сам по
             * NeedAppearances=true (так же работают Rust-версия и бот).
             * do_appearance=0 не трогает аннотации исходного документа. */
            opts.do_appearance = 0;
            pdf_write_document(ctx, doc, fzout, &opts);
        }
        fz_close_output(ctx, fzout);
        fz_drop_output(ctx, fzout);
        fzout = NULL;

        {
            unsigned char *data = NULL;
            size_t n = fz_buffer_storage(ctx, outbuf, &data);
            if (n == 0 || !data)
                fz_throw(ctx, FZ_ERROR_GENERIC, "получен пустой PDF");
            result = (unsigned char *)malloc(n);
            if (!result)
                fz_throw(ctx, FZ_ERROR_GENERIC, "не хватило памяти на результат");
            memcpy(result, data, n);
            result_len = n;
        }
    }
    fz_always(ctx) {
        if (fzout)
            fz_drop_output(ctx, fzout);
        if (page)
            fz_drop_page(ctx, (fz_page *)page);
        if (doc)
            pdf_drop_document(ctx, doc);
        if (stream)
            fz_drop_stream(ctx, stream);
        if (inbuf)
            fz_drop_buffer(ctx, inbuf);
        if (outbuf)
            fz_drop_buffer(ctx, outbuf);
    }
    fz_catch(ctx) {
        rc = TTN_PDF_ERR_MUPDF;
        if (result) {
            free(result);
            result = NULL;
            result_len = 0;
        }
        /* Если err уже заполнен (например, детальная причина из fill_page),
         * дополняем его сообщением MuPDF. */
        if (err && err_len > 0 && err[0] != '\0')
            set_err(err + strlen(err), err_len - strlen(err), ": %s",
                    fz_caught_message(ctx));
        else
            set_err(err, err_len, "MuPDF: %s", fz_caught_message(ctx));
    }

    fz_drop_context(ctx);

    if (rc == TTN_PDF_OK) {
        *out = result;
        *out_len = result_len;
    }
    return rc;
}

/* ---------------------------------------------------------------------- */
/* Публичный API                                                           */
/* ---------------------------------------------------------------------- */

int ttn_pdf_process_buffer(const unsigned char *in, size_t in_len,
                           const ttn_config_t *cfg,
                           unsigned char **out, size_t *out_len,
                           char *err, size_t err_len)
{
    ttn_fill_t fill;

    if (err && err_len > 0)
        err[0] = '\0';

    memset(&fill, 0, sizeof(fill));
    fill.cfg = cfg;
    fill.single = 0;

    return run_pdf(in, in_len, &fill, out, out_len, err, err_len);
}

int ttn_pdf_process_buffer_single(const unsigned char *in, size_t in_len,
                                  const char *field_name, const char *field_value,
                                  float x0, float y0, float x1, float y1,
                                  unsigned char **out, size_t *out_len,
                                  char *err, size_t err_len)
{
    ttn_fill_t fill;

    if (err && err_len > 0)
        err[0] = '\0';

    memset(&fill, 0, sizeof(fill));
    fill.single = 1;
    fill.name = field_name;
    fill.value = field_value;
    fill.x0 = x0;
    fill.y0 = y0;
    fill.x1 = x1;
    fill.y1 = y1;

    return run_pdf(in, in_len, &fill, out, out_len, err, err_len);
}

/* ---------------------------------------------------------------------- */
/* Файловые обёртки                                                        */
/* ---------------------------------------------------------------------- */

static unsigned char *read_whole_file(const char *path, size_t *out_len,
                                      char *err, size_t err_len)
{
    FILE *fp;
    unsigned char *buf;
    long size;
    size_t got;

    *out_len = 0;

    fp = ttn_fopen_utf8(path, "rb");
    if (!fp) {
        set_err(err, err_len, "не удалось открыть файл '%s'", path);
        return NULL;
    }

    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        set_err(err, err_len, "не удалось определить размер файла '%s'", path);
        return NULL;
    }
    size = ftell(fp);
    if (size < 0) {
        fclose(fp);
        set_err(err, err_len, "не удалось определить размер файла '%s'", path);
        return NULL;
    }
    if (size == 0) {
        fclose(fp);
        set_err(err, err_len, "файл '%s' пуст", path);
        return NULL;
    }
    rewind(fp);

    buf = (unsigned char *)malloc((size_t)size);
    if (!buf) {
        fclose(fp);
        set_err(err, err_len, "не хватило памяти на файл '%s'", path);
        return NULL;
    }

    got = fread(buf, 1, (size_t)size, fp);
    fclose(fp);
    if (got != (size_t)size) {
        free(buf);
        set_err(err, err_len, "не удалось прочитать файл '%s'", path);
        return NULL;
    }

    *out_len = got;
    return buf;
}

static int write_whole_file(const char *path, const unsigned char *data, size_t len,
                            char *err, size_t err_len)
{
    FILE *fp = ttn_fopen_utf8(path, "wb");
    size_t put;

    if (!fp) {
        set_err(err, err_len, "не удалось создать файл '%s'", path);
        return -1;
    }
    put = fwrite(data, 1, len, fp);
    if (fclose(fp) != 0 || put != len) {
        set_err(err, err_len, "не удалось записать файл '%s'", path);
        return -1;
    }
    return 0;
}

int ttn_pdf_process_file(const char *in_path, const char *out_path,
                         const ttn_config_t *cfg, char *err, size_t err_len)
{
    unsigned char *in = NULL;
    unsigned char *out = NULL;
    size_t in_len = 0, out_len = 0;
    int rc;

    in = read_whole_file(in_path, &in_len, err, err_len);
    if (!in)
        return TTN_PDF_ERR_INPUT;

    rc = ttn_pdf_process_buffer(in, in_len, cfg, &out, &out_len, err, err_len);
    free(in);
    if (rc != TTN_PDF_OK)
        return rc;

    if (write_whole_file(out_path, out, out_len, err, err_len) != 0) {
        free(out);
        return TTN_PDF_ERR_INPUT;
    }
    free(out);
    return TTN_PDF_OK;
}

int ttn_pdf_process_file_single(const char *in_path, const char *out_path,
                                const char *field_name, const char *field_value,
                                float x0, float y0, float x1, float y1,
                                char *err, size_t err_len)
{
    unsigned char *in = NULL;
    unsigned char *out = NULL;
    size_t in_len = 0, out_len = 0;
    int rc;

    in = read_whole_file(in_path, &in_len, err, err_len);
    if (!in)
        return TTN_PDF_ERR_INPUT;

    rc = ttn_pdf_process_buffer_single(in, in_len, field_name, field_value,
                                       x0, y0, x1, y1, &out, &out_len,
                                       err, err_len);
    free(in);
    if (rc != TTN_PDF_OK)
        return rc;

    if (write_whole_file(out_path, out, out_len, err, err_len) != 0) {
        free(out);
        return TTN_PDF_ERR_INPUT;
    }
    free(out);
    return TTN_PDF_OK;
}
