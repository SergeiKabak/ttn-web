/*
 * Проверка обновлений расширения через GitHub Releases.
 * Используется и в service worker (background.js), и в app.js.
 */

export const RELEASES_API =
  'https://api.github.com/repos/SergeiKabak/ttn-web/releases/latest';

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

export async function fetchLatestExtensionRelease() {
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

  const version = normalizeVersion(rel.tag_name) ||
    normalizeVersion((asset.name.match(EXTENSION_ZIP_RE) || [])[1]);
  if (!version)
    throw new Error('Не удалось определить версию расширения');

  const sums = assets.find(a => a.name === 'SHA256SUMS.txt');
  return {
    version,
    tag: rel.tag_name,
    releaseUrl: rel.html_url,
    publishedAt: rel.published_at,
    assetName: asset.name,
    assetUrl: asset.browser_download_url,
    checksumUrl: sums ? sums.browser_download_url : null,
  };
}
