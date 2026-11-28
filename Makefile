# Makefile для c_ozon_ttn
#
# Две программы из одного ядра (ttn_pdf.c + ttn_config.c + ttn_compat.c):
#   ttn_add_field — консольная утилита (CLI);
#   ttn_web       — веб-сервер (Windows 7 и POSIX), см. WINDOWS7.md.
#
# Требуется MuPDF: заголовки и библиотека.
#
# Переменные:
#   make MUPDF_INC=/usr/local/include MUPDF_LIB=/usr/local/lib
#   MUPDF_LIBS — какие библиотеки линковать (-lmupdf или -lmupdf -lmupdf-third)
#   SYS_LIBS   — системные библиотеки (-lm -lpthread -lz на Linux/macOS)
#   EXTRA_LIBS — доп. флаги (на macOS с dylib из PyMuPDF нужны -framework ...)

CC       ?= cc
CFLAGS   ?= -std=c11 -Wall -Wextra -O2
LDFLAGS  ?=

MUPDF_INC  ?= /usr/local/include
MUPDF_LIB  ?= /usr/local/lib
MUPDF_LIBS ?= -lmupdf
SYS_LIBS   ?= -lm -lpthread -lz
EXTRA_LIBS ?=

# Версия попадает в баннер сервера: make VERSION=1.2.3
ifneq ($(VERSION),)
VERSION_DEF := -DTTN_WEB_VERSION=\"$(VERSION)\"
endif

# На POSIX нужен _POSIX_C_SOURCE (его же задаёт ttn_compat.h, здесь — на всякий).
POSIX_DEFS ?= -D_POSIX_C_SOURCE=200809L

ALL_CFLAGS = $(CFLAGS) $(POSIX_DEFS) $(VERSION_DEF) -I"$(MUPDF_INC)" -I.
ALL_LDLIBS = $(MUPDF_LIBS) $(SYS_LIBS) $(EXTRA_LIBS)

TEST_PDF ?= tests/fixtures/ttn.pdf

CORE_SRCS = ttn_pdf.c ttn_config.c ttn_compat.c
CORE_HDRS = ttn_pdf.h ttn_config.h ttn_compat.h
CLI_SRCS  = ttn_add_field.c $(CORE_SRCS)
WEB_SRCS  = ttn_web.c ttn_http.c ttn_multipart.c ttn_service_win.c $(CORE_SRCS)

TARGET     = ttn_add_field
WEB_TARGET = ttn_web

.PHONY: all cli web html clean run test test-core test-web test-win help

all: $(TARGET) $(WEB_TARGET)

cli: $(TARGET)

web: $(WEB_TARGET)

$(TARGET): $(CLI_SRCS) $(CORE_HDRS)
	$(CC) $(ALL_CFLAGS) -o $@ $(CLI_SRCS) -L"$(MUPDF_LIB)" $(ALL_LDLIBS)
	@sh tools/fix_macos_dylib.sh $@ "$(MUPDF_LIB)" || true

$(WEB_TARGET): $(WEB_SRCS) $(CORE_HDRS) ttn_http.h ttn_multipart.h ttn_service.h ttn_web_html.h
	$(CC) $(ALL_CFLAGS) -o $@ $(WEB_SRCS) -L"$(MUPDF_LIB)" $(ALL_LDLIBS)
	@sh tools/fix_macos_dylib.sh $@ "$(MUPDF_LIB)" || true

# Страница сервера встроена в бинарник: генерируем заголовок из web/index.html.
html: ttn_web_html.h

ttn_web_html.h: web/index.html tools/embed_html.sh
	sh tools/embed_html.sh web/index.html ttn_web_html.h

# --- Тесты -----------------------------------------------------------------

test_core: tests/test_pdf_core.c $(CORE_SRCS) $(CORE_HDRS)
	$(CC) $(ALL_CFLAGS) -o $@ tests/test_pdf_core.c $(CORE_SRCS) \
	    -L"$(MUPDF_LIB)" $(ALL_LDLIBS)
	@sh tools/fix_macos_dylib.sh $@ "$(MUPDF_LIB)" || true

pdfinfo: tests/pdfinfo.c
	$(CC) $(ALL_CFLAGS) -o $@ tests/pdfinfo.c -L"$(MUPDF_LIB)" $(ALL_LDLIBS)
	@sh tools/fix_macos_dylib.sh $@ "$(MUPDF_LIB)" || true

test-core: test_core
	LD_LIBRARY_PATH="$(MUPDF_LIB)" DYLD_LIBRARY_PATH="$(MUPDF_LIB)" ./test_core "$(TEST_PDF)"

test: $(TARGET) test-core
	@echo "=== Тест 1: 5 полей по умолчанию (без ini) ==="
	@LD_LIBRARY_PATH="$(MUPDF_LIB)" DYLD_LIBRARY_PATH="$(MUPDF_LIB)" ./$(TARGET) \
	    "$(TEST_PDF)" ttn_test_default.pdf
	@echo ""
	@echo "=== Тест 2: 5 полей из ini-файла ==="
	@LD_LIBRARY_PATH="$(MUPDF_LIB)" DYLD_LIBRARY_PATH="$(MUPDF_LIB)" ./$(TARGET) \
	    "$(TEST_PDF)" ttn_test_ini.pdf -c settings.example.ini
	@echo ""
	@echo "=== Тест 3: одно кастомное поле ==="
	@LD_LIBRARY_PATH="$(MUPDF_LIB)" DYLD_LIBRARY_PATH="$(MUPDF_LIB)" ./$(TARGET) \
	    "$(TEST_PDF)" ttn_test_single.pdf \
	    100 200 300 210 "Автомобиль" "BMW X5 A123BC"
	@echo ""
	@echo "=== Тест 4: ошибка — несуществующий файл ==="
	@LD_LIBRARY_PATH="$(MUPDF_LIB)" DYLD_LIBRARY_PATH="$(MUPDF_LIB)" ./$(TARGET) /nonexistent.pdf out.pdf || true

test-web: $(WEB_TARGET) pdfinfo
	TEST_PDF="$(TEST_PDF)" \
	    LD_LIBRARY_PATH="$(MUPDF_LIB)" DYLD_LIBRARY_PATH="$(MUPDF_LIB)" \
	    sh tests/test_web.sh ./$(WEB_TARGET) ./pdfinfo

test-win:
	sh tests/test_mingw.sh

clean:
	rm -f $(TARGET) $(WEB_TARGET) test_core pdfinfo *.o *.pdf
	rm -rf build-win

help:
	@echo "make            — собрать ttn_add_field и ttn_web"
	@echo "make cli        — только консольная утилита"
	@echo "make web        — только веб-сервер"
	@echo "make html       — перегенерировать ttn_web_html.h из web/index.html"
	@echo "make test       — тесты CLI"
	@echo "make test-core  — тесты ядра (в памяти, с проверкой через MuPDF)"
	@echo "make test-web   — интеграционные тесты веб-сервера (нужен curl)"
	@echo "make test-win   — проверка сборки под Windows (нужен mingw-w64)"
