// frontend/astro.config.mjs
import { defineConfig } from 'astro/config';

export default defineConfig({
  // Static HTML output — no server, no JS runtime
  output: 'static',

  // Write build output to a temp dir; the deploy script copies to ../data/
  // This prevents Astro from wiping config.json when it clears the outDir.
  outDir: '../data_build_tmp',

  // Never add trailing slashes — ESP32's WebServer.h serves exact paths
  trailingSlash: 'never',

  // Build pages as flat .html files (not directories with index.html)
  // So /about becomes about.html, not /about/index.html
  build: {
    format: 'file',
  },

  vite: {
    build: {
      // Inline all assets below this threshold (effectively everything).
      // Prevents Astro from creating an _astro/ subdirectory in the output,
      // keeping the data/ folder flat as LittleFS expects.
      assetsInlineLimit: 1048576, // 1 MB
    },
  },
});
