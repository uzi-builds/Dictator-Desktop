'use strict';
// Run with node tests/workspace-scope.cjs. No microphone, media access, external service, or real profiles.
const { chromium }=require('playwright-core'),assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const web=path.resolve(__dirname,'..','web');
const source=fs.readFileSync(path.join(web,'ultracode.html'),'utf8');
const item=(id,title,project)=>({id,title,project,model:'Fixture',messages:[{role:'user',text:'Question '+id},{role:'assistant',text:'Answer '+id}]});
const binding={vault:{path:'fixture',id:'vault'},path:'plan.md'};
const make=(name,mode,extra)=>({name,id:name,api:'OpenCode',model:'',mode,desc:'',instructions:'instructions '+name,
  files:[],chats:[item(name+'1','Existing '+name,name)],...extra});
const accounts={a:{pinned:[],chats:[item('normal','Regular')],projects:[
  make('Shared','Agent'),make('Own','Agent',{workspace:'C:\\project'}),make('Cleared','Plan',{useDefaultDirectory:true,obsidianPlan:binding}),
  make('Implicit','Agent',{obsidianPlan:binding}),make('Bound','Ask',{obsidianPlan:binding})]}};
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
    ultraWorkspace:()=>window.shared,ultraClearWorkspace:()=>{window.shared=''},
    ultraProjectNotes:()=>({desktop:async()=>({}),read:async binding=>{window.reads++;return {content:'Plan draft',path:binding.path}},
      save:async (binding,content)=>{window.saves++;return {content,path:binding.path}}}),
    ultraProjectDeepSeek:()=>window.direct,
    ultraChat:async args=>{const {keyId,provider,projectProviderId,model,mode,messages,access,workspace,system}=args;
      requests.push({keyId,provider,projectProviderId,model,mode,messages,access,workspace,system});
      return {text:'Fixture reply '+requests.length}}};

   const frame=document.createElement('iframe');frame.srcdoc=source;document.body.append(frame);
  },{profile,lang,source});
  await loc('.conv-item').first().waitFor();await p.waitForTimeout(100);
 }
 const project=async name=>{await click('.proj-sidebar-btn[data-proj="'+name+'"]');await loc('#projectDetailView').waitFor();assert(await loc('#ucGlobalDock').isHidden())};
 const count=()=>p.evaluate(()=>requests.length);
 await p.evaluate(()=>{window.shared='C:\\shared';window.reads=0;window.saves=0;
   window.models=[{id:'opencode/deepseek-v4.1-flash-free',name:'OpenCode · DeepSeek V4.1 Flash',keyId:'ultra-opencode-cli',provider:'opencode',providerName:'OpenCode CLI',providerId:'opencode-cli'}]});
 async function check(name,workspace,mode,reads=0,explicit=false){
   await project(name);
   if(workspace)assert.equal(await loc('#btnProjChooseFolder').innerText(),workspace);
   const n=await count();await loc('#projPromptInput').fill('Question '+name);
   await p.waitForTimeout(100);
   const before=await p.evaluate(()=>[window.reads,window.saves]);
   await click(explicit?'#btnProjGeneratePlan':'#btnProjSend');
   await p.waitForFunction(n=>requests.length>n,n);await loc('#chatView').waitFor();
   await p.waitForTimeout(80);
   const req=await p.evaluate(()=>requests.at(-1)),after=await p.evaluate(()=>[window.reads,window.saves]);
   assert.equal(req.mode,mode);assert.equal(req.workspace,workspace);
   assert.equal(req.keyId,'ultra-opencode-cli');assert.equal(req.access,'ask');
   assert.equal(after[0]-before[0],reads);assert.equal(after[1]-before[1],explicit?1:0);
   if(!reads)assert(!req.system.includes('Plan draft'));
 }
 await mount('a','en');await check('Shared','C:\\shared','Agent');
 await check('Own','C:\\project','Agent');await check('Cleared','','Plan');
 await check('Cleared','','Ask',1,true);
 await p.evaluate(()=>window.shared='');
 await mount('a','ru');await check('Implicit','','Agent');await check('Bound','','Ask',1);
 await check('Own','C:\\project','Agent');
 assert.deepEqual(errors,[]);assert.deepEqual(unwanted,[]);
 console.log('PASS project > shared; manual clear; no implicit Agent/Plan vault I/O; manual plan and existing bound Ask preserved; RU and EN reload');
 }finally{await browser.close()}
})().catch(err=>{console.error(err);process.exitCode=1});