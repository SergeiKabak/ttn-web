/*
 * ttn-pdf.js — порт ядра ttn_pdf.c (C11 + MuPDF) на MuPDF.js (WebAssembly).
 *
 * Добавляет 5 текстовых AcroForm-полей на первую страницу PDF и заполняет их.
 * Всё происходит в памяти браузера: входной Uint8Array -> выходной Uint8Array.
 */

import { PDFDocument } from './vendor/mupdf.js';

export const TTN_FIELDS = [
  { name: 'Автомобиль',               key: 'car',         x: 65.0,  y: 160.0, w: 200.0, h: 10.0 },
  { name: 'Водитель',                 key: 'driver',      x: 55.0,  y: 187.5, w: 200.0, h: 10.0 },
  { name: 'Отпуск разрешил',          key: 'released_by', x: 20.0,  y: 441.0, w: 200.0, h: 10.0 },
  { name: 'Сдал грузоотправитель',    key: 'handed_by',   x: 20.0,  y: 463.0, w: 200.0, h: 10.0 },
  { name: 'Товар к перевозке принял', key: 'accepted_by', x: 307.5, y: 441.0, w: 200.0, h: 10.0 },
];

const DA_STRING = '/Helvetica 6 Tf 0 0 0 rg';
const FIELD_MAXLEN = 40;

function resolve(obj) {
  return obj && obj.isIndirect() ? obj.resolve() : obj;
}

function numOr(obj, fallback) {
  return obj && obj.isNumber() ? obj.asNumber() : fallback;
}

function getPageGeometry(pageObj) {
  const geom = { llx: 0, lly: 0, urx: 595, ury: 842, rotate: 0 };

  const mediabox = pageObj.getInheritable('MediaBox');
  if (mediabox && mediabox.isArray() && mediabox.length >= 4) {
    const a = numOr(mediabox.get(0), 0);
    const b = numOr(mediabox.get(1), 0);
    const c = numOr(mediabox.get(2), 0);
    const d = numOr(mediabox.get(3), 0);
    if (c !== a && d !== b) {
      geom.llx = Math.min(a, c);
      geom.urx = Math.max(a, c);
      geom.lly = Math.min(b, d);
      geom.ury = Math.max(b, d);
    }
  }

  let rotate = numOr(pageObj.getInheritable('Rotate'), 0) | 0;
  rotate = ((rotate % 360) + 360) % 360;
  if (rotate !== 0 && rotate !== 90 && rotate !== 180 && rotate !== 270)
    rotate = 0;
  geom.rotate = rotate;
  return geom;
}

/* Прямоугольник из координат «от верхнего левого угла» -> PDF (с учётом /Rotate). */
function mapRect(g, x0, y0, x1, y1) {
  let ax, ay, bx, by;
  switch (g.rotate) {
    case 90:
      ax = g.urx - y0; ay = g.lly + x0;
      bx = g.urx - y1; by = g.lly + x1;
      break;
    case 180:
      ax = g.urx - x0; ay = g.ury - y0;
      bx = g.urx - x1; by = g.ury - y1;
      break;
    case 270:
      ax = g.llx + y0; ay = g.ury - x0;
      bx = g.llx + y1; by = g.ury - x1;
      break;
    default:
      ax = g.llx + x0; ay = g.ury - y0;
      bx = g.llx + x1; by = g.ury - y1;
      break;
  }
  return [Math.min(ax, bx), Math.min(ay, by), Math.max(ax, bx), Math.max(ay, by)];
}

function getOrCreateAcroForm(doc, root) {
  let acro = root.get('AcroForm');
  acro = resolve(acro);
  if (acro && acro.isDictionary())
    return acro;

  acro = doc.newDictionary();
  acro.put('Fields', doc.newArray());
  acro.put('NeedAppearances', true);
  const indirect = doc.addObject(acro);
  root.put('AcroForm', indirect);
  return indirect;
}

function putRect(doc, obj, key, rect) {
  const arr = doc.newArray();
  for (const n of rect)
    arr.push(doc.newReal(n));
  obj.put(key, arr);
}

function addTextField(doc, page, pageObj, geom, acroform, fields, field, value) {
  /* На странице должен быть /Annots (MuPDF обычно создаёт его сам). */
  const annots = pageObj.get('Annots');
  if (!annots.isArray())
    pageObj.put('Annots', doc.newArray());

  const annot = page.createAnnotation('Widget');
  const obj = annot.getObject();

  obj.put('FT', doc.newName('Tx'));
  obj.put('T', doc.newString(field.name));
  if (value) /* непустое значение — UTF-16BE с BOM (MuPDF.js делает это сам) */
    obj.put('V', doc.newString(value));
  obj.put('F', doc.newInteger(4)); /* 4 = Print */
  obj.put('Q', doc.newInteger(0));
  obj.put('MaxLen', doc.newInteger(FIELD_MAXLEN));
  obj.put('DA', doc.newString(DA_STRING));
  putRect(doc, obj, 'Rect',
          mapRect(geom, field.x, field.y, field.x + field.w, field.y + field.h));

  if (pageObj.isIndirect()) {
    const pageRef = doc.newIndirect(pageObj.asIndirect());
    obj.put('P', pageRef);
  }

  fields.push(obj);
  acroform.put('NeedAppearances', true);
}

/**
 * Добавить 5 полей ТТН в PDF и заполнить их.
 *
 * @param {Uint8Array|ArrayBuffer} input — исходный PDF
 * @param {Record<string,string>} values — значения по ключам car, driver, ...
 *        (также принимаются русские имена полей)
 * @returns {Uint8Array} готовый PDF
 */
export async function fillTtnPdf(input, values = {}) {
  const bytes = input instanceof Uint8Array ? input : new Uint8Array(input);
  if (bytes.length < 8 ||
      bytes[0] !== 0x25 || bytes[1] !== 0x50 || bytes[2] !== 0x44 || bytes[3] !== 0x46) {
    throw new Error('Это не PDF-файл (нет сигнатуры %PDF)');
  }

  let doc = null;
  let page = null;
  try {
    doc = new PDFDocument(bytes);
    if (doc.countPages() < 1)
      throw new Error('В PDF нет страниц');

    page = doc.loadPage(0);
    const pageObj = page.getObject();
    const geom = getPageGeometry(pageObj);

    const root = resolve(doc.getTrailer().get('Root'));
    if (!root || !root.isDictionary())
      throw new Error('В PDF отсутствует каталог (/Root)');

    const acroform = getOrCreateAcroForm(doc, root);
    let fields = acroform.get('Fields');
    if (!fields || !fields.isArray()) {
      fields = doc.newArray();
      acroform.put('Fields', fields);
    }

    const byName = new Map(TTN_FIELDS.map(f => [f.name, f.key]));

    for (const field of TTN_FIELDS) {
      let v = values[field.key];
      if (v === undefined && byName.has(field.name))
        v = values[field.name];
      const value = v === undefined || v === null ? '' : String(v);
      addTextField(doc, page, pageObj, geom, acroform, fields, field, value);
    }

    /* /AP не пересоздаём (appearance=no): как в ttn_pdf.c,
     * просмотрщик построит появление по /DA и /V (NeedAppearances=true). */
    const out = doc.saveToBuffer('appearance=no');
    /* asUint8Array() — view в WASM-память, поэтому копируем. */
    return new Uint8Array(out.asUint8Array());
  } finally {
    if (page) page.destroy();
    if (doc) doc.destroy();
  }
}
