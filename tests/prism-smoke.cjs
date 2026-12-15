// Focused smoke test for the Obsidian Prism full-interface switch and the
// launch splash. Serves the real web/ assets with a minimal /api stub.
const fs = require('fs');
const http = require('http');
const path = require('path');
const crypto = require('crypto');
const assert = require('assert/strict');
const { chromium } = require('playwright-core');

const root = path.resolve(__dirname, '..');
const web = path.join(root, 'web');
fs.mkdirSync(path.join(root, 'tests', 'results'), { recursive: true });

let stateData = { keys: [], chats: [], prefs: { onboarded: false, lang: 'ru' } };
let subscribed=false;
const postedStates = [];
const chatImages = new Map();

function assetFor(name) {
  const clean = name.split('?')[0].slice('/assets/'.length);
  const direct = path.join(web, clean);
  if (fs.existsSync(direct)) return direct;
  const vendor = path.join(web, 'vendor', clean);
  if (fs.existsSync(vendor)) return vendor;
  return null;
}

const server = http.createServer(async (req, res) => {
  const url = new URL(req.url, 'http://localhost');
  const chunks = [];
  for await (const chunk of req) chunks.push(chunk);
  const raw = Buffer.concat(chunks);
  const body = raw.toString('utf8');
  const json = (data) => { res.setHeader('content-type', 'application/json'); res.end(JSON.stringify(data)); };
  if (url.pathname === '/api/chat-images/store') {
    const mime = String(req.headers['content-type'] || 'image/png').split(';')[0];
    const id = crypto.createHash('md5').update(raw).digest('hex');
    chatImages.set(id, { mime, bytes: raw });
    return json({ ok: true, id, mime });
  }
  if (url.pathname === '/api/chat-images/read') {
    try {
      const { id } = JSON.parse(body);
      const image = chatImages.get(id);
      if (!image) { res.statusCode = 404; return res.end(); }
      res.setHeader('content-type', image.mime);
      return res.end(image.bytes);
    } catch {
      res.statusCode = 400;
      return res.end();
    }
  }

  if (url.pathname === '/api/info') return json({ isDesktop: true, version: '2.12.13' });
  if (url.pathname === '/api/auth/site/restore') return json({ ok: true, account: null, profileVersion: '1' });
  if (url.pathname === '/api/state') {
    if (req.method === 'POST') {
      try { stateData = JSON.parse(body); postedStates.push(stateData); } catch {}
      return json({ ok: true });
    }
    return json({ ok: true, profileVersion: '1', data: stateData });
  }
  if(url.pathname==='/api/subscriptions/status')return json({ok:true,providers:subscribed?{openai:{connected:true,label:'test@example.com'}}:{}});
  if(url.pathname==='/api/subscriptions/models')return json({ok:true,models:['gpt-6.2-sol']});
  if (url.pathname === '/api/proxy') return json({ status: 200, body: '{}' });
  if (url.pathname.startsWith('/api/')) return json({ ok: true });

  if (url.pathname.startsWith('/assets/')) {
    const file = assetFor(url.pathname);
    if (!file) { res.statusCode = 404; return res.end(); }
    const ext = path.extname(file);
    res.setHeader('content-type', ext === '.css' ? 'text/css; charset=utf-8'
      : ext === '.html' ? 'text/html; charset=utf-8'
      : ext === '.js' ? 'application/javascript; charset=utf-8'
      : 'application/octet-stream');
    return res.end(fs.readFileSync(file));
  }
  res.setHeader('content-type', 'text/html; charset=utf-8');
  res.end(fs.readFileSync(path.join(web, 'index.html')));
});

(async () => {
  await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
  const port = server.address().port;
  const browser = await chromium.launch({
    executablePath: 'C:/Program Files/Google/Chrome/Application/chrome.exe',
    headless: true
  });
  const context = await browser.newContext({ viewport: { width: 1440, height: 1000 } });
  const page = await context.newPage();
  const errors = [];
  page.on('pageerror', (err) => errors.push('pageerror: ' + err.message));
  page.on('console', (msg) => { if (msg.type() === 'error') errors.push('console: ' + msg.text()); });

  try {
    // Fresh install: splash plays, then the registration/sign-in screen opens.
    const firstRun = await browser.newContext({ viewport: { width: 1440, height: 1000 } });
    const firstRunPage = await firstRun.newPage();
    await firstRunPage.goto(`http://127.0.0.1:${port}`, { waitUntil: 'domcontentloaded' });
    await firstRunPage.waitForFunction(() => !document.getElementById('appSplash'), null, { timeout: 15000 });
    await firstRunPage.waitForFunction(() => {
      const m = document.getElementById('onboardingModal');
      return m && m.classList.contains('is-visible');
    }, null, { timeout: 10000 });
    assert.ok(await firstRunPage.locator('#onbStepAccount').isVisible(), 'registration/sign-in step must be visible after the splash');
    await firstRunPage.screenshot({ path: path.join(root, 'tests', 'results', 'onboarding.png') });
    await firstRun.close();
    console.log('PASS first-run splash leads into the registration / sign-in screen');

    stateData = { keys: [], chats: [], prefs: { onboarded: true, lang: 'ru' } };
    await page.goto(`http://127.0.0.1:${port}`, { waitUntil: 'domcontentloaded' });

    // Splash: iframe loads, then the safety timer/ready path removes it.
    const splashFrame = page.locator('#appSplashFrame');
    await splashFrame.waitFor({ state: 'attached', timeout: 5000 });
    const splashSrc = await splashFrame.getAttribute('src');
    assert.match(splashSrc, /\/assets\/splash\.html\?embed=1$/, 'splash iframe must point at embedded splash');
    const splashDocReady = await page.frameLocator('#appSplashFrame').locator('.wordmark').count();
    assert.ok(splashDocReady > 0, 'splash content must render inside the iframe');
    await page.waitForTimeout(1400);
    await page.screenshot({ path: path.join(root, 'tests', 'results', 'splash.png') });
    await page.waitForFunction(() => !document.getElementById('appSplash'), null, { timeout: 15000 });
    console.log('PASS launch splash plays and is removed when the app is ready');

    // The launcher was removed from Appearance. Existing profiles can still return from Prism.
    assert.equal(await page.locator('#openPrismModeBtn').count(),0);
    stateData.prefs.interfaceMode='prism';
    await page.reload({waitUntil:'domcontentloaded'});
    await page.waitForFunction(() => !document.getElementById('appSplash'), null, {timeout:15000});
    await page.waitForFunction(() => {
      const shell = document.getElementById('prismShell');
      const frame = document.getElementById('prismFrame');
      return shell && frame && getComputedStyle(shell).display === 'block' && frame.getAttribute('src');
    }, null, { timeout: 10000 });
    const frameEl = page.frameLocator('#prismFrame');
    await frameEl.locator('.sidebar, aside, body').first().waitFor({ timeout: 15000 });
    const prismBody = await frameEl.locator('body').innerText();
    assert.ok(prismBody.length > 100, 'prism interface must render content');
    assert.match(prismBody, /Obsidian|Prism|Studio/i);

    // Opening Prism presents the paid-subscription connection menu.
    const gate = frameEl.locator('#connectGate');
    await gate.waitFor({ state: 'visible', timeout: 10000 });
    const gateText = await gate.innerText();
    for (const provider of ['ChatGPT', 'Claude', 'Gemini', 'Grok']) {
      assert.ok(gateText.includes(provider), `connection gate must offer ${provider}`);
    }
    assert.equal(await gate.locator('#connectGateClose').isVisible(), false, 'gate must stay pinned until a subscription connects');
    await page.evaluate(()=>DictatorHost.ultraSetLanguage('en'));
    await frameEl.locator('html[lang=en]').waitFor();
    assert.equal(await gate.locator('#connectGateTitle').textContent(),'Connect a subscription');
    assert.equal(await frameEl.locator('#btnNewChat').getAttribute('title'),'New session');
    await frameEl.locator('.opt-lang[data-val=ru]').evaluate(node=>node.click());
    await page.locator('html[lang=ru]').waitFor();
    assert.equal(await gate.locator('#connectGateTitle').textContent(),'Подключите подписку');
    console.log('PASS Prism gate offers ChatGPT/Claude/Gemini/Grok and stays pinned without a subscription');

    // A connected subscription unlocks the interface and lets the gate close.
    const brands=await gate.locator('.dictator-brand').evaluateAll(async imgs=>Promise.all(imgs.map(async img=>{await img.decode();return img.dataset.brand})));
    assert.deepEqual([...new Set(brands)].sort(),['claude','gemini','grok','openai']);
    await gate.screenshot({path:'tests/results/prism-brands.png'});
    subscribed=true;
    await page.evaluate(async()=>{await dictatorFeatures.refreshDirect(true);await DictatorHost.refreshSubscriptions()});
    await gate.locator('#connectGateContinue').waitFor({ state: 'visible', timeout: 5000 });
    await gate.locator('#connectGateContinue').click();
    await gate.waitFor({ state: 'hidden', timeout: 5000 });
    console.log('PASS connected subscription unlocks Prism and makes the gate dismissible');

    // Image attachments: the host stores real bytes through the native image
    // endpoint and Prism forwards the stored refs with the outgoing request.
    const png = await page.evaluate(async () => {
      const canvas = document.createElement('canvas');
      canvas.width = 96; canvas.height = 48;
      const ctx = canvas.getContext('2d');
      ctx.fillStyle = '#0d47a1'; ctx.fillRect(0, 0, canvas.width, canvas.height);
      ctx.fillStyle = '#ffeb3b'; ctx.font = 'bold 24px Arial'; ctx.textAlign = 'center'; ctx.textBaseline = 'middle';
      ctx.fillText('IMG', canvas.width / 2, canvas.height / 2);
      const blob = await new Promise((resolve) => canvas.toBlob(resolve, 'image/png'));
      return new Promise((resolve) => {
        const reader = new FileReader();
        reader.onload = () => resolve(String(reader.result).split(',')[1]);
        reader.readAsDataURL(blob);
      });
    });
    const imageBuffer = Buffer.from(png, 'base64');
    const refs = await page.evaluate(async (base64) => {
      const binary = atob(base64);
      const bytes = new Uint8Array(binary.length);
      for (let i = 0; i < binary.length; i++) bytes[i] = binary.charCodeAt(i);
      const file = new File([bytes], 'smoke-vision.png', { type: 'image/png' });
      return window.DictatorHost.ultraAttachFiles([file]);
    }, png);
    assert.equal(refs.length, 1, 'host must attach one image');
    assert.equal(refs[0].kind, 'stored', 'image must be stored through the native image endpoint');
    assert.match(refs[0].id, /^[0-9a-f]{32}$/, 'stored image id must be a 32-hex reference');
    console.log('PASS image attachment stores through the native image endpoint');

    await page.evaluate(() => {
      window.__prismOriginalSend = window.DictatorHost.send;
      window.__prismSent = null;
      window.DictatorHost.send = (text, options) => { window.__prismSent = { text, options }; return 'smoke-chat'; };
    });
    await frameEl.locator('#btnNewChat').click();
    await frameEl.locator('#attachFilesInput').setInputFiles({ name: 'smoke-vision.png', mimeType: 'image/png', buffer: imageBuffer });
    await frameEl.locator('#attachedFilesRow').filter({ hasText: 'smoke-vision.png' }).waitFor({ timeout: 10000 });
    await frameEl.locator('#promptInput').fill('SMOKE_VISION: what is on the image?');
    await frameEl.locator('#btnSend').click();
    const sent = await page.evaluate(() => window.__prismSent);
    assert.ok(sent, 'Prism must call the host send bridge');
    assert.equal(sent.options.newChat, true, 'New session must start a new chat');
    assert.equal(sent.options.files.length, 1, 'image attachment must reach the host send call');
    assert.equal(sent.options.files[0].kind, 'stored');
    assert.equal(sent.options.files[0].name, 'smoke-vision.png');
    await page.evaluate(() => { window.DictatorHost.send = window.__prismOriginalSend; });
    console.log('PASS Prism forwards attached images to the host send');

    const iframeHasOwnChrome = await page.locator('#prismBackBtn').isVisible();
    assert.ok(iframeHasOwnChrome, 'return-to-Dictator button must be visible');
    await page.waitForTimeout(1400);
    await page.screenshot({ path: path.join(root, 'tests', 'results', 'prism-mode.png') });
    console.log('PASS Obsidian Prism interface loads inside the full-screen shell');

    // Persisted preference is saved to the desktop state.
    await page.waitForTimeout(600);
    assert.ok(
      postedStates.some((s) => s && s.prefs && s.prefs.interfaceMode === 'prism'),
      'interfaceMode=prism must be persisted through /api/state'
    );
    console.log('PASS interface choice is persisted to desktop state');

    // Return to Dictator.
    await page.locator('#prismBackBtn').click();
    await page.waitForFunction(() => {
      const shell = document.getElementById('prismShell');
      return shell && getComputedStyle(shell).display === 'none';
    }, null, { timeout: 5000 });
    await page.waitForTimeout(300);
    assert.deepEqual(errors, [], 'no page errors while switching interfaces');
    console.log('PASS return to Dictator restores the main interface without JS errors');

    // UltraCode is a separate full-screen iframe built from the supplied
    // obsidian_prism_local_ai_studio.html studio export.
    const ultraEntry = page.locator('#openUltraCodeBtn');
    assert.ok(await ultraEntry.isVisible(), 'UltraCode entry button must be visible in the sidebar');
    await ultraEntry.click();
    await page.waitForFunction(() => {
      const shell = document.getElementById('ultraShell');
      const frame = document.getElementById('ultraFrame');
      return shell && frame && getComputedStyle(shell).display === 'block' &&
        (frame.getAttribute('src') || frame.srcdoc);
    }, null, { timeout: 10000 });
    const ultraFrame = page.frameLocator('#ultraFrame');
    await ultraFrame.locator('#homeView').waitFor({ state: 'visible', timeout: 20000 });
    const ultraBody = await ultraFrame.locator('body').innerText();
    assert.ok(ultraBody.length > 200, 'UltraCode studio must render content');
    assert.match(ultraBody, /Obsidian|UltraCode|Antigravity|Локальный|Studio/i);
    assert.ok(await page.locator('#ultraBackBtn').isVisible(), 'return-to-Dictator button must be visible in UltraCode');
    await page.waitForTimeout(800);
    await page.screenshot({ path: path.join(root, 'tests', 'results', 'ultracode-mode.png') });
    console.log('PASS UltraCode studio interface loads inside its full-screen shell');

    assert.ok(
      postedStates.some((s) => s && s.prefs && s.prefs.interfaceMode === 'ultra'),
      'interfaceMode=ultra must be persisted through /api/state'
    );
    await page.locator('#ultraBackBtn').click();
    await page.waitForFunction(() => {
      const shell = document.getElementById('ultraShell');
      return shell && getComputedStyle(shell).display === 'none';
    }, null, { timeout: 5000 });
    await page.waitForTimeout(300);
    assert.deepEqual(errors, [], 'no page errors while switching to UltraCode');
    console.log('PASS UltraCode returns to Dictator without JS errors');
  } finally {
    await browser.close();
    server.close();
  }
})().catch((err) => {
  console.error(err);
  try { server.close(); } catch {}
  process.exitCode = 1;
});
