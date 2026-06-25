import { chromium } from 'playwright-core';

const browser = await chromium.launch({
  headless: true,
  executablePath: '/Applications/Brave Browser.app/Contents/MacOS/Brave Browser',
});
const context = await browser.newContext({
  viewport: { width: 390, height: 844 },
  deviceScaleFactor: 1,
  isMobile: true,
  hasTouch: true,
});
const page = await context.newPage();
const consoleIssues = [];
page.on('console', (message) => {
  if (message.type() === 'error' || message.type() === 'warning') {
    consoleIssues.push(`${message.type()}: ${message.text()}`);
  }
});
page.on('pageerror', (error) => consoleIssues.push(`pageerror: ${error.message}`));

let reminders = [{
  id: 2001,
  message: 'Submit electricity reading',
  eventTimestamp: 1782651600,
  reminderOffset: -900,
  triggerTimestamp: 1782650700,
  triggered: false,
}];
const history = [
  {
    id: 1001,
    type: 'message',
    content: 'Today is a good day to have a good day.\nBe kind to yourself.',
    printedAt: 1782379800,
  },
  {
    id: 1000,
    type: 'list',
    content: '[ ] Oat milk\n[ ] Printer paper',
    printedAt: 1782376200,
  },
];

await page.route('**/api/**', async (route) => {
  const request = route.request();
  const url = new URL(request.url());
  const path = url.pathname;

  if (path === '/api/config') {
    return route.fulfill({
      contentType: 'application/json',
      body: JSON.stringify({ deviceName: 'Kitchen printer', currentEpoch: 1782379860 }),
    });
  }
  if (path === '/api/history') {
    return route.fulfill({ contentType: 'application/json', body: JSON.stringify({ history }) });
  }
  if (path === '/api/reminders' && request.method() === 'GET') {
    return route.fulfill({ contentType: 'application/json', body: JSON.stringify({ reminders }) });
  }
  if (path === '/api/reminders' && request.method() === 'POST') {
    const created = {
      id: 2002,
      message: 'Replace water filter',
      eventTimestamp: 1782703800,
      reminderOffset: -900,
      triggerTimestamp: 1782702900,
      triggered: false,
    };
    reminders.push(created);
    return route.fulfill({ status: 201, contentType: 'application/json', body: JSON.stringify(created) });
  }
  if (path === '/api/reminders' && request.method() === 'DELETE') {
    reminders = reminders.filter((item) => String(item.id) !== url.searchParams.get('id'));
    return route.fulfill({ contentType: 'application/json', body: '{"ok":true}' });
  }
  if (path === '/api/settings' && request.method() === 'GET') {
    return route.fulfill({
      contentType: 'application/json',
      body: JSON.stringify({
        paperAdvanceBefore: 2,
        paperAdvanceAfter: 3,
        localIp: '192.168.1.42',
        localUrl: 'http://lifereceipt.local',
        tailscaleCommand: 'sudo tailscale up --advertise-routes=192.168.1.42/32',
      }),
    });
  }
  if (path === '/api/settings' && request.method() === 'POST') {
    return route.fulfill({ contentType: 'application/json', body: '{"ok":true}' });
  }
  if (path === '/api/submit') {
    return route.fulfill({ status: 202, contentType: 'application/json', body: '{"ok":true,"jobId":3001}' });
  }
  return route.continue();
});

async function capture(name) {
  await page.screenshot({ path: `/private/tmp/lifereceipt-${name}.png`, fullPage: true });
}

await page.goto('http://localhost:4321/', { waitUntil: 'networkidle' });
await page.waitForSelector('#app.ready');
await page.waitForSelector('.receipt-preview');
await capture('message-mobile');

await page.fill('#msg-input', 'Test receipt');
const counter = await page.textContent('#char-counter');
if (counter?.trim() !== '12 / 200') throw new Error(`Unexpected counter: ${counter}`);
await page.click('#submit-btn');
await page.waitForSelector('.toast--success.visible');
await page.click('#open-history');
await page.waitForSelector('#history-dialog[open]');
await capture('history-mobile');
await page.click('#close-history');

await page.click('.mobile-nav__link[href="/list"]');
await page.waitForSelector('h1:text("Print a list")');
await page.fill('.list-input', 'Oat milk');
await page.click('#add-btn');
await page.locator('.list-input').nth(1).fill('Printer paper');
await capture('list-mobile');

await page.click('.mobile-nav__link[href="/reminders"]');
await page.waitForSelector('h1:text("Schedule a reminder")');
await page.waitForSelector('.reminder-row');
await capture('reminders-mobile');

await page.click('.mobile-nav__link[href="/about"]');
await page.waitForSelector('h1:text("Paper, on purpose.")');
await capture('info-mobile');

await page.click('.mobile-nav__link[href="/settings"]');
await page.waitForSelector('h1:text("Settings")');
await page.waitForFunction(() => document.querySelector('#local-ip')?.textContent === '192.168.1.42');
await page.click('[data-theme-choice="dark"]');
if (await page.getAttribute('html', 'data-theme') !== 'dark') throw new Error('Dark theme did not apply');
await page.click('[data-theme-choice="light"]');
await capture('settings-mobile');

await page.setViewportSize({ width: 1440, height: 1000 });
await page.goto('http://localhost:4321/', { waitUntil: 'networkidle' });
await page.waitForSelector('#app.ready');
await page.waitForSelector('.desktop-nav');
await capture('message-desktop');

console.log(JSON.stringify({
  title: await page.title(),
  url: page.url(),
  h1: await page.textContent('h1'),
  consoleIssues,
}, null, 2));
await browser.close();
