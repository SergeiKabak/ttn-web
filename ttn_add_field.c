/*
 * ttn_add_field.c — CLI: добавить интерактивные AcroForm-поля (текстовые)
 * в PDF-документы ТТН.
 *
 * Вся работа с PDF вынесена в ttn_pdf.c (общая с веб-сервером ttn_web),
 * чтение INI — в ttn_config.c.
 *
 * CLI:
 *   ttn_add_field <вход.pdf> <выход.pdf> [-c <config.ini>]
 *      Добавить все 5 стандартных полей ТТН. Значения берутся из ini-файла;
 *      отсутствующие ключи получают значения по умолчанию.
 *
 *   ttn_add_field <вход.pdf> <выход.pdf> <x0> <y0> <x1> <y1> <имя_поля> <значение>
 *      Добавить одно текстовое поле с заданными координатами (точки, Y сверху).
 *
 * Сборка (macOS, MuPDF из PyMuPDF):
 *   make MUPDF_INC=... MUPDF_LIB=... \
 *        EXTRA_LIBS="-framework CoreGraphics -framework CoreText -framework CoreFoundation"
 *   DYLD_LIBRARY_PATH=... ./ttn_add_field in.pdf out.pdf -c settings.ini
 */

#include "ttn_compat.h" /* первым: задаёт _POSIX_C_SOURCE */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ttn_config.h"
#include "ttn_pdf.h"

static void print_usage(const char *prog)
{
    fprintf(stderr,
            "Использование:\n"
            "  %s <вход.pdf> <выход.pdf> [-c <config.ini>]\n"
            "      Добавить все 5 стандартных полей ТТН. Значения берутся из ini-файла\n"
            "      (секция [fields]); отсутствующие ключи получают значения по умолчанию.\n"
            "\n"
            "  %s <вход.pdf> <выход.pdf> <x0> <y0> <x1> <y1> <имя_поля> <значение>\n"
            "      Добавить одно текстовое поле с заданными координатами.\n"
            "\n"
            "Формат config.ini:\n"
            "  [fields]\n"
            "  Автомобиль = BMW X5 A123BC\n"
            "  Водитель = Иванов Иван Иванович\n"
            "  Отпуск разрешил =\n"
            "\n"
            "Пример:\n"
            "  %s ttn.pdf out.pdf -c settings.ini\n"
            "  %s ttn.pdf out.pdf 65 170 265 180 \"Автомобиль\" \"BMW X5\"\n",
            prog, prog, prog, prog);
}

#ifndef TTN_NO_MAIN

int main(int argc, char **argv)
{
    const char *in_path = NULL;
    const char *out_path = NULL;
    const char *ini_path = NULL;
    char err[512];
    int argi = 1;

    ttn_console_init();

    while (argi < argc) {
        if (strcmp(argv[argi], "-c") == 0 || strcmp(argv[argi], "--config") == 0) {
            if (argi + 1 >= argc) {
                fprintf(stderr, "ошибка: -c требует путь к ini-файлу\n");
                print_usage(argv[0]);
                return EXIT_FAILURE;
            }
            ini_path = argv[argi + 1];
            argi += 2;
        } else if (!in_path) {
            in_path = argv[argi];
            argi++;
        } else if (!out_path) {
            out_path = argv[argi];
            argi++;
        } else {
            break;
        }
    }

    if (!in_path || !out_path) {
        print_usage(argv[0]);
        return EXIT_FAILURE;
    }

    if (argc - argi == 6) {
        float x0 = strtof(argv[argi], NULL);
        float y0 = strtof(argv[argi + 1], NULL);
        float x1 = strtof(argv[argi + 2], NULL);
        float y1 = strtof(argv[argi + 3], NULL);
        const char *field_name = argv[argi + 4];
        const char *field_value = argv[argi + 5];
        int rc;

        printf("Обработка: %s -> %s (поле '%s'=%s, rect=%.2f,%.2f,%.2f,%.2f)\n",
               in_path, out_path, field_name, field_value, x0, y0, x1, y1);

        err[0] = '\0';
        rc = ttn_pdf_process_file_single(in_path, out_path, field_name, field_value,
                                         x0, y0, x1, y1, err, sizeof(err));
        if (rc != TTN_PDF_OK) {
            fprintf(stderr, "ttn_add_field: %s\n", err[0] ? err : "ошибка обработки");
            return EXIT_FAILURE;
        }
        return EXIT_SUCCESS;
    }

    if (argi != argc) {
        fprintf(stderr, "ошибка: неожиданные аргументы после путей к файлам\n");
        print_usage(argv[0]);
        return EXIT_FAILURE;
    }

    {
        ttn_config_t cfg;
        int cfg_ok = 0;
        int rc;

        if (ini_path) {
            if (parse_ini(ini_path, &cfg) == 0) {
                cfg_ok = 1;
                printf("Загружена конфигурация: %s (%d полей)\n", ini_path, cfg.count);
            } else {
                fprintf(stderr, "предупреждение: не удалось прочитать ini-файл '%s', "
                                "будут использованы значения по умолчанию\n", ini_path);
            }
        }

        printf("Обработка: %s -> %s (5 полей ТТН)\n", in_path, out_path);

        err[0] = '\0';
        rc = ttn_pdf_process_file(in_path, out_path, cfg_ok ? &cfg : NULL,
                                  err, sizeof(err));
        if (rc != TTN_PDF_OK) {
            fprintf(stderr, "ttn_add_field: %s\n", err[0] ? err : "ошибка обработки");
            return EXIT_FAILURE;
        }
        return EXIT_SUCCESS;
    }
}

#endif /* TTN_NO_MAIN */
