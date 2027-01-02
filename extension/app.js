import { fillTtnPdf, TTN_FIELDS } from './ttn-pdf.js';

const fileInput = document.getElementById('file');
const runButton = document.getElementById('run');
const statusBox = document.getElementById('status');
const themeButton = document.getElementById('theme-toggle');

let lastUrl = null;

/* Тёмная тема по умолчанию; выбор пользователя запоминается. */
const THEME_KEY = 'ttn-web-theme';
function applyTheme(theme) {
  const dark = theme !== 'light';
  document.documentElement.dataset.theme = dark ? 'dark' : 'light';
  themeButton.textContent = dark ? 'Светлая тема' : 'Тёмная тема';
}
applyTheme(localStorage.getItem(THEME_KEY) || 'dark');
themeButton.addEventListener('click', () => {
  const next = document.documentElement.dataset.theme === 'dark' ? 'light' : 'dark';
  localStorage.setItem(THEME_KEY, next);
  applyTheme(next);
});

function setStatus(kind, text) {
  statusBox.className = 'status ' + kind;
  statusBox.textContent = text;
}

function collectValues() {
  const values = {};
  for (const f of TTN_FIELDS)
    values[f.key] = document.getElementById(f.key).value;
  return values;
}

async function openPdfInNewTab(url) {
  if (globalThis.chrome && chrome.tabs && chrome.tabs.create) {
    await chrome.tabs.create({ url });
    return;
  }
  window.open(url, '_blank', 'noopener');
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

    /* Держим результат только в памяти браузера: Blob + object URL.
     * Старый blob освобождаем, новый открываем в новой вкладке. */
    if (lastUrl)
      URL.revokeObjectURL(lastUrl);
    lastUrl = URL.createObjectURL(new Blob([output], { type: 'application/pdf' }));
    await openPdfInNewTab(lastUrl);

    setStatus('ok', `Готово: поля AcroForm созданы и заполнены, PDF открыт в новой вкладке. ` +
      `Файл (${output.byteLength.toLocaleString('ru-RU')} байт) хранится в памяти браузера.`);
  } catch (err) {
    console.error(err);
    setStatus('err', 'Ошибка: ' + (err && err.message ? err.message : String(err)));
  } finally {
    runButton.disabled = false;
  }
});
