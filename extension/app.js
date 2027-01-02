import { fillTtnPdf, TTN_FIELDS } from './ttn-pdf.js';

const fileInput = document.getElementById('file');
const runButton = document.getElementById('run');
const statusBox = document.getElementById('status');
const linksBox = document.getElementById('links');
const downloadLink = document.getElementById('download');
const openLink = document.getElementById('open');

let lastUrl = null;

function setStatus(kind, text) {
  statusBox.className = 'status ' + kind;
  statusBox.textContent = text;
}

function timestamp() {
  const d = new Date();
  const p = n => String(n).padStart(2, '0');
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())}_${p(d.getHours())}${p(d.getMinutes())}`;
}

function collectValues() {
  const values = {};
  for (const f of TTN_FIELDS)
    values[f.key] = document.getElementById(f.key).value;
  return values;
}

fileInput.addEventListener('change', () => {
  const file = fileInput.files && fileInput.files[0];
  runButton.disabled = !file;
  if (!file) {
    setStatus('info', 'Ожидание: выберите PDF-файл.');
    return;
  }
  setStatus('info', `Выбран файл: ${file.name} (${file.size.toLocaleString('ru-RU')} байт).`);
});

runButton.addEventListener('click', async () => {
  const file = fileInput.files && fileInput.files[0];
  if (!file) {
    setStatus('err', 'Сначала выберите PDF-файл.');
    return;
  }

  runButton.disabled = true;
  setStatus('info', 'Загрузка MuPDF (WebAssembly) и обработка PDF…');
  try {
    const input = new Uint8Array(await file.arrayBuffer());
    const output = await fillTtnPdf(input, collectValues());

    if (lastUrl)
      URL.revokeObjectURL(lastUrl);
    lastUrl = URL.createObjectURL(new Blob([output], { type: 'application/pdf' }));

    const name = `ttn_${timestamp()}.pdf`;
    downloadLink.href = lastUrl;
    downloadLink.download = name;
    openLink.href = lastUrl;
    linksBox.classList.remove('hidden');

    setStatus('ok', `Готово: поля AcroForm созданы и заполнены. ` +
      `Результат — ${output.byteLength.toLocaleString('ru-RU')} байт (${name}).`);
  } catch (err) {
    console.error(err);
    setStatus('err', 'Ошибка: ' + (err && err.message ? err.message : String(err)));
  } finally {
    runButton.disabled = false;
  }
});
