'use strict';
// Run with node tests/archive-voice.cjs. No microphone, media access, external service, or real profiles.
const { chromium }=require('playwright-core'),assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const web=path.resolve(__dirname,'..','web');
const source=fs.readFileSync(path.join(web,'ultracode.html'),'utf8');
const item=(id,title,project)=>({id,title,project,model:'Fixture',messages:[{role:'user',text:'Question '+id},{role:'assistant',text:'Answer '+id}]});
const accounts={
 a:{pinned:[item('p','Pinned')],chats:[item('a','Settings'),item('b','Beta')],projects:[
  {id:'z',name:'Z',files:[],instructions:'',desc:'fixture',api:'Fixture',model:'Fixture',chats:[item('z1','One','Z'),item('z2','Two','Z')]}]},
 b:{chats:[item('a','Other profile')]}
};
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
   const catalog=()=>({accounts:{chatgpt:true},models:[{id:'m',name:'Fixture',keyId:'fixture',provider:'chatgpt',providerName:'Fixture',active:true}]});
   window.DictatorHost={ultraReadHistory:()=>structuredClone(stores[profile]),ultraSaveHistory:data=>{stores[profile]=structuredClone(data)},
    ultraLanguage:()=>lang,ultraReadStyle:()=>({motion:'off',scene:'plain'}),ultraCatalog:catalog,ultraStatus:async()=>catalog(),
    ultraChat:args=>{requests.push(args.messages);return new Promise(ok=>window.release=()=>ok({text:'Late answer'}))}};
   const frame=document.createElement('iframe');frame.srcdoc=source;document.body.append(frame);
  },{profile,lang,source});
  await loc('.conv-item').first().waitFor();await p.waitForTimeout(100);
 }
 const conv=id=>'.conv-item[data-id="'+id+'"]';
 const menu=async selector=>{await loc(selector).click({button:'right'});await click('#ctxArchiveChat')};
 const saved=()=>p.evaluate(()=>stores.a);
 await mount('a');
 await click(conv('a'));await input.fill('draft A');
 await loc(conv('a')).focus();await p.keyboard.press('Shift+F10');await p.keyboard.press('Escape');
 assert.equal(await loc(conv('a')).evaluate(x=>document.activeElement===x),true);
 await p.keyboard.press('Shift+F10');await p.keyboard.press('ArrowDown');await p.keyboard.press('Enter');
 assert.equal(await loc(conv('a')).count(),0);
 assert.equal(await input.inputValue(),'');
 assert((await saved()).chats[0].archivedAt);
 await click('#btnNavBack');assert(await loc('#chatView').isHidden());
 await click('#btnArchive');assert.equal(await loc('#archiveList button').count(),1);
 assert.match(await loc('#archiveList').innerText(),/Settings/);
 await click('#archiveList button');await click(conv('a'));assert.equal(await input.inputValue(),'draft A');
 assert.match(await loc('#chatMessages').innerText(),/Answer a/);
 console.log('PASS Shift+F10, Escape and focus, active archive, skipped history, restore with messages and unsent draft');
 await menu(conv('p'));await menu(conv('a'));await menu('.proj-subchat-btn[data-cid="z1"]');
 await click('.proj-sidebar-btn[data-proj="Z"]');
 assert.equal(await loc('.proj-chat-row').count(),1);
 assert.equal(await loc('.proj-chat-row').getAttribute('data-cidx'),'1');
 await click('.proj-chat-row');assert.match(await loc('#chatMessages').innerText(),/Answer z2/);
 await click('.proj-sidebar-btn[data-proj="Z"]');await menu('.proj-chat-row');
 assert.equal(await loc('.proj-chat-row').count(),0);
 const snapshot=await saved();
 assert.deepEqual(snapshot.projects[0].chats.map(x=>!!x.archivedAt),[true,true]);
 assert(snapshot.pinned[0].archivedAt);
 await mount('b');await click('#btnArchive');assert(await loc('#archiveEmpty').isVisible());assert.match(await loc(conv('a')).innerText(),/Other profile/);
 await mount('a','en');await click('#btnArchive');assert.equal(await loc('#archiveList button').count(),4);
 assert.equal(await loc('#archiveList button').first().innerText(),'Restore');
 for(let i=0;i<4;i++)await loc('#archiveList button').first().click();
 await mount('a');assert.equal(await loc('.proj-subchat-btn').count(),2);assert.equal(await loc('#pinnedList .conv-item').count(),1);
 console.log('PASS pinned and two project rows, stable original indices, independent profile with overlapping ID, EN/RU and synthetic reload');
 await click(conv('a'));await input.fill('Question in progress');await input.press('Enter');
 await p.waitForFunction(()=>requests.length===1,null,{timeout:4000});
 await menu(conv('a'));assert.equal(await loc(conv('a')).count(),1);assert.match(await loc('#toast').innerText(),/остановите|stop/i);
 await click(conv('b'));await input.fill('Keep me');await p.evaluate(()=>release());
 await p.waitForFunction(()=>stores.a.chats[0].messages.at(-1)?.text==='Late answer',null,{timeout:4000});
 assert.equal(await input.inputValue(),'Keep me');assert(!/Late answer/.test(await loc('#chatMessages').innerText()));
 await menu(conv('a'));assert.equal(await loc(conv('a')).count(),0);
 console.log('PASS active generation cannot be archived, late answer stays in its own chat, archive after completion');
 const mic=loc('#btnMic'),voice=fn=>mic.evaluate(fn);
 await mic.click();assert.match(await loc('#toast').innerText(),/Win\+H/);
 await voice(()=>{
   window.mode='downloadable';window.started=0;window.built=0;window.aborted=0;window.checks=[];
   window.SpeechRecognition=class {
    static async available(args){checks.push(args);return mode==='wait'?new Promise(ok=>window.resume=ok):mode}
    get processLocally(){return this.local}set processLocally(x){this.local=x}
    constructor(){window.built++}
    start(){if(!this.processLocally)throw Error('Must be local');window.started++;window.engine=this;this.onstart()}
    abort(){window.aborted++}
    stop(){this.onend()}
   };
 });
 await mic.click();assert.equal(await voice(()=>built),0);
 await voice(()=>window.mode='available');
 await input.evaluate(x=>x.setSelectionRange(5,7));await mic.click();
 assert.equal(await mic.getAttribute('aria-pressed'),'true');
 assert.deepEqual(await voice(()=>checks.at(-1)),{langs:['ru-RU'],processLocally:true});
 await voice(()=>engine.onresult({results:[{0:{transcript:'this'},isFinal:true}]}));
 assert.equal(await input.inputValue(),'Keep this');assert.equal(await mic.getAttribute('aria-pressed'),'false');
 await mic.click();await voice(()=>engine.onerror({error:'not-allowed'}));assert.match(await loc('#toast').innerText(),/разрешения/);
 await mic.click();await mic.click();assert.equal(await mic.getAttribute('aria-pressed'),'false');
 await mic.click();await voice(()=>window.late=engine.onresult);await click(conv('p'));
 await voice(()=>late({results:[{0:{transcript:'discard'},isFinal:true}]}));assert.equal(await input.inputValue(),'');
 await click(conv('b'));assert.equal(await input.inputValue(),'Keep this');
 await voice(()=>window.mode='wait');await mic.click();const before=await voice(()=>built);await click(conv('p'));await voice(()=>resume('available'));
 assert.equal(await voice(()=>built),before);
 assert.equal(await p.evaluate(()=>requests.length),1);
 assert.deepEqual(errors,[]);assert.deepEqual(unwanted,[]);
 console.log('PASS mocked local-only recognition, unsupported fallback, no install or auto-send, selection edit, permission, stop, stale results and async availability');
 }finally{await browser.close()}
})().catch(err=>{console.error(err.message.slice(0,700),err.stack?.split('\n').slice(-2));process.exitCode=1});
