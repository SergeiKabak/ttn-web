/*
 * Проверка обновлений расширения через GitHub Releases.
 * Используется и в service worker (background.js), и в app.js.
 *
 * Специально не используем api.github.com: у анонимного API лимит
 * 60 запросов/час на IP (при превышении — 403). Вместо этого читаем
 * обычную страницу /releases/latest (редирект на тег), а в качестве
 * запасного варианта — Atom-ленту релизов.
 */

const REPO = 'SergeiKabak/ttn-web';
const RELEASES_LATEST = `https://github.com/${REPO}/releases/latest`;
const RELEASES_ATOM = `https://github.com/${REPO}/releases.atom`;

export const EXTENSION_ZIP_RE = /^ttn-web-(.+)-extension-chrome\.zip$/;

export function normalizeVersion(v) {
  return String(v || '').trim().replace(/^v/i, '');
}

/* Сравнение версий вида 1.3.10 > 1.3.2; возвращает -1 / 0 / 1. */
export function compareVersions(a, b) {
  const pa = normalizeVersion(a).split(/[.-]/).map(x => parseInt(x, 10) || 0);
  const pb = normalizeVersion(b).split(/[.-]/).map(x => parseInt(x, 10) || 0);
  const n = Math.max(pa.length, pb.length);
  for (let i = 0; i < n; i++) {
    const x = pa[i] || 0;
    const y = pb[i] || 0;
    if (x !== y) return x > y ? 1 : -1;
  }
  return 0;
}

function releaseInfoFromTag(tag) {
  const version = normalizeVersion(tag);
  if (!version)
    throw new Error('Не удалось определить версию расширения');
  const base = `https://github.com/${REPO}/releases/download/${encodeURIComponent(tag)}/`;
  const assetName = `ttn-web-${version}-extension-chrome.zip`;
  return {
    version,
    tag,
    releaseUrl: `https://github.com/${REPO}/releases/tag/${encodeURIComponent(tag)}`,
    publishedAt: null,
    assetName,
    assetUrl: base + assetName,
    checksumUrl: base + 'SHA256SUMS.txt',
  };
}

async function fetchViaLatestPage() {
  const resp = await fetch(RELEASES_LATEST, {
    cache: 'no-store',
    redirect: 'follow',
  });
  if (!resp.ok)
    throw new Error(`GitHub вернул ${resp.status}`);

  const finalUrl = resp.url || '';
  const m = finalUrl.match(/\/releases\/tag\/([^/?#]+)/);
  if (!m)
    throw new Error('Не удалось определить тег последнего релиза');
  return releaseInfoFromTag(decodeURIComponent(m[1]));
}

async function fetchViaAtom() {
  const resp = await fetch(RELEASES_ATOM, { cache: 'no-store' });
  if (!resp.ok)
    throw new Error(`GitHub вернул ${resp.status}`);
  const text = await resp.text();
  const entry = text.match(/<entry>([\s\S]*?)<\/entry>/);
  const chunk = entry ? entry[1] : text;
  const m = chunk.match(/\/releases\/tag\/([^"<\s]+)/);
  if (!m)
    throw new Error('Не удалось найти последний релиз в Atom-ленте');
  return releaseInfoFromTag(decodeURIComponent(m[1]));
}

export async function fetchLatestExtensionRelease() {
  try {
    return await fetchViaLatestPage();
  } catch (firstErr) {
    try {
      return await fetchViaAtom();
    } catch (secondErr) {
      throw new Error('Не удалось проверить обновления на GitHub');
    }
  }
}
