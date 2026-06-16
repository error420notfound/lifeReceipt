// frontend/scripts/clean.mjs
// Removes the temporary build directory if it exists (e.g. after a failed build).

import { rmSync, existsSync } from 'node:fs';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = dirname(fileURLToPath(import.meta.url));
const buildDir  = join(__dirname, '..', '..', 'data_build_tmp');

if (existsSync(buildDir)) {
  rmSync(buildDir, { recursive: true, force: true });
  console.log('Cleaned data_build_tmp/');
} else {
  console.log('Nothing to clean.');
}
