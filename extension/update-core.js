/*
 * Проверка обновлений расширения через GitHub Releases.
 * Используется и в service worker (background.js), и в app.js.
 *
 * Основной источник — обычная страница /releases/latest (редирект на тег):
 * у неё нет лимита 60 запросов/час, который есть у GitHub API.
 * API используется только как запасной вариант.
 */

const REPO = 'SergeiKabak/ttn-web';
const RELEASES_LATEST = `https://github.com/${REPO}/releases/latest`;
const RELEASES_API = `https://api.github.com/repos/${REPO}/releases/latest`;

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

async function fetchViaApi() {
  const resp = await fetch(RELEASES_API, {
    cache: 'no-store',
    headers: { Accept: 'application/vnd.github+json' },
  });
  if (!resp.ok)
    throw new Error(`GitHub API вернул ${resp.status}`);

  const rel = await resp.json();
  if (!rel || rel.draft || rel.prerelease)
    throw new Error('Не найден опубликованный релиз');

  const assets = rel.assets || [];
  const asset = assets.find(a => EXTENSION_ZIP_RE.test(a.name));
  if (!asset)
    throw new Error('В последнем релизе нет архива расширения Chrome');

  const tag = rel.tag_name || '';
  const version = normalizeVersion(tag) ||
    normalizeVersion((asset.name.match(EXTENSION_ZIP_RE) || [])[1]);
  if (!version)
    throw new Error('Не удалось определить версию расширения');

  const sums = assets.find(a => a.name === 'SHA256SUMS.txt');
  return {
    version,
    tag,
    releaseUrl: rel.html_url,
    publishedAt: rel.published_at,
    assetName: asset.name,
    assetUrl: asset.browser_download_url,
    checksumUrl: sums ? sums.browser_download_url : null,
  };
}

export async function fetchLatestExtensionRelease() {
  try {
    return await fetchViaLatestPage();
  } catch (e) {
    return await fetchViaApi();
  }
}
