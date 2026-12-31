#!/bin/sh
# build-win7.sh — сборка веб-сервера ТТН под Windows 7 (x86/x64) с MinGW-w64.
#
# Запускать из каталога c_ozon_ttn. Работает и как кросс-сборка (Linux/macOS),
# и нативно внутри MSYS2/MinGW.
#
# Переменные:
#   MUPDF_DIR    — каталог MuPDF: должен содержать include/mupdf и lib/
#                  (обязательно; см. WINDOWS7.md, раздел «Сборка MuPDF»)
#   CROSS        — префикс кросс-компилятора: x86_64-w64-mingw32- или i686-w64-mingw32-
#                  (по умолчанию определяется автоматически)
#   OUT_DIR      — куда положить результат (по умолчанию build-win)
#   MUPDF_SHARED — 1, если MuPDF собран как DLL (тогда рядом кладём libmupdf.dll)
#   EXTRA_LDLIBS — дополнительные библиотеки (например "-lz" при USE_SYSTEM_ZLIB)
#
# Про размер: MuPDF по умолчанию вшивает ~33 МБ CJK-шрифтов (Source Han Serif,
# DroidSansFallback) и Noto-набор. Нам они не нужны — поля заполняются строками
# /V, а не рендерингом. Соберите MuPDF с XCFLAGS="-DNO_CJK -DTOFU" (см.
# WINDOWS7.md), и exe будет ~4.5 МБ вместо ~40 МБ.
#
# Пример:
#   MUPDF_DIR=$HOME/mupdf-1.23.2-win64 CROSS=x86_64-w64-mingw32- sh build-win7.sh
#
# Результат: build-win/ttn_web.exe, build-win/ttn_add_field.exe,
#            build-win/settings.example.ini, build-win/start-ttn-web.bat

set -u

MUPDF_DIR="${MUPDF_DIR:-}"
OUT_DIR="${OUT_DIR:-build-win}"
MUPDF_SHARED="${MUPDF_SHARED:-0}"
EXTRA_LDLIBS="${EXTRA_LDLIBS:-}"

die() { echo "build-win7: $*" >&2; exit 1; }

# --- 1. Компилятор ---------------------------------------------------------

if [ -z "${CROSS:-}" ]; then
    for candidate in x86_64-w64-mingw32- i686-w64-mingw32-; do
        if command -v "${candidate}gcc" >/dev/null 2>&1; then
            CROSS="$candidate"
            break
        fi
    done
    if [ -z "${CROSS:-}" ] && command -v gcc >/dev/null 2>&1; then
        # Нативная сборка в MSYS2/MinGW: gcc уже целевой.
        case "$(gcc -dumpmachine 2>/dev/null)" in
            *mingw*) CROSS="" ;;
        esac
    fi
fi

CC="${CROSS}gcc"
command -v "$CC" >/dev/null 2>&1 || die "не найден компилятор $CC (нужен MinGW-w64)"

case "$("$CC" -dumpmachine 2>/dev/null)" in
    i686*)  ARCH="x86 (32 бита)" ;;
    x86_64*) ARCH="x64 (64 бита)" ;;
    *) ARCH="неизвестно" ;;
esac

# --- 2. MuPDF --------------------------------------------------------------

[ -n "$MUPDF_DIR" ] || die "не задан MUPDF_DIR (каталог с include/mupdf и lib/)"
[ -f "$MUPDF_DIR/include/mupdf/fitz.h" ] || \
    die "нет $MUPDF_DIR/include/mupdf/fitz.h — проверьте MUPDF_DIR"

MUPDF_LIB_DIR="$MUPDF_DIR/lib"
[ -d "$MUPDF_LIB_DIR" ] || die "нет каталога $MUPDF_LIB_DIR"

# Что именно линковать: статические .a или импорт-библиотеку к DLL.
MUPDF_LINK=""
if [ "$MUPDF_SHARED" = "1" ]; then
    MUPDF_LINK="-lmupdf"
else
    # Статическая сборка MuPDF: libmupdf.a (+ libmupdf-third.a в некоторых версиях).
    MUPDF_LINK="-lmupdf"
    [ -f "$MUPDF_LIB_DIR/libmupdf-third.a" ] && MUPDF_LINK="$MUPDF_LINK -lmupdf-third"
fi

# --- 3. Сборка -------------------------------------------------------------

mkdir -p "$OUT_DIR" || die "не удалось создать $OUT_DIR"

DEFS="-D_WIN32_WINNT=0x0601 -D__USE_MINGW_ANSI_STDIO=1"
[ -n "${VERSION:-}" ] && DEFS="$DEFS -DTTN_WEB_VERSION=\\\"$VERSION\\\""
CFLAGS="-std=c11 -Wall -Wextra -O2 -I. -I\"$MUPDF_DIR/include\" $DEFS"
LDFLAGS="-L\"$MUPDF_LIB_DIR\" $MUPDF_LINK -lws2_32 -lm $EXTRA_LDLIBS"

# -static: без libgcc_s/libwinpthread (их нет на чистой Windows 7);
# -s: удалить символы; --gc-sections: выбросить неиспользуемые объекты MuPDF.
STATIC_FLAGS="-static -static-libgcc -s"
[ "$MUPDF_SHARED" = "1" ] && STATIC_FLAGS="-static-libgcc -s"
GC_FLAGS="-Wl,--gc-sections"

echo "build-win7: архитектура $ARCH, компилятор $CC"
echo "build-win7: MuPDF $MUPDF_DIR"

sh tools/embed_html.sh web/index.html ttn_web_html.h >/dev/null || \
    die "не удалось сгенерировать ttn_web_html.h"

# shellcheck disable=SC2086
eval "$CC" $CFLAGS $STATIC_FLAGS -o "$OUT_DIR/ttn_web.exe" \
    ttn_web.c ttn_http.c ttn_multipart.c ttn_service_win.c \
    ttn_pdf.c ttn_config.c ttn_compat.c \
    $LDFLAGS || die "сборка ttn_web.exe не удалась"

# shellcheck disable=SC2086
eval "$CC" $CFLAGS $STATIC_FLAGS -o "$OUT_DIR/ttn_add_field.exe" \
    ttn_add_field.c ttn_pdf.c ttn_config.c ttn_compat.c \
    $LDFLAGS || die "сборка ttn_add_field.exe не удалась"

cp settings.example.ini "$OUT_DIR/settings.example.ini"
if [ -f settings.ini ]; then
    cp settings.ini "$OUT_DIR/settings.ini"
else
    cp settings.example.ini "$OUT_DIR/settings.ini"
fi

if [ "$MUPDF_SHARED" = "1" ]; then
    for dll in libmupdf.dll mupdf.dll; do
        if [ -f "$MUPDF_LIB_DIR/$dll" ]; then
            cp "$MUPDF_LIB_DIR/$dll" "$OUT_DIR/"
            break
        fi
    done
fi

# --- 3.1. Скрипты запуска (CRLF: cmd.exe надёжнее с виндовыми переводами) ---

crlf() { awk '{ printf "%s\r\n", $0 }' "$1" > "$1.tmp" && mv "$1.tmp" "$1"; }

cat > "$OUT_DIR/start-ttn-web.bat" <<'BAT'
@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"
title TTN Web - запуск

rem Если служба установлена - просто запускаем её и открываем браузер.
sc query ttn-web >nul 2>&1
if not errorlevel 1 (
    echo Служба "ttn-web" установлена - запускаю её...
    sc start ttn-web >nul 2>&1
    timeout /t 2 /nobreak >nul
    start "" http://127.0.0.1:8080/
    exit /b 0
)

if exist settings.ini (set "CFG=--config settings.ini") else (set "CFG=--config settings.example.ini")

echo Запускаю сервер в фоне (окно консоли не нужно)...
"%~dp0ttn_web.exe" --background --port 8080 %CFG%
if errorlevel 1 (
    echo.
    echo Не удалось запустить сервер. Подробности: ttn_web.log
    pause
    exit /b 1
)

timeout /t 2 /nobreak >nul
start "" http://127.0.0.1:8080/

echo.
echo Сервер работает в фоне: http://127.0.0.1:8080/
echo   лог:  ttn_web.log
echo   PID:  ttn_web.pid
echo   стоп: stop-ttn-web.bat
echo.
echo Чтобы сервер поднимался сам при загрузке Windows, запустите
echo install-service.bat от имени администратора.
timeout /t 6 >nul
endlocal
BAT

cat > "$OUT_DIR/stop-ttn-web.bat" <<'BAT'
@echo off
chcp 65001 >nul
cd /d "%~dp0"
title TTN Web - остановка

sc query ttn-web >nul 2>&1
if not errorlevel 1 (
    echo Останавливаю службу "ttn-web"...
    sc stop ttn-web
    echo.
    echo Служба остановлена. Она снова запустится при следующей загрузке Windows.
    pause
    exit /b 0
)

echo Останавливаю фоновый сервер...
"%~dp0ttn_web.exe" --stop
echo.
pause
BAT

cat > "$OUT_DIR/run-console.bat" <<'BAT'
@echo off
chcp 65001 >nul
cd /d "%~dp0"
title TTN Web - консольный режим (отладка)

if exist settings.ini (set "CFG=--config settings.ini") else (set "CFG=--config settings.example.ini")

echo Запуск в консоли. Откройте http://127.0.0.1:8080/
echo Остановка - Ctrl+C.
echo.
"%~dp0ttn_web.exe" --port 8080 %CFG%
pause
BAT

cat > "$OUT_DIR/install-service.bat" <<'BAT'
@echo off
chcp 65001 >nul
cd /d "%~dp0"
title TTN Web - установка службы

rem Проверка прав администратора.
net session >nul 2>&1
if errorlevel 1 (
    echo Нужны права администратора.
    echo Нажмите правой кнопкой по install-service.bat и выберите
    echo "Запуск от имени администратора".
    pause
    exit /b 1
)

if exist settings.ini (set "CFG=--config settings.ini") else (set "CFG=--config settings.example.ini")

echo Устанавливаю службу "ttn-web" с автозапуском при загрузке Windows...
"%~dp0ttn_web.exe" --install-service --port 8080 %CFG%
if errorlevel 1 (
    echo.
    echo Установка не удалась. Сообщение об ошибке выше.
    pause
    exit /b 1
)

echo.
echo Разрешаю порт 8080 в брандмауэре Windows...
netsh advfirewall firewall delete rule name="TTN web 8080" >nul 2>&1
netsh advfirewall firewall add rule name="TTN web 8080" dir=in action=allow protocol=TCP localport=8080 >nul
if errorlevel 1 echo   (не удалось - сервер будет доступен только с этой машины)

echo.
echo Готово. Служба запущена и будет стартовать вместе с Windows,
echo даже если никто не вошёл в систему.
echo   адрес:  http://127.0.0.1:8080/
echo   лог:    ttn_web.log
echo   статус: sc query ttn-web
echo   стоп:   sc stop ttn-web
echo   убрать: uninstall-service.bat (от администратора)
echo.
start "" http://127.0.0.1:8080/
pause
BAT

cat > "$OUT_DIR/uninstall-service.bat" <<'BAT'
@echo off
chcp 65001 >nul
cd /d "%~dp0"
title TTN Web - удаление службы

net session >nul 2>&1
if errorlevel 1 (
    echo Нужны права администратора.
    echo Нажмите правой кнопкой по uninstall-service.bat и выберите
    echo "Запуск от имени администратора".
    pause
    exit /b 1
)

echo Останавливаю и удаляю службу "ttn-web"...
"%~dp0ttn_web.exe" --uninstall-service
echo.
echo Убираю правило брандмауэра...
netsh advfirewall firewall delete rule name="TTN web 8080" >nul 2>&1
echo.
echo Готово. Служба удалена и больше не запускается автоматически.
pause
BAT

# Скрипты запуска/автозагрузки из packaging/ (перекрывают старые варианты).
if [ -d packaging ]; then
    for f in start-ttn-web.bat stop-ttn-web.bat run-console.bat \
             install-autostart.bat remove-autostart.bat ttn_web_launcher.vbs; do
        [ -f "packaging/$f" ] && cp "packaging/$f" "$OUT_DIR/$f"
    done
fi
[ -f "ИНСТРУКЦИЯ.txt" ] && cp "ИНСТРУКЦИЯ.txt" "$OUT_DIR/ИНСТРУКЦИЯ.txt"

for f in start-ttn-web.bat stop-ttn-web.bat run-console.bat \
         install-autostart.bat remove-autostart.bat \
         install-service.bat uninstall-service.bat; do
    [ -f "$OUT_DIR/$f" ] && crlf "$OUT_DIR/$f"
done

# --- 4. Проверки совместимости с Windows 7 ---------------------------------

echo ""
echo "Проверки совместимости:"

OBJDUMP="${CROSS}objdump"
HAS_OBJDUMP=0
command -v "$OBJDUMP" >/dev/null 2>&1 && HAS_OBJDUMP=1

if [ "$HAS_OBJDUMP" -eq 1 ]; then
    IMPORTS=$("$OBJDUMP" -p "$OUT_DIR/ttn_web.exe" 2>/dev/null)

    # 4.1 UCRT: api-ms-win-crt-*.dll есть только с обновлением KB2999226.
    if printf '%s' "$IMPORTS" | grep -qi 'api-ms-win-crt'; then
        echo "  [!] Сборка использует UCRT (api-ms-win-crt-*.dll)."
        echo "      На Windows 7 SP1 нужен KB2999226 (Universal C Runtime),"
        echo "      иначе используйте MSYS2 MSVCRT-тулчейн:"
        echo "      pacman -S mingw-w64-x86_64-gcc   (не ...-ucrt-x86_64-gcc)"
    else
        echo "  [ok] UCRT не требуется (CRT = msvcrt.dll, есть в Windows 7)"
    fi

    # 4.2 Лишние DLL (libwinpthread и т.п. поставляются с тулчейном).
    EXTRA_DLLS=$(printf '%s' "$IMPORTS" | awk '/DLL Name:/ {print $3}' | \
        grep -viE '^(kernel32|user32|gdi32|advapi32|shell32|ws2_32|msvcrt|ole32|oleaut32|comdlg32|comctl32|shlwapi|winmm|imm32|usp10|version|rpcrt4|mpr)\.dll$' || true)
    if [ -n "$EXTRA_DLLS" ]; then
        echo "  [!] Дополнительные DLL (должны лежать рядом с exe):"
        printf '      %s\n' $EXTRA_DLLS
    else
        echo "  [ok] Только системные DLL"
    fi

    # 4.3 API, появившиеся после Windows 7.
    WIN8_APIS="GetSystemTimePreciseAsFileTime SetThreadDescription GetThreadDescription
WaitOnAddress WakeByAddressAll WakeByAddressSingle CreateFile2 CopyFile2
GetOverlappedResultEx PrefetchVirtualMemory VirtualAlloc2 InitializeSynchronizationBarrier
SetThreadGroupAffinity GetThreadGroupAffinity QueryInterruptTime QueryUnbiasedInterruptTimePrecise"
    FOUND=""
    for api in $WIN8_APIS; do
        if printf '%s' "$IMPORTS" | grep -q " $api\$"; then
            FOUND="$FOUND $api"
        fi
    done
    if [ -n "$FOUND" ]; then
        echo "  [!] Найдены API новее Windows 7:$FOUND"
        echo "      Такой exe не запустится на Windows 7."
    else
        echo "  [ok] Импортируемые API совместимы с Windows 7"
    fi
else
    echo "  (пропуск: нет $OBJDUMP — проверьте импорты вручную, см. WINDOWS7.md)"
fi

echo ""
echo "Готово:"
ls -l "$OUT_DIR"/ttn_web.exe "$OUT_DIR"/ttn_add_field.exe 2>/dev/null | \
    awk '{printf "  %-40s %s байт\n", $NF, $5}'
WEB_SIZE=$(wc -c < "$OUT_DIR/ttn_web.exe" | tr -d ' ')
if [ "$WEB_SIZE" -gt 12000000 ]; then
    echo ""
    echo "  [!] ttn_web.exe весит $((WEB_SIZE / 1048576)) МБ: похоже, MuPDF собран"
    echo "      с полным набором шрифтов. Пересоберите MuPDF с"
    echo "      XCFLAGS=\"-DNO_CJK -DTOFU\" — будет ~4.5 МБ (см. WINDOWS7.md)."
fi

echo ""
echo "Запуск на Windows 7:"
echo "  1) скопируйте каталог $OUT_DIR на машину (например C:\ttn-web);"
echo "  2) при необходимости поправьте settings.ini;"
echo "  3) start-ttn-web.bat       — запуск в фоне (без окна консоли);"
echo "     stop-ttn-web.bat       — остановить;"
echo "     run-console.bat        — запуск с окном (для отладки);"
echo "     install-service.bat    — служба Windows с автозапуском (от админа);"
echo "     uninstall-service.bat  — убрать службу."
echo ""
echo "Первый запуск спросит про брандмауэр — разрешите доступ для частных сетей."
echo "Разрешить заранее (cmd от администратора):"
echo "  netsh advfirewall firewall add rule name=\"TTN web 8080\" dir=in action=allow protocol=TCP localport=8080"
