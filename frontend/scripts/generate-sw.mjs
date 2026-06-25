// frontend/scripts/generate-sw.mjs
// Generates sw.js directly into data/ using workbox-build.
// Runs AFTER deploy.mjs so globDirectory is the fully-populated data/ folder.

import { generateSW } from 'workbox-build';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = dirname(fileURLToPath(import.meta.url));
const dataDir   = join(__dirname, '..', '..', 'data');

const { count, size, warnings } = await generateSW({
  swDest: join(dataDir, 'sw.js'),
  globDirectory: dataDir,

  // Precache HTML, fonts, SVG, manifest
  globPatterns: ['**/*.{html,woff2,svg,json}'],

  // Exclude firmware-managed files and the SW itself
  globIgnores: ['config.json', 'reminders.json', 'history.json', 'sw.js'],

  skipWaiting:          true,  // New SW activates immediately on install
  clientsClaim:         true,  // Takes control of existing clients right away
  inlineWorkboxRuntime: true,  // Single-file output — no separate workbox-*.js
  sourcemap:            false, // No .map file — saves ~150KB on LittleFS

  runtimeCaching: [{
    // Print history must always reflect the device's live 24-hour log.
    urlPattern: /\/api\/history$/,
    handler: 'NetworkOnly',
  }, {
    // All API calls: network-first with 5s fallback to cache
    urlPattern: /^\/api\//,
    handler: 'NetworkFirst',
    options: {
      networkTimeoutSeconds: 5,
      cacheName: 'api-v1',
    },
  }],
});

if (warnings.length > 0) console.warn('SW warnings:', warnings);
console.log(`  SW generated: ${count} assets precached (${(size / 1024).toFixed(1)} KB total)`);
console.log('  Output: data/sw.js');
