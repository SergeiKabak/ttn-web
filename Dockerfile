# Dockerfile для c_ozon_ttn — лёгкий образ (Debian slim + MuPDF, без Python)
#
# Сборка:
#   docker build -t ttn_add_field .
#
# CLI (по умолчанию):
#   docker run --rm \
#       -v "$(pwd)/settings.ini:/app/settings.ini:ro" \
#       -v "$(pwd)/in.pdf:/app/in.pdf:ro" \
#       -v "$(pwd):/out" \
#       ttn_add_field in.pdf /out/out.pdf -c settings.ini
#
# Веб-сервер:
#   docker run --rm -p 8080:8080 \
#       -v "$(pwd)/settings.ini:/app/settings.ini:ro" \
#       --entrypoint ttn_web ttn_add_field --port 8080 --config /app/settings.ini

# ---------- Этап 1: библиотеки MuPDF ----------
FROM debian:bookworm-slim AS mupdf-builder

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        build-essential pkg-config wget ca-certificates libssl-dev zlib1g-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /tmp
# Официальный source-tarball содержит bundled thirdparty-зависимости.
# 1.23.2 — та же версия, что проверена на Windows 7 (см. WINDOWS7.md).
# XCFLAGS="-DNO_CJK -DTOFU": в MuPDF по умолчанию вшито ~33 МБ CJK/Noto-шрифтов.
# Нам они не нужны (поля заполняются через /V + /DA), без них образ заметно меньше.
RUN wget -q https://mupdf.com/downloads/archive/mupdf-1.23.2-source.tar.gz \
    && tar xzf mupdf-1.23.2-source.tar.gz \
    && cd mupdf-1.23.2-source \
    && make -j"$(nproc)" build=release HAVE_X11=no HAVE_GLUT=no HAVE_CURL=no \
            USE_SYSTEM_ZLIB=yes USE_TESSERACT=no XCFLAGS="-DNO_CJK -DTOFU" \
            prefix=/usr/local install-libs

# ---------- Этап 2: сборка программ ----------
FROM debian:bookworm-slim AS builder

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        build-essential pkg-config libssl-dev zlib1g-dev \
    && rm -rf /var/lib/apt/lists/*

COPY --from=mupdf-builder /usr/local/include /usr/local/include
COPY --from=mupdf-builder /usr/local/lib /usr/local/lib

WORKDIR /app
COPY ttn_add_field.c ttn_pdf.c ttn_pdf.h ttn_config.c ttn_config.h \
     ttn_compat.c ttn_compat.h ttn_web.c ttn_http.c ttn_http.h \
     ttn_multipart.c ttn_multipart.h ttn_service_win.c ttn_service.h \
     ttn_web_html.h ./

# Статическая линковка: runtime-образ не нуждается в библиотеках MuPDF.
RUN cc -std=c11 -Wall -Wextra -O2 -I/usr/local/include \
       -o ttn_add_field ttn_add_field.c ttn_pdf.c ttn_config.c ttn_compat.c \
       -L/usr/local/lib -lmupdf -lmupdf-third \
       -static -s -Wl,--gc-sections -lm -lpthread -ldl -lz -lcrypto \
    && cc -std=c11 -Wall -Wextra -O2 -I/usr/local/include \
       -o ttn_web ttn_web.c ttn_http.c ttn_multipart.c ttn_service_win.c \
          ttn_pdf.c ttn_config.c ttn_compat.c \
       -L/usr/local/lib -lmupdf -lmupdf-third \
       -static -s -Wl,--gc-sections -lm -lpthread -ldl -lz -lcrypto \
    && test -x ttn_add_field && test -x ttn_web && ls -lh ttn_add_field ttn_web

# ---------- Этап 3: runtime ----------
FROM debian:bookworm-slim

RUN apt-get update \
    && apt-get install -y --no-install-recommends ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --create-home --uid 1001 app

WORKDIR /app
COPY --from=builder /app/ttn_add_field /app/ttn_web /usr/local/bin/
COPY settings.example.ini ./settings.example.ini

EXPOSE 8080
USER app
ENTRYPOINT ["/usr/local/bin/ttn_add_field"]
