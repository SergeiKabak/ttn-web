# Веб-сервер ТТН на Windows 7

`ttn_web` — локальный веб-сервер, который заполняет AcroForm-поля ТТН в PDF.
Пользователь открывает страницу в браузере, выбирает PDF, вписывает значения и
получает готовый файл. Всё считается на машине, интернет не нужен.

Документ целиком: консольная утилита тоже осталась (`ttn_add_field.exe`).

> **Готовый архив:** [последний релиз](https://github.com/SergeiKabak/ttn-web/releases) →
> `ttn-web-<ver>-windows-x64.zip`. Собирать ничего не нужно — раздел 2 нужен,
> только если хотите пересобрать самому.

**Почему это работает на Windows 7:** сервер написан на C11 без внешних
зависимостей — только Winsock 2 (есть с Windows 95), потоки Win32 и MuPDF.
Никакого Rust/Tokio/OpenSSL/Node, которые требуют Windows 10.

---

## 1. Что получится

```
ttn_web.exe            сервер (HTTP, один exe, без установки)
ttn_add_field.exe      консольная утилита (та же логика)
settings.ini           значения полей по умолчанию (необязательно)
start-ttn-web.bat      запуск в один клик
```

Запуск: `ttn_web.exe --port 8080` → браузер на `http://127.0.0.1:8080/`.

Маршруты:

| Метод | Путь       | Назначение                                                        |
|-------|------------|-------------------------------------------------------------------|
| GET   | `/`        | HTML-страница с формой (значения по умолчанию из INI)             |
| POST  | `/process` | PDF в `multipart/form-data` (поле `file`) или в теле как `application/pdf` |
| GET   | `/healthz` | `ok` — для проверки, что сервер жив                                |

Ответ `POST /process` — готовый PDF (`application/pdf`,
`Content-Disposition: attachment`).

Параметры командной строки:

```
--port N          порт (по умолчанию 8080; можно задать переменной окружения PORT)
--host ADDR       адрес (0.0.0.0 — вся сеть, 127.0.0.1 — только эта машина)
--config FILE     INI со значениями по умолчанию
--max-upload MB   максимальный размер загружаемого PDF (по умолчанию 32)
--workers N       сколько PDF обрабатывать одновременно (по умолчанию 4)
--open            открыть браузер после старта
--help / --version
```

---

## 2. Сборка

### Вариант А (рекомендуется): собрать прямо на Windows 7 в MSYS2

Важно: нужен **MSVCRT**-тулчейн MSYS2, а не UCRT (см. раздел 4).

1. Установите [MSYS2](https://www.msys2.org/) (последняя версия работает на
   Windows 7 SP1; если установщик ругается — берите msys2-base-x86_64-20220603).
2. В консоли MSYS2 (MINGW64 для x64 или MINGW32 для x86):

   ```bash
   pacman -Syu
   pacman -S --needed git make wget tar gcc binutils
   # для x64: mingw-w64-x86_64-gcc  (НЕ mingw-w64-ucrt-x86_64-gcc)
   # для x86: mingw-w64-i686-gcc
   ```

3. Соберите MuPDF (см. раздел 3) — получится каталог `mupdf-win` с
   `include/` и `lib/`.
4. Соберите сервер:

   ```bash
   cd c_ozon_ttn
   MUPDF_DIR=/c/mupdf-win sh build-win7.sh
   ```

   Результат — каталог `build-win/`.

### Вариант Б: кросс-сборка на Linux/macOS

```bash
# Debian/Ubuntu: apt-get install gcc-mingw-w64-x86-64
# macOS:         brew install mingw-w64
MUPDF_DIR=$HOME/mupdf-win64 CROSS=x86_64-w64-mingw32- sh build-win7.sh
```

Скрипт сам проверит импорты готового exe и предупредит, если сборка требует
UCRT или API новее Windows 7.

### Сборка вручную (если скрипт не подходит)

```bash
x86_64-w64-mingw32-gcc -std=c11 -O2 -s \
    -D_WIN32_WINNT=0x0601 -D__USE_MINGW_ANSI_STDIO=1 \
    -I. -I"$MUPDF_DIR/include" \
    -o ttn_web.exe \
    ttn_web.c ttn_http.c ttn_multipart.c ttn_pdf.c ttn_config.c ttn_compat.c \
    -L"$MUPDF_DIR/lib" -lmupdf -lws2_32 -lm \
    -static -static-libgcc
```

Флаг `-D_WIN32_WINNT=0x0601` обязателен: без него mingw может подставить
API Windows 8+. `-static -static-libgcc` убирает зависимость от
`libgcc_s_*.dll`/`libwinpthread-1.dll`.

---

## 3. Сборка MuPDF для Windows 7

Нужны заголовки и библиотека. Готовая версия 1.23.2 собирается так
(в MSYS2/MINGW64, тот же тулчейн, что и для сервера):

```bash
wget https://mupdf.com/downloads/archive/mupdf-1.23.2-source.tar.gz
tar xzf mupdf-1.23.2-source.tar.gz
cd mupdf-1.23.2-source
make -j4 build=release HAVE_X11=no HAVE_GLUT=no HAVE_CURL=no libs
make build=release HAVE_X11=no HAVE_GLUT=no HAVE_CURL=no prefix=/c/mupdf-win install-libs
```

Получится `/c/mupdf-win/include/mupdf/...` и `/c/mupdf-win/lib/libmupdf.a`
(в некоторых версиях ещё `libmupdf-third.a` — `build-win7.sh` подключит его сам).

Кросс-сборка MuPDF под Windows из Linux/macOS возможна, но требует
дополнительной настройки Makefile MuPDF; проще собрать MuPDF на Windows.

Версия MuPDF: 1.23.x проверена на Windows 7. Более новые (1.25+) официально
ориентированы на Windows 10 — если берёте их, проверьте импорты (раздел 4).

---

## 4. Про UCRT: почему exe может не запуститься на «чистой» Windows 7

Если при запуске появляется ошибка вида
`api-ms-win-crt-runtime-l1-1-0.dll не найден`, значит exe собран с
**Universal C Runtime**. Варианты:

1. Установить на Windows 7 SP1 обновление **KB2999226** (Universal C Runtime) —
   оно нужно половине современного софта.
2. Или собрать MSVCRT-тулчейном: в MSYS2 пакеты `mingw-w64-x86_64-gcc` /
   `mingw-w64-i686-gcc` (НЕ `...-ucrt-...`). Тогда exe зависит только от
   `msvcrt.dll`, которая в Windows 7 есть изначально.

`build-win7.sh` после сборки показывает вердикт:

```
  [ok] UCRT не требуется (CRT = msvcrt.dll, есть в Windows 7)
  [ok] Только системные DLL
  [ok] Импортируемые API совместимы с Windows 7
```

Проверить вручную:

```bash
x86_64-w64-mingw32-objdump -p ttn_web.exe | grep "DLL Name"
x86_64-w64-mingw32-objdump -p ttn_web.exe | grep -E "WaitOnAddress|SetThreadDescription|GetSystemTimePrecise"
```

---

## 5. Установка и запуск на Windows 7

1. Скопируйте каталог `build-win` на машину (например, `C:\ttn-web`).
2. При необходимости отредактируйте `settings.ini` (значения по умолчанию):

   ```ini
   [fields]
   Автомобиль = BMW X5 A123BC
   Водитель = Иванов Иван Иванович
   Отпуск разрешил = ИП Кабак Сергей Анатольевич
   Сдал грузоотправитель = ИП Кабак Сергей Анатольевич
   Товар к перевозке принял =
   ```

3. Запустите `start-ttn-web.bat` (или `ttn_web.exe --port 8080`).
   При первом запуске Windows спросит про брандмауэр — если сервер нужен только
   на этой машине, доступ в сеть можно не давать: страница работает и по
   `127.0.0.1`.

   Разрешить доступ из локальной сети заранее (cmd от администратора):

   ```
   netsh advfirewall firewall add rule name="TTN web 8080" dir=in action=allow protocol=TCP localport=8080
   ```

4. Откройте `http://127.0.0.1:8080/`.

### Если сервер должен работать постоянно

- Ярлык `start-ttn-web.bat` в `shell:startup` (автозапуск при входе).
- Или «Планировщик заданий» → задача «При входе в систему» → программа
  `C:\ttn-web\ttn_web.exe`, аргументы `--port 8080 --config C:\ttn-web\settings.ini`,
  «Выполнять с правами наивысшего уровня» можно не включать.
- Проверка живости: `http://<ip>:8080/healthz` должен вернуть `ok`.

### Браузеры

Работает в Chrome/Opera/Firefox последних версий для Windows 7 и в IE11:
страница — обычная HTML-форма без JavaScript-зависимостей, отправка идёт
нативной отправкой формы (`multipart/form-data`), поэтому даже при отключённом
JavaScript файл придёт. Сервер отвечает IE11 `100 Continue`, если тот его просит.

---

## 6. Ограничения и особенности

| Ограничение | Подробности |
|-------------|-------------|
| Только HTTP | TLS в сервер не встроен (на Windows 7 это отдельная боль). Для локальной работы это нормально; для доступа из сети ставьте перед сервером reverse-proxy с HTTPS или используйте только `127.0.0.1`. |
| Только IPv4 | Достаточно для локальной сети и `127.0.0.1`. |
| Один запрос на соединение | `Connection: close` — просто и предсказуемо. |
| Поля формы | Заполняются первые 5 стандартных полей на первой странице (как в CLI и боте). |
| `/NeedAppearances` | Значения записываются в `/V`, а отрисовку текста выполняет просмотрщик (так же работают Rust-версия и Telegram-бот). Adobe Reader, Chrome и Firefox это делают; экзотические просмотрщики могут показать пустые поля — тогда откройте файл в Adobe Reader. |
| Кириллица | Значения пишутся в PDF как UTF-16BE с BOM — корректно отображаются в Acrobat/Chrome/Firefox. |
| Максимальный файл | 32 МБ по умолчанию (`--max-upload`). |

---

## 7. Если что-то не работает

| Симптом | Что проверить |
|---------|---------------|
| `ttn_web.exe` не запускается, «не найден api-ms-win-crt-*» | Нужен KB2999226 или сборка MSVCRT-тулчейном (раздел 4). |
| «Не удалось занять порт 8080» | Порт занят: `netstat -ano | findstr :8080`; запустите с `--port 8081`. |
| Страница не открывается с другого компьютера | Брандмауэр; сервер должен быть запущен с `--host 0.0.0.0` (по умолчанию так). |
| «Не удалось обработать PDF» | Файл повреждён/защищён паролем. Проверьте тот же файл через `ttn_add_field.exe in.pdf out.pdf`. |
| В PDF пустые поля | Просмотрщик не строит `/AP`; откройте в Adobe Reader или распечатайте из него. |
| Кириллица в консоли — «кракозябры» | Консоль переключается в UTF-8 автоматически; если запускаете из старого cmd, выполните `chcp 65001`. |
| Нужен лог | stdout сервера — это access-лог: `клиент метод путь -> код (байты, мс)`. Запуск с `> log.txt` сохранит его. |

---

## 8. Как это проверялось

- Кросс-компиляция под `x86_64-w64-mingw32` и `i686-w64-mingw32` без
  предупреждений (`make test-win`).
- Запуск Windows-сборки под Wine: страница, `/healthz`, `POST /process`
  (multipart), 4 параллельных запроса, 404 (`make test-win`).
- Нативный сервер: 30 интеграционных проверок (`make test-web`), включая
  chunked-тело, `Expect: 100-continue`, лимит размера, битые PDF.
- PDF-ядро: `make test-core` — проверка через MuPDF, что в результате ровно 5
  полей с ожидаемыми значениями (включая кириллицу).
