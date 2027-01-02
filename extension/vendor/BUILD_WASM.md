# Урезанная сборка MuPDF WASM

`mupdf-wasm.wasm` собран из исходников MuPDF **1.28.6** (не из готового npm-пакета),
чтобы уменьшить размер с ~10,4 МБ до ~4,36 МБ (примерно на 58%).

## Что отключено

- `TOFU_CJK` — убран `DroidSansFallback.ttf` (~3,4 МБ) и CJK-шрифты;
- `TOFU` — без Noto/SIL шрифтов;
- `html=no` — без HTML/EPUB/Office парсера, HarfBuzz, Gumbo, cmark;
- `brotli=no`, `mujs=no`, `extract=no`, `xps=no`, `svg=no`;
- `FZ_ENABLE_ICC=0` — без LCMS2/ICC-профилей (нам не нужен рендеринг);
- `FZ_ENABLE_JPX=0` — без OpenJPEG (JPEG2000);
- `FZ_ENABLE_HYPHEN=0` — без таблиц переносов.

Base14-шрифты оставлены: они нужны для поля `/DA /Helvetica 6 Tf ...`
(без них MuPDF ругается `cannot find builtin font with name 'Helvetica'`).

## Инструменты

- Emscripten SDK **4.0.8** (та же версия, что у официального MuPDF.js);
- Node.js 22+;
- `wasm-opt` из комплекта emsdk (Binaryen).

## Сборка

```bash
# 1. Исходники MuPDF 1.28.6
curl -sSL -o mupdf-1.28.6-source.tar.gz \
  https://mupdf.com/downloads/archive/mupdf-1.28.6-source.tar.gz
tar xzf mupdf-1.28.6-source.tar.gz
cd mupdf-1.28.6-source

# 2. Исправить сигнатуру заглушки при FZ_ENABLE_JPX=0
#    (в source/fitz/load-jpx.c у fz_load_jpx_info не хватает параметра defcs)
#    В #else-ветке добавить в конец списка аргументов: fz_colorspace *defcs

# 3. Собрать библиотеки
make -j8 build=small build_suffix=-tiny OS=wasm \
  XCFLAGS="-DTOFU -DTOFU_CJK -DFZ_ENABLE_HYPHEN=0 -DFZ_ENABLE_ICC=0 -DFZ_ENABLE_JPX=0" \
  brotli=no mujs=no extract=no xps=no svg=no html=no libs

# 4. Слинковать wasm + JS-обвязку
cd platform/wasm
emcc -o /tmp/mupdf-wasm.js -I ../../include -Oz --no-entry \
  -mno-nontrapping-fptoint -fwasm-exceptions -sSUPPORT_LONGJMP=wasm \
  -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME='"libmupdf_wasm"' \
  -sALLOW_MEMORY_GROWTH=1 -sTEXTDECODER=2 -sFILESYSTEM=0 \
  -sEXPORTED_RUNTIME_METHODS='["UTF8ToString","lengthBytesUTF8","stringToUTF8","HEAPU8","HEAP32","HEAPU32","HEAPF32"]' \
  lib/mupdf.c \
  ../../build/wasm/small-tiny/libmupdf.a \
  ../../build/wasm/small-tiny/libmupdf-third.a

# 5. Оптимизировать wasm
wasm-opt /tmp/mupdf-wasm.wasm -Oz --all-features --strip-debug \
  -o /tmp/mupdf-wasm.opt.wasm

# 6. Минифицировать JS-обвязку
terser --module -c -m -o /tmp/mupdf-wasm.min.js /tmp/mupdf-wasm.js

# 7. Заменить в extension/vendor/
cp /tmp/mupdf-wasm.opt.wasm <путь-к-ttn-web>/extension/vendor/mupdf-wasm.wasm
cp /tmp/mupdf-wasm.min.js <путь-к-ttn-web>/extension/vendor/mupdf-wasm.js
```

После замены проверить:

```bash
node tests/test_wasm.mjs tests/fixtures/ttn.pdf /tmp/out.pdf
```

Контрольная сумма текущего `mupdf-wasm.wasm` (4 361 379 байт):
`sha256` указан в релизных `SHA256SUMS.txt`.
