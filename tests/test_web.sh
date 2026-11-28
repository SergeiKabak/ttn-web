#!/bin/sh
# test_web.sh — интеграционные тесты веб-сервера ttn_web.
#
# Требуется: curl, собранные ./ttn_web и ./pdfinfo (make test-web их соберёт).
#
# Использование:
#   sh tests/test_web.sh [./ttn_web] [./pdfinfo]
#
# Переменные:
#   TEST_PORT (по умолчанию 18099), TEST_PDF (путь к тестовому ТТН)

set -u

BIN="${1:-./ttn_web}"
PDFINFO="${2:-./pdfinfo}"
PORT="${TEST_PORT:-18099}"
BASE="http://127.0.0.1:${PORT}"
FIXTURE="${TEST_PDF:-tests/fixtures/ttn.pdf}"
TMPDIR_TEST="$(mktemp -d)"
PID=""
PASS=0
FAIL=0

cleanup() {
    if [ -n "$PID" ]; then
        kill "$PID" 2>/dev/null
        wait "$PID" 2>/dev/null
    fi
    rm -rf "$TMPDIR_TEST"
}
trap cleanup EXIT INT TERM

ok()   { PASS=$((PASS + 1)); printf '  ok:   %s\n' "$1"; }
bad()  { FAIL=$((FAIL + 1)); printf '  FAIL: %s\n' "$1"; }
check() { # check <условие-команда> <описание>
    if eval "$1"; then ok "$2"; else bad "$2"; fi
}

if [ ! -x "$BIN" ]; then
    echo "Нет исполняемого файла $BIN (соберите: make web)" >&2
    exit 2
fi
if [ ! -f "$FIXTURE" ]; then
    echo "Нет тестового PDF $FIXTURE" >&2
    exit 2
fi
if ! command -v curl >/dev/null 2>&1; then
    echo "Нужен curl" >&2
    exit 2
fi

# --- Тестовые данные -------------------------------------------------------

cat > "$TMPDIR_TEST/settings.ini" <<'INI'
[fields]
Автомобиль = BMW X5 A123BC
Водитель = Иванов Иван Иванович
Отпуск разрешил = ИП Кабак Сергей Анатольевич
Сдал грузоотправитель = ИП Кабак Сергей Анатольевич
Товар к перевозке принял =
INI

echo "test_web: $BIN на $BASE"

"$BIN" --port "$PORT" --config "$TMPDIR_TEST/settings.ini" --workers 4 \
    > "$TMPDIR_TEST/server.log" 2>&1 &
PID=$!

# Ждём готовности сервера.
ready=0
i=0
while [ "$i" -lt 60 ]; do
    if curl -s -m 1 -o /dev/null "$BASE/healthz" 2>/dev/null; then
        ready=1
        break
    fi
    i=$((i + 1))
    sleep 0.1
done

if [ "$ready" -ne 1 ]; then
    echo "Сервер не поднялся. Лог:" >&2
    cat "$TMPDIR_TEST/server.log" >&2
    exit 1
fi

# --- Тесты -----------------------------------------------------------------

printf '\n[1] GET / — страница с формой\n'
code=$(curl -s -o "$TMPDIR_TEST/index.html" -w '%{http_code}' "$BASE/")
check "[ \"$code\" = 200 ]" "ответ 200 (получено: $code)"
check "grep -q 'Заполнение ТТН' '$TMPDIR_TEST/index.html'" "страница содержит заголовок"
check "grep -q 'name=\"car\"' '$TMPDIR_TEST/index.html'" "есть поле формы car"
check "grep -q 'BMW X5 A123BC' '$TMPDIR_TEST/index.html'" "значение из INI подставлено"
check "grep -q 'Иванов Иван Иванович' '$TMPDIR_TEST/index.html'" "кириллица из INI подставлена"

printf '\n[2] GET /healthz\n'
code=$(curl -s -o "$TMPDIR_TEST/health.txt" -w '%{http_code}' "$BASE/healthz")
check "[ \"$code\" = 200 ]" "ответ 200"
check "grep -q '^ok' '$TMPDIR_TEST/health.txt'" "тело 'ok'"

printf '\n[3] POST /process — сырой PDF (application/pdf)\n'
code=$(curl -s -o "$TMPDIR_TEST/raw.pdf" -w '%{http_code}' \
    -H 'Content-Type: application/pdf' --data-binary "@$FIXTURE" "$BASE/process")
check "[ \"$code\" = 200 ]" "ответ 200 (получено: $code)"
check "head -c 4 '$TMPDIR_TEST/raw.pdf' | grep -q '%PDF'" "ответ — PDF"
if [ -x "$PDFINFO" ]; then
    "$PDFINFO" "$TMPDIR_TEST/raw.pdf" > "$TMPDIR_TEST/raw.info" 2>/dev/null
    check "grep -q '^fields: 5' '$TMPDIR_TEST/raw.info'" "в PDF 5 полей AcroForm"
    check "grep -q 'V=BMW X5 A123BC' '$TMPDIR_TEST/raw.info'" "значение из INI (по умолчанию)"
    check "grep -q 'V=Иванов Иван Иванович' '$TMPDIR_TEST/raw.info'" "кириллица из INI"
else
    echo "  (пропуск проверки полей: нет $PDFINFO)"
fi

printf '\n[4] POST /process — multipart/form-data с переопределением значений\n'
code=$(curl -s -o "$TMPDIR_TEST/form.pdf" -D "$TMPDIR_TEST/form.headers" -w '%{http_code}' \
    -F "file=@$FIXTURE" \
    -F "car=LADA VESTA X123AB" \
    -F "driver=Петров Пётр Петрович" \
    -F "released_by=" \
    -F "handed_by=ООО Отправитель" \
    -F "accepted_by=ООО Получатель" \
    "$BASE/process")
check "[ \"$code\" = 200 ]" "ответ 200 (получено: $code)"
check "head -c 4 '$TMPDIR_TEST/form.pdf' | grep -q '%PDF'" "ответ — PDF"
check "grep -qi 'content-disposition: attachment' '$TMPDIR_TEST/form.headers'" \
      "есть Content-Disposition: attachment"
check "grep -qi 'content-type: application/pdf' '$TMPDIR_TEST/form.headers'" \
      "Content-Type: application/pdf"
if [ -x "$PDFINFO" ]; then
    "$PDFINFO" "$TMPDIR_TEST/form.pdf" > "$TMPDIR_TEST/form.info" 2>/dev/null
    check "grep -q 'V=LADA VESTA X123AB' '$TMPDIR_TEST/form.info'" "переопределённое значение car"
    check "grep -q 'V=Петров Пётр Петрович' '$TMPDIR_TEST/form.info'" "переопределённая кириллица"
    check "grep -q 'V=ООО Отправитель' '$TMPDIR_TEST/form.info'" "значение handed_by"
    check "! grep -q 'V=ИП Кабак' '$TMPDIR_TEST/form.info'" "пустое значение из формы не заменяется значением INI"
fi

printf '\n[5] POST /process — chunked-тело\n'
code=$(curl -s -o "$TMPDIR_TEST/chunked.pdf" -w '%{http_code}' \
    -H 'Content-Type: application/pdf' -H 'Transfer-Encoding: chunked' \
    --data-binary "@$FIXTURE" "$BASE/process")
check "[ \"$code\" = 200 ]" "chunked-запрос обработан (получено: $code)"

printf '\n[6] POST /process — Expect: 100-continue (как IE11)\n'
code=$(curl -s -o /dev/null -w '%{http_code}' -H 'Expect: 100-continue' \
    -H 'Content-Type: application/pdf' --data-binary "@$FIXTURE" "$BASE/process")
check "[ \"$code\" = 200 ]" "100-continue обработан (получено: $code)"

printf '\n[7] Ошибки\n'
code=$(curl -s -o /dev/null -w '%{http_code}' -F "car=без файла" "$BASE/process")
check "[ \"$code\" = 400 ]" "без PDF — 400 (получено: $code)"

code=$(curl -s -o /dev/null -w '%{http_code}' -H 'Content-Type: application/pdf' \
    --data-binary "это не pdf" "$BASE/process")
check "[ \"$code\" = 422 ]" "мусор с Content-Type: application/pdf — 422 (получено: $code)"

code=$(curl -s -o "$TMPDIR_TEST/broken.pdf" -w '%{http_code}' \
    -H 'Content-Type: application/pdf' --data-binary "%PDF-1.4
мусор без структуры" "$BASE/process")
check "[ $code -ge 400 ]" "битый PDF — код ошибки (получено: $code)"

code=$(curl -s -o /dev/null -w '%{http_code}' "$BASE/no-such-page")
check "[ \"$code\" = 404 ]" "неизвестный путь — 404 (получено: $code)"

code=$(curl -s -o /dev/null -w '%{http_code}' -X PUT "$BASE/")
check "[ \"$code\" = 405 ]" "PUT — 405 (получено: $code)"

printf '\n[8] HEAD / — без тела\n'
body_size=$(curl -sI "$BASE/" -o "$TMPDIR_TEST/head.txt" -w '%{size_download}')
check "[ \"$body_size\" = 0 ]" "HEAD не возвращает тело (получено: $body_size)"
check "grep -qi 'content-length:' '$TMPDIR_TEST/head.txt'" "есть Content-Length"

printf '\n[9] Лимит размера загрузки (--max-upload 1)\n'
"$BIN" --port "$((PORT + 1))" --config "$TMPDIR_TEST/settings.ini" --max-upload 1 \
    > "$TMPDIR_TEST/server2.log" 2>&1 &
PID2=$!
i=0
while [ "$i" -lt 60 ]; do
    curl -s -m 1 -o /dev/null "http://127.0.0.1:$((PORT + 1))/healthz" 2>/dev/null && break
    i=$((i + 1))
    sleep 0.1
done
# ~2 МБ мусора с PDF-заголовком — должен быть отвергнут по Content-Length.
awk 'BEGIN {
    printf "%%PDF-1.4\n"
    for (i = 0; i < 20000; i++)
        printf "0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789\n"
    printf "%%%%EOF\n"
}' > "$TMPDIR_TEST/big.pdf"
code=$(curl -s -o /dev/null -w '%{http_code}' -H 'Content-Type: application/pdf' \
    --data-binary "@$TMPDIR_TEST/big.pdf" "http://127.0.0.1:$((PORT + 1))/process")
check "[ \"$code\" = 413 ]" "большой файл — 413 (получено: $code)"
kill "$PID2" 2>/dev/null
wait "$PID2" 2>/dev/null
PID2=""

printf '\n[10] Фоновый режим и --stop\n'
BG_PORT="$((PORT + 2))"
BG_PID_FILE="$TMPDIR_TEST/bg.pid"
BG_LOG="$TMPDIR_TEST/bg.log"
"$BIN" --background --port "$BG_PORT" --config "$TMPDIR_TEST/settings.ini" \
       --pid-file "$BG_PID_FILE" --log "$BG_LOG" > "$TMPDIR_TEST/bg_start.txt" 2>&1
bg_rc=$?
i=0
bg_ok=0
while [ "$i" -lt 60 ]; do
    if curl -s -m 1 -o /dev/null "http://127.0.0.1:$BG_PORT/healthz" 2>/dev/null; then
        bg_ok=1
        break
    fi
    i=$((i + 1))
    sleep 0.1
done
check "[ $bg_rc -eq 0 ]" "запуск в фоне вернул 0"
check "[ $bg_ok -eq 1 ]" "фоновый сервер отвечает на /healthz"
check "[ -s '$BG_PID_FILE' ]" "создан pid-файл"
check "[ -f '$BG_LOG' ]" "создан файл лога"

# Повторный запуск не должен плодить второй экземпляр.
"$BIN" --background --port "$BG_PORT" --config "$TMPDIR_TEST/settings.ini" \
       --pid-file "$BG_PID_FILE" --log "$BG_LOG" > "$TMPDIR_TEST/bg_second.txt" 2>&1
check "grep -qi 'уже запущен' '$TMPDIR_TEST/bg_second.txt'" "повторный запуск распознаёт работающий сервер"

code=$(curl -s -o /dev/null -w '%{http_code}' -F "file=@$FIXTURE" -F "car=BG" \
    "http://127.0.0.1:$BG_PORT/process")
check "[ \"$code\" = 200 ]" "фоновый сервер обрабатывает PDF (получено: $code)"

"$BIN" --stop --pid-file "$BG_PID_FILE" > "$TMPDIR_TEST/bg_stop.txt" 2>&1
stop_rc=$?
i=0
stopped=0
while [ "$i" -lt 60 ]; do
    if ! curl -s -m 1 -o /dev/null "http://127.0.0.1:$BG_PORT/healthz" 2>/dev/null; then
        stopped=1
        break
    fi
    i=$((i + 1))
    sleep 0.1
done
check "[ $stop_rc -eq 0 ]" "--stop вернул 0"
check "[ $stopped -eq 1 ]" "фоновый сервер остановлен по --stop"
check "[ ! -f '$BG_PID_FILE' ]" "pid-файл удалён после остановки"

# --- Итог ------------------------------------------------------------------

printf '\n'
if [ "$FAIL" -eq 0 ]; then
    printf 'ИТОГ: %d проверок пройдено\n' "$PASS"
    exit 0
fi
printf 'ИТОГ: пройдено %d, провалено %d\n' "$PASS" "$FAIL"
printf 'Лог сервера:\n'
tail -40 "$TMPDIR_TEST/server.log"
exit 1
