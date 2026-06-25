// frontend/scripts/deploy.mjs
// Copies Astro build output (data_build_tmp/) into the PlatformIO data/ folder,
// preserving config.json and any other firmware-managed files.

import { cpSync, rmSync, readdirSync, existsSync, mkdirSync } from 'node:fs';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = dirname(fileURLToPath(import.meta.url));
const root      = join(__dirname, '..');              // frontend/
const buildDir  = join(root, '..', 'data_build_tmp'); // Astro's outDir
const dataDir   = join(root, '..', 'data');           // LittleFS source

// Files managed by firmware — never delete these
const PRESERVE = new Set(['config.json', 'reminders.json', 'history.json', 'qrcode.bmp']);

// Astro content-collection stubs — not needed by the ESP32
const EXCLUDE = new Set(['content-assets.mjs', 'content-modules.mjs']);

// Ensure data/ exists (defensive)
if (!existsSync(dataDir)) mkdirSync(dataDir, { recursive: true });

// Remove stale build artifacts from data/, leaving preserved files intact
for (const entry of readdirSync(dataDir, { withFileTypes: true })) {
  if (PRESERVE.has(entry.name)) continue;
  rmSync(join(dataDir, entry.name), { recursive: true, force: true });
  console.log(`  Removed: data/${entry.name}`);
}

// Copy the fresh build output into data/, skipping Astro internal files
cpSync(buildDir, dataDir, {
  recursive: true,
  filter: (src) => !EXCLUDE.has(src.split(/[/\\]/).pop()),
});
console.log(`  Copied build output → data/`);

const indexPath = join(dataDir, 'index.html');
if (!existsSync(indexPath)) {
  console.error('\nDeploy failed: data/index.html is missing after copying the Astro build output.');
  console.error('The ESP32 firmware serves /index.html for the root page, so the filesystem bundle is incomplete.');
  process.exit(1);
}
console.log(`  Verified: data/index.html`);

// Clean up the temporary build directory
rmSync(buildDir, { recursive: true, force: true });
console.log(`  Cleaned up data_build_tmp/`);

console.log('\nDeploy complete. Flash with: pio run --target uploadfs');
