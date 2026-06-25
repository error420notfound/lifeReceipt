# LifeReceipt frontend

The frontend is an Astro static site. Normal frontend development does not
require rebuilding or uploading the ESP32 firmware.

## Local development

Install dependencies once:

```bash
npm install
```

Start the development server with hot reload:

```bash
npm run dev
```

Open `http://localhost:4321`.

To open the development site from a phone on the same network:

```bash
npm run dev:host
```

Use the network URL printed by Astro.

### Connect local pages to the ESP32

During development, `/api/*` requests are proxied to:

```text
http://lifereceipt.local
```

If that hostname does not resolve, copy `.env.example` to `.env` and set the
ESP32's current IP address:

```bash
cp .env.example .env
```

```dotenv
ESP_API_URL=http://192.168.1.123
```

Restart the development server after changing `.env`. The ESP32 and development
computer must be reachable on the same network for live API actions.

## Production build and device upload

Build the static site and copy it into the PlatformIO `data/` directory:

```bash
npm run build
```

Preview the production build:

```bash
npm run preview
```

Then, from the repository root, upload only the LittleFS filesystem:

```bash
pio run --target uploadfs
```

Frontend-only changes do not require uploading the firmware.
