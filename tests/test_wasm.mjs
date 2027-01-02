/*
 * Проверка WASM-ядра (extension/ttn-pdf.js) без браузера.
 *
 *   node tests/test_wasm.mjs tests/fixtures/ttn.pdf /tmp/ttn_wasm_out.pdf
 *
 * Заполняет 5 полей, затем перечитывает результат через MuPDF.js и проверяет,
 * что все 5 виджетов на месте и значения совпадают.
 */
import fs from 'node:fs';
import { fillTtnPdf, TTN_FIELDS } from '../extension/ttn-pdf.js';
import { PDFDocument } from '../extension/vendor/mupdf.js';

const inputPath = process.argv[2] || 'tests/fixtures/ttn.pdf';
const outputPath = process.argv[3] || 'ttn_wasm_out.pdf';

const values = {
  car: 'BMW X5 А123БС',
  driver: 'Иванов Иван Иванович',
  released_by: 'ИП Кабак Сергей Анатольевич',
  handed_by: 'ИП Кабак Сергей Анатольевич',
  accepted_by: '',
};

const input = fs.readFileSync(inputPath);
const out = await fillTtnPdf(input, values);
fs.writeFileSync(outputPath, out);

const doc = new PDFDocument(out);
const page = doc.loadPage(0);
const widgets = page.getWidgets();
if (widgets.length !== TTN_FIELDS.length) {
  console.error('ОЖИДАЛОСЬ', TTN_FIELDS.length, 'полей, получено:', widgets.length);
  process.exit(1);
}
for (const field of TTN_FIELDS) {
  const w = widgets.find(x => x.getName() === field.name);
  if (!w || !w.isText()) {
    console.error('Нет текстового поля:', field.name);
    process.exit(1);
  }
  const got = w.getValue();
  const want = values[field.key];
  if (got !== want) {
    console.error(`Поле "${field.name}": ожидалось "${want}", получено "${got}"`);
    process.exit(1);
  }
}
page.destroy();
doc.destroy();
console.log(`OK: ${out.byteLength} байт, 5 полей AcroForm заполнено -> ${outputPath}`);
