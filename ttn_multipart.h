/*
 * ttn_multipart.h — минимальный разбор multipart/form-data.
 *
 * Достаточно для приёма <form enctype="multipart/form-data">: файл + текстовые
 * поля. Части не копируются — data указывает внутрь буфера тела запроса.
 */

#ifndef TTN_MULTIPART_H
#define TTN_MULTIPART_H

#include <stddef.h>

typedef struct {
    char name[128];         /* имя поля формы (name="...") */
    char filename[256];     /* имя файла (filename="..."), "" для текстовых полей */
    char content_type[128]; /* Content-Type части, может быть "" */
    const unsigned char *data; /* указатель внутрь тела запроса */
    size_t len;
} ttn_multipart_part_t;

/*
 * Разобрать тело multipart/form-data.
 *
 * content_type — заголовок Content-Type целиком (с boundary=...);
 * body/body_len — тело запроса;
 * parts/max_parts — массив под результат;
 * out_count — число разобранных частей.
 *
 * Возвращает 0 при успехе, -1 если это не multipart или boundary не найден,
 * -2 если частей больше max_parts.
 */
int ttn_multipart_parse(const char *content_type,
                        const unsigned char *body, size_t body_len,
                        ttn_multipart_part_t *parts, int max_parts,
                        int *out_count);

#endif /* TTN_MULTIPART_H */
