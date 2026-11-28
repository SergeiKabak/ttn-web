#!/bin/sh
# embed_html.sh — встроить web/index.html в C-заголовок (одним файлом проще
# распространять: сервер не зависит от внешних файлов на Windows 7).
#
# Использование:
#   sh tools/embed_html.sh [web/index.html] [ttn_web_html.h]
#
# Требуется только POSIX sh + awk.

set -eu

src="${1:-web/index.html}"
out="${2:-ttn_web_html.h}"

if [ ! -f "$src" ]; then
    echo "embed_html: нет файла $src" >&2
    exit 1
fi

{
    echo "/*"
    echo " * ttn_web_html.h — СГЕНЕРИРОВАННЫЙ файл, не редактировать вручную."
    echo " * Источник: $src"
    echo " * Пересборка: make html  (sh tools/embed_html.sh)"
    echo " */"
    echo
    echo "#ifndef TTN_WEB_HTML_H"
    echo "#define TTN_WEB_HTML_H"
    echo
    echo "static const char TTN_WEB_INDEX_HTML[] ="
    awk '{
        s = $0
        n = length(s)
        r = ""
        for (i = 1; i <= n; i++) {
            c = substr(s, i, 1)
            if (c == "\\")      r = r "\\\\"
            else if (c == "\"") r = r "\\\""
            else if (c == "\t") r = r "\\t"
            else                r = r c
        }
        printf "    \"%s\\n\"\n", r
    }' "$src"
    echo "    \"\";"
    echo
    echo "#endif /* TTN_WEB_HTML_H */"
} > "$out"

echo "embed_html: $src -> $out ($(wc -c < "$src" | tr -d ' ') байт)"
