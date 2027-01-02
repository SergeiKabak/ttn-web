# ttn-web

[![CI](https://github.com/SergeiKabak/ttn-web/actions/workflows/ci.yml/badge.svg)](https://github.com/SergeiKabak/ttn-web/actions/workflows/ci.yml)
[![Release](https://github.com/SergeiKabak/ttn-web/actions/workflows/release.yml/badge.svg)](https://github.com/SergeiKabak/ttn-web/actions/workflows/release.yml)
[![License: AGPL-3.0](https://img.shields.io/badge/license-AGPL--3.0-blue.svg)](LICENSE)

Заполнение AcroForm-полей (текстовых полей формы) в PDF-документах ТТН
(Товарно-транспортная накладная) на чистом **C11 + MuPDF**. Без Python, Rust,
Node и прочих рантаймов.

Логика перенесена из Rust-проекта `ozon_bot/src/pdf.rs`. Каталог в исходном
монорепозитории назывался `c_ozon_ttn` — отсюда имя в командах ниже.

Два продукта из одного ядра:

| Программа | Что делает |
|-----------|------------|
| **`ttn_add_field`** | консольная утилита: `in.pdf out.pdf -c settings.ini` |
| **`ttn_web`** | локальный веб-сервер для Windows 7 (и Linux/macOS): форма в браузере → готовый PDF. См. [WINDOWS7.md](WINDOWS7.md) |
| **Расширение Chrome** | заполнение PDF ТТН прямо в браузере через MuPDF WebAssembly, без сервера: [extension/README.md](extension/README.md) |

## Готовые сборки

Не нужно ничего компилировать — берите **[последний релиз](https://github.com/SergeiKabak/ttn-web/releases)**:

Краткая пошаговая инструкция для запуска на другом компьютере —
[ИНСТРУКЦИЯ.txt](ИНСТРУКЦИЯ.txt) (входит в Windows-архив релиза).

| Платформа | Файл |
|-----------|------|
| Windows 7/10/11 x64 | `ttn-web-<ver>-windows-x64.zip` (~9 МБ) → `start-ttn-web.bat` |
| Linux x86_64 | `ttn-web-<ver>-linux-x86_64.tar.gz` (MuPDF внутри) |
| macOS 11+ (Intel/Apple Silicon) | `ttn-web-<ver>-macos-<arch>.tar.gz` (MuPDF внутри) |
| Docker | `ghcr.io/sergeikabak/ttn-web:latest` |
| Chrome / Chromium (расширение) | `ttn-web-<ver>-extension-chrome.zip` → распаковать и загрузить как распакованное расширение |

```bash
docker run --rm -p 8080:8080 --entrypoint ttn_web \
    ghcr.io/sergeikabak/ttn-web:latest --port 8080
```

---

## Возможности

- Добавляет 5 стандартных полей ТТН с настраиваемыми координатами, именами и
  значениями: Автомобиль, Водитель, Отпуск разрешил, Сдал грузоотправитель,
  Товар к перевозке принял.
- INI-файл (`-c settings.ini` / `--config`) со значениями по умолчанию.
- Режим одного кастомного поля с произвольными координатами (CLI).
- Кириллица в значениях пишется как UTF-16BE с BOM — корректно в
  Adobe Reader, Chrome, Firefox.
- Учёт `/MediaBox` (в том числе унаследованного от `/Pages`) и `/Rotate`
  страницы: координаты задаются от верхнего левого угла.
- Работа с PDF **в памяти** на стороне сервера: файлы не сохраняются на диск.
- Веб-сервер без внешних зависимостей: Winsock 2 / BSD sockets, потоки
  Win32 / pthread, свой HTTP/1.1-парсер и разбор `multipart/form-data`.

## Размер бинарников

MuPDF статически линкуется, и по умолчанию он весит ~40 МБ: внутри ~33 МБ
CJK/Noto-шрифтов, которые нужны для отрисовки документов. Сервер ничего не
рендерит (значения идут в `/V`, вид строит просмотрщик), поэтому MuPDF
собирается с `XCFLAGS="-DNO_CJK -DTOFU"` — остаются только Base14-шрифты:

| | полный MuPDF | `-DNO_CJK -DTOFU` |
|---|---|---|
| `ttn_web` / `ttn_add_field` | ~40 МБ | **~4,5 МБ** |

Так собираются релизы, Docker-образ и CI. Если собираете MuPDF сами —
используйте эти флаги (см. [WINDOWS7.md](WINDOWS7.md#3-сборка-mupdf-для-windows-7))
или возьмите системный пакет MuPDF (сборка будет работать, но весить больше).

## Структура

```
ttn_pdf.c/.h        ядро: PDF в памяти → поля AcroForm (MuPDF)
ttn_config.c/.h     чтение INI
ttn_compat.c/.h     POSIX/Windows-слой (сокеты, потоки, fopen с UTF-8 путём)
ttn_add_field.c     CLI (использует ttn_pdf)
ttn_web.c           веб-сервер: маршруты, страница, приём файла
ttn_http.c/.h       мини-HTTP/1.1-сервер (select + поток на соединение)
ttn_multipart.c/.h  разбор multipart/form-data
web/index.html      страница сервера (встраивается в бинарник)
ttn_web_html.h      сгенерированный из web/index.html заголовок
tests/              тесты ядра, веб-сервера и Windows-сборки
tools/              генератор HTML-заголовка, хелпер для macOS
build-win7.sh       сборка под Windows 7 (MinGW-w64)
```

## Сборка

### Требования

- gcc / clang (C11);
- MuPDF (mupdf-c): заголовки + библиотека;
- для веб-сервера дополнительных зависимостей нет.

### Команды

```bash
cd c_ozon_ttn        # каталог проекта; на GitHub это корень репозитория

# MuPDF в стандартных путях (/usr/local)
make

# MuPDF в нестандартных путях
make MUPDF_INC=/opt/mupdf/include MUPDF_LIB=/opt/mupdf/lib

# Только консольная утилита / только сервер
make cli
make web
```

`make` собирает `ttn_add_field` и `ttn_web`. `make html` перегенерирует
`ttn_web_html.h` после правки `web/index.html`.

### macOS (MuPDF из Homebrew)

```bash
brew install mupdf
make MUPDF_INC=$(brew --prefix mupdf)/include MUPDF_LIB=$(brew --prefix mupdf)/lib
```

### macOS (MuPDF из wheel-пакета PyMuPDF)

```bash
MUPDF_LIB=$HOME/py-venv/lib/python3.12/site-packages/pymupdf
make MUPDF_INC=$MUPDF_LIB/mupdf-devel/include MUPDF_LIB=$MUPDF_LIB \
     MUPDF_LIBS=-lmupdf SYS_LIBS="-lm -lz" \
     EXTRA_LIBS="-framework CoreGraphics -framework CoreText -framework CoreFoundation"
```

Скрипт сборки поправит относительный `install_name` библиотеки
(`tools/fix_macos_dylib.sh`), поэтому запускать бинарники можно без
`DYLD_LIBRARY_PATH`.

### Linux (Debian/Ubuntu)

```bash
sudo apt-get install build-essential libmupdf-dev
make
```

### Windows 7

Полная инструкция (MSYS2, сборка MuPDF, UCRT, брандмауэр): [WINDOWS7.md](WINDOWS7.md).

```bash
MUPDF_DIR=/c/mupdf-win sh build-win7.sh      # → build-win/ttn_web.exe
```

## Использование CLI

### Режим 5 полей ТТН

```bash
./ttn_add_field in.pdf out.pdf -c settings.ini
```

Без `-c` используются пустые значения из `ttn_default_value()`.

### Режим одного поля

```bash
./ttn_add_field in.pdf out.pdf 65 170 265 180 "Автомобиль" "BMW X5 A123BC"
```

Аргументы: `x0 y0 x1 y1 имя_поля значение` — координаты в точках PDF,
отсчёт Y от верхнего края страницы.

### Формат settings.ini

```ini
[fields]
Автомобиль = BMW X5 A123BC
Водитель = Иванов Иван Иванович
Отпуск разрешил = ИП Кабак Сергей Анатольевич
Сдал грузоотправитель = ИП Кабак Сергей Анатольевич
Товар к перевозке принял =
```

- Ключ без значения (`Товар к перевозке принял =`) — поле остаётся пустым.
- Ключа нет — берётся значение по умолчанию из кода (пустое).
- Комментарии: `#` или `;`.

## Использование веб-сервера

```bash
./ttn_web --port 8080 --config settings.ini
# открыть http://127.0.0.1:8080/
```

Страница: выбор PDF, 5 полей (предзаполнены значениями из INI), кнопка
«Заполнить и открыть PDF». Ответ — PDF с полями и именем
`ttn_ГГГГ-ММ-ДД_ЧЧММ.pdf`.

API (удобно для скриптов):

```bash
# multipart, как из формы
curl -F "file=@ttn.pdf" -F "car=BMW X5 A123BC" -F "driver=Иванов Иван" \
     -o out.pdf http://127.0.0.1:8080/process

# или сырой PDF — значения возьмутся из settings.ini
curl -H "Content-Type: application/pdf" --data-binary @ttn.pdf \
     -o out.pdf http://127.0.0.1:8080/process
```

Ключи полей формы: `car`, `driver`, `released_by`, `handed_by`,
`accepted_by` (принимаются и русские имена полей).

Режимы запуска:

```bash
./ttn_web --port 8080                     # передний план (консоль)
./ttn_web --background --port 8080        # в фоне, лог в ttn_web.log
./ttn_web --stop                          # остановить фоновый экземпляр
```

Windows-служба с автозапуском (только Windows, из-под администратора):

```bat
ttn_web.exe --install-service --port 8080
ttn_web.exe --uninstall-service
```

Подробнее — [WINDOWS7.md](WINDOWS7.md).

## Тесты

```bash
make test        # CLI: 5 полей, INI, одно поле, обработка ошибок
make test-core   # ядро в памяти + проверка результата через MuPDF
make test-web    # 30 интеграционных проверок сервера (нужен curl)
make test-win    # сборка под MinGW + дымовой тест под Wine (если есть)
```

## Сборка Docker-образа

```bash
docker build -t ttn_add_field .
docker run --rm -v "$(pwd)/settings.ini:/app/settings.ini:ro" \
    -v "$(pwd)/in.pdf:/app/in.pdf:ro" -v "$(pwd):/out" \
    ttn_add_field in.pdf /out/out.pdf -c settings.ini

# веб-сервер в контейнере (меняем entrypoint на ttn_web)
docker run --rm -p 8080:8080 -v "$(pwd)/settings.ini:/app/settings.ini:ro" \
    --entrypoint ttn_web ttn_add_field --port 8080 --config /app/settings.ini
```

## Требования к runtime

- `libmupdf.so` / `libmupdf.dylib` (Linux/macOS) либо статическая линковка
  (Windows, Docker);
- `libz`, `libjpeg`, `libcrypto` — зависимости MuPDF.

## CI/CD

Релиз создаётся автоматически по тегу `vX.Y.Z`:

```bash
git tag v1.2.0 && git push origin v1.2.0
```

GitHub Actions (`.github/workflows/`):

- **CI** (каждый push/PR): сборка и тесты ядра + 30 интеграционных проверок
  HTTP-сервера на Linux (MuPDF 1.23.2 из исходников) и macOS (Homebrew);
  кросс-сборка Windows-exe с проверкой импортов на совместимость с Windows 7;
  прогон HTTP-слоя под Wine; сборка Docker-образа с дымовым тестом.
- **Release** (тег `vX.Y.Z`): архивы под Windows/Linux/macOS, `SHA256SUMS.txt`,
  GitHub Release и образ в GHCR.

```bash
git tag v1.0.0 && git push origin v1.0.0
```

## Лицензия

[AGPL-3.0](LICENSE) — как и у MuPDF (или коммерческая лицензия Artifex).
При распространении бинарников с MuPDF действуют требования AGPL: исходники
доступны в этом репозитории.
