# Расширение Chrome: заполнение ТТН PDF (WebAssembly)

Локальное расширение Manifest V3. Заполняет 5 полей AcroForm в PDF ТТН
прямо в браузере через MuPDF WebAssembly — без локального сервера (`ttn_web`)
и без отправки файла куда-либо.

## Установка

1. Откройте `chrome://extensions/`.
2. Включите «Режим разработчика».
3. «Загрузить распакованное расширение» → выберите каталог `extension/`.
4. Нажмите на иконку расширения на панели — откроется страница `app.html`.
   (Либо откройте `chrome-extension://<id>/app.html` напрямую.)

## Использование

1. Выберите PDF-файл ТТН (например, `49c7151d-...pdf`).
2. При необходимости отредактируйте 5 значений полей:
   Автомобиль, Водитель, Отпуск разрешил, Сдал грузоотправитель,
   Товар к перевозке принял.
3. «Заполнить и открыть PDF» — расширение добавит поля AcroForm на первую
   страницу с координатами и параметрами из `ttn_pdf.c` (Helvetica 6 pt,
   MaxLen 40, NeedAppearances=true) и откроет готовый PDF в новой вкладке.
   Файл остаётся в памяти браузера (Blob/object URL) и на диск не сохраняется.

## Состав

- `manifest.json` — MV3, CSP с `'wasm-unsafe-eval'` (WASM без eval);
- `background.js` — открывает `app.html` по клику на иконку;
- `app.html`, `app.js` — интерфейс;
- `ttn-pdf.js` — порт ядра `ttn_pdf.c` на MuPDF.js API:
  создаёт `/AcroForm`, 5 виджетов `/FT /Tx`, кодирует кириллицу в UTF-16BE
  с BOM, сохраняет с `appearance=no`;
- `vendor/` — MuPDF.js 1.28.6 (`mupdf.js`, `mupdf-wasm.js`, `mupdf-wasm.wasm`)
  из npm-пакета `mupdf@1.28.6` (лицензия AGPL-3.0-or-later).

## Проверка без браузера

`ttn-pdf.js` и `vendor/` работают и в Node.js 22 (mupdf.js сам читает wasm с диска):

```js
import fs from 'node:fs';
import { fillTtnPdf } from './extension/ttn-pdf.js';

const inPdf = fs.readFileSync('in.pdf');
const outPdf = await fillTtnPdf(inPdf, {
  car: 'BMW X5 А123БС',
  driver: 'Иванов Иван Иванович',
  released_by: 'ИП Кабак Сергей Анатольевич',
  handed_by: 'ИП Кабак Сергей Анатольевич',
  accepted_by: '',
});
fs.writeFileSync('out.pdf', outPdf);
```
