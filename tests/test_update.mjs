/*
 * Проверка логики сравнения версий для автообновления.
 *   node tests/test_update.mjs
 */
import { compareVersions, normalizeVersion } from '../extension/update-core.js';

const cases = [
  ['1.4.0', '1.3.3', 1],
  ['1.3.10', '1.3.2', 1],
  ['v1.3.2', '1.3.2', 0],
  ['1.3.1', '1.3.2', -1],
  ['2.0', '1.99.99', 1],
  ['0.0.0', '0.0.0', 0],
];
for (const [a, b, expected] of cases) {
  const got = compareVersions(a, b);
  if (got !== expected) {
    console.error(`compareVersions(${a}, ${b}) = ${got}, ожидалось ${expected}`);
    process.exit(1);
  }
}
if (normalizeVersion('v1.4.0') !== '1.4.0') {
  console.error('normalizeVersion не срезает v');
  process.exit(1);
}
console.log('OK: update-core');
