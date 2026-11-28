#!/bin/sh
# test_mingw.sh — проверка сборки под Windows (MinGW-w64) и дымовой тест.
#
# Что делает:
#   1) находит кросс-компиляторы (x86_64-w64-mingw32-gcc / i686-w64-mingw32-gcc);
#   2) компилирует исходники под Windows (с заголовками MuPDF, если они есть);
#   3) линкует тестовый exe с заглушкой PDF-ядра (tests/stub_ttn_pdf.c);
#   4) если есть wine и curl — запускает exe и проверяет HTTP: так проверяются
#      Winsock, потоки, select и разбор запросов на Windows ABI.
#
# Переменные:
#   MUPDF_INC        — каталог с mupdf/fitz.h (необязательно)
#   TEST_SKIP_WINE=1 — не запускать wine
#
# Запуск: make test-win   (или sh tests/test_mingw.sh)

set -u

FAIL=0
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT="$ROOT/build-win/test"
PORT="${TEST_PORT:-18095}"
FIXTURE="${TEST_PDF:-$ROOT/tests/fixtures/ttn.pdf}"

WIN_DEFS="-D_WIN32_WINNT=0x0601 -D__USE_MINGW_ANSI_STDIO=1"

ok()   { printf '  ok:   %s\n' "$1"; }
bad()  { FAIL=$((FAIL + 1)); printf '  FAIL: %s\n' "$1"; }
skip() { printf '  skip: %s\n' "$1"; }

mkdir -p "$OUT"

# --- 1. Компиляторы --------------------------------------------------------

COMPILERS=""
for candidate in x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc; do
    if command -v "$candidate" >/dev/null 2>&1; then
        COMPILERS="$COMPILERS $candidate"
    fi
done

if [ -z "$COMPILERS" ]; then
    echo "MinGW-w64 не найден (нет x86_64-w64-mingw32-gcc)."
    echo "macOS: brew install mingw-w64; Debian/Ubuntu: apt-get install gcc-mingw-w64"
    exit 2
fi

if [ -z "${MUPDF_INC:-}" ]; then
    for candidate in \
        "$HOME/development/local-llm-pdf-ocr/.venv/lib/python3.12/site-packages/pymupdf/mupdf-devel/include" \
        /usr/local/include /opt/homebrew/include /usr/include; do
        if [ -f "$candidate/mupdf/fitz.h" ]; then
            MUPDF_INC="$candidate"
            break
        fi
    done
fi
MUPDF_INC="${MUPDF_INC:-}"

for CC in $COMPILERS; do
    printf '\n[%s] компиляция под Windows\n' "$CC"
    rm -f "$OUT"/*.o

    if [ -n "$MUPDF_INC" ] && [ -f "$MUPDF_INC/mupdf/fitz.h" ]; then
        ( cd "$OUT" && $CC -std=c11 -Wall -Wextra -O2 $WIN_DEFS \
              -I"$MUPDF_INC" -I"$ROOT" -c \
              "$ROOT/ttn_web.c" "$ROOT/ttn_http.c" "$ROOT/ttn_multipart.c" \
              "$ROOT/ttn_service_win.c" "$ROOT/ttn_pdf.c" "$ROOT/ttn_config.c" \
              "$ROOT/ttn_compat.c" "$ROOT/ttn_add_field.c" ) 2>"$OUT/compile.log"
        if [ $? -eq 0 ]; then
            ok "все исходники компилируются под Windows (заголовки MuPDF: да)"
        else
            bad "компиляция под Windows не удалась"
            sed -n '1,25p' "$OUT/compile.log"
        fi
    else
        skip "заголовки MuPDF не найдены — проверяю только платформенные файлы"
        ( cd "$OUT" && $CC -std=c11 -Wall -Wextra -O2 $WIN_DEFS -I"$ROOT" -c \
              "$ROOT/ttn_http.c" "$ROOT/ttn_multipart.c" \
              "$ROOT/ttn_config.c" "$ROOT/ttn_compat.c" ) 2>"$OUT/compile2.log"
        if [ $? -eq 0 ]; then
            ok "ttn_http/ttn_multipart/ttn_config/ttn_compat компилируются под Windows"
        else
            bad "компиляция платформенных файлов не удалась"
            sed -n '1,25p' "$OUT/compile2.log"
        fi
    fi
done

# --- 2. Линковка тестового exe (заглушка PDF-ядра) -------------------------

CC_X64=""
CC_ANY=""
for candidate in x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc; do
    if command -v "$candidate" >/dev/null 2>&1; then
        [ -z "$CC_ANY" ] && CC_ANY="$candidate"
        case "$candidate" in
            x86_64*) [ -z "$CC_X64" ] && CC_X64="$candidate" ;;
        esac
    fi
done

printf '\n[%s] линковка ttn_web.exe с заглушкой PDF-ядра\n' "$CC_ANY"
STUB_EXE="$OUT/ttn_web_stub.exe"
if $CC_ANY -std=c11 -O2 $WIN_DEFS -I"$ROOT" -static -static-libgcc \
        -o "$STUB_EXE" \
        "$ROOT/ttn_web.c" "$ROOT/ttn_http.c" "$ROOT/ttn_multipart.c" \
        "$ROOT/ttn_service_win.c" "$ROOT/ttn_config.c" "$ROOT/ttn_compat.c" \
        "$ROOT/tests/stub_ttn_pdf.c" \
        -lws2_32 -lshell32 2>"$OUT/link.log"; then
    ok "ttn_web.exe собран ($(wc -c < "$STUB_EXE" | tr -d ' ') байт)"
else
    bad "линковка exe не удалась"
    sed -n '1,25p' "$OUT/link.log"
fi

# --- 3. Дымовой тест под Wine ---------------------------------------------

WINE_OK=0
if [ "${TEST_SKIP_WINE:-0}" = "1" ]; then
    skip "TEST_SKIP_WINE=1 — wine не запускаем"
elif [ -z "$CC_X64" ]; then
    skip "нет x86_64-компилятора — запуск под wine пропущен"
elif ! command -v wine >/dev/null 2>&1; then
    skip "wine не найден — запуск exe пропущен"
elif ! command -v curl >/dev/null 2>&1; then
    skip "curl не найден — запуск exe пропущен"
elif [ ! -f "$FIXTURE" ]; then
    skip "нет тестового PDF $FIXTURE"
else
    WINE_OK=1
fi

if [ "$WINE_OK" -eq 1 ]; then
    printf '\n[wine] дымовой тест HTTP-слоя\n'

    # Путь к INI в терминах wine (Z: — корень файловой системы).
    ini_unix="$OUT/settings.ini"
    cat > "$ini_unix" <<'INI'
[fields]
Автомобиль = BMW X5 A123BC
Водитель = Иванов Иван Иванович
INI
    ini_win="Z:$(printf '%s' "$ini_unix" | tr '/' '\\')"

    WINEDEBUG=-all wine "$STUB_EXE" --port "$PORT" --config "$ini_win" \
        > "$OUT/wine.log" 2>&1 &
    WINEPID=$!

    ready=0
    i=0
    while [ "$i" -lt 200 ]; do
        if curl -s -m 1 -o /dev/null "http://127.0.0.1:$PORT/healthz" 2>/dev/null; then
            ready=1
            break
        fi
        i=$((i + 1))
        sleep 0.1
    done

    if [ "$ready" -ne 1 ]; then
        bad "exe под wine не поднял сервер"
        sed -n '1,30p' "$OUT/wine.log"
    else
        ok "сервер поднялся под wine"

        body=$(curl -s -m 5 "http://127.0.0.1:$PORT/healthz")
        [ "$body" = "ok" ] && ok "GET /healthz -> ok" || bad "GET /healthz вернул '$body'"

        curl -s -m 5 -o "$OUT/page.html" "http://127.0.0.1:$PORT/"
        if grep -q 'BMW X5 A123BC' "$OUT/page.html"; then
            ok "страница содержит значение из INI (UTF-8/кириллица)"
        else
            bad "страница без значения из INI"
        fi

        code=$(curl -s -m 15 -o "$OUT/out.pdf" -w '%{http_code}' \
            -F "file=@$FIXTURE" -F "car=WIN7" \
            "http://127.0.0.1:$PORT/process")
        if [ "$code" = "200" ] && head -c 4 "$OUT/out.pdf" | grep -q '%PDF'; then
            ok "POST /process (multipart) -> PDF"
        else
            bad "POST /process вернул $code"
        fi

        pids=""
        i=0
        while [ "$i" -lt 4 ]; do
            curl -s -m 15 -o "$OUT/par$i.pdf" \
                -F "file=@$FIXTURE" -F "car=PAR$i" \
                "http://127.0.0.1:$PORT/process" &
            pids="$pids $!"
            i=$((i + 1))
        done
        parallel_ok=1
        for p in $pids; do
            wait "$p" || parallel_ok=0
        done
        [ "$parallel_ok" -eq 1 ] && ok "4 параллельных запроса обработаны" \
                                 || bad "параллельные запросы завершились с ошибкой"

        code=$(curl -s -m 5 -o /dev/null -w '%{http_code}' "http://127.0.0.1:$PORT/nope")
        [ "$code" = "404" ] && ok "неизвестный путь -> 404" || bad "404 не сработал ($code)"

        kill "$WINEPID" 2>/dev/null
        wait "$WINEPID" 2>/dev/null
    fi

    # --- фоновый режим и --stop на Windows ABI ---
    printf '\n[wine] фоновый режим и --stop\n'
    BG_PORT="$((PORT + 1))"
    BG_DIR="$OUT/bg"
    mkdir -p "$BG_DIR"
    cp "$STUB_EXE" "$BG_DIR/ttn_web.exe"
    BG_PIDREG="Z:$(printf '%s' "$BG_DIR/ttn_web.pid" | tr '/' '\\')"

    ( cd "$BG_DIR" && WINEDEBUG=-all wine ./ttn_web.exe --background \
        --port "$BG_PORT" --pid-file "$BG_PIDREG" > "$BG_DIR/start.log" 2>&1 )

    bg_ok=0
    i=0
    while [ "$i" -lt 200 ]; do
        if curl -s -m 1 -o /dev/null "http://127.0.0.1:$BG_PORT/healthz" 2>/dev/null; then
            bg_ok=1
            break
        fi
        i=$((i + 1))
        sleep 0.1
    done
    [ "$bg_ok" -eq 1 ] && ok "фоновый процесс поднял HTTP-сервер" \
                       || { bad "фоновый процесс не отвечает"; tail -5 "$BG_DIR/start.log"; }
    [ -s "$BG_DIR/ttn_web.pid" ] && ok "создан pid-файл" || bad "нет pid-файла"

    ( cd "$BG_DIR" && WINEDEBUG=-all wine ./ttn_web.exe --stop \
        --pid-file "$BG_PIDREG" > "$BG_DIR/stop.log" 2>&1 )

    stopped=0
    i=0
    while [ "$i" -lt 200 ]; do
        if ! curl -s -m 1 -o /dev/null "http://127.0.0.1:$BG_PORT/healthz" 2>/dev/null; then
            stopped=1
            break
        fi
        i=$((i + 1))
        sleep 0.1
    done
    [ "$stopped" -eq 1 ] && ok "--stop остановил фоновый процесс" \
                         || { bad "--stop не остановил процесс"; tail -5 "$BG_DIR/stop.log"; }

    # --- --service вне SCM: должен корректно отказать (код 1063) и писать лог ---
    printf '\n[wine] режим службы (--service вне SCM)\n'
    SVC_LOG="$BG_DIR/service.log"
    SVC_LOGREG="Z:$(printf '%s' "$SVC_LOG" | tr '/' '\\')"
    rm -f "$SVC_LOG"
    ( cd "$BG_DIR" && WINEDEBUG=-all wine ./ttn_web.exe --service \
        --port "$((PORT + 3))" --log "$SVC_LOGREG" \
        > "$BG_DIR/service_stdout.log" 2>&1 )
    svc_rc=$?
    [ "$svc_rc" -ne 0 ] && ok "--service вне SCM завершился с ошибкой (код $svc_rc)" \
                        || bad "--service вне SCM не вернул ошибку"
    if grep -q "Запуск не из SCM" "$SVC_LOG" 2>/dev/null; then
        ok "запись в лог из режима службы работает"
    else
        bad "лог режима службы пуст или не создан"
        tail -3 "$BG_DIR/service_stdout.log" 2>/dev/null
    fi

    # --- служба Windows (best-effort: не все версии wine умеют SCM) ---
    printf '\n[wine] служба Windows (SCM)\n'
    SVC_PORT="$((PORT + 2))"
    if ( cd "$BG_DIR" && WINEDEBUG=-all wine ./ttn_web.exe --install-service \
            --port "$SVC_PORT" > "$BG_DIR/svc_install.log" 2>&1 ); then
        ok "служба установлена (--install-service)"
        svc_ok=0
        i=0
        while [ "$i" -lt 300 ]; do
            if curl -s -m 1 -o /dev/null "http://127.0.0.1:$SVC_PORT/healthz" 2>/dev/null; then
                svc_ok=1
                break
            fi
            i=$((i + 1))
            sleep 0.1
        done
        if [ "$svc_ok" -eq 1 ]; then
            ok "служба принимает HTTP-запросы"
        else
            skip "wine не запустил службу (SCM wine ограничен)"
        fi
        ( cd "$BG_DIR" && WINEDEBUG=-all wine ./ttn_web.exe --uninstall-service \
            > "$BG_DIR/svc_uninstall.log" 2>&1 ) \
            && ok "служба удалена (--uninstall-service)" \
            || bad "не удалось удалить службу"
    else
        skip "wine не поддерживает установку служб (SCM)"
        tail -3 "$BG_DIR/svc_install.log" 2>/dev/null
    fi
fi

printf '\n'
if [ "$FAIL" -eq 0 ]; then
    printf 'ИТОГ: проверки Windows-сборки пройдены\n'
    exit 0
fi
printf 'ИТОГ: провалено проверок: %d\n' "$FAIL"
exit 1
