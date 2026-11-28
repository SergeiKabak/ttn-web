#!/bin/sh
# fix_macos_dylib.sh — macOS-хелпер сборки.
#
# У некоторых сборок libmupdf.dylib (например, из wheel-пакета PyMuPDF)
# install_name относительный: "build/arm64-.../libmupdf.dylib". Такой бинарник
# запускается только если запускать его из нужного каталога или задавать
# DYLD_LIBRARY_PATH (а он вырезается при запуске из-под /bin/sh).
#
# Скрипт заменяет относительный install_name на абсолютный путь к найденной
# библиотеке. Для нормальных сборок (Homebrew, /usr/local/lib) — ничего не делает.
#
# Использование: sh tools/fix_macos_dylib.sh <binary> <mupdf_lib_dir>

set -u

binary="${1:-}"
mupdf_lib_dir="${2:-}"

[ -n "$binary" ] || exit 0
[ -f "$binary" ] || exit 0
[ "$(uname -s)" = "Darwin" ] || exit 0
command -v otool >/dev/null 2>&1 || exit 0
command -v install_name_tool >/dev/null 2>&1 || exit 0

id=$(otool -L "$binary" 2>/dev/null | awk 'NR > 1 {print $1}' | grep -m1 'mupdf' || true)
[ -n "${id:-}" ] || exit 0

case "$id" in
    /*|@rpath/*|@loader_path/*|@executable_path/*)
        exit 0 ;;   # уже корректный
esac

[ -n "$mupdf_lib_dir" ] || exit 0

# Ищем библиотеку в каталоге или рядом с заголовками.
for candidate in \
    "$mupdf_lib_dir/libmupdf.dylib" \
    "$mupdf_lib_dir/lib/libmupdf.dylib" \
    "$mupdf_lib_dir/../lib/libmupdf.dylib"; do
    if [ -f "$candidate" ]; then
        absolute=$(cd "$(dirname "$candidate")" && pwd)/$(basename "$candidate")
        install_name_tool -change "$id" "$absolute" "$binary" && \
            echo "fix_macos_dylib: $binary -> $absolute"
        exit 0
    fi
done

exit 0
