/*
 * Применение обновления расширения из GitHub Release.
 *
 * Скачивает zip, проверяет SHA-256 (если есть SHA256SUMS.txt), распаковывает
 * и записывает файлы в папку, из которой загружено unpacked-расширение.
 * Доступ к папке даёт File System Access API; выбор папки запоминается в
 * IndexedDB, поэтому в следующие разы достаточно нажать «Обновить».
 */

import { unzipSync } from './vendor/fflate.js';

const DB_NAME = 'ttn-web-updater';
const DB_STORE = 'handles';
const DIR_KEY = 'extensionDir';

function openDb() {
  return new Promise((resolve, reject) => {
    const req = indexedDB.open(DB_NAME, 1);
    req.onupgradeneeded = () => {
      const db = req.result;
      if (!db.objectStoreNames.contains(DB_STORE))
        db.createObjectStore(DB_STORE);
    };
    req.onsuccess = () => resolve(req.result);
    req.onerror = () => reject(req.error || new Error('Не удалось открыть IndexedDB'));
  });
}

function idbGet(key) {
  return openDb().then(db => new Promise((resolve, reject) => {
    const tx = db.transaction(DB_STORE, 'readonly');
    const req = tx.objectStore(DB_STORE).get(key);
    req.onsuccess = () => { db.close(); resolve(req.result); };
    req.onerror = () => { db.close(); reject(req.error); };
  }));
}

function idbPut(key, value) {
  return openDb().then(db => new Promise((resolve, reject) => {
    const tx = db.transaction(DB_STORE, 'readwrite');
    tx.objectStore(DB_STORE).put(value, key);
    tx.oncomplete = () => { db.close(); resolve(); };
    tx.onerror = () => { db.close(); reject(tx.error); };
  }));
}

async function validateExtensionFolder(dir) {
  try {
    const fh = await dir.getFileHandle('manifest.json');
    const json = JSON.parse(await (await fh.getFile()).text());
    if (!json || json.manifest_version !== 3 || !/ТТН/.test(json.name || ''))
      throw new Error('not ttn');
    await dir.getFileHandle('app.html');
    await dir.getFileHandle('ttn-pdf.js');
  } catch (e) {
    throw new Error(
      'Выбрана не та папка. Укажите папку, из которой загружено расширение ' +
      '(внутри должны быть manifest.json, app.html и ttn-pdf.js).'
    );
  }
}

async function getOrPickDirectory(progress) {
  let dir = null;
  try {
    dir = await idbGet(DIR_KEY);
  } catch (e) {
    // IndexedDB может быть недоступна — просто попросим выбрать папку.
  }

  if (!dir) {
    if (typeof showDirectoryPicker !== 'function') {
      throw new Error(
        'Браузер не поддерживает File System Access API. ' +
        'Обновите распакованное расширение вручную из релиза.'
      );
    }
    progress('Укажите папку расширения (это нужно сделать один раз)…');
    dir = await showDirectoryPicker({
      id: 'ttn-web-extension-dir',
      mode: 'readwrite',
    });
    await validateExtensionFolder(dir);
    try { await idbPut(DIR_KEY, dir); } catch (e) { /* не критично */ }
  }

  const opts = { mode: 'readwrite' };
  let perm = await dir.queryPermission(opts);
  if (perm !== 'granted') {
    progress('Разрешите доступ к папке расширения…');
    perm = await dir.requestPermission(opts);
  }
  if (perm !== 'granted')
    throw new Error('Нет доступа на запись в папку расширения');

  await validateExtensionFolder(dir);
  return dir;
}

async function verifyChecksum(info, zipBytes) {
  if (!info.checksumUrl)
    return;
  const resp = await fetch(info.checksumUrl, { cache: 'no-store' });
  if (!resp.ok)
    return; // нет файла сумм — не блокируем обновление
  const text = await resp.text();
  const line = text.split(/\r?\n/)
    .map(l => l.trim())
    .find(l => l.endsWith(info.assetName));
  if (!line)
    return;
  const expected = line.split(/\s+/)[0].toLowerCase();
  const hash = new Uint8Array(await crypto.subtle.digest('SHA-256', zipBytes));
  const actual = Array.from(hash, b => b.toString(16).padStart(2, '0')).join('');
  if (actual !== expected)
    throw new Error('Контрольная сумма обновления не совпадает');
}

function zipToFiles(zipBytes) {
  const all = unzipSync(zipBytes);
  const entries = Object.entries(all).filter(([name]) => !name.endsWith('/'));
  if (!entries.length)
    throw new Error('Архив обновления пуст');

  const firstSeg = entries[0][0].split('/')[0];
  const prefixed = entries.every(([name]) => name.startsWith(firstSeg + '/'));
  const files = entries.map(([name, data]) => ({
    path: prefixed ? name.slice(firstSeg.length + 1) : name,
    data,
  })).filter(f => f.path);

  for (const f of files) {
    const parts = f.path.split('/');
    if (parts.some(p => !p || p === '.' || p === '..') || f.path.startsWith('/'))
      throw new Error('Недопустимый путь в архиве обновления: ' + f.path);
  }
  if (!files.some(f => f.path === 'manifest.json'))
    throw new Error('В архиве обновления нет manifest.json');
  return files;
}

async function writeFile(rootDir, relPath, data) {
  const parts = relPath.split('/');
  let dir = rootDir;
  for (let i = 0; i < parts.length - 1; i++)
    dir = await dir.getDirectoryHandle(parts[i], { create: true });
  const fh = await dir.getFileHandle(parts[parts.length - 1], { create: true });
  const w = await fh.createWritable();
  await w.write(data);
  await w.close();
}

/**
 * Скачать и установить обновление в папку расширения.
 *
 * @param {{version:string, assetName:string, assetUrl:string, checksumUrl?:string}} info
 * @param {(text:string)=>void} progress
 * @returns {Promise<{version:string}>}
 */
export async function applyExtensionUpdate(info, progress = () => {}) {
  if (!info || !info.assetUrl)
    throw new Error('Нет данных об обновлении');

  const dir = await getOrPickDirectory(progress);

  progress('Загрузка обновления с GitHub…');
  const resp = await fetch(info.assetUrl, { cache: 'no-store' });
  if (!resp.ok)
    throw new Error(`Не удалось скачать обновление (HTTP ${resp.status})`);
  const zipBytes = new Uint8Array(await resp.arrayBuffer());

  progress('Проверка целостности…');
  await verifyChecksum(info, zipBytes);

  progress('Распаковка…');
  const files = zipToFiles(zipBytes);

  progress('Запись файлов новой версии…');
  /* manifest.json пишем последним, чтобы при обрыве не оставить полуобновление. */
  const ordered = files.slice().sort((a, b) =>
    (a.path === 'manifest.json') - (b.path === 'manifest.json'));
  for (const f of ordered)
    await writeFile(dir, f.path, f.data);

  return { version: info.version };
}
