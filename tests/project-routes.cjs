'use strict';
// Run with node tests/project-routes.cjs. No microphone, media access, external service, or real profiles.
const { chromium }=require('playwright-core'),assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const web=path.resolve(__dirname,'..','web');
const source=fs.readFileSync(path.join(web,'ultracode.html'),'utf8');
const item=(id,title,project)=>({id,title,project,model:'Fixture',messages:[{role:'user',text:'Question '+id},{role:'assistant',text:'Answer '+id}]});
const host=fs.readFileSync(path.join(web,'index.html'),'utf8');
const models=[
 ['claude','anthropic','c','claude-sonnet-5-5','Claude'],
 ['chatgpt','openai','g1','gpt-6.3-astra','GPT'],
 ['chatgpt','openai','g2','gpt-6.3-astra','GPT'],
 ['gemini','gemini','m','gemini-4-neon','Gemini Neon'],
 ['grok','grok','x','grok-4.7','Grok 4.7'],
 ['opencode','opencode-cli','ultra-opencode-cli','opencode/deepseek-v4.1-flash-free','OpenCode · DeepSeek V4.1 Flash']
].map(([provider,providerId,keyId,id,name],i)=>({provider,providerId,keyId,id,name,providerName:providerId==='opencode-cli'?'OpenCode CLI':providerId,active:!i,tag:'fixture'}));
const state={keys:[{id:'d',provider:'deepseek',validation:{status:'connected',authenticated:true,models:['deepseek-v4-flash','unknown']}},
 {id:'not-verified',provider:'deepseek'},{id:'other',provider:'deepseek',validation:{status:'connected',authenticated:true},baseUrl:'https://test.invalid'}]};
const helper=host.slice(host.indexOf('function ultraProjectDeepSeek()'),host.indexOf('async function ultraRefreshStatus()'));
const {ultraProjectDeepSeek,ultraProjectReady}=Function('state','ultraCatalog',
 "const PROVIDERS={deepseek:{baseUrl:'https://api.deepseek.com/v1',models:['deepseek-v4-flash']}},ultraKeyReady=()=>true,modelLimits=()=>null,ultraContextLabel=()=>'',modelEffortOptions=()=>[],selectedModelEffort=()=>'';\n"+
 helper+'\nreturn {ultraProjectDeepSeek,ultraProjectReady}')(state,()=>({models}));
assert.equal(ultraProjectDeepSeek().length,1);
assert(host.includes('!ultraProjectReady(args)'));
const make=(name,api='OpenCode',model='')=>({name,id:name,api,model,workspace:'fixture/'+name,desc:'',instructions:'instructions '+name,files:['note.txt'],chats:[item(name+'1','Existing '+name,name)]});
const accounts={a:{pinned:[],chats:[item('normal','Regular')],projects:[make('Free'),make('Paid','OpenAI','GPT'),make('Legacy','Gemini API','Gemini Neon'),make('Old','OpenRouter','unknown'),
 {...make('Notes'),obsidianPlan:{vault:{path:'fixture',id:'vault'},path:'plan.md'}}]}};

(async()=>{
 const browser=await chromium.launch({executablePath:process.env.CHROME_PATH||'C:/Program Files/Google/Chrome/Application/chrome.exe',headless:true});
 try {
 const p=await browser.newPage({viewport:{width:1360,height:850},permissions:[]});p.setDefaultTimeout(4800);
 const errors=[],unwanted=[];p.on('pageerror',e=>{errors.push(e.message);console.error(e.message,e.stack?.slice(0,200))});
 await p.addInitScript(()=>{
  Object.defineProperty(window,'SpeechRecognition',{value:undefined,writable:true,configurable:true});
  Object.defineProperty(window,'webkitSpeechRecognition',{value:undefined,writable:true,configurable:true});
  if(navigator.mediaDevices)navigator.mediaDevices.getUserMedia=()=>{throw Error('Media access forbidden')};
 });
 await p.route('**/*',r=>{
  const u=new URL(r.request().url()),name=path.basename(u.pathname);
  if(u.origin==='http://127.0.0.1:19849'&&u.pathname==='/')return r.fulfill({contentType:'text/html',body:'<!doctype html><meta charset="utf-8"><style>body{margin:0}iframe{width:100%;height:100vh;display:block;border:0}</style><script src="/assets/brand-icons.js"></script>'});
  if(u.origin==='http://127.0.0.1:19849'&&['tailwind.css','xterm.css','brand-icons.js'].includes(name)){
   const direct=path.join(web,name);return r.fulfill({path:fs.existsSync(direct)?direct:path.join(web,'vendor',name)});
  }
  unwanted.push(name);return r.abort();
 });
 await p.goto('http://127.0.0.1:19849/');
 await p.evaluate(fixtures=>{window.stores=fixtures;window.requests=[]},accounts);
 const f=p.frameLocator('iframe'),loc=s=>f.locator(s),click=s=>loc(s).click(),input=loc('#promptInput');
 async function mount(profile,lang='ru'){
  await p.evaluate(({profile,lang,source})=>{
   document.querySelector('iframe')?.remove();
   const catalog=()=>({accounts:{chatgpt:true,gemini:true,grok:true,claude:true},models:window.models});
   window.DictatorHost={ultraReadHistory:()=>structuredClone(stores[profile]),ultraSaveHistory:data=>{stores[profile]=structuredClone(data)},
    ultraLanguage:()=>lang,ultraReadStyle:()=>({motion:'off',scene:'plain'}),ultraCatalog:catalog,ultraStatus:async()=>catalog(),
    ultraProjectNotes:()=>({desktop:async()=>({}),read:async binding=>({content:'Plan draft',path:binding.path}),
     save:async (binding,content)=>{window.savedPlan=content;return {content,path:binding.path}}}),
    ultraProjectDeepSeek:()=>window.direct,
    ultraChat:async args=>{const {keyId,provider,projectProviderId,model,mode,messages,access,workspace,system}=args;
      requests.push({keyId,provider,projectProviderId,model,mode,messages,access,workspace,system});
      return {text:'Fixture reply '+requests.length}}};

   const frame=document.createElement('iframe');frame.srcdoc=source;document.body.append(frame);
  },{profile,lang,source});
  await loc('.conv-item').first().waitFor();await p.waitForTimeout(100);
 }
 const conv=id=>'.conv-item[data-id="'+id+'"]';
 const saved=()=>p.evaluate(()=>stores.a);
 const project=async name=>{await click('.proj-sidebar-btn[data-proj="'+name+'"]');await loc('#projectDetailView').waitFor();assert(await loc('#ucGlobalDock').isHidden())};
 const provider=async name=>{await click('#btnProjApiCycle');await click('.proj-api-opt[data-val="'+name+'"]');await p.waitForTimeout(100)};
 const pick=async n=>{await click('#btnProjModelCycle');await loc('.proj-mdl-opt').nth(n).click();await p.waitForTimeout(100)};
 const count=()=>p.evaluate(()=>requests.length);
 const send=async (keyId,name,mode='Ask',button='#btnProjSend')=>{
   const n=await count();await loc('#projPromptInput').fill('Question '+name);await click(button);
   await p.waitForFunction(n=>requests.length>n,n);await loc('#chatView').waitFor();await loc('#ucGlobalDock').waitFor();
   const req=await p.evaluate(()=>requests.at(-1));assert.equal(req.keyId,keyId);assert.equal(req.mode,mode);assert.equal(req.workspace,'fixture/'+name);
   assert(ultraProjectReady(req));assert.equal(req.access,'ask');assert(req.messages.at(-1).content.includes('Question '+name));
   assert(!ultraProjectReady({...req,projectProviderId:'bad-route'}));assert(!ultraProjectReady({...req,model:'other'}));return req;
 };
 const noSend=async()=>{const n=await count();await loc('#projPromptInput').fill('Keep this draft');await click('#btnProjSend');assert.equal(await count(),n);assert.equal(await loc('#projPromptInput').inputValue(),'Keep this draft')};
 await p.evaluate(({models,direct})=>Object.assign(window,{models,direct}),{models,direct:ultraProjectDeepSeek()});
 await mount('a','en');
 await loc('#btnProjects').press('Enter');await loc('#projectsView').waitFor();
 assert.equal(await loc('#btnProjects').innerText(),'Projects');
 assert.equal(await loc('#btnProjects').getAttribute('aria-current'),'page');
 assert(await loc('#projectsHubGrid .proj-hub-card').count()>0);
 await loc('#projectsHubGrid .proj-hub-card[data-proj="Free"]').click();await loc('#projectDetailView').waitFor();
 assert.equal(await loc('#btnProjects').getAttribute('aria-current'),'page');
 await p.setViewportSize({width:840,height:720});await mount('a','ru');
 await click('#btnMobileMenu');assert.equal(await loc('#btnProjects').innerText(),'Проекты');
 await click('#btnProjects');await loc('#projectsView').waitFor();
 assert.equal(await loc('#btnProjects').getAttribute('aria-current'),'page');
 assert(await loc('#sidebarBackdrop').isHidden());
 await p.setViewportSize({width:1440,height:940});
 console.log('PASS sidebar Projects navigation EN/RU, keyboard, detail highlight and compact drawer');
 await mount('a','en');await project('Free');
 assert.equal(await loc('#projApiName').textContent(),'DeepSeek');assert.match(await loc('#projModelName').textContent(),/DeepSeek.*OpenCode Free/);
 assert.deepEqual(await loc('.proj-api-opt').evaluateAll(a=>a.map(x=>x.dataset.val)),['DeepSeek','Grok','ChatGPT','Gemini','Claude']);
 await loc('#btnProjAttach').waitFor();await send('ultra-opencode-cli','Free');
 assert.match(await loc('#activeModelName').textContent(),/DeepSeek/);
 await input.fill('follow up');await click('#btnSend');await p.waitForFunction(()=>requests.length===2);
 assert.equal(await p.evaluate(()=>requests[1].keyId),'ultra-opencode-cli');
 await click('#btnModelMenu');assert.equal(await loc('.model-opt[data-key=c]').count(),1);
 await click('.model-opt[data-key=x]');await input.fill('follow up Grok');await click('#btnSend');
 await p.waitForFunction(()=>requests.length===3);assert.equal(await p.evaluate(()=>requests[2].keyId),'x');
 console.log('PASS DeepSeek Free → project follow-up → Grok, no global Claude selection in project');
 await project('Paid');await noSend();await provider('ChatGPT');await pick(1);await send('g2','Paid');
 await project('Legacy');await send('m','Legacy');
 await project('Old');await noSend();await provider('Grok');await pick(0);
 await click('#btnProjAgentMode');await click('.proj-ag-opt[data-val=Agent]');await send('x','Old','Agent');
 await project('Free');await provider('DeepSeek');await pick(1);await send('d','Free');
 await project('Old');await provider('Claude');await pick(0);
 const claude=await send('c','Old','Agent');assert.equal(claude.provider,'claude');assert.equal(claude.projectProviderId,'anthropic');
 assert.match(await loc('#activeModelName').textContent(),/Claude/);
 console.log('PASS Claude in Projects with verified Anthropic routing; appears in project threads');
 await project('Notes');await provider('Gemini');await pick(0);await send('m','Notes','Ask','#btnProjGeneratePlan');
 assert.match(await p.evaluate(()=>savedPlan),/Fixture reply/);
 console.log('PASS duplicate names, supported legacy and stale legacy, Grok Agent, DeepSeek direct, Gemini + Obsidian plan');
 await mount('a','ru');await project('Free');assert.match(await loc('#projModelName').textContent(),/deepseek-v4-flash/);
 await project('Paid');assert.match(await loc('#projModelName').textContent(),/GPT.*#2/);await send('g2','Paid');
 await project('Legacy');assert.equal(await loc('#projApiName').textContent(),'Gemini');
 await click('.conv-item[data-id=normal]');assert.match(await loc('#activeModelName').textContent(),/Claude/);
 assert.deepEqual((await saved()).chats,accounts.a.chats);
 for(const meta of (await saved()).projects)assert.deepEqual(meta.chats.at(-1),JSON.parse(JSON.stringify(accounts.a.projects.find(x=>x.name===meta.name).chats[0])));
 await p.evaluate(()=>{window.models=window.models.filter(m=>m.keyId==='c'||m.keyId==='g1');window.direct=[]});
 await mount('a','ru');await project('Paid');await noSend();assert.match(await loc('#projectRouteStatus').textContent(),/Выберите модель/);
 await project('Legacy');await noSend();assert.match(await loc('#projectRouteStatus').textContent(),/нет доступных/);
 await project('Free');await noSend();await provider('Grok');await noSend();assert.match(await loc('#projectRouteStatus').textContent(),/нет доступных/);
 await mount('a','en');await project('Free');await noSend();assert.match(await loc('#projectRouteStatus').textContent(),/no models available/);
 console.log('PASS RU + EN; reload and lost key, no silent fallback, regular model and existing history unchanged');
 assert.deepEqual(errors,[]);assert.deepEqual(unwanted,[]);
 }finally{await browser.close()}
})().catch(err=>{console.error(err);process.exitCode=1});
