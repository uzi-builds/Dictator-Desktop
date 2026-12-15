// Focused smoke test for the embedded UltraCode studio:
// - new main-interface entry points
// - official-site sign-in buttons for ChatGPT / Claude / Grok / Gemini
// - reasoning-effort plaque and starry slider
const fs = require('fs');
const http = require('http');
const path = require('path');
const assert = require('assert/strict');
const { randomUUID } = require('crypto');
const { chromium } = require('playwright-core');

const root = path.resolve(__dirname, '..');
const web = path.join(root, 'web');
fs.mkdirSync(path.join(root, 'tests', 'results'), { recursive: true });

// index.html embeds UltraCode as base64 for the full-screen studio; the build
// syncs it from web/ultracode.html, so fail fast if the two ever drift apart.
const indexHtml = fs.readFileSync(path.join(web, 'index.html'), 'utf8');
const embedded = indexHtml.match(/window\.__ultraCodeB64 = "([^"]*)"/);
assert.ok(embedded, 'index.html must embed window.__ultraCodeB64');
assert.equal(embedded[1], fs.readFileSync(path.join(web, 'ultracode.html')).toString('base64'),
  'embedded UltraCode must match web/ultracode.html (run build.ps1 to sync)');

const images = new Map();
const plans = new Map();
plans.set('Projects/Outline.md',{path:'Projects/Outline.md',content:'# Outline',version:randomUUID()});
const vault = {id:'test-vault',path:'C:\\Fixture\\Vault',name:'Vault',isObsidian:true};
const terminals = new Map();
const requests = [];
let samplePng, imageUrl;
// Three blue VP8 frames in a WebM container, generated with FFmpeg.
const sampleVideo=Buffer.from(
  'GkXfo59ChoEBQveBAULygQRC84EIQoKEd2VibUKHgQJChYECGFOAZwEAAAAAAAI/EU2bdLpNu4tTq4QVSalmU6yBoU27i1OrhBZUrmtTrIHYTbuMU6uEElTDZ1OsggE0TbuMU6uEHFO7a1OsggIp7AEAAAAAAABZAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAVSalmsirXsYMPQkBNgI1MYXZmNjMuMTYuMTAwV0GNTGF2ZjYzLjE2LjEwMESJiEB/QAAAAAAAFlSua9euAQAAAAAAAE7XgQFzxYhIan1HlSbk3JyBACK1nIN1bmSIgQCGhVZfVlA4g4EBI+ODhAnvIargkLCBELqBEJqBAlWwhFW5gQFV7oEA7AEAAAAAAAACAAASVMNn/HNzoGPAgGfImkWjh0VOQ09ERVJEh41MYXZmNjMuMTYuMTAwc3PWY8CLY8WISGp9R5Um5NxnyKFFo4dFTkNPREVSRIeUTGF2YzYzLjI0LjEwMCBsaWJ2cHhnyKFFo4hEVVJBVElPTkSHkzAwOjAwOjAwLjUwMDAwMDAwMAAfQ7Z17+eBAKO8gQAAgLACAJ0BKhAAEAAARwiFhYiFhIgCAgJ1qgP4Agz9KAD+/00S//xYV/FhX8WFf/FhX/z8zu3F/OYAo5WBAKcAsQEABRCsABgAGFgv9AAIAACjlYEBTQCxAQAFEKwAGAAYWC/0AAgAABxTu2uRu4+zgQC3iveBAfGCAbXwgQM=',
  'base64'
);
const legacySystemPrompt='Ты опытный senior-разработчик. Отвечай чётко, пиши рабочий код и объясняй по делу.';
let unblock;
let pendingGeneration;
let detectGrok = false, directConnected=false;
let googleCli='missing';
const googleActions=[];
let stateData = {
  keys: [], chats: [{
    id:'legacy',projectId:'old',title:'Usage fixture',createdAt:Date.now()-40*86400000,
    messages:[{role:'user',content:'One'},{role:'assistant',content:'Two',model:'Model A',
      usage:{promptTokens:80,completionTokens:20,totalTokens:100,cachedTokens:40,estimated:false}}]
  }],
  prefs: {
    onboarded: true, lang: 'ru', showSnow: false, agentTools: false,
    projects: [{id:'old',name:'Archive project'}], autoFailover: false,
    ultraHistory:{chats:[{id:'older',title:'Older',project:'Ultra project',createdAt:Date.now()-40*86400000,
      messages:[{role:'user',text:'Question'},{role:'assistant',text:'Reply',model:'Older Ultra',
        usage:{promptTokens:80,completionTokens:20,totalTokens:100,cachedTokens:40}}]},
      {id:'current',title:'Current',messages:[
      {role:'user',text:'Question'},
      {role:'assistant',model:'Model B',text:'Reply',completedAt:Date.now(),
        usage:{promptTokens:20,completionTokens:10,totalTokens:30,cachedTokens:10}},
      {role:'assistant',model:'Model C',text:'Estimate',completedAt:Date.now(),
        usage:{promptTokens:500,completionTokens:500,totalTokens:1000,estimated:true}}
    ]}]}
  }
};

function assetFor(name) {
  const clean = name.split('?')[0].slice('/assets/'.length);
  const direct = path.join(web, clean);
  if (fs.existsSync(direct)) return direct;
  const vendor = path.join(web, 'vendor', clean);
  if (fs.existsSync(vendor)) return vendor;
  return null;
}

async function openSystemPrompt(page) {
  await page.evaluate(()=>{
    const input=document.getElementById('systemPromptInput');
    DictatorHost.openSettings(input.closest('[data-tab]').dataset.tab);
  });
  const prompt=page.locator('#systemPromptInput');
  await prompt.waitFor();
  return prompt;
}

async function copiedImagePixels(page) {
  return page.evaluate(async () => {
    const [item] = await navigator.clipboard.read();
    const image = await createImageBitmap(await item.getType('image/png'));
    const canvas = document.createElement('canvas');
    canvas.width = image.width;
    canvas.height = image.height;
    const ctx = canvas.getContext('2d');
    ctx.drawImage(image, 0, 0);
    return {
      size: [image.width, image.height],
      center: [...ctx.getImageData(image.width / 2, image.height / 2, 1, 1).data],
      corner: [...ctx.getImageData(0, 0, 1, 1).data]
    };
  });
}

async function verifyImageMarkup(page, dialog) {
  const stage = dialog.locator('.chat-image-stage');
  assert(await dialog.evaluate(n=>n.offsetWidth===n.ownerDocument.defaultView.innerWidth));
  if(await dialog.evaluate(n=>n.ownerDocument.defaultView!==n.ownerDocument.defaultView.top))assert(!await page.locator('#ultraBackBtn').isVisible());
  const sizeButton=dialog.locator('.viewer-fit');
  await sizeButton.click();
  assert.equal(await stage.locator('img').evaluate(n=>n.clientWidth),96);
  await sizeButton.click();
  assert(await stage.locator('img').evaluate(n=>n.clientWidth>96));
  const download=page.waitForEvent('download',{timeout:6000});
  await dialog.getByRole('button',{name:'Скачать',exact:true}).click();
  assert.match((await download).suggestedFilename(),/\.png$/i);
  await dialog.screenshot({path:'tests/results/uc-image-viewer.png'});
  const status = dialog.getByRole('status');
  const menu = dialog.getByRole('menu');
  await stage.locator('img').click({ button: 'right' });
  await menu.getByRole('menuitem', { name: 'Копировать изображение' }).click();
  await status.getByText('Изображение скопировано').waitFor();
  const original = await copiedImagePixels(page);
  assert.deepEqual(original, { size: [96, 96], center: [34, 64, 160, 255], corner: [34, 64, 160, 255] });

  await stage.locator('img').click({ button: 'right' });
  await menu.getByRole('menuitem', { name: 'Рисовать на изображении' }).click();
  const { x, y, width, height } = await stage.boundingBox();
  await page.mouse.move(x + width * .2, y + height * .5);
  await page.mouse.down();
  await page.mouse.move(x + width * .8, y + height * .5, { steps: 6 });
  await page.mouse.up();
  const tools = dialog.locator('.chat-image-tools');
  await tools.getByRole('button', { name: 'Готово' }).click();
  await stage.locator('img').click({ button: 'right' });
  await menu.getByRole('menuitem', { name: 'Копировать изображение' }).click();
  await status.getByText('Изображение скопировано').waitFor();
  const annotated = await copiedImagePixels(page);
  assert.deepEqual(annotated, { ...original, center: [255, 82, 104, 255] });

  await stage.locator('img').click({ button: 'right' });
  await menu.getByRole('menuitem', { name: 'Рисовать на изображении' }).click();
  await tools.getByRole('button', { name: 'Отменить штрих' }).click();
  await tools.getByRole('button', { name: 'Копировать изображение' }).click();
  await status.getByText('Изображение скопировано').waitFor();
  assert.deepEqual(await copiedImagePixels(page), original);
  await tools.getByRole('button', { name: 'Готово' }).click();
}

const server = http.createServer(async (req, res) => {
  const url = new URL(req.url, 'http://localhost');
  const chunks = [];
  for await (const chunk of req) chunks.push(chunk);
  const bytes = Buffer.concat(chunks);
  const body = bytes.toString('utf8');
  const json = (data) => { res.setHeader('content-type', 'application/json'); res.end(JSON.stringify(data)); };

  if (url.pathname === '/api/info') return json({ isDesktop: true, version: '2.12.13' });
  if (url.pathname.startsWith('/api/obsidian/')) {
    const action=url.pathname.split('/').at(-1);
    if(action==='desktop'||action==='desktop-select')return json({ok:true,installed:true,vault,vaults:[vault]});
    if(action==='desktop-open')return json({ok:true});
    if(action==='search')return json({ok:true,notes:[{title:'Project outline',path:'Projects/Outline.md'}],hasMore:false});
    if (action==='status') return json({ok:true,connected:true,available:true,vault});
    if (action==='pick') return json({ok:true,path:vault.path});
    if (action==='project-connect') return json({ok:true,vault});
    const args=JSON.parse(body);
    assert.equal(args.scope,'project');
    assert.equal(args.vaultId,vault.id);
    const note=plans.get(args.path);
    if (action==='read') return json(note?{ok:true,note}:{ok:false,code:'not_found'});
    if (action==='write') {
      if (note && note.version!==args.version) return json({ok:false,code:'conflict'});
      const saved={path:args.path,content:args.content,version:randomUUID()};
      plans.set(args.path,saved);
      return json({ok:true,note:saved});
    }
    return json({ok:action==='open' && !!note});
  }
  if (url.pathname === '/api/auth/site/restore') return json({ ok: true, account: null, profileVersion: '1' });
  if (url.pathname === '/api/state') {
    if (req.method === 'POST') { try { stateData = JSON.parse(body); } catch {} return json({ ok: true }); }
    return json({ ok: true, profileVersion: '1', data: stateData });
  }
  if (url.pathname === '/api/subscriptions/status') return json({ ok: true, providers: directConnected?{openai:{connected:true}}:{}, login: { status: 'off' } });
  if (url.pathname === '/api/subscriptions/cli-status') {
    if(JSON.parse(body).provider==='gemini')return json({ok:true,installed:googleCli!=='missing',connected:googleCli==='ready'});
    const ready = detectGrok && JSON.parse(body).provider === 'xai';
    return json({ ok: true, installed: ready, connected: ready });
  }
  if(url.pathname==='/api/subscriptions/install-agy'){
    googleActions.push('install');
    googleCli='installed';
    return json({ok:true});
  }
  if(url.pathname==='/api/subscriptions/cli-login' && JSON.parse(body).provider==='gemini'){
    googleActions.push('login');
    return json({ok:true,cli:true});
  }
  if(url.pathname==='/api/antigravity/status')return json({running:googleCli==='ready',installed:true,url:'http://127.0.0.1:'+server.address().port});
  if(url.pathname==='/config/providers')return json({providers:[{models:{fixture:{id:'gemini-4-hydrogen',name:'Gemini CLI'}}}]});
  if (url.pathname === '/api/subscriptions/start') {
    return json({ ok: true, url: 'https://auth.openai.com/oauth/authorize?fixture=1', status: 'waiting' });
  }
  if (url.pathname === '/api/ws/pick' || url.pathname === '/api/ws/info') {
    return json({ ok: true, exists: true, root: 'C:\\UltraCode-test' });
  }
  if (url.pathname === '/api/ws/tool') {
    requests.push({ path: url.pathname, payload: JSON.parse(body) });
    return json({ ok: true, content: 'Workspace fixture' });
  }
  if (url.pathname === '/api/runtime/start' && JSON.parse(body).kind === 'codex') {
    requests.push({path:url.pathname,payload:JSON.parse(body)});
    return json({ok:true,id:'rejected-model'});
  }
  if (url.pathname === '/api/runtime/poll' && url.searchParams.get('id')==='rejected-model') {
    return json({ok:true,status:'error',error:"The 'gpt-6.3-astra' model is not supported when using Codex with a ChatGPT account."});
  }
  if (url.pathname === '/api/subscriptions/request') {
    const payload=JSON.parse(body);
    requests.push({path:url.pathname,payload});
    const done=payload.messages.at(-1)?.content.includes('[Tool result: read_file]');
    return json({ok:true,text:done?'Fallback read completed.':'<tool_call>{"name":"read_file","arguments":{"path":"smoke.txt"}}</tool_call>'});
  }
  if (url.pathname === '/api/runtime/start' && JSON.parse(body).kind === 'terminal') {
    const id=randomUUID();
    terminals.set(id,{output:'PS> ',input:'',status:'running'});
    return json({ok:true,id});
  }
  if (url.pathname === '/api/runtime/write') {
    const args=JSON.parse(body);
    const terminal=terminals.get(args.id);
    assert.ok(terminal);
    terminal.input+=Buffer.from(args.bytesBase64,'base64').toString('utf8');
    for (;;) {
      const end=terminal.input.indexOf('\r');
      if (end<0) break;
      const command=terminal.input.slice(0,end);
      terminal.input=terminal.input.slice(end+1);
      terminal.output+=command+'\r\nPTY_OUTPUT '+command+'\r\nPS> ';
    }
    return json({ok:true});
  }
  if (url.pathname === '/api/runtime/poll') {
    const terminal=terminals.get(url.searchParams.get('id'));
    if (terminal) {
      const output=Buffer.from(terminal.output,'utf8');
      return json({ok:true,status:terminal.status,dataBase64:output.subarray(Number(url.searchParams.get('offset'))).toString('base64'),
        offset:output.length,finished:terminal.status!=='running'});
    }
  }
  if (url.pathname === '/api/runtime/stop') {
    const terminal=terminals.get(JSON.parse(body).id);
    if (terminal) terminal.status='stopped';
    return json({ok:true});
  }
  if (url.pathname === '/api/chat-images/store') {
    const id = randomUUID().replaceAll('-', '');
    images.set(id, bytes);
    return json({ id, mime: 'image/png' });
  }
  if (url.pathname === '/api/chat-images/read') {
    const image = images.get(JSON.parse(body).id);
    if (!image) { res.statusCode = 404; return json({ error: 'missing' }); }
    res.setHeader('content-type', 'image/png');
    return res.end(image);
  }
  if (url.pathname === '/api/proxy') {
    const request = JSON.parse(body);
    const upstream = new URL(request.url);
    const payload = JSON.parse(request.bodyText || '{}');
    const reply = (value, headers) => json({ status: 200, body: JSON.stringify(value), headers });
    if (request.method === 'POST') requests.push({ path: upstream.pathname, payload });
    if (upstream.pathname.endsWith('/images/edits') || upstream.pathname.endsWith('/images/generations')) {
      if (pendingGeneration) await pendingGeneration;
      return reply({ data: [{ b64_json: samplePng.toString('base64') }] });
    }
    if (upstream.pathname.endsWith('/responses')) {
      const parts = payload.input.flatMap(message => message.content).map(part => part.text || '');
      let text = 'I can see the image.';
      if (String(payload.instructions).includes('Draft or update the project plan')) {
        text='# Vault plan\n- [ ] Verify fixture';
      } else if (parts.at(-1)?.includes('PROPOSE_AGENT_TEST')) {
        assert.match(payload.instructions,/agent-task/);
        text='I can prepare an agent task.\n[[agent-task]] Review the fixture plan';
      } else if (parts.some(value => value.includes('PC_SMOKE'))) {
        if (parts.some(value => value.includes('[Tool result: read_file]'))) text = 'Workspace file read.';
        else if (parts.some(value => value.includes('[Tool result: run_command]'))) {
          text = '<tool_call>{"name":"read_file","arguments":{"path":"smoke.txt"}}</tool_call>';
        } else {
          await new Promise(resolve => setTimeout(resolve,300));
          text = '<tool_call>{"name":"run_command","arguments":{"cmd":"Get-Location"}}</tool_call>';
        }
      }
      return reply({ output: [{ type: 'message', content: [{ type: 'output_text', text }] }],
        usage:{input_tokens:75,output_tokens:25,total_tokens:100,input_tokens_details:{cached_tokens:30}} },
        { 'x-ratelimit-limit-requests':'10', 'x-ratelimit-remaining-requests':'4', 'x-ratelimit-reset-requests':'50s' });
    }
    if (upstream.pathname.endsWith('/messages')) return reply({ content: [{ text: 'Claude received it.' }] });
    if (upstream.pathname.includes(':generateContent')) return reply({ candidates: [{ content: { parts: [{ text: 'Gemini received it.' }] } }] });
    if (upstream.pathname.endsWith('/interactions')) return reply({
      steps: [{ type: 'model_output', content: [{ type: 'image', data: samplePng.toString('base64'), mime_type: 'image/png' }] }]
    });
    if (upstream.pathname.endsWith('/chat/completions')) return reply({ choices: [{ message: { content: 'Grok received it.' } }] });
    return reply({});
  }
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
  res.end(indexHtml.replace('window.DictatorHost = {','window.testUltraState=state; window.testQueueSave=()=>{persistDesktopState();window.testSaveDone=flushDesktopState()}; window.testEffort={modelEffortOptions,readOpenRouterEfforts,callLLM}; window.DictatorHost = {'));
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
  if(process.env.TEST_ULTRA_OPENCODE)await context.route('**/*',r=>{
    const url=new URL(r.request().url());
    if(url.origin==='http://127.0.0.1:'+port)return r.continue();
    if(url.origin==='https://openrouter.ai' && url.pathname==='/api/v1/models' && r.request().method()==='GET')
      return r.fulfill({json:{data:[]},headers:{'access-control-allow-origin':'*'}});
    return r.abort();
  });
  if(process.env.TEST_PHOTO_VIEWER){
    // Isolate both network and clipboard for synthetic viewer tests.
    await context.route('**/*',r=>new URL(r.request().url()).hostname==='127.0.0.1'?r.continue():r.abort());
    await page.addInitScript(()=>{
      Object.defineProperty(navigator,'clipboard',{value:{
        async write(items){window.top.__viewerTestPng=await items[0].getType('image/png')},
        async read(){return [{getType:async()=>window.top.__viewerTestPng}]}
      }});
    });
  }
  let nextUpdate={ok:true,available:true,version:'2.12.14',build:100},checks=0,installs=0,finishInstall,lastRequest;
  if(process.env.TEST_PROFILE_UPDATE){
    await page.addInitScript(()=>{
      if(self!==top)return;
      window.__dictatorDesktopProfile=true;
      const host=new EventTarget();
      host.postMessage=()=>{};
      Object.defineProperty(window.chrome,'webview',{value:host});
      window.pushProgress=data=>host.dispatchEvent(new MessageEvent('message',{data}));
    });
    await page.route('**/api/update/*',async route=>{
      const req=route.request();
      if(req.url().endsWith('/check')){checks++;return route.fulfill({json:nextUpdate})}
      assert.equal(req.method(),'POST');lastRequest=req.postDataJSON();
      assert.equal(lastRequest.build,100);assert.match(lastRequest.operation,/^[a-f0-9]{32}$/);
      assert.equal(req.headers()['x-dictator-profile'],'1');
      installs++;const result=await new Promise(resolve=>finishInstall=resolve);
      return route.fulfill({json:result});
    });
  }
  const errors = [];
  page.on('pageerror', (err) => errors.push('pageerror: ' + err.message));
  page.on('console', (msg) => { if (msg.type() === 'error') errors.push('console: ' + msg.text()); });

  try {
    await page.goto(`http://127.0.0.1:${port}`, { waitUntil: 'domcontentloaded' });
    await page.waitForFunction(() => !document.getElementById('appSplash'), null, { timeout: 15000 });
    if(process.env.TEST_PHOTO_VIEWER){
      page.setDefaultTimeout(7500);
      page.on('pageerror',err=>console.log(err.stack.slice(0,320)));
      await page.evaluate(()=>{
        const k={id:'viewer',provider:'openai',customModel:'gpt-6.2-sol',secret:'sk-'.padEnd(55,'z'),label:'fixture',validation:{status:'connected',models:['gpt-6.2-sol']}};
        window.testUltraState.keys=[k];window.testUltraState.activeKeyId=k.id;window.testUltraState.activeModel=k.customModel;
      });
      const sample=async plain=>Buffer.from(await page.evaluate(plain=>{
        const c=document.createElement('canvas'),g=c.getContext('2d');
        c.width=plain?96:1460;c.height=plain?96:812;
        g.fillStyle=plain?'#2240a0':'#b2d8de';g.fillRect(0,0,c.width,c.height);
        if(!plain){
          g.beginPath();g.roundRect(80,65,1300,682,36);g.clip();
          const sky=g.createLinearGradient(0,0,0,670);
          sky.addColorStop(0,'#136281');sky.addColorStop(.52,'#f3bf85');sky.addColorStop(1,'#eed0a6');
          g.fillStyle=sky;g.fillRect(0,0,c.width,c.height);
          g.fillStyle='#ffeca6';g.beginPath();g.arc(1040,360,127,0,2*Math.PI);g.fill();
          ['#8089a1','#536b83','#285267','#113547'].forEach((color,j)=>{
            g.fillStyle=color;g.beginPath();g.moveTo(0,812);
            for(let x=0;x<=1480;x+=10)g.lineTo(x,350+j*100+80*Math.sin(x/182+j*.67)+12*Math.sin(x/22-j)+5*Math.cos(x/7+j));
            g.lineTo(1480,812);g.fill();
          });
        }
        return c.toDataURL().split(',')[1];
      },plain),'base64');
      samplePng=await sample(true);const art=await sample(false);
      const file={name:'draft.png',mimeType:'image/png',buffer:art};
      const openDraft=async(root,sel)=>{
        await root.locator(sel).setInputFiles(file);
        await root.getByRole('button',{name:'Открыть вложение: draft.png'}).click();
        const d=root.locator('dialog.viewer');await d.locator('img').waitFor();
        await d.locator('img').evaluate(i=>i.decode());return d;
      };
      const d=await openDraft(page,'#fileAttachInput');
      const b=name=>d.getByRole('button',{name,exact:true});
      const key=k=>page.keyboard.press(k);
      const geometry=async(dialog)=>{
        const lens=await dialog.evaluate(el=>{
          const rect=q=>el.querySelector(q).getBoundingClientRect();
          const img=rect('.chat-image-stage img'),dock=rect('.viewer-dock'),header=rect('header');
          return [img.bottom<=dock.top+.5,img.top>=header.bottom-.5,dock.right<=el.clientWidth,rect('.chat-image-actions').right<=el.clientWidth,img.width>85,img.height>45];
        });
        assert.ok(lens.every(Boolean),JSON.stringify(lens));
      };
      await geometry(d);
      await page.screenshot({path:'tests/results/viewer-main.png'});
      await b('Выбрать масштаб').click();await key('ArrowDown');await key('Enter');
      await d.getByRole('button',{name:'50%',exact:true}).waitFor();
      assert.equal(await d.locator('.chat-image-stage img').evaluate(i=>i.width),730);
      await b('50%').click();
      await b('Развернуть').click();assert.ok(!await d.locator('.viewer-dock').isVisible());
      await key('Escape');await geometry(d);
      const copy=async()=>{
        await d.evaluate(el=>el.ownerDocument.defaultView.top.__viewerTestPng=null);
        await key('Control+c');await page.waitForFunction(()=>window.__viewerTestPng!=null);
        return copiedImagePixels(page);
      };
      const initial=await copy();
      assert.deepEqual(initial.size,[1460,812]);assert.deepEqual(initial.corner,[178,216,222,255]);
      const ink=d.locator('.chat-image-ink');
      await b('Разметка').click();await ink.click();
      const annotated=await copy();assert.equal(annotated.center[0],255);
      await b('Стереть').click();await ink.click();
      assert.deepEqual(await copy(),initial);
      await key('Control+z');assert.deepEqual(await copy(),annotated);
      await b('Готово').click();
      await b('Открыть').click();await d.getByRole('menuitem',{name:'Открыть оригинал'}).click();
      assert.deepEqual(await copy(),initial);await key('Escape');
      assert.deepEqual(await copy(),annotated);await key('Control+z');
      await b('Комментировать').click();
      const note=d.getByPlaceholder('Текст заметки');await note.fill('private-note <i>not markup</i>');
      await ink.click();assert.equal(await d.locator('.viewer-pin').count(),1);
      await b('Готово').click();
      assert.deepEqual(await copy(),initial);
      await d.locator('.viewer-pin').click();assert.ok((await note.inputValue()).includes('private-note'));
      await b('Удалить').click();await b('Готово').click();
      assert.equal(await d.locator('.viewer-pin').count(),0);
      await b('Удалить фон').click();await b('Применить').click();
      const matte=await copy();assert.equal(matte.corner[3],0);
      assert.deepEqual(matte.center,initial.center);await b('Вернуть фон').click();
      assert.deepEqual(await copy(),initial);await b('Готово').click();
      await b('Изменить размер').click();
      const width=d.getByRole('spinbutton',{name:'Ширина'});
      await width.fill('99999');await b('Скачать PNG').click();
      await d.getByRole('status').getByText(/8192/).waitFor();
      await width.fill('730');
      const [dl]=await Promise.all([page.waitForEvent('download'),b('Скачать PNG').click()]);
      const png=fs.readFileSync(await dl.path());assert.equal(png.readUInt32BE(16),730);assert.equal(png.readUInt32BE(20),406);
      await b('Готово').click();
      const [originalDl]=await Promise.all([page.waitForEvent('download'),b('Скачать').click()]);
      assert.ok(fs.readFileSync(await originalDl.path()).equals(art));
      await page.setViewportSize({width:365,height:570});await geometry(d);
      await page.screenshot({path:'tests/results/viewer-narrow.png'});
      await b('Комментировать').click();await note.fill('private-note-only');
      await key('Enter');assert.equal(await d.locator('.viewer-pin').count(),1);
      await key('Escape');await geometry(d);
      assert.ok(!JSON.stringify(requests).includes('private-note'));

      await b('Закрыть').click();await d.waitFor({state:'detached'});
      await page.setViewportSize({width:1440,height:1000});
      // Video has a separate viewer. Reopening the photo must not restore edits or local notes.
      await page.getByRole('button',{name:'Открыть вложение: draft.png'}).click();
      await d.locator('img').waitFor();
      assert.equal(await d.locator('.viewer-pin').count(),0);
      assert.deepEqual(await copy(),initial);
      await b('Закрыть').click();await d.waitFor({state:'detached'});
      await page.locator('#fileAttachInput').setInputFiles({name:'clip.webm',mimeType:'video/webm',buffer:sampleVideo});
      await page.getByRole('button',{name:'Открыть вложение: clip.webm'}).click();
      const video=page.getByRole('dialog',{name:'clip.webm'});
      await video.locator('video').evaluate(v=>v.play());
      assert.equal(await video.locator('.viewer-dock').count(),0);
      await video.getByRole('button',{name:'Закрыть'}).click();
      await page.locator('#openUltraCodeBtn').click();
      const f=page.frameLocator('#ultraFrame');
      await f.locator('#btnModelMenu').click();
      await f.locator('#modelOptionsList [data-id="gpt-6.2-sol"]').click();
      const inner=await openDraft(f,'#attachFileInput');
      await geometry(inner);
      await page.screenshot({path:'tests/results/viewer-ultra.png'});
      await inner.getByRole('button',{name:'Закрыть'}).click();
      await f.locator('#promptInput').fill('Отредактируй изображение');
      await f.locator('#promptInput').press('Enter');
      await f.locator('.chat-msg-assistant .chat-image-preview').click();
      await verifyImageMarkup(page,inner);
      await key('Escape');await inner.waitFor({state:'detached'});
      await page.locator('#ultraBackBtn').waitFor({state:'visible'});
      assert.ok(!JSON.stringify(requests).includes('private-note'));
      assert.deepEqual(errors.filter(s=>s.startsWith('pageerror:')),[]);
      console.log('PASS photo viewer: main and UltraCode composer, UltraCode message; video; original, copy, eraser, undo, temporary notes, solid matte, resize, keyboard, 365px');return;
    }
if(process.env.TEST_ULTRA_OPENCODE){await require('./opencode-ui.cjs')({page,errors,requests});return;}
    if(process.env.TEST_BROWSER_PREVIEW){
      let visits=0;
      const preview=require('node:http').createServer((req,res)=>{
        if(req.url==='/two')visits++;
        res.writeHead(200,{'Content-Type':'text/html','Cache-Control':'no-store'});
        res.end('<h1>'+req.url+'</h1>');
      });
      await new Promise(resolve=>preview.listen(0,'127.0.0.1',resolve));
      try{
        const base='127.0.0.1:'+preview.address().port;
        for(const ultra of [false,true]){
          const doc=ultra?page.frameLocator('#ultraFrame'):page;
          if(ultra){
            await page.locator('#openUltraCodeBtn').click();
            await doc.locator('#handleWorkspaceBar').press('Enter');
            await doc.locator('[data-ws=browser]').click();
          }else{
            await page.locator('#workbenchToggleBtn').click();
            await page.locator('.workbench-home button').filter({hasText:/Browser|Браузер/}).click();
          }
          const toolbar=doc.locator('.workbench-browser-toolbar'),input=toolbar.locator('input'),buttons=toolbar.locator('button'),frame=doc.frameLocator('.workbench-browser-surface iframe');
          const go=async path=>{await input.fill(base+path);await input.press('Enter');assert.equal(await input.inputValue(),'http://'+base+path);await frame.getByText(path,{exact:true}).waitFor({timeout:4000})};
          await go('/one');await go('/two');
          await buttons.nth(0).click();await frame.getByText('/one',{exact:true}).waitFor();
          await buttons.nth(1).click();await frame.getByText('/two',{exact:true}).waitFor();
          const before=visits;
          await buttons.nth(2).click();for(let i=0;i<60&&visits===before;i++)await page.waitForTimeout(30);
          assert(visits>before);
          const surface=doc.locator('.workbench-browser-surface');
          const bounds=await surface.boundingBox();console.log({ultra,bounds});assert(bounds.width>180&&bounds.height>90);
          await input.fill('not a valid address');await input.press('Enter');
          await toolbar.locator('.workbench-error').waitFor({timeout:2000});
          await input.press('Escape');assert.equal(await input.inputValue(),'http://'+base+'/two');
          await page.screenshot({path:require('path').join(__dirname,'results',ultra?'ultra-browser.png':'stock-browser.png')});
          await doc.locator(ultra?'#btnWsCloseActiveTab':'.workbench-tab [aria-selected=true]+button').click();
          if(!ultra)await page.locator('#workbenchToggleBtn').click();
          await toolbar.waitFor({state:'hidden'});
        }
        assert.deepEqual(errors.filter(x=>x.startsWith('pageerror:')),[]);
        console.log('PASS embedded browser fallback: stock and UltraCode.');
      }finally{preview.close()}
      return;
    }
    if(process.env.TEST_ULTRA_WAKE){
    const healthy=async()=>page.waitForFunction(()=>window.__dictatorCanRestore?.()===true,null,{timeout:5500});
    const safe=()=>page.evaluate(()=>window.__dictatorCanRestore());
    await healthy();
    let release,observed;
    const pending=new Promise(resolve=>release=resolve),started=new Promise(resolve=>observed=resolve);
    await page.route('**/api/state',async r=>{observed();await pending;await r.continue();},{times:1});
    await page.evaluate(()=>{window.testQueueSave()});
    await started;
    assert.equal(await safe(),false);
    release();
    await healthy();
    await page.locator('#promptInput').fill('Main draft');
    assert.equal(await safe(),false);
    await page.locator('#promptInput').fill('');
    await healthy();
    await page.locator('#openUltraCodeBtn').click();
    const f=page.frameLocator('#ultraFrame');
    await f.locator('#promptInput').waitFor();
    await healthy();
    await f.locator('#promptInput').fill('Ultra draft');
    assert.equal(await safe(),false);
    await f.locator('#promptInput').fill('');
    await healthy();
    await page.evaluate(()=>window.dictatorWorkbench.add('notes'));
    assert.equal(await safe(),false);
    console.log('PASS production UI recovery guard: clean view, main and UltraCode drafts, workbench');
    return;
  }
if(process.env.TEST_REMINDERS){await require('./reminder-test.cjs')({page,assert,errors,getState:()=>stateData,setState:v=>{stateData=v}});return;}
if(process.env.TEST_APP_OPEN){await require('./app-open.cjs')({page,assert,errors});return;}
if(process.env.TEST_ULTRA_STOP){
    page.setDefaultTimeout(7500);
    page.on('pageerror',err=>console.log(err.stack.slice(0,320)));
    await context.grantPermissions(['clipboard-read','clipboard-write']);
    await page.evaluate(()=>{
      const k={id:'stoptest',provider:'openai',customModel:'gpt-6.2-sol',secret:'sk-'.padEnd(55,'z'),label:'fixture',validation:{status:'connected',models:['gpt-6.2-sol']}};
      window.testUltraState.keys=[k];window.testUltraState.activeKeyId=k.id;
      const request=DictatorHost.ultraChat;
      window.stopSignals=[];
      DictatorHost.ultraChat=args=>{
        const text=args.messages.at(-1).content;
        window.stopSignals.push({text,signal:args.signal});
        if(text==='runtime fixture'){
          const state=window.testUltraState;
          state.keys.push({id:'stop-sub',subscription:'openai',provider:'openai-subscription',secret:'@dictator-vault'});
          state.directSubscriptions={openai:{connected:true}};
          return request({...args,keyId:'stop-sub',model:'gpt-6.3-astra',mode:'Agent',workspace:'C:\\UltraCode-test'});
        }
        return request(args);
      };
    });
    let unblockAsk;const blocked=new Promise(resolve=>{unblockAsk=resolve});
    await page.route('**/api/proxy',async r=>{
      if(r.request().postDataJSON().bodyText?.includes('pause fixture')&&!r.request().postDataJSON().bodyText?.includes('queued fixture')){
        await blocked;await r.abort().catch(()=>{});return;
      }
      await r.continue();
    });
    const nativeStops=[];
    await page.route('**/api/runtime/*',async r=>{
      const req=r.request(),url=new URL(req.url());
      if(url.pathname.endsWith('start'))return r.fulfill({json:{ok:true,id:'stop-scope'}});
      if(url.pathname.endsWith('poll'))return r.fulfill({json:{ok:true,status:'running',text:'Preserved partial answer'}});
      if(url.pathname.endsWith('stop'))nativeStops.push(req.postDataJSON().id);
      await r.fulfill({json:{ok:true}});
    });
    await page.locator('#openUltraCodeBtn').click();
    const f=page.frameLocator('#ultraFrame'),el=sel=>f.locator(sel),send=el('#btnSend'),input=el('#promptInput');
    await el('#btnModelMenu').click();await el('#modelOptionsList [data-id="gpt-6.2-sol"]').first().click();
    await input.fill('pause fixture');await send.click();
    await page.waitForFunction(()=>window.stopSignals.length===1);
    assert.equal(await send.getAttribute('aria-label'),'Остановить');
    await input.fill('queued fixture');await input.press('Enter');
    await el('#chatMessages').getByText('В очереди',{exact:true}).waitFor();
    await input.fill('draft retained');
    await send.click();
    await el('#chatMessages').getByText('Остановлено',{exact:true}).waitFor();
    await el('#chatMessages').getByText('I can see the image.',{exact:true}).waitFor();
    unblockAsk();
    assert.equal(await input.inputValue(),'draft retained');
    assert.deepEqual(await page.evaluate(()=>window.stopSignals.map(t=>t.signal.aborted)),[true,false]);
    assert.equal(await send.getAttribute('aria-label'),'Отправить');
    for(const cls of ['user','assistant']){
      const body=el('#chatMessages .chat-msg-'+cls+' .assistant-body').last();
      const bounds=await body.boundingBox();
      await page.mouse.move(bounds.x+1,bounds.y+bounds.height/2);
      await page.mouse.down();await page.mouse.move(bounds.x+Math.min(bounds.width-2,85),bounds.y+bounds.height/2,{steps:5});await page.mouse.up();
      assert(await body.evaluate(n=>n.ownerDocument.getSelection().toString().length>0),'pointer selection '+cls);
      await body.press('Control+a');await page.keyboard.press('Control+c');
      const text=await body.innerText();
      await page.waitForFunction(async v=>(await navigator.clipboard.readText())===v,text);
    }
    await input.fill('runtime fixture');await send.click();
    await el('#chatMessages').getByText('Preserved partial answer',{exact:true}).waitFor();
    await send.screenshot({path:'tests/results/uc-stop.png'});
    await send.click();
    await el('#chatMessages .assistant-body').filter({hasText:/Preserved partial answer\s+Остановлено/}).waitFor();
    assert.deepEqual(nativeStops,['stop-scope']);
    assert.equal(await send.getAttribute('aria-label'),'Отправить');
    assert.deepEqual(errors,[]);
    console.log('PASS composer stop, isolated queue, retained draft, drag and keyboard copy, agent runtime abort, partial preservation');
    return;
  }
  if(process.env.TEST_ULTRA_LOCALE){
    page.setDefaultTimeout(7500);
    page.on('pageerror',err=>console.log(err.stack.slice(0,320)));
    const f=page.frameLocator('#ultraFrame'),loc=sel=>f.locator(sel);
    const open=async()=>{if(!await page.locator('#ultraBackBtn').isVisible())await page.locator('#openUltraCodeBtn').click();};
    const setMain=async lang=>{
      await page.evaluate(()=>DictatorHost.openSettings('general'));
      await page.locator(lang==='en'?'#langEnBtn':'#langRuBtn').click();
      await page.locator('#saveSettingsBtn').click();await page.locator('#settingsModal').waitFor({state:'hidden'});
    };
    await page.evaluate(()=>{
      const k={id:'locale-slider',provider:'openai',customModel:'gpt-6.2-sol',secret:'sk-'.padEnd(55,'z'),label:'fixture',validation:{status:'connected',models:['gpt-6.2-sol']}};
      window.testUltraState.keys=[k];window.testUltraState.activeKeyId=k.id;window.testUltraState.activeModel=k.customModel;
    });
    await setMain('en');await open();
    await loc('html[lang=en]').waitFor();
    assert.equal(await loc('#btnSearchToggle').getAttribute('title'),'Search chats');
    assert.equal(await loc('#promptInput').getAttribute('aria-label'),'Message');
    assert.equal(await loc('#projGitHubLabel').textContent(),'GitHub repository');
    assert.equal(await page.locator('#accountNameLabel').textContent(),'Guest');
    assert.equal(await page.locator('#winMinBtn').getAttribute('title'),'Minimize');
    assert.match(await loc('#reasoningTrack').getAttribute('aria-valuetext'),/^(Low|High|Medium|Max|Extra High)$/);
    await loc('#btnOpenSettings').click();
    assert.equal(await loc('[data-stab="workspace"]').innerText(),'Workspace');
    await loc('[data-stab="subscriptions"]').click();
    await loc('#providerAccountsList').getByText('Sign in with Dictator').first().waitFor();
    await loc('[data-stab="appearance"]').click();
    await loc('.opt-lang[data-val="ru"]').click();
    assert.equal(await page.locator('html').getAttribute('lang'),'ru');
    assert.equal(await loc('[data-stab="workspace"]').innerText(),'Рабочая область');
    assert.equal(await loc('#projGitHubLabel').textContent(),'Репозиторий GitHub');
    assert.equal(await page.locator('#accountNameLabel').textContent(),'Гость');
    assert.match(await loc('#reasoningTrack').getAttribute('aria-valuetext'),/^(Низкий|Средний|Высокий|Очень высокий|Максимальный)$/);
    await loc('#btnCloseSettings').click();await loc('#settingsModal').waitFor({state:'hidden'});
    await loc('#promptInput').fill('Save');
    await page.locator('#ultraBackBtn').click();await setMain('en');await open();
    assert.equal(await loc('#promptInput').inputValue(),'Save');
    assert.equal(await loc('#btnSearchToggle').getAttribute('title'),'Search chats');
    await loc('#btnApiKeys').click();
    await page.waitForTimeout(600);await page.screenshot({path:'tests/results/uc-keys-en.png'});
    await loc('#btnOpenSettings').click();
    const saved=page.waitForRequest(r=>r.url().endsWith('/api/state')&&r.method()==='POST'&&r.postDataJSON().prefs.lang==='ru');
    await loc('.opt-lang[data-val="ru"]').click();await saved;
    await page.reload();await page.waitForFunction(()=>!document.getElementById('appSplash'));await open();
    await loc('html[lang=ru]').waitFor();
    assert.equal(await loc('#btnSearchToggle').getAttribute('title'),'Поиск по чатам');
    await loc('#btnApiKeys').click();
    await page.waitForTimeout(600);await page.screenshot({path:'tests/results/uc-keys-ru.png'});
    assert.deepEqual(errors,[]);
    console.log('PASS initial language, both directions, toolbar hints, draft, subscriptions, settings and reload');
    return;
  }
  if(process.env.TEST_ULTRA_WORKSPACE){
    page.setDefaultTimeout(5600);
    page.on('pageerror',err=>console.log(err.stack.slice(0,320)));
    await page.route('**/*',route=>new URL(route.request().url()).hostname==='127.0.0.1'?route.continue():route.abort());
    await page.evaluate(()=>{
      const fixture=(id,provider,model,prefix)=>({id,provider,customModel:model,secret:prefix.padEnd(55,'z'),label:'fixture',
        validation:{status:'connected',models:[model]}});
      window.testUltraState.keys=[fixture('private-test','openai','gpt-6.2-sol','sk-'),
        fixture('private-test-2','anthropic','claude-sonnet-5-5','sk-ant-')];
      window.testUltraState.activeKeyId='private-test';
    });
    const f=page.frameLocator('#ultraFrame'),loc=sel=>f.locator(sel);
    const open=async()=>{if(!await page.locator('#ultraBackBtn').isVisible())await page.locator('#openUltraCodeBtn').click();await loc('#promptInput').waitFor()};
    const settings=async()=>{await loc('#btnOpenSettings').click();await loc('[data-stab="workspace"]').click()};
    const close=async()=>{await loc('#btnCloseSettings').click();await loc('#settingsModal').waitFor({state:'hidden'})};
    const prompt=loc('#promptInput'),panel=loc('#ucAskPanel');
    const sent=()=>requests.filter(r=>/\/(responses|messages)$/.test(r.path));
    await open();
    assert.equal(await loc('#ucOpenCompare').count(),0);
    await settings();await loc('#ucToggleCompare').click();await loc('#ucToggleReview').click();
    await loc('#ucSlot1').click();
    const modelIndex=await loc('#ucPresetModel').evaluate(el=>Array.from(el.options).findIndex(opt=>opt.text.includes('gpt-6.2-sol')));
    assert.ok(modelIndex>0);await loc('#ucPresetModel').selectOption({index:modelIndex});
    await loc('#ucPresetApply').click();
    await loc('#ucPresetExport').click();
    const exported=await loc('#ucAskJson').inputValue(),decoded=JSON.parse(exported);
    assert.ok(!/private-test|secret|keys?|sk-|legacy|Question|model|path/i.test(exported),exported);
    assert.equal(decoded.style.palette,'ocean');
    await loc('#ucAskClose').click();
    await loc('#ucSlot2').click();await loc('#ucPresetImport').click();
    for(const style of [{...decoded.style,path:'C:/Private'},{...decoded.style,accent:'bad'},{...decoded.style,showSlider:'true'}]){
      await loc('#ucAskJson').fill(JSON.stringify({...decoded,style}));
      assert.ok(await loc('#ucImportStyle').isDisabled());
    }
    await loc('#ucAskJson').fill(exported);await loc('#ucImportStyle').click();
    await loc('#ucSlot1').click();await loc('#ucPresetApply').click();
    await close();
    await prompt.fill('Same test <i>question</i>');await loc('#ucOpenCompare').click();
    assert.equal(sent().length,0);
    assert.equal(await panel.locator('i').count(),0);
    await loc('#ucCompareSend').click();await loc('#ucInsert1').waitFor();
    await loc('#ucInsert0').waitFor();assert.equal(sent().length,2);
    for(const {payload} of sent()){
      assert.equal((payload.input||payload.messages).length,1);
      assert.ok(!JSON.stringify(payload).includes('themes'));
      assert.ok(JSON.stringify(payload).includes('Same test'));
    }
    await loc('#ucInsert1').click();
    assert.ok((await prompt.inputValue()).includes('Claude received it.'));
    assert.equal(sent().length,2);
    await prompt.fill('First unique draft');await prompt.press('Enter');await panel.waitFor();
    assert.equal(sent().length,2);
    await loc('#ucAskClose').click();assert.equal(await prompt.inputValue(),'First unique draft');
    await loc('#btnSend').click();await loc('#ucReviewedSend').click();
    await loc('#chatMessages').getByText('I can see the image.',{exact:false}).first().waitFor();
    assert.equal(sent().length,3);
    await prompt.fill('Second text');
    await loc('#attachFileInput').setInputFiles([
      {name:'include.txt',mimeType:'text/plain',buffer:Buffer.from('FILE_YES')},
      {name:'omit.txt',mimeType:'text/plain',buffer:Buffer.from('FILE_NO')}]);
    await loc('#ucOpenReview').click();
    assert.ok((await panel.textContent()).includes('FILE_NO'));
    await loc('#ucUseHistory').uncheck();await loc('#ucUseFile1').uncheck();
    await loc('#ucReviewedSend').click();
    await loc('#chatView').getByText('I can see the image.',{exact:false}).nth(1).waitFor();
    assert.equal(sent().length,4);
    const last=sent().at(-1).payload;
    assert.equal(last.input.length,1);assert.ok(last.instructions.includes('[[agent-task]]'));
    assert.match(JSON.stringify(last),/FILE_YES/);assert.doesNotMatch(JSON.stringify(last),/FILE_NO|First unique draft/);
    const chats=await page.evaluate(()=>DictatorHost.ultraReadHistory().chats);
    assert.match(JSON.stringify(chats),/First unique draft/);
    assert.doesNotMatch(JSON.stringify(chats),/FILE_NO|Same test/);
    await prompt.fill('Original');await loc('#ucOpenReview').click();
    await prompt.evaluate(el=>el.value='Changed');
    await loc('#ucReviewedSend').click();assert.equal(sent().length,4);
    await page.evaluate(()=>{window.testQueueSave();return window.testSaveDone});
    await page.reload();await page.waitForFunction(()=>!document.getElementById('appSplash'));await open();
    await loc('#ucOpenReview').waitFor();await loc('#ucOpenCompare').waitFor();
    await settings();assert.equal(await loc('#ucSlot1').getAttribute('aria-pressed'),'true');
    assert.equal(await loc('#ucPresetModel').inputValue(),String(modelIndex));
    await loc('[data-stab="appearance"]').click();
    await loc('.opt-lang[data-val="en"]').click();
    await loc('[data-stab="workspace"]').click();
    assert.equal(await loc('#ucSlot0').innerText(),'Focus');
    await close();
    assert.equal(await loc('#ucOpenReview').innerText(),'What will the model see?');
    await prompt.fill('Save');await loc('#ucOpenCompare').click();
    assert.equal(await panel.locator('details pre').first().textContent(),'Save');
    await page.evaluate(()=>window.testUltraState.keys=window.testUltraState.keys.filter(k=>k.provider!=='anthropic'));
    await loc('#ucCompareSend').click();await loc('#ucInsert0').waitFor();
    assert.equal(await loc('#ucInsert1').count(),0);
    assert.ok((await panel.textContent()).includes('No reply.'));
    assert.equal(sent().length,5);
    assert.equal(sent().at(-1).payload.model,'gpt-6.2-sol');
    assert.equal(await prompt.inputValue(),'Save');
    assert.deepEqual(errors.filter(e=>e.startsWith('pageerror:')),[]);
    console.log('UltraCode workspace: comparison, review, files, exclusions, history, stale draft, preset validation and persistence PASS');return;
  }
  if(process.env.TEST_COMPACT_ASK){
    page.setDefaultTimeout(7500);
    page.on('pageerror',err=>console.log(err.stack.slice(0,320)));
    await page.evaluate(()=>{
      const k={id:'compact',provider:'openai',customModel:'gpt-6.2-sol',secret:'sk-'.padEnd(55,'z'),label:'fixture',validation:{status:'connected',models:['gpt-6.2-sol']}};
      window.testUltraState.keys=[k];window.testUltraState.activeKeyId=k.id;
    });
    const text='Stable exact instructions: keep all punctuation.\n'+('Use the existing project file. Keep the original format.\n').repeat(70);
    const json='\x60\x60\x60json\n[\n'+Array.from({length:100},()=>String.raw`    { "id": 900719925474099300, "id": 3.40e+50, "name": "  A   B \"  " }`).join(',\n')+'\n]\n\x60\x60\x60';
    const history=['First user instruction',text,'Please repeat',text,'JSON now',json,'code','def x():\n    return 42\n'.repeat(60),'recent',text,'recent2',json,'recent3','confirmed','Current user message'].map((content,i)=>({role:i%2?'assistant':'user',content}));
    const system='Global rule\nProject fixture\nDo not change';
    const send=async(ultra,hist=history,mode='Ask')=>{
      const start=requests.length;
      await page.evaluate(async({ultra,messages,system,mode})=>{
        const state=window.testUltraState,key=state.keys.find(k=>k.id==='compact'),model='gpt-6.2-sol';
        const original=JSON.stringify(messages);
        if(ultra)await DictatorHost.ultraChat({keyId:key.id,model,mode,messages,system,imageRequested:false});
        else await window.testEffort.callLLM(key,model,messages,new AbortController().signal,{mode,rawSystem:system,imageRequested:false});
        if(original!==JSON.stringify(messages))throw Error('stored history mutated');
      },{ultra,messages:hist,system,mode});
      const sent=requests.slice(start).filter(r=>r.path.endsWith('/responses'));
      assert.equal(sent.length,1);
      return sent[0].payload;
    };
    const before=[await send(false),await send(true)];
    const miniature=['Parse fixture',json,'Preserve original layout here',json,'Current user message'].map((content,i)=>({role:i%2?'assistant':'user',content}));
    const smallBefore=[await send(false,miniature),await send(true,miniature)];
    await openSystemPrompt(page);
    const input=page.locator('#compactAskInput');
    assert(!await input.isChecked());
    await input.check();
    await input.locator('..').screenshot({path:'tests/results/compact-ask.png'});
    const saved=page.waitForRequest(r=>r.url().endsWith('/api/state')&&r.method()==='POST'&&r.postDataJSON().prefs.compactAskHistory===true);
    await page.locator('#saveSettingsBtn').click();await saved;
    await page.locator('#settingsModal').waitFor({state:'hidden'});
    await page.reload();await page.waitForFunction(()=>!document.getElementById('appSplash'));
    await openSystemPrompt(page);assert(await input.isChecked());
    await page.keyboard.press('Escape');await page.locator('#settingsModal').waitFor({state:'hidden'});
    for(const ultra of [false,true]){
      const raw=before[+ultra],after=await send(ultra);
      assert.equal(raw.instructions,system);assert.equal(after.instructions,raw.instructions);
      assert.equal(raw.input.length,history.length);assert.equal(after.input.length,history.length);
      for(const [i,m] of history.entries()){
        assert.equal(raw.input[i].content[0].text,m.content);
        if(i!==3&&i!==5)assert.deepEqual(after.input[i],raw.input[i]);
      }
      assert.match(after.input[3].content[0].text,/Exact repeat of assistant reply #1/);
      const packed=after.input[5].content[0].text;
      assert(packed.includes('900719925474099300,"id":3.40e+50'));assert(packed.includes('  A   B '));
      const bytes=x=>Buffer.byteLength(JSON.stringify(x));
      assert(bytes(after)<bytes(raw));
      console.log('PASS',ultra?'UltraCode':'stock','15-message request bytes',bytes(raw),'->',bytes(after));
      const small=await send(ultra,miniature);
      const full=smallBefore[+ultra];
      assert.equal(full.input[1].content[0].text,json);
      assert.equal(small.input[1].content[0].text,packed);
      for(const i of [0,2,3,4])assert.equal(small.input[i].content[0].text,miniature[i].content);
      assert(bytes(small)<bytes(full));
      console.log('PASS',ultra?'UltraCode':'stock','5-message JSON bytes',bytes(full),'->',bytes(small));
      const plain=['First','Noted.','More details','Keep this exact.','Current user message'].map((content,i)=>({role:i%2?'assistant':'user',content}));
      assert.deepEqual((await send(ultra,plain)).input.map(m=>m.content[0].text),plain.map(m=>m.content));
      const consecutive=miniature.map((m,i)=>i===3?{role:'user',content:'Follow-up'}:m);
      assert.equal((await send(ultra,consecutive)).input[1].content[0].text,json);
      const short=await send(ultra,history.slice(0,7));
      assert.deepEqual(short.input,raw.input.slice(0,7));
      const guarded=history.map((m,i)=>i===1?{...m,tool_calls:[{id:'safe-fixture'}]}:m);
      assert.deepEqual((await send(ultra,guarded)).input,raw.input);
      const image = await page.evaluate(()=>document.createElement('canvas').toDataURL());
      const media=history.map((m,i)=>i===1||i===14?{...m,[ultra||i===1?'images':'attachments']:[{kind:'image',name:'test.png',dataUrl:image}]}:m);
      const multimodal=await send(ultra,media);
      for(const i of [1,14])assert.equal(multimodal.input[i].content[1].image_url,image);
      assert.equal(multimodal.input[3].content[0].text,text);
      const pending=history.map((m,i)=>i===1?{...m,pending:'running'}:m);
      assert.deepEqual((await send(ultra,pending)).input,raw.input);
      const malformed=history.map((m,i)=>i===5?{...m,content:json.replace('900719925474099300','invalid')}:m);
      assert.equal((await send(ultra,malformed)).input[5].content[0].text,malformed[5].content);
    }
    assert.deepEqual((await send(false,history,'Plan')).input,before[0].input);
    assert.deepEqual(errors,[]);
    await page.evaluate(hist=>{
      const state=window.testUltraState;
      DictatorHost.selectModel('compact','gpt-6.2-sol');
      state.modeIdx=2;
      state.systemPrompt='Keep this instruction';
      const chat=state.chats.find(c=>c.id===state.activeChatId);
      chat.messages=hist;chat.keyId='compact';chat.model='gpt-6.2-sol';
    },history.slice(0,-1));
    await page.locator('#promptInput').fill('Current user message');
    const captured=page.waitForRequest(r=>r.url().endsWith('/api/proxy')&&r.postDataJSON().url.endsWith('/responses'));
    await page.locator('#sendBtn').click();
    const actual=JSON.parse((await captured).postDataJSON().bodyText);
    assert.match(actual.instructions,/Keep this instruction/);
    assert.match(actual.input[3].content[0].text,/Exact repeat/);
    assert.equal(actual.input.at(-1).content[0].text,'Current user message');
    console.log('PASS current and prior attachments, pending guard, real stock send button');
    console.log('PASS opt-in, reload, exact repeats, JSON lexical integrity, user/recent/code, tool guard, no extra requests');
    return;
  }
  if(process.env.TEST_CODE_RAIN){
 page.setDefaultTimeout(7500);
 const f=page.frameLocator('#ultraFrame'),loc=sel=>f.locator(sel),canvas=loc('#codeRain');
 const enter=async()=>{if(!await page.locator('#ultraBackBtn').isVisible())await page.locator('#openUltraCodeBtn').click()};
 await enter();await loc('#btnOpenSettings').click();
 await loc('.opt-palette[data-val=dark]').click();await loc('.opt-scene[data-val=rain]').click();
 await loc('#settingsModal>div').screenshot({path:'tests/results/uc-rain-style.png'});
 await loc('#btnCloseSettings').click();await loc('#settingsModal').waitFor({state:'hidden'});
 for(const [width,height]of [[990,740],[490,720],[1920,1080]]){
   await page.setViewportSize({width,height});await page.waitForTimeout(420);
   const report=await canvas.evaluate(e=>{
    const r=e.getBoundingClientRect(),ctx=e.getContext('2d'),a=ctx.getImageData(0,0,e.width,e.height).data;
    let edge=0,center=0,bright=0;
    for(let i=3;i<a.length;i+=4){
     const x=((i>>2)%e.width)/e.width,y=Math.floor((i>>2)/e.width)/e.height;
     if(x>.4&&x<.6&&y>.4&&y<.6)center+=a[i];
     if(x<.1||x>.9)edge+=a[i];
     if(a[i]>40)bright++;
    }
    return {w:r.width,h:r.height,iw:innerWidth,ih:innerHeight,pixels:e.width*e.height,edge,center,bright,hit:getComputedStyle(e).pointerEvents};
   });
   console.log(width,report);
   assert.equal(report.w,report.iw);assert.equal(report.h,report.ih);assert(report.pixels<=10010000&&report.bright>120&&report.edge>report.center*20);assert.equal(report.hit,'none');
   await page.screenshot({path:'tests/results/uc-rain-'+width+'.png'});
 }
 const sample=()=>canvas.evaluate(c=>c.toDataURL().slice(-8000));
 const before=await sample();await page.waitForTimeout(260);assert.notEqual(before,await sample());
 await page.emulateMedia({reducedMotion:'reduce'});await loc('html.motion-off').waitFor();await page.waitForTimeout(200);
 const still=await sample();await page.waitForTimeout(320);assert.equal(still,await sample());
 await page.reload();await page.waitForFunction(()=>!document.getElementById('appSplash'));await enter();await canvas.waitFor();
 assert.equal(await loc('html').getAttribute('data-scene'),'rain');
 await loc('#btnOpenSettings').click();await loc('.opt-palette[data-val=ocean]').click();
 assert.equal(await loc('html').getAttribute('data-scene'),'rain');await loc('.opt-scene[data-val=eye]').click();
 assert(!await canvas.isVisible());assert(await loc('#eyeRaster').isVisible());
 assert.deepEqual(errors.filter(x=>x.startsWith('pageerror:')),[]);
 console.log('PASS Code Rain viewport, motion, contrast, reduced motion, persistence and Crimson Eye return');
 return;
}
  if(process.env.TEST_APPEARANCE){
 page.setDefaultTimeout(6000);
 page.on('pageerror',err=>console.log(err.stack.slice(0,320)));
 const f=page.frameLocator('#ultraFrame'),el=sel=>f.locator(sel);
 const enter=async()=>{
  if(!await page.locator('#ultraBackBtn').isVisible())await page.locator('#openUltraCodeBtn').click();
  await el('#btnOpenSettings').click();
 };
 await enter();
 assert.equal(await page.locator('#ultraShell').evaluate(n=>getComputedStyle(n).animationName),'uiShellIn');
 const tabs=await el('.stab').evaluateAll(nodes=>nodes.map(n=>n.dataset.stab));
 assert.deepEqual(tabs,['appearance','workspace','subscriptions','thought','about']);
 for(const id of [...tabs,'appearance']){
  await el('[data-stab="'+id+'"]').click();
  assert.equal(await el('.settings-section:visible').getAttribute('data-sgroup'),id);
  if(id==='workspace'){
   await el('#swMascots').press('Space');
   assert.equal(await el('#swMascots').getAttribute('aria-checked'),'false');
   assert(!await el('#mascotsContainer').isVisible());
  }
 }
 const choose=(cls,value)=>el('.opt-'+cls+'[data-val="'+value+'"]').click();
 const wide=[
  ['#settingsModal>div',0],['#modelPopover',0],['#drawerAgentsPane',0],['#drawerWorkspacePane',0],
  ['#projModelMenu',0],['#secModelPopover',0],['#composerShell',2],['#projComposerShell',2],
  ['#settingsBody .setting-row',12],['#btnOpenSettings',10],['.opt-scene[data-val="eye"]',10]
 ];
 for(const [mode,card,ctrl] of [['sharp',8,5],['balanced',16,10],['soft',24,14]]){
  await choose('radius',mode);
  await page.waitForTimeout(300);
  for(const [sel,type] of wide){
   const px=type===12?ctrl+2:type===10?ctrl:card+type;
   const node=el(sel).first();
   if(sel==='#secModelPopover'&&!await node.count())continue;
   assert.equal(await node.evaluate(n=>getComputedStyle(n).borderTopLeftRadius),px+'px',mode+' '+sel);
  }
  assert.equal(await el('.opt-radius.active').getAttribute('data-val'),mode);
 }
 await choose('accent','crimson');
 assert.equal(await el('.opt-accent.active').getAttribute('data-val'),'crimson');
 const colors=new Set();
 for(const palette of ['dark','light','ocean','forest','plum','copper']){
  await choose('palette',palette);
  assert.equal(await el('html').evaluate(n=>getComputedStyle(n).getPropertyValue('--accent').trim()),palette==='light'?'#a41129':'#ff737b');
  colors.add(await el('html').evaluate(n=>getComputedStyle(n).getPropertyValue('--bg-base')));
 }
 assert.equal(colors.size,6);
 for(const id of ['plain','mist','matrix','rain','eye']){
  await choose('scene',id);
  assert.equal(await el('html').getAttribute('data-scene'),id);
  assert.equal(await el('.opt-palette.active').getAttribute('data-val'),'copper');
  assert.equal(await el('#eyeRaster').isVisible(),id==='eye');
 }
 await choose('palette','dark');
 await page.waitForTimeout(300);await el('#settingsModal>div').screenshot({path:'tests/results/uc-style.png'});
 await el('#btnCloseSettings').click();
 await el('#settingsModal').waitFor({state:'hidden'});
 const sample=()=>el('#eyeRaster').evaluate(n=>n.toDataURL());
 await page.mouse.move(350,150);await page.waitForTimeout(300);
 const left=await sample();await page.mouse.move(890,175);await page.waitForTimeout(400);
 assert.notEqual(left===await sample(),true);
 const checkScene=async name=>{
   await page.waitForTimeout(300);
   const layout=await el('#eyeScene').evaluate(n=>{
    const rect=n.getBoundingClientRect(),home=n.ownerDocument.querySelector('#homeView');
    return [rect.left,rect.top,rect.width-innerWidth,rect.height-innerHeight,getComputedStyle(home).paddingTop];
   });
   assert.deepEqual(layout,[0,0,0,0,'0px']);
   assert(await el('#eyeRaster').evaluate(n=>n.width>=Math.min(n.clientWidth*devicePixelRatio,3200)));
   assert.equal(await el('#eyeScene').evaluate(n=>getComputedStyle(n).pointerEvents),'none');
   if(page.viewportSize().width<1024){
    const [menu,back,title,settings]=await Promise.all([el('#btnMobileMenu'),page.locator('#ultraBackBtn'),el('.uc-mobile-title'),el('#btnMobileSettings')].map(btn=>btn.boundingBox()));
    assert(menu.x+menu.width<=back.x && back.x+back.width<=title.x && title.x+title.width<=settings.x,'narrow title and back control must not overlap');
    await el('#btnMobileSettings').click({trial:true});
   }
   await page.screenshot({path:'tests/results/'+name+'.png'});
  };
  await checkScene('uc-eye');
  assert(await el('#eyePreview').evaluate(n=>n.getContext('2d').getImageData(180,72,1,1).data[3]>0));
  await el('#mainScroll').evaluate(n=>n.scrollTop=180);
  assert.equal(await el('#eyeScene').evaluate(n=>getComputedStyle(n).opacity),'1');
  await el('#mainScroll').evaluate(n=>n.scrollTop=0);
  for(const [width,height,name] of [[1920,1080,'uc-eye-wide'],[990,740,'uc-eye-window'],[490,720,'uc-eye-narrow']]){
   await page.setViewportSize({width,height});await checkScene(name);
  }
  await page.setViewportSize({width:1440,height:1000});
 await page.emulateMedia({reducedMotion:'reduce'});await page.waitForTimeout(300);assert.equal(await el('#settingsModal button').first().evaluate(n=>getComputedStyle(n).transitionDuration),'0s');
 const still=await sample();await page.mouse.move(420,145);await page.waitForTimeout(200);
 assert.equal(still===await sample(),true);
 await page.emulateMedia({reducedMotion:'no-preference'});
 await enter();await el('[data-preset="eco"]').click();await el('html.motion-off').waitFor();
 await page.waitForTimeout(700);
 await page.reload();await page.waitForFunction(()=>!document.getElementById('appSplash'));await enter();
 assert.equal(await el('html').getAttribute('data-scene'),'eye');
 assert.equal(await el('#swMascots').getAttribute('aria-checked'),'false');
 assert.equal(await el('.opt-motion.active').getAttribute('data-val'),'off');
 assert.equal(await el('.opt-radius.active').getAttribute('data-val'),'soft');
 assert.equal(await el('.opt-accent.active').getAttribute('data-val'),'crimson');
 await page.setViewportSize({width:490,height:680});
 await el('[data-stab="about"]').click();await el('#ucUpdateApp').waitFor();
 await el('[data-stab="appearance"]').click();
 assert(await el('#settingsBody').evaluate(n=>n.scrollWidth<=n.clientWidth+1));
 await el('.opt-accent[data-val="crimson"]').click({trial:true});
 assert(await el('.opt-accent').evaluateAll(nodes=>nodes.length===5&&nodes.every(n=>n.getBoundingClientRect().right<=innerWidth)));
 await el('.opt-accent[data-val="crimson"]').locator('..').screenshot({path:'tests/results/uc-red-narrow.png'});
 await page.setViewportSize({width:1250,height:820});await page.locator('#ultraBackBtn').click();await page.locator('#openUltraCodeBtn').waitFor();
 assert.equal(await page.locator('#appShellWrap').evaluate(n=>getComputedStyle(n).animationName),'uiShellIn');
 assert.deepEqual(errors,[]);
 console.log('PASS settings routing, keyboard switches, themes, scenes, cursor, reduced motion, eco, persistence and narrow layout');
 return;
}
if(process.env.TEST_API_KEYS){
  page.setDefaultTimeout(7500);
  const f=page.frameLocator('#ultraFrame');
  const open=async()=>{
    if(!await page.locator('#ultraBackBtn').isVisible())await page.locator('#openUltraCodeBtn').click();
    await f.locator('#btnApiKeys').click();
  };
  await open();
  const status=f.locator('#apiCheckStatus'),input=f.locator('#apiKeyInput');
  const fixture='synthetic-key-for-smoke-only';
  const seen=[];
  let responseStatus=401, writeFailed=false, payload={};
  await page.route('**/api/proxy', route=>{
    const p=route.request().postDataJSON();
    if(!p.headersText.includes(fixture)&&!p.url.endsWith('/api/tags'))return route.continue();
    seen.push(p);
    if(!responseStatus)return route.fulfill({json:{error:fixture}});
    return route.fulfill({json:{status:responseStatus,body:JSON.stringify(payload)}});
  });
  let overlap=null, overlapped=0;
  await page.route('**/api/state', async route=>{
    if(overlap && route.request().method()==='POST' && overlap(route.request().postDataJSON())) {
      overlap=null;
      // The key commit is blocked on this HTTP response. Queue a normal
      // save now, then release it; neither operation may lose the other's data.
      await page.evaluate(()=>window.testQueueSave());
      overlapped++;
    }
    if(writeFailed&&route.request().method()==='POST'&&route.request().postData().includes(fixture))
      return route.fulfill({json:{ok:false}});
    return route.continue();
  });
  const click=async()=>{
    await f.locator('#btnAddApiKey').click();
    await f.locator('#btnAddApiKey:enabled').waitFor();
    assert(!(await status.innerText()).includes(fixture));
  };
  const submit=async prov=>{
    await f.locator('[data-pid="'+prov+'"].prov-card').click();
    await input.fill(fixture);
    await click();
  };
  const saved=()=>stateData.keys.filter(k=>k.secret===fixture);
  assert(!/OpenCode Agent Key|HuggingFace Hub Token/.test(await f.locator('#apiKeysList').innerText()));
  await click();assert.equal(seen.length,0);
  for(responseStatus of [401,403,429,0,200]){
    payload=responseStatus===200?{}:{error:{message:fixture}};
    await submit('ChatGPT');
    assert.equal(saved().length,0);assert.doesNotMatch(await status.innerText(),/Verified|Проверено/);
  }
  writeFailed=true;payload={data:[{id:'gpt-6.3-astra'}]};
  await submit('ChatGPT');assert.equal(saved().length,0);assert.match(await status.innerText(),/сохранить/);
  writeFailed=false;
  overlap=body=>body.keys.some(k=>k.secret===fixture);
  for(const [provider,path,reply] of [
    ['OpenCode Zen','opencode.ai/console/api/v1/models',{opencode:{id:'opencode',models:{sample:{id:'sample'}}}}],
    ['ChatGPT','api.openai.com/v1/models'],['Claude','api.anthropic.com/v1/models?limit=100'],
    ['Grok','api.x.ai/v1/models'],['Gemini','generativelanguage.googleapis.com/v1beta/models?pageSize=100',{models:[{name:'models/gemini-4-neon'}]}],
    ['OpenRouter','openrouter.ai/api/v1/key',{data:{label:'fixture'}}],
    ['Cerebras','api.cerebras.ai/v1/models'],['DeepSeek','api.deepseek.com/v1/models']
  ]){
    payload=reply||{data:[{id:'sample'}]};
    await submit(provider);
    if(provider==='OpenCode Zen'){
      await page.evaluate(()=>window.testSaveDone);
      assert.equal(overlapped,1);
      assert.equal(saved().length,1);
    }
    assert.equal(seen.at(-1).method,'GET');
    assert.equal(seen.at(-1).url,'https://'+path);
    assert.equal(seen.at(-1).followRedirects,false);
    assert.match(await status.innerText(),/Verified|Проверено/);
  }
  assert.equal(saved().length,8);
  assert(!JSON.stringify(await page.evaluate(()=>DictatorHost.ultraKeyList())).includes(fixture));
  await f.locator('.prov-card[data-pid="Ollama"]').click();
  assert(await input.isDisabled());payload={models:[]};await click();
  assert.match(await status.innerText(),/Ollama/);assert(!seen.at(-1).headersText);
  await page.reload({waitUntil:'domcontentloaded'});
  await page.waitForFunction(()=>!document.getElementById('appSplash'));
  await open();
  assert.equal(await f.locator('#apiKeysList .del-key-btn').count(),9);
  assert(!(await f.locator('#apiKeysList').innerText()).includes(fixture));
  await page.evaluate(()=>{window.testUltraState.activeKeyId=DictatorHost.ultraKeyList()[1].id});
  overlap=body=>body.keys.filter(k=>k.secret===fixture).length===7;
  await f.locator('#apiKeysList .del-key-btn').nth(1).click();
  await f.locator('#apiCheckStatus').filter({hasText:'Удалено'}).waitFor();
  await page.evaluate(()=>window.testSaveDone);
  assert.equal(overlapped,2);
  assert.equal(saved().length,7);
  assert.equal(stateData.prefs.activeKeyId,'');
  const compact=f.locator('#ucApiKeyInput');
  await compact.evaluate((node,value)=>{
    node.value=value;
    node.dispatchEvent(new Event('input'));
    const select=document.querySelector('#ucApiKeyProvider');
    select.value='claude';select.dispatchEvent(new Event('change'));
  },fixture);
  assert.equal(await compact.inputValue(),'');
  assert.match(await f.locator('#ucApiKeyStatus').textContent(),/не проверен/);
  console.log('PASS compact provider reset and concurrent autosave during add/delete');
  console.log('PASS UltraCode 8 authenticated key endpoints, Ollama, rejection, throttling, malformed/network/write failure, masked reload and deletion');
  return;
}
if(process.env.TEST_BRANDS){
  page.setDefaultTimeout(7500);
  page.on('pageerror',err=>console.log(err.stack.slice(0,320)));
  await page.locator('#openUltraCodeBtn').click();
  const f=page.frameLocator('#ultraFrame');
  await f.locator('#btnApiKeys').click();
  const grid=f.locator('#providerCardsGrid');
  const actual=await grid.locator('.prov-card img').evaluateAll(async imgs=>Promise.all(imgs.map(async img=>{await img.decode();return img.dataset.brand})));
  console.log(actual,errors);
  if(actual.join()!=='openai,claude,gemini,grok,opencode,openrouter,cerebras,ollama,deepseek')throw Error('wrong artwork');
  await page.waitForTimeout(500);
  await grid.screenshot({path:'tests/results/brands.png'});
  await grid.locator('[data-pid="Cerebras"]').click();
  if(await f.locator('#apiProviderSelect').inputValue()!=='Cerebras')throw Error('wrong selection');
  await page.locator('#ultraBackBtn').click();
  await page.evaluate(()=>DictatorHost.openSettings('models'));
  await page.locator('#settingsOpenKeysBtn').click();
  if(await page.locator('#keyQuickProviders img.dictator-brand').count()!==6)throw Error('missing quick providers');
  await page.locator('#keyProviderBtn').click();
  await page.waitForTimeout(500);
  await page.locator('#keyProviderMenu').screenshot({path:'tests/results/brands-main.png'});
  console.log(await page.locator('#keyProviderMenu img').evaluateAll(set=>set.map(i=>i.dataset.brand)),errors);
  if(errors.length||!(await page.locator('#keyProviderMenu img').count()))throw Error('missing menu');
  await page.locator('#keyProviderMenu [data-value="ollama"]').click();
  await page.locator('#keyProviderBtn [data-brand="ollama"]').waitFor();
  return;
}

    if(process.env.TEST_PROFILE_UPDATE){
      page.setDefaultTimeout(7500);
      const main=page.locator('#updateBadge'),frame=page.frameLocator('#ultraFrame'),uc=frame.locator('#ucUpdateBadge');
      const geometry=async(badge,name)=>{
        await badge.waitFor({state:'visible'});await page.waitForTimeout(430);
        const info=await badge.evaluate(b=>{
          const p=b.nextElementSibling,r=b.getBoundingClientRect(),q=p.getBoundingClientRect();
          return {id:p.id, gap:q.top-r.bottom,x:r.x,y:r.y,w:r.width,height:r.height,inside:r.x>=-1&&r.right<=innerWidth+1&&r.top>0&&q.bottom<=innerHeight+1,clipped:b.scrollWidth>b.clientWidth+1,version:b.querySelector('small').textContent};
        });
        console.log(name,info);assert.equal(info.id,name.startsWith('main')?'accountBtn':'ucProfileBtn');
        assert.ok(info.inside && !info.clipped && info.gap>=0 && info.gap<=10);
        assert.ok(info.version.includes('2.12.14'));
        const b=await badge.boundingBox();
        await page.screenshot({path:'tests/results/update-'+name+'.png',clip:{x:Math.max(0,b.x-6),y:b.y-44,width:b.width+12,height:b.height+90}});
      };
      const top=page.locator('#updateTop');
      const waitPhase=phase=>page.waitForFunction(p=>document.getElementById('updateBadge').dataset.phase===p,phase);
      const event=async(phase,received,extra={})=>page.evaluate(data=>window.pushProgress(data),
        {kind:'dictator.update',profileVersion:'1',...lastRequest,phase,received,total:80000000,...extra});
      const recheck=async()=>{const before=checks;await page.evaluate(()=>window.dispatchEvent(new Event('online')));
        await page.waitForFunction(()=>!document.getElementById('updateBadge').disabled);assert.equal(checks,before+1)};
      const request=async button=>{const hit=page.waitForRequest(r=>r.url().endsWith('/api/update/install'));await button.click();await hit;
        for(let i=0;i<60&&!finishInstall;i++)await page.waitForTimeout(20);
        assert.ok(finishInstall);};
      const respond=async result=>{const fn=finishInstall;finishInstall=null;fn(result);await page.waitForTimeout(240);};
      await waitPhase('available');await geometry(main,'main');assert.equal(checks,1);
      assert.match(await main.innerText(),/Доступно обновление/);
      await page.locator('#toggleSidebarDesktopBtn').click();await main.waitFor({state:'hidden'});
      assert.ok(await top.isVisible());assert.match(await top.innerText(),/2\.12\.14/);
      await request(top);
      await page.evaluate(()=>{document.getElementById('updateDesktop').click();window.checkDictatorUpdate()});
      await event('confirming',0);await waitPhase('confirming');
      await respond({ok:true,cancelled:true});await waitPhase('cancelled');assert.equal(installs,1);
      await page.locator('#openSidebarBtn').click();await main.waitFor();await recheck();
      await page.locator('#openUltraCodeBtn').click();await geometry(uc,'ultra');
      assert.equal(await frame.locator('#ucDesktopRelease').textContent(),'Dictator 2.12.13');
      assert.equal(await frame.locator('#ucProfileName').textContent(),await page.locator('#accountNameLabel').textContent());
      await frame.locator('#btnToggleSidebar').click();await uc.waitFor({state:'hidden'});assert.ok(await top.isVisible());
      await frame.locator('#btnReopenSidebar').click();await uc.waitFor();
      await request(uc);await page.evaluate(()=>document.getElementById('updateBadge').click());
      await event('downloading',60000000,{profileVersion:'wrong'});await event('downloading',40000000,{operation:'stale'});
      assert.equal(await main.getAttribute('data-phase'),'preparing');
      await event('downloading',20000000);await waitPhase('downloading');
      await event('downloading',1000000);await event('downloading',81000000);
      for(const row of [main,uc]){
        assert.match(await row.textContent(),/25%/);assert.match(await row.textContent(),/20,0 \/ 80,0 МБ/);
        assert.equal(await row.locator('progress').evaluate(p=>p.value/p.max),0.25);
        assert.ok(await row.isDisabled());
      }
      assert.match(await top.innerText(),/25%/);
      await uc.screenshot({path:'tests/results/update-progress-ultra.png'});
      await page.locator('#ultraBackBtn').click();await main.screenshot({path:'tests/results/update-progress-main.png'});
      await respond({ok:false,error:'network'});await waitPhase('error');assert.match(await main.innerText(),/Загрузка прервана/);
      await request(main);await event('downloading',80000000);await event('verifying',80000000);await waitPhase('verifying');
      await respond({ok:false,error:'verification_failed'});await waitPhase('error');
      assert.match(await main.innerText(),/Проверка подлинности/);
      nextUpdate={ok:true,available:false,version:'2.12.13',build:99};
      await main.click();await waitPhase('current');assert.equal(installs,3);assert.equal(await top.isVisible(),false);
      for(const row of [main,uc])assert.match(await row.textContent(),/Установлена версия 2\.12\.13/);
      await main.screenshot({path:'tests/results/update-current-main.png'});
      nextUpdate={ok:true,available:true,version:'2.12.14',build:100};await recheck();
      await page.locator('#openUltraCodeBtn').click();await page.setViewportSize({width:540,height:690});
      await frame.locator('#btnMobileMenu').click();await geometry(uc,'ultra-narrow');
      await frame.locator('#ucProfileBtn').click();await page.locator('#accountModal').waitFor();
      await page.locator('#accCloseBtn').click();await page.locator('#accountModal').waitFor({state:'hidden'});
      await page.locator('#openSidebarBtn').click();await geometry(main,'main-narrow');
      assert.ok(await top.evaluate(t=>t.getBoundingClientRect().right<=innerWidth));
      await request(main);await event('downloading',80000000);await event('verifying',80000000);await event('launching',80000000);
      await waitPhase('launching');await respond({ok:false,error:'launch'});await waitPhase('error');
      assert.match(await main.innerText(),/Установщик не запустился/);
      await request(main);await respond({ok:true,installing:true});await waitPhase('installing');
      assert.ok(await main.isDisabled());assert.equal(installs,5);assert.deepEqual(errors,[]);
      console.log('PASS profile and top notice, real byte rendering in both interfaces, stale events, failed download, retry, verification, cancellation, launch failure and handoff');return;
    }
    const systemPrompt=await openSystemPrompt(page);
    assert.equal(await systemPrompt.inputValue(),'');
    await systemPrompt.fill('Сохранённая системная инструкция');
    const saved=page.waitForRequest(request=>request.url().endsWith('/api/state') &&
      request.method()==='POST' && request.postDataJSON().prefs.systemPrompt==='Сохранённая системная инструкция');
    await page.locator('#saveSettingsBtn').click();
    await saved;
    await page.locator('#settingsModal').waitFor({state:'hidden'});

    // New main-interface shell: profile row, side workspace, UltraCode entry in the chat top bar.
    await page.locator('#openUltraCodeBtn').waitFor({ state: 'visible', timeout: 10000 });
    assert.equal(await page.locator('#chatTopBar').count(), 1, 'chat top bar with UltraCode entry must exist');
    assert.equal(await page.locator('#sideWorkspacePanel').count(), 1, 'side workspace panel must exist');
    assert.equal(await page.locator('#accountNameLabel').count(), 1, 'bottom-left profile row must exist');
    assert.equal(await page.locator('#accountBtn svg,#openPrismModeBtn').count(),0);
    assert.deepEqual(await page.locator('#chatTopBar button').evaluateAll(bs=>bs.map(b=>b.id)),['workbenchToggleBtn','agentsToggleBtn']);
    await page.locator('#menuViewBtn').click();
    await page.locator('#viewMenu').getByRole('menuitem',{name:/Боковой чат|Side chat/}).click();
    assert.equal(await page.evaluate(() => document.body.classList.contains('side-workspace-collapsed')), false,
      'side workspace must open from View');
    await page.locator('[data-sw-action="terminal"]').click();
    await page.locator('#swNativeTerminal .xterm-helper-textarea').focus();
    await page.keyboard.type('whoami');
    await page.keyboard.press('Enter');
    await page.locator('#swNativeTerminal').getByText('PTY_OUTPUT whoami').waitFor();
    await page.locator('#swClosePanelBtn').click();
    assert.equal(await page.evaluate(() => document.body.classList.contains('side-workspace-collapsed')), true,
      'side workspace must collapse cleanly');
    console.log('PASS new main interface: top bar, side workspace, profile row, UltraCode entry');

    // Open UltraCode.
    await page.locator('#openUltraCodeBtn').click();
    await page.waitForFunction(() => {
      const f = document.getElementById('ultraFrame');
      return f && f.contentDocument && f.contentDocument.querySelector('#btnOpenSettings');
    }, null, { timeout: 15000 });
    const frame = page.frameLocator('#ultraFrame');
    await frame.locator('#statTokens').getByText('130',{exact:true}).waitFor({timeout:5000});
    assert.equal(await frame.locator('#statMessages').innerText(),'5');
    assert.equal(await frame.locator('#statCache').innerText(),'50%');
    assert.equal(await frame.locator('#heatmapGrid [tabindex]').count(),2);
    await frame.locator('.tf-btn[data-tf="30d"]').click();
    assert.equal(await frame.locator('#statTokens').innerText(),'30');
    await frame.locator('.tf-btn[data-tf="all"]').click();
    assert.equal(await frame.locator('#ctxBadge,#btnDashScope').count(),0);
    assert.doesNotMatch(await frame.locator('#dashProjFilter').textContent(),/Archive project/);
    await frame.locator('#dashProjFilter').selectOption({label:'Ultra project'});
    assert.equal(await frame.locator('#statTokens').innerText(),'100');
    await frame.locator('#dashProjFilter').selectOption('all');
    await frame.locator('.dash-tab[data-tab="models"]').click();
    assert.equal(await frame.locator('#modelsChartSvg .usage-bar').count(),2);
    await frame.locator('#modelsChartSvg [tabindex]').first().hover();
    await frame.locator('#chartTooltip').getByText(/Older Ultra/).waitFor({timeout:3000});
    assert.doesNotMatch(await frame.locator('#tabModels').innerText(),/Model A/);
    await frame.locator('.dash-tab[data-tab="overview"]').click();
    console.log('PASS UltraCode-only dashboard, project and period filters, historical usage, cache and chart tooltip');
    await frame.locator('#btnOpenSettings').waitFor({ state: 'visible', timeout: 10000 });
    console.log('PASS UltraCode iframe boots');
    await frame.locator('#btnObsidianNotes').click();
    assert.equal(await frame.locator('#obsidianNoteArea,#drawerNoteArea').count(),0);
    await frame.locator('#obsVaultName').filter({hasText:'Vault'}).waitFor({timeout:5000});
    await frame.locator('#obsResults button').first().waitFor({timeout:5000});
    await frame.locator('#obsResults button').first().click();
    await frame.locator('#obsText').waitFor();
    assert.equal(await frame.locator('#obsText').inputValue(),'# Outline');
    await frame.locator('#obsText').fill('# Outline\n- [x] Inline note');
    await frame.locator('#obsSave').click();
    await frame.locator('#obsFileStatus').getByText(/Сохранено|Saved/).waitFor();
    assert.match(plans.get('Projects/Outline.md').content,/Inline note/);
    await frame.locator('#obsReadMode').click();
    await frame.locator('#obsPreview').getByText(/☑ Inline note/).waitFor();
    await frame.locator('#notesView').screenshot({path:path.join(root,'tests/results/obsidian-hub.png')});
    const launch=page.waitForRequest(r=>r.url().endsWith('/api/obsidian/desktop-open'));
    await frame.locator('#obsLaunch').click();
    assert.equal((await launch).postDataJSON().vaultId,vault.id);
    await frame.locator('#btnNewChat').click();
    await frame.locator('#handleWorkspaceBar').press('Enter');
    await frame.locator('[data-ws="notes"]').click();
    await frame.locator('#wsToolBody #obsNew').click();
    await frame.locator('#obsFilePath').fill('Projects/New');
    await frame.locator('#obsText').fill('Created alongside chat');
    await frame.locator('#obsSave').click();
    await frame.locator('#obsFileStatus').getByText(/Сохранено|Saved/).waitFor();
    assert.equal(plans.get('Projects/New.md').content,'Created alongside chat');
    await frame.locator('#wsToolBody').screenshot({path:path.join(root,'tests/results/obsidian-panel.png')});
    await frame.locator('#btnWsCloseActiveTab').click();
    await frame.locator('[data-ws="terminal"]').click();
    const ultraInput=frame.locator('#ultraNativeTerminal .xterm-helper-textarea');
    await ultraInput.focus();
    await page.keyboard.type('Get-Location');
    await page.keyboard.press('Enter');
    await frame.locator('#ultraNativeTerminal').getByText('PTY_OUTPUT Get-Location').waitFor();
    await frame.locator('#btnWsCloseActiveTab').click();
    await frame.locator('#btnCloseRightDrawer2').click();
    console.log('PASS the main and UltraCode panels use the same native terminal and open the desktop vault');


    // Subscriptions tab: all four providers expose an in-app Dictator sign-in.
    await frame.locator('#btnOpenSettings').click();
    await frame.locator('#settingsModal').waitFor({ state: 'visible', timeout: 5000 });
    await frame.locator('#settingsTabs [data-stab="subscriptions"]').last().click();
    await frame.locator('#providerAccountsList').waitFor({ state: 'visible', timeout: 5000 });
    const providerRows = await frame.locator('#providerAccountsList .setting-row').count();
    assert.equal(providerRows, 4, 'subscriptions must list ChatGPT, Claude, Grok and Gemini');
    const loginButtons = frame.locator('#providerAccountsList [data-prov-login]');
    const loginCount = await loginButtons.count();
    assert.ok(loginCount >= 1, 'at least one provider must offer the in-app sign-in button');
    assert.ok((await loginButtons.first().innerText()).includes('Dictator'),
      'sign-in button must say it goes through Dictator, not the website');
    // The real connectSubscription normally starts native OAuth. Stub it so
    // this smoke test verifies the wiring without opening a provider page.
    await frame.locator('body').evaluate(() => {
      window.__loginCalls = [];
      const host = window.parent.DictatorHost;
      window.__origConnectSubscription = host.connectSubscription;
      host.connectSubscription = async (provider) => { window.__loginCalls.push(provider); };
    });
    const firstProvider = await loginButtons.first().getAttribute('data-prov-login');
    await loginButtons.first().click();
    const expectedProvider = { chatgpt: 'openai', claude: 'anthropic', grok: 'xai', gemini: 'gemini' }[firstProvider];
    const loginCalls = await frame.locator('body').evaluate(() => window.__loginCalls);
    assert.ok(loginCalls.includes(expectedProvider),
      `${firstProvider} sign-in must go through DictatorHost.connectSubscription`);
    await frame.locator('body').evaluate(() => {
      window.parent.DictatorHost.connectSubscription = window.__origConnectSubscription;
    });
    console.log('PASS UltraCode in-app sign-in wiring: ChatGPT / Claude / Grok / Gemini');
    const google=frame.locator('[data-prov-login="gemini"]');
    await frame.locator('[data-prov-login="gemini"][data-install="true"]').waitFor({timeout:10000});
    assert.deepEqual(googleActions,[]);
    await google.click();
    await frame.locator('#providerAccountsList').getByText(/Подтвердите вход в браузере|Complete sign-in in your browser/).waitFor({timeout:5000});
    assert.deepEqual(googleActions,['install','login']);
    assert.equal(await frame.locator('[data-prov-logout="gemini"]').count(),0);
    googleCli='ready';
    await frame.locator('[data-prov-logout="gemini"]').waitFor({timeout:10000});
    await page.evaluate(()=>DictatorHost.connectSubscription('gemini'));
    assert.deepEqual(googleActions,['install','login'],'reuse the signed-in CLI');
    assert.ok(await page.evaluate(()=>DictatorHost.ultraCatalog().models.some(m=>m.providerId==='antigravity-local')));
    console.log('PASS Google install, sign-in, session confirmation and reuse without opening a documentation page');

    // Reasoning plaque: slider levels, fill, thumb, label and the always-visible badge.
    await frame.locator('#btnCloseSettings').click();
    await frame.locator('#settingsModal').waitFor({ state: 'hidden', timeout: 5000 });

    imageUrl = await page.evaluate(() => {
      const canvas = document.createElement('canvas');
      canvas.width = canvas.height = 96;
      const ctx = canvas.getContext('2d');
      ctx.fillStyle = '#2240a0';
      ctx.fillRect(0, 0, 96, 96);
      return canvas.toDataURL('image/png');
    });
    samplePng = Buffer.from(imageUrl.split(',')[1], 'base64');
    await frame.locator('#attachFileInput').setInputFiles({
      name: 'ultra-vision.png', mimeType: 'image/png', buffer: samplePng
    });
    await frame.locator('#attachedFilesRow .composer-attachment img').waitFor({ timeout: 10000 });
    console.log('PASS UltraCode renders a composer preview from a stored image ref');
    await frame.locator('#btnModelMenu').click();
    await frame.locator('#modelPopover').waitFor({ state: 'visible', timeout: 5000 });
    assert.equal(await frame.locator('#reasoningBlock').isVisible(), true, 'reasoning slider must be visible in model menu');
    assert.equal(await frame.locator('#activeModelReasonBadge').isVisible(), true, 'reasoning badge must be visible');

    const levels = await frame.locator('html').getAttribute('lang')==='ru'?['Низкий','Средний','Высокий','Очень высокий']:['Low','Medium','High','Extra High'];
    const track = frame.locator('#reasoningTrack');
    assert.equal(await frame.locator('#reasoningTicks > span').count(),levels.length);
    for (const [i,label] of levels.entries()) {
      const box = await track.boundingBox();
      await page.mouse.click(box.x + 19 + (box.width - 38) * i / (levels.length - 1), box.y + box.height/2);
      assert.equal(await track.getAttribute('aria-valuenow'),String(i));
      assert.equal(await track.getAttribute('aria-valuetext'),label);
      assert.equal(await frame.locator('#reasoningLabel').textContent(),label);
      assert.equal(await frame.locator('#activeModelReasonBadge').textContent(),label);
      await track.evaluate(async el => {
        await new Promise(resolve=>requestAnimationFrame(resolve));
        await Promise.all(el.getAnimations({subtree:true}).filter(a=>a instanceof CSSTransition).map(a=>a.finished.catch(()=>{})));
      });
      const offset=await track.evaluate(el=>{
        const dot=el.querySelector('#reasoningTicks').children[+el.getAttribute('aria-valuenow')].getBoundingClientRect();
        const thumb=el.querySelector('#reasoningThumb').getBoundingClientRect();
        const fill=el.querySelector('#reasoningFill').getBoundingClientRect();
        return [Math.abs(dot.x+dot.width/2-thumb.x-thumb.width/2), Math.abs(fill.right-thumb.right-4)];
      });
      assert.ok(offset.every(n=>n<2),'ticks, fill and thumb must align: '+JSON.stringify(offset));
    }
    console.log('PASS Gemini: real pointer, four supported levels, fill, ticks and thumb');

    // The model menu opens with the current catalog and keeps the reasoning
    // badge intact when the popover closes.
    assert.equal(await frame.locator('#modelOptionsList').count(), 1, 'model options list must exist');
    await frame.locator('#btnModelMenu').click(); // close the popover
    await frame.locator('#modelPopover').waitFor({ state: 'hidden', timeout: 5000 });
    assert.equal(await frame.locator('#activeModelReasonBadge').isVisible(), true,
      'reasoning badge must survive closing the model menu');
    console.log('PASS model menu and reasoning badge stay wired');

    await page.screenshot({ path: path.join(root, 'tests', 'results', 'ultracode-new-ui.png'), fullPage: false });
    assert.deepEqual(errors, [], 'no runtime errors');

    await context.close();
    // Keep Gemini connected through the final badge assertion and any late catalog refresh.
    googleCli='missing';
    // Simulate connected providers while keeping all requests on the test server.
    const addKey = (id, provider, customModel, models, prefix) => ({
      id, provider, customModel, label: provider, secret: prefix.padEnd(55, 'z'),
      validation: { status: 'connected', models }
    });
    stateData = {
      keys: [
        addKey('test-openai', 'openai', 'gpt-6.2-sol', ['gpt-6.2-sol', 'gpt-4o', 'dall-e-3'], 'sk-'),
        addKey('test-grok', 'grok', 'grok-4.7', ['grok-4.7', 'grok-3'], 'xai-'),
        addKey('test-claude', 'anthropic', 'claude-sonnet-5-5', ['claude-sonnet-5-5', 'claude-3-haiku'], 'sk-ant-'),
        addKey('test-gemini', 'gemini', 'gemini-3.8-flash', ['gemini-3.8-flash', 'gemini-2.0-flash'], 'AIza'),
        addKey('test-ollama', 'ollama', 'llava', ['llava'], '')
      ],
      chats: [],
      prefs: {
        activeKeyId: 'test-openai', activeModel: 'gpt-6.2-sol', onboarded: true,
        lang: 'ru', showSnow: false, agentTools: false, modeIdx: 0, projects: [],
        systemPrompt:legacySystemPrompt
      }
    };
    const visionContext = await browser.newContext({ viewport: { width: 1440, height: 1000 } });
    await visionContext.grantPermissions(['clipboard-read', 'clipboard-write']);
    const vision = await visionContext.newPage();
    const visionErrors = [];
    vision.on('pageerror', err => visionErrors.push(err.message));
    await vision.goto('http://127.0.0.1:' + port, { waitUntil: 'domcontentloaded' });
    await vision.waitForFunction(() => !document.getElementById('appSplash'), null, { timeout: 15000 });
    const effortMatrix=await vision.evaluate(async()=>{
      const {modelEffortOptions:levels,readOpenRouterEfforts,callLLM}=window.testEffort;
      const state=window.testUltraState;
      state.subscriptionEfforts={'openai-subscription':{'gpt-6.3-astra':['max','persistent','ultra','high','high']}};
      readOpenRouterEfforts([
        {id:'test/limited',reasoning:{supported_efforts:['max','low','none'],mandatory:true}},
        {id:'test/all',reasoning:{supported_efforts:null}},
        {id:'test/gpt-6.3-astra',reasoning:{}}
      ]);
      const list=[
        levels('openrouter','test/limited'),levels('openrouter','test/all'),levels('openrouter','test/gpt-6.3-astra'),
        levels('openai-subscription','gpt-6.3-astra'),levels('openai','gpt-6.3-astra'),
        levels('gemini','gemini-3.5-flash-lite'),levels('gemini','gemini-4-neon'),
        levels('grok','grok-4.6'),levels('anthropic','claude-haiku-5-5'),
        levels('ollama','gpt-6.3-astra'),levels('custom','gpt-6.3-astra'),levels('opencode','deepseek-v4-pro'),
        levels('openai','gpt-image-2.6-flare'),levels('openai','gpt-unrecognized')
      ];
      delete state.subscriptionEfforts;
      for(const [provider,model,effort] of [['openrouter','test/limited','max'],['deepseek','deepseek-v4-pro','none'],['deepseek','deepseek-v4-pro','max']]) {
        await callLLM({id:'fixture-'+provider,provider,secret:'sk-'.padEnd(60,'z'),label:'Fixture'},model,
          [{role:'user',content:'EFFORT_TEST'}],null,{rawSystem:'',reasoningEffort:effort});
      }
      return list;
    });
    const five=['low','medium','high','xhigh','max'];
    assert.deepEqual(effortMatrix,[['low','max'],['none','minimal',...five],[],['high','max'],five,
      ['minimal','low','medium','high'],five.slice(0,4),five.slice(0,4),five,[],[],[],[],[]]);
    assert.deepEqual(requests.at(-3).payload.reasoning,{effort:'max'});
    assert.deepEqual(requests.at(-2).payload.thinking,{type:'disabled'});
    assert.equal(requests.at(-2).payload.reasoning_effort,undefined);
    assert.equal(requests.at(-1).payload.reasoning_effort,'max');
    console.log('PASS model/transport matrix, dynamic catalog filtering, OpenRouter Max and DeepSeek off/max');
    const migratedPrompt=await openSystemPrompt(vision);
    assert.equal(await migratedPrompt.inputValue(),'');
    await vision.keyboard.press('Escape');
    await vision.locator('#settingsModal').waitFor({state:'hidden'});
    console.log('PASS System Prompt starts blank, clears the former default, and saves custom text');
    const data = await vision.evaluate(async (base64) => {
      const file = new File([Uint8Array.from(atob(base64), c => c.charCodeAt(0))], 'vision.png', { type: 'image/png' });
      const [attachment] = await DictatorHost.ultraAttachFiles([file]);
      const catalog = await DictatorHost.ultraStatus();
      return { attachment, geminiSession:catalog.geminiSession, models: catalog.models.map(m => ({ id: m.id, provider: m.provider })) };
    }, samplePng.toString('base64'));
    assert.equal(data.attachment.kind, 'stored');
    assert.deepEqual(new Set(data.models.map(m => m.provider)), new Set(['chatgpt', 'claude', 'gemini', 'grok']));
    assert.ok(!data.models.some(m => /gpt-4o|grok-3|claude-3|gemini-2|llava|dall-e/.test(m.id)));
    assert.equal(data.geminiSession.connected,false,'a Gemini API key must not imply a Google subscription');
    assert.ok(data.models.some(m => m.id === 'gpt-image-2.6-flare'));

    for (const [keyId, model] of [['test-claude', 'claude-sonnet-5-5'], ['test-gemini', 'gemini-3.8-flash'], ['test-grok', 'grok-4.7']]) {
      await vision.evaluate(async ({ keyId, model, attachment }) => DictatorHost.ultraChat({
        keyId, model, effort:keyId==='test-gemini'?'low':'xhigh', messages: [{ role: 'user', content: 'What is in this picture?', images: [attachment] }]
      }), { keyId, model, attachment: data.attachment });
      const { payload } = requests.at(-1);
      const base64 = samplePng.toString('base64');
      if (keyId === 'test-claude') assert.equal(payload.output_config.effort,'xhigh');
      if (keyId === 'test-gemini') assert.equal(payload.generationConfig.thinkingConfig.thinkingLevel,'LOW');
      if (keyId === 'test-grok') assert.equal(payload.reasoning_effort,'xhigh');
      if (keyId === 'test-claude') assert.equal(payload.messages.at(-1).content.at(-1).source.data, base64);
      if (keyId === 'test-gemini') assert.equal(payload.contents.at(-1).parts.at(-1).inline_data.data, base64);
      if (keyId === 'test-grok') assert.equal(payload.messages.at(-1).content.at(-1).image_url.url, imageUrl);
    }
    const geminiImage = await vision.evaluate(() => DictatorHost.ultraChat({
      keyId: 'test-gemini', model: 'gemini-3.8-flash',
      messages: [{ role: 'user', content: 'Create a picture of a lemon' }]
    }));
    assert.equal(requests.at(-1).payload.model, 'gemini-nano-banana-3');
    assert.equal(geminiImage.images[0].kind, 'stored');
    console.log('PASS provider payloads, Gemini image output, and UltraCode catalog');

    await vision.locator('#fileAttachInput').setInputFiles([
      {name:'draft.png',mimeType:'image/png',buffer:samplePng},
      {name:'recording.webm',mimeType:'video/webm',buffer:sampleVideo}
    ]);
    const mainDraft=vision.locator('#attachChipWrap');
    await mainDraft.locator('img').waitFor();
    assert.equal(await mainDraft.locator('.composer-attachment.is-media').count(),2);
    await mainDraft.getByRole('button',{name:'Открыть вложение: draft.png'}).click();
    const draftImagePreview=vision.getByRole('dialog',{name:'draft.png'});
    await draftImagePreview.locator('img').waitFor();
    await draftImagePreview.getByRole('button',{name:'Закрыть'}).click();
    await mainDraft.getByRole('button',{name:'Открыть вложение: recording.webm'}).click();
    const draftVideoPreview=vision.getByRole('dialog',{name:'recording.webm'});
    await draftVideoPreview.locator('video').evaluate(video=>video.play());
    await draftVideoPreview.getByRole('button',{name:'Закрыть'}).click();
    await mainDraft.getByRole('button',{name:'Удалить вложение: recording.webm'}).click();
    assert.equal(await mainDraft.locator('.composer-attachment.is-media').count(),1);
    await mainDraft.getByRole('button',{name:'Удалить вложение: draft.png'}).click();
    await mainDraft.waitFor({state:'hidden'});

    await vision.evaluate(ref => {
      DictatorHost.selectModel('test-openai', 'gpt-6.2-sol');
      window.dictatorAttachNative(ref.name, '', ref, 'stale', '');
    }, data.attachment);
    assert.equal(await mainDraft.locator('.composer-attachment.is-media').count(),0,'stale profile drop must be ignored');
    await vision.evaluate(ref=>window.dictatorAttachNative(ref.name,'',ref,'1',''),data.attachment);
    await mainDraft.locator('img').waitFor();
    assert.equal(await mainDraft.locator('.composer-attachment.is-media').count(),1,'active profile accepts one native drop');
    console.log('PASS profile-scoped drop: stale ignored, current accepted');
    await vision.locator('#promptInput').fill('Отредактируй изображение');
    pendingGeneration = new Promise(resolve => { unblock = resolve; });
    await vision.locator('#sendBtn').click();
    await vision.locator('.image-generation-progress').waitFor();
    unblock();
    pendingGeneration = null;
    const mainPreview = vision.locator('.msg-ai-card .chat-image-preview').last();
    await mainPreview.waitFor();
    const mainRequest = requests.findLast(request => request.path.endsWith('/images/edits'));
    assert.equal(mainRequest.payload.images[0].image_url, imageUrl);
    await mainPreview.click();
    await verifyImageMarkup(vision, vision.locator('dialog.chat-image-dialog'));
    await vision.keyboard.press('Escape');
    await vision.locator('dialog.chat-image-dialog').waitFor({ state: 'detached' });
    console.log('PASS main Windows attachment, image generation, preview markup and PNG clipboard');

    await vision.locator('#openUltraCodeBtn').click();
    const studio = vision.frameLocator('#ultraFrame');
    const studioPrompt=studio.getByRole('textbox',{name:'Сообщение'});
    assert.equal(await studioPrompt.getAttribute('placeholder'),'Введите / для команд (/agent, /roles, /model)');
    await studioPrompt.click();
    await vision.keyboard.type('/');
    await studio.locator('#slashMenu .slash-opt').first().waitFor();
    await studioPrompt.fill('');
    await studio.locator('#btnModelMenu').click();
    await studio.locator('#modelOptionsList [data-id="gpt-6.2-sol"]').click();
    const modelEffortPicker = studio.locator('#btnModelMenu');
    const slider = studio.locator('#reasoningTrack');
    const ruSlider=await studio.locator('html').getAttribute('lang')==='ru';
    await modelEffortPicker.click();
    assert.equal(await studio.locator('#reasoningTicks > span').count(),5);
    assert(await slider.isVisible(),'rapid reopen must leave the slider focusable');
    await slider.press('Home');
    assert.equal(await slider.getAttribute('aria-valuetext'),ruSlider?'Низкий':'Low');
    await slider.press('End');
    assert.equal(await slider.getAttribute('aria-valuetext'),ruSlider?'Максимальный':'Max');
    await studio.locator('#modelOptionsList [data-id="gemini-3.8-flash"]').click();
    await modelEffortPicker.click();
    assert.equal(await studio.locator('#reasoningTicks > span').count(),3);
    await slider.press('End');
    assert.equal(await slider.getAttribute('aria-valuetext'),ruSlider?'Высокий':'High');
    await studio.locator('#modelOptionsList [data-id="gpt-image-2.6-flare"]').click();
    await modelEffortPicker.click();
    assert.equal(await studio.locator('#reasoningBlock').isVisible(),false);
    assert.equal(await studio.locator('#activeModelReasonBadge').isVisible(),false);
    await studio.locator('#modelOptionsList [data-id="gpt-6.2-sol"]').click();
    assert.equal(await studio.locator('#activeModelReasonBadge').innerText(),ruSlider?'Максимальный':'Max');
    console.log('PASS slider keyboard, model-specific levels, image-only hiding, per-model selection');
    await studio.locator('#attachFileInput').setInputFiles({
      name: 'vision.png', mimeType: 'image/png', buffer: samplePng
    });
    const studioDraft=studio.locator('#attachedFilesRow');
    await studioDraft.locator('img').waitFor();
    await studioDraft.getByRole('button',{name:'Открыть вложение: vision.png'}).click();
    const studioDraftPreview=studio.getByRole('dialog',{name:'vision.png'});
    await studioDraftPreview.locator('img').waitFor();
    await studioDraftPreview.getByRole('button',{name:'Закрыть'}).click();
    console.log('PASS composer thumbnails, local video playback, removal, and the UltraCode input hint');
    const start = requests.length;
    pendingGeneration = new Promise(resolve => { unblock = resolve; });
    await studio.locator('#promptInput').fill('Отредактируй изображение');
    await studio.locator('#promptInput').press('Enter');
    await studio.locator('.image-generation-progress').waitFor();
    await studio.locator('#promptInput').fill('Сделай анализ прикреплённой картинки');
    await studio.locator('#promptInput').press('Enter');
    await studio.locator('#chatMessages').getByText('В очереди', { exact: true }).waitFor();
    assert.equal(requests.slice(start).filter(request => request.path.endsWith('/responses')).length, 0);
    unblock();
    pendingGeneration = null;
    await studio.locator('#chatMessages').getByText('I can see the image.').waitFor();
    const sent = requests.slice(start);
    assert.equal(sent.find(request=>request.path.endsWith('/responses')).payload.reasoning.effort,'max');
    assert.ok(sent.find(request => request.path.endsWith('/images/edits')).payload.images.some(image => image.image_url === imageUrl));
    assert.ok(sent.find(request => request.path.endsWith('/responses')).payload.input.flatMap(m => m.content).some(part => part.image_url === imageUrl));
    const reply = studio.locator('.chat-msg-assistant').filter({ hasText: 'I can see the image.' });
    await reply.locator('.copy-msg-btn').click();
    assert.equal(await vision.evaluate(() => navigator.clipboard.readText()), 'I can see the image.');
    await studio.locator('.chat-msg-assistant .chat-image-preview').click();
    const studioPreview=studio.locator('dialog.chat-image-dialog');
    await verifyImageMarkup(vision, studioPreview);
    await studioPreview.getByRole('button', { name: 'Закрыть' }).click();
    await vision.locator('#ultraBackBtn').waitFor({state:'visible'});
    assert.deepEqual(visionErrors, [], 'no runtime errors in either chat mode');
    console.log('PASS UltraCode image attachment, early send, ordered history, preview markup and PNG clipboard');

    // Choosing PC permissions activates the Agent even after starting in Chat.
    await studio.locator('#btnModeSelect').click();
    await studio.locator('#modeOptionsList [data-key="chat"]').click();
    const pc=studio.locator('#btnUltraAccess');
    await pc.click();
    await studio.locator('#pcAccessMenu [data-policy=full]').click();
    assert.equal(await studio.locator('#activeModeLabel').innerText(),'Агент');
    assert.equal(await vision.evaluate(()=>DictatorHost.ultraReadHistory().mode),'Agent');
    await pc.click();
    await studio.locator('#pcAccessMenu [data-policy=full][aria-checked=true]').waitFor();
    await studio.locator('#pcAccessMenu').screenshot({path:path.join(root,'tests/results/pc-access.png')});
    await studio.locator('#ultraToolbar').screenshot({path:path.join(root,'tests/results/pc-toolbar.png')});
    const defaultStart=requests.length;
    const noFolder=await vision.evaluate(()=>DictatorHost.ultraChat({keyId:'test-openai',model:'gpt-6.2-sol',messages:[{role:'user',content:'No folder fallback'}],mode:'Agent',access:'full',workspace:''}));
    assert.equal(noFolder.text,'I can see the image.');
    assert.equal(requests.slice(defaultStart).filter(r=>r.path==='/api/ws/tool').length,0);
    await studio.locator('#pcAccessMenu [data-policy=auto]').click();
    await pc.click();
    await studio.locator('#pcAccessMenu [data-policy=ask]').click();
    await pc.click();
    await studio.locator('#btnUltraWorkspace').click();
    await vision.waitForFunction(()=>DictatorHost.ultraWorkspace()==='C:\\UltraCode-test');
    await studio.locator('#promptInput').fill('PC_SMOKE read smoke.txt');
    const before = requests.length;
    await studio.locator('#promptInput').press('Enter');
    await studio.locator('.ultra-thinking').waitFor();
    const modal = vision.locator('.permission-card');
    await modal.waitFor({ state: 'visible', timeout: 10000 });
    assert.ok((await modal.innerText()).includes('Get-Location'));
    assert.equal(requests.slice(before).some(request => request.path === '/api/ws/tool'), false);
    await modal.getByRole('button', { name: 'Разрешить один раз' }).click();
    await studio.locator('#chatMessages').getByText('Workspace file read.').waitFor();
    assert.ok(requests.slice(before).filter(r=>r.path.endsWith('/responses')).every(r=>r.payload.reasoning.effort==='max'));
    const toolCalls = requests.slice(before).filter(request => request.path === '/api/ws/tool').map(request => request.payload);
    assert.deepEqual(toolCalls.map(call => call.tool), ['run_command', 'read_file']);
    assert.ok(toolCalls.every(call => call.root === 'C:\\UltraCode-test' && call.access === 'ask'));
    await studio.locator('.ultra-thinking').waitFor({ state: 'detached' });
    console.log('PASS UltraCode thinking animation, workspace, and native PC approval');

    await studio.locator('#btnBackHome').click();
    assert.equal(await studio.locator('#statCache').innerText(),'40%');
    await studio.locator('.dash-tab[data-tab="quotas"]').click();
    await studio.locator('#quotasGrid .quota-track div').first().waitFor();
    assert.equal(await studio.locator('#quotasGrid .quota-track div').first().evaluate(el=>el.style.width),'40%');
    assert.equal(await studio.locator('#dashFilters').isVisible(),false);
    await studio.locator('.dash-tab[data-tab="models"]').click();
    const quota=studio.locator('#modelQuotas').getByText(/4 \/ 10 осталось.*сброс через/);
    await quota.waitFor();
    const firstCountdown=await quota.innerText();
    await studio.locator('#modelQuotas').getByText(firstCountdown,{exact:true}).waitFor({state:'detached'});
    assert.equal(await studio.locator('#modelsLegend .model-name').filter({hasText:'gpt-6.2-sol'}).count(),1);
    await studio.locator('#btnCtxTankTrigger').click();
    await studio.locator('#vialSummaryPct').getByText('60% использовано',{exact:true}).waitFor();
    await studio.locator('#vialCtxBadge').getByText('Запросы',{exact:true}).waitFor();
    const vial=studio.locator('#vialLiquidCanvas');
    const iframe=await vision.locator('#ultraFrame').elementHandle();
    await (await iframe.contentFrame()).waitForFunction(()=>{
      const ctx=document.getElementById('vialLiquidCanvas').getContext('2d');
      return ctx.getImageData(22,70,1,1).data[3]>0 && ctx.getImageData(22,42,1,1).data[3]===0;
    });
    await studio.locator('#btnModelMenu').click();
    await studio.locator('#modelOptionsList [data-id="grok-4.7"]').click();
    await studio.locator('#btnCtxTankTrigger').click();
    assert.equal(await studio.locator('#vialSummaryPct').innerText(),'—');
    const empty=await vial.evaluate(canvas=>new Promise(resolve=>requestAnimationFrame(()=>{
      const pixels=canvas.getContext('2d').getImageData(0,0,canvas.width,canvas.height).data;
      resolve(pixels.every(value=>value===0));
    })));
    assert.equal(empty,true);
    console.log('PASS UltraCode real request limits, live countdown, liquid fill and unknown quota state');

    await studio.locator('#btnCtxTankTrigger').click();
    await studio.locator('.dash-tab[data-tab="overview"]').click();
    const beforeSecondary=Number(await studio.locator('#statSessions').innerText());
    await studio.locator('#handleWorkspaceBar').press('Enter');
    await studio.locator('[data-ws="secondchat"]').click();
    await studio.locator('#btnSecModelMenu').click();
    await studio.locator('#secReasoningTrack').press('Home');
    assert.equal(await studio.locator('#secReasoningLabel').textContent(),ruSlider?'Низкий':'Low');
    await studio.locator('#btnSecModelMenu').click();
    const beforeSecondSend=requests.length;
    await studio.locator('#secPromptInput').fill('SECOND_USAGE_TEST');
    await studio.locator('#btnSecSend').click();
    await vision.waitForFunction(()=>DictatorHost.ultraReadHistory()?.sessionUsage?.some(chat=>
      chat.messages.some(message=>message.role==='assistant' && message.completedAt)),null,{timeout:10000});
    const secondary=await vision.evaluate(()=>DictatorHost.ultraReadHistory().sessionUsage);
    assert.ok(!JSON.stringify(secondary).includes('SECOND_USAGE_TEST'));
    assert.equal(requests.slice(beforeSecondSend).find(r=>r.path.endsWith('/chat/completions')).payload.reasoning_effort,'low');
    assert.equal(Number(await studio.locator('#statSessions').innerText()),beforeSecondary+1);
    await studio.locator('#btnWsCloseActiveTab').click();
    await studio.locator('#btnCloseRightDrawer2').click();
    console.log('PASS secondary chat usage is saved separately without its transcript');

    await studio.locator('#btnModelMenu').click();
    await studio.locator('#modelOptionsList [data-id="gpt-6.2-sol"]').click();
    await studio.locator('#btnModeSelect').click();
    await studio.locator('#modeOptionsList [data-key="chat"]').click();
    const requestCount=requests.length;
    await studio.locator('#promptInput').fill('/agent 2 /roles code, tests');
    await studio.locator('#promptInput').press('Enter');
    const agents=studio.locator('#drawerAgentsPane.is-open');
    await agents.locator('#agentPrompt').waitFor();
    assert.equal(requests.length,requestCount,'opening Agents must not send a model request');
    assert.equal(await studio.locator('#agentsPerTaskVal').innerText(),'2');
    const mainChat=await studio.locator('#chatMessages').innerText();
    const mainModel=await studio.locator('#activeModelName').innerText();
    const taskModel=agents.locator('#agentTaskModel');
    await taskModel.click();
    assert.doesNotMatch(await agents.locator('#agentModelChoices').innerText(),/gpt-image|nano-banana/);
    await agents.locator('#agentModelChoices [role="option"]').filter({hasText:'claude-sonnet-5-5'}).click();
    assert.match(await taskModel.innerText(),/claude-sonnet-5-5/);
    assert.equal(await studio.locator('#activeModelName').innerText(),mainModel);
    await agents.locator('#agentPrompt').fill('AGENT_TASK');
    await agents.locator('#btnSendAgent').click();
    await vision.waitForFunction(()=>DictatorHost.ultraReadHistory()?.agents?.filter(agent=>
      agent.messages.some(message=>message.role==='assistant' && message.text==='Claude received it.')).length===2,null,{timeout:10000});
    const involved=await vision.evaluate(()=>DictatorHost.ultraReadHistory().agents);
    assert.ok(involved.every(agent=>agent.modelId==='claude-sonnet-5-5' && agent.keyId==='test-claude'));
    assert.deepEqual(involved.map(agent=>agent.role),['Code','Tests']);
    const picker=agents.locator('#agentsChatSelect');
    await picker.click();
    assert.equal(await agents.getByRole('option').count(),3);
    await agents.screenshot({path:path.join(root,'tests','results','ultra-agent-choices.png')});
    await vision.keyboard.press('Escape');
    assert.equal(await agents.locator('#agentChoices').isVisible(),false);
    await picker.click();
    await agents.getByRole('option').filter({hasText:'@tests'}).click();
    assert.match(await picker.innerText(),/@tests/);
    await picker.press('ArrowDown');
    await vision.keyboard.press('ArrowUp');
    await vision.keyboard.press('Enter');
    assert.match(await picker.innerText(),/@code/);
    await picker.click();
    await agents.getByRole('option').filter({hasText:'@tests'}).click();
    await agents.locator('#agentPrompt').fill('AGENT_FOLLOW_UP');
    await agents.locator('#agentPrompt').press('Enter');
    await vision.waitForFunction(id=>DictatorHost.ultraReadHistory().agents.find(agent=>
      agent.id===id)?.messages.filter(message=>message.role==='assistant').length===2,involved[1].id);
    const followup=requests.findLast(request=>JSON.stringify(request.payload).includes('AGENT_FOLLOW_UP'));
    assert.ok(JSON.stringify(followup.payload).includes('AGENT_TASK'));
    assert.equal(followup.payload.model,'claude-sonnet-5-5');
    await agents.locator('#btnNewAgentTask').click();
    assert.equal(await taskModel.innerText(),mainModel);
    await taskModel.click();
    await agents.screenshot({path:path.join(root,'tests','results','ultra-task-models.png')});
    await vision.keyboard.press('Escape');
    assert.equal(await studio.locator('#chatMessages').innerText(),mainChat);
    assert.equal(await studio.locator('#bottomHud').count(),0);
    await agents.locator('#btnCloseRightDrawer1').click();
    const mascot=studio.locator('#mascotWhale');
    // Wait for the drawer and composer, not a fixed timeout. The layout can
    // shift a few pixels during closing, independently of the drop animation.
    await studio.locator('#drawerAgentsPane').evaluate(n=>Promise.allSettled(n.getAnimations().map(a=>a.finished)));
    await mascot.hover();
    await mascot.evaluate(async n=>{
      const target=n.ownerDocument.querySelector('#mascotOrange');
      let last='',stable=0;
      for(let i=0;i<120 && stable<4;i++){
        await new Promise(resolve=>requestAnimationFrame(resolve));
        const bounds=[n,target].map(el=>{const r=el.getBoundingClientRect();return [r.x,r.y,r.width,r.height]}).join();
        stable=bounds===last?stable+1:0;last=bounds;
      }
      if(stable<4)throw Error('mascot positions have not settled');
    });
    const initialMascot=await mascot.boundingBox();
    const orange=await studio.locator('#mascotOrange').boundingBox();
    assert.ok(orange.x>=initialMascot.x+initialMascot.width,'mascots must start in separate positions');
    await vision.mouse.move(initialMascot.x+initialMascot.width/2,initialMascot.y+initialMascot.height/2);
    await vision.mouse.down();
    await vision.mouse.move(orange.x+orange.width/2,orange.y-38,{steps:8});
    await vision.mouse.up();
    await mascot.evaluate(el=>Promise.all(el.getAnimations().map(anim=>anim.finished)));
    const movedMascot=await mascot.boundingBox();
    const baseMascot=await studio.locator('#mascotOrange').boundingBox();
    assert.ok(Math.abs(movedMascot.x+movedMascot.width/2-baseMascot.x-baseMascot.width/2)<3);
    assert.ok(movedMascot.y<initialMascot.y-20);
    await vision.screenshot({path:path.join(root,'tests/results/ultra-pile.png')});
    assert.deepEqual(visionErrors,[], 'no errors after opening Agents and moving a mascot');
    console.log('PASS Agents runs roles, saves isolated follow-up history, and mascots stack on drop');

    await studio.locator('#promptInput').fill('PROPOSE_AGENT_TEST');
    await studio.locator('#promptInput').press('Enter');
    const proposedTask=studio.locator('#chatMessages').getByRole('button',{name:'Подготовить задачу агенту'});
    await proposedTask.waitFor();
    assert.doesNotMatch(await studio.locator('#chatMessages').innerText(),/\[\[agent-task\]\]/);
    const proposalsBefore=requests.length;
    await proposedTask.click();
    assert.equal(await agents.locator('#agentPrompt').inputValue(),'Review the fixture plan');
    assert.equal(requests.length,proposalsBefore,'an agent proposal must wait for user submission');
    await taskModel.click();
    await agents.locator('#agentModelChoices [role="option"]').filter({hasText:'claude-sonnet-5-5'}).click();
    await agents.locator('#btnSendAgent').click();
    await agents.getByText('Claude received it.',{exact:true}).waitFor();
    const beforeInsert=requests.length;
    await agents.getByRole('button',{name:'Вставить ответ в исходный чат'}).click();
    assert.match(await studio.locator('#promptInput').inputValue(),/Claude received it/);
    assert.equal(requests.length,beforeInsert,'returning a reply must only fill the draft');
    await studio.locator('#promptInput').fill('');
    console.log('PASS model proposals require user confirmation; selected agent model and reply handoff work');

    await studio.locator('#btnAddProject').click();
    await studio.locator('#newProjNameInput').fill('Obsidian fixture');
    await studio.locator('#btnCreateProjectConfirm').click();
    await studio.locator('#projPlanPath').waitFor();
    assert.match(await studio.locator('#projPlanPath').inputValue(),/^Projects\/Obsidian fixture-.*\/Plan\.md$/);
    await studio.locator('#btnProjChooseVault').click();
    await studio.locator('#projPlanPath').fill('Projects/Fixture.md');
    await studio.locator('#btnProjBindPlan').click();
    await studio.locator('#btnProjGeneratePlan').waitFor();
    // Projects require a verified project model selection.
    await studio.locator('#btnProjApiCycle').click();
    await studio.locator('.proj-api-opt[data-val="ChatGPT"]').click();
    await studio.locator('#btnProjModelCycle').click();
    await studio.locator('.proj-mdl-opt').first().click();
    await studio.locator('#projPromptInput').fill('Plan the fixture project');
    await studio.locator('#btnProjGeneratePlan').click();
    await studio.locator('#chatMessages').getByText(/Vault plan/).waitFor();
    assert.match(plans.get('Projects/Fixture.md').content,/Verify fixture/);
    const note=plans.get('Projects/Fixture.md');
    plans.set(note.path,{...note,content:'# Updated externally\n- [ ] NEW_DISK_STEP',version:randomUUID()});
    await studio.locator('#promptInput').fill('Continue the project');
    await studio.locator('#promptInput').press('Enter');
    await studio.locator('#chatMessages').getByText('I can see the image.').waitFor();
    const plannedCall=requests.findLast(request=>JSON.stringify(request.payload).includes('Continue the project'));
    assert.match(plannedCall.payload.instructions,/NEW_DISK_STEP/);
    await studio.locator('#btnChatProjectPlan').click();
    const planText=studio.locator('#projPlanText');
    await vision.waitForFunction(()=>document.querySelector('#ultraFrame').contentDocument
      .querySelector('#projPlanText').value.includes('NEW_DISK_STEP'),null,{timeout:5000});
    await planText.fill('# Edited in Dictator\n- [ ] Write test');
    await studio.locator('#btnProjSavePlan').click();
    await studio.locator('#projPlanStatus').getByText('План записан в vault.').waitFor();
    assert.match(plans.get(note.path).content,/Edited in Dictator/);
    const savedProject=await vision.evaluate(()=>DictatorHost.ultraReadHistory().projects.find(project=>project.name==='Obsidian fixture'));
    assert.equal(savedProject.obsidianPlan.path,note.path);
    assert.ok(savedProject.chats.length);
    await studio.locator('#projPlanPath').fill('Projects/AgentPlan.md');
    await studio.locator('#btnProjBindPlan').click();
    await studio.locator('#projPlanStatus').getByText(/Файл появится/).waitFor();
    await studio.locator('#btnProjChooseFolder').click();
    await studio.locator('#btnProjChooseFolder').getByText(/UltraCode-test/).waitFor();
    await studio.locator('#btnProjAgentMode').click();
    await studio.locator('.proj-ag-opt[data-val="Agent"]').click();
    const startAgent=requests.length;
    await studio.locator('#projPromptInput').fill('Execute the fixture plan');
    await studio.locator('#btnProjSend').click();
    await studio.locator('#chatMessages').getByText('I can see the image.').waitFor({timeout:10000});
    const turns=requests.slice(startAgent).filter(r=>r.path.endsWith('/responses'));
    assert.match(turns[0].payload.instructions,/Draft or update the project plan/);
    assert.match(plans.get('Projects/AgentPlan.md').content,/Verify fixture/);
    assert.match(JSON.stringify(turns[1].payload),/Verify fixture/);
    console.log('PASS UltraCode links a vault, writes a model plan, reads external edits on the next turn, and saves project history');

    detectGrok = true;
    const localModels = await vision.evaluate(async () => {
      await DictatorHost.connectSubscription('xai');
      return DictatorHost.ultraCatalog().models;
    });
    assert.ok(localModels.some(model => model.keyId === 'ultra-grok-cli' && model.id === 'grok-4.7'));
    await vision.evaluate(async () => {
      window.open = url => { window.authOpened = url; };
      await DictatorHost.connectSubscription('openai');
    });
    await vision.waitForFunction(() => window.authOpened?.startsWith('https://auth.openai.com/'));
    await vision.locator('[data-direct-status]').locator('..').getByRole('button', { name: 'Отмена' }).click();
    console.log('PASS UltraCode reuses a reported Grok CLI login and automatically opens ChatGPT sign-in');
    directConnected=true;
  await vision.evaluate(()=>dictatorFeatures.refreshDirect(true));
  const startFallback=requests.length;
    const subscriptionFallbackReply=await vision.evaluate(async()=>{
      const state=window.testUltraState;
      state.keys.push({id:'subscription-test',subscription:'openai',provider:'openai-subscription',secret:'@dictator-vault'});
      state.directSubscriptions={openai:{connected:true}};
      return DictatorHost.ultraChat({keyId:'subscription-test',model:'gpt-6.3-astra',mode:'Agent',access:'ask',effort:'max',
        workspace:'C:\\UltraCode-test',messages:[{role:'user',content:'Read smoke.txt'}]});
    });
    assert.equal(subscriptionFallbackReply.text,'Fallback read completed.');
    const fallback=requests.slice(startFallback);
    assert.deepEqual(fallback.map(r=>r.path),['/api/runtime/start','/api/subscriptions/request','/api/ws/tool','/api/subscriptions/request']);
    assert.equal(fallback[1].payload.model,'gpt-6.3-astra');
    assert.deepEqual([fallback[0],fallback[1],fallback[3]].map(r=>r.payload.reasoning),['max','max','max']);
    assert.equal(fallback[2].payload.access,'ask');
    assert.equal(fallback[2].payload.root,'C:\\UltraCode-test');
    console.log('PASS Codex unsupported model retries the same subscription and preserves workspace and permissions');
    await visionContext.close();
  } finally {
    unblock?.();
    await browser.close();
    await new Promise((resolve) => server.close(resolve));
  }
})().catch((err) => { console.error(err); process.exit(1); });
