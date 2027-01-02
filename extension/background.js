import {
  compareVersions,
  fetchLatestExtensionRelease,
  normalizeVersion,
} from './update-core.js';

const ALARM_NAME = 'ttn-update-check';
const CACHE_MS = 15 * 60 * 1000;

function setBadge(info) {
  try {
    if (info && info.updateAvailable) {
      chrome.action.setBadgeBackgroundColor({ color: '#d97706' });
      chrome.action.setBadgeText({ text: 'NEW' });
      chrome.action.setTitle({ title: `ТТН: доступна версия v${info.version}` });
    } else {
      chrome.action.setBadgeText({ text: '' });
      chrome.action.setTitle({ title: 'Заполнить ТТН (PDF)' });
    }
  } catch (e) {
    // ignore
  }
}

async function checkForUpdate(force = false) {
  const currentVersion = chrome.runtime.getManifest().version;
  const stored = await chrome.storage.local.get('updateInfo');
  const cached = stored && stored.updateInfo;

  if (!force && cached && !cached.error &&
      cached.currentVersion === currentVersion &&
      Date.now() - (cached.checkedAt || 0) < CACHE_MS) {
    setBadge(cached);
    return cached;
  }

  let info;
  try {
    const latest = await fetchLatestExtensionRelease();
    const version = normalizeVersion(latest.version);
    info = {
      ...latest,
      version,
      currentVersion,
      updateAvailable: compareVersions(version, currentVersion) > 0,
      checkedAt: Date.now(),
    };
  } catch (e) {
    info = {
      error: e && e.message ? e.message : String(e),
      currentVersion,
      updateAvailable: false,
      checkedAt: Date.now(),
    };
  }

  await chrome.storage.local.set({ updateInfo: info });
  setBadge(info);
  return info;
}

function ensureAlarm() {
  chrome.alarms.get(ALARM_NAME, alarm => {
    if (!alarm) {
      chrome.alarms.create(ALARM_NAME, {
        delayInMinutes: 1,
        periodInMinutes: 360,
      });
    }
  });
}

chrome.action.onClicked.addListener(() => {
  chrome.tabs.create({ url: chrome.runtime.getURL('app.html') });
});

chrome.runtime.onInstalled.addListener(() => {
  ensureAlarm();
  checkForUpdate(true);
});

chrome.runtime.onStartup.addListener(() => {
  ensureAlarm();
  checkForUpdate(false);
});

chrome.alarms.onAlarm.addListener(alarm => {
  if (alarm.name === ALARM_NAME)
    checkForUpdate(true);
});

chrome.runtime.onMessage.addListener((msg, sender, sendResponse) => {
  if (msg && msg.type === 'ttn-check-update') {
    checkForUpdate(!!msg.force)
      .then(sendResponse)
      .catch(e => sendResponse({ error: e && e.message ? e.message : String(e) }));
    return true;
  }
});

/* При пробуждении service worker показываем бейдж по кэшу и следим за alarm. */
ensureAlarm();
chrome.storage.local.get('updateInfo').then(stored => {
  if (stored && stored.updateInfo) {
    if (stored.updateInfo.currentVersion === chrome.runtime.getManifest().version)
      setBadge(stored.updateInfo);
  }
});
