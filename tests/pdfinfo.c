/*
 * pdfinfo.c — утилита проверки результата: показывает AcroForm-поля PDF.
 *
 * Используется в интеграционных тестах (tests/test_web.sh), чтобы убедиться,
 * что сервер вернул PDF с заполненными полями.
 *
 * Сборка: make pdfinfo
 * Запуск: ./pdfinfo out.pdf
 *
 * Код возврата: 0 — всегда (это отчёт, а не проверка).
 */

#include <stdio.h>
#include <stdlib.h>

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

static const char *text_or_dash(fz_context *ctx, pdf_obj *dict, pdf_obj *key)
{
    if (!pdf_is_string(ctx, pdf_dict_get(ctx, dict, key)))
        return "-";
    return pdf_to_text_string(ctx, pdf_dict_get(ctx, dict, key));
}

int main(int argc, char **argv)
{
    fz_context *ctx;
    pdf_document *doc = NULL;
    pdf_page *page = NULL;
    int failed = 0;

    fz_var(doc);
    fz_var(page);
    fz_var(failed);

    if (argc < 2) {
        fprintf(stderr, "Использование: %s <file.pdf>\n", argv[0]);
        return 2;
    }

    ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
    if (!ctx) {
        fprintf(stderr, "pdfinfo: нет контекста MuPDF\n");
        return 2;
    }
    fz_register_document_handlers(ctx);

    fz_try(ctx) {
        pdf_obj *root, *acroform, *fields, *need;
        int i, n;

        doc = pdf_open_document(ctx, argv[1]);
        printf("file: %s\n", argv[1]);
        printf("pages: %d\n", pdf_count_pages(ctx, doc));

        root = pdf_dict_get(ctx, pdf_trailer(ctx, doc), PDF_NAME(Root));
        acroform = pdf_dict_get(ctx, root, PDF_NAME(AcroForm));
        if (!pdf_is_dict(ctx, acroform)) {
            printf("acroform: none\n");
            failed = 1;
        } else {
            fields = pdf_dict_get(ctx, acroform, PDF_NAME(Fields));
            n = pdf_array_len(ctx, fields);
            printf("fields: %d\n", n);
            for (i = 0; i < n; i++) {
                pdf_obj *widget = pdf_array_get(ctx, fields, i);
                const char *name = text_or_dash(ctx, widget, PDF_NAME(T));
                const char *value = text_or_dash(ctx, widget, PDF_NAME(V));
                fz_rect rect = pdf_to_rect(ctx, pdf_dict_get(ctx, widget, PDF_NAME(Rect)));

                printf("  [%d] T=%s V=%s rect=(%.2f,%.2f,%.2f,%.2f)\n",
                       i, name, value, rect.x0, rect.y0, rect.x1, rect.y1);
            }
            need = pdf_dict_get(ctx, acroform, pdf_new_name(ctx, "NeedAppearances"));
            printf("need_appearances: %s\n",
                   pdf_is_bool(ctx, need) ? (pdf_to_bool(ctx, need) ? "true" : "false")
                                          : "(absent)");
        }

        page = pdf_load_page(ctx, doc, 0);
        if (!page) {
            printf("page0: cannot load\n");
            failed = 1;
        }
    }
    fz_catch(ctx) {
        printf("error: %s\n", fz_caught_message(ctx));
        failed = 1;
    }

    if (page)
        fz_drop_page(ctx, (fz_page *)page);
    if (doc)
        pdf_drop_document(ctx, doc);
    fz_drop_context(ctx);
    return failed ? 1 : 0;
}
