const fs=require('fs'),http=require('http'),assert=require('assert/strict');
const {chromium}=require('playwright-core');
const root=require('path').resolve(__dirname,'..').replace(/\\/g,'/');
fs.mkdirSync('tests/results',{recursive:true});
const web=process.env.DICTATOR_ASSET_ROOT||root+'/web';const html=fs.readFileSync(web+'/index.html','utf8');
// Test-only access to the IIFE. Production exposes no app state.
const pageHtml=html.replace('      applyLanguage(state.lang', '      applyLanguage(state.lang');
const marker='      // Keep local OpenCode, Antigravity & Claude statuses fresh';
const instrumented=pageHtml.replace(marker, `      window.testApp={state,refreshOnboardingAgents,updateOnboardingSetupUI,openOnboarding,setOnboardingStep,finishOnboarding,showModalShell,hideModalShell,openSettingsModal,openKeysModal,openProjectWorkspace,activateChat,createNewChat,renderMessages,renderChatList,saveAll,parseImportConversations,handleImportFile,readZipEntries,importReadZipText,validateKeyRemote,connectSubscription,executeAgentTool,renderKeysUI,renderModelsUI,sendMessage,callLLM,applyLanguage,positionSlashMenu,PROVIDERS,MODES,selectedModelEffort,setModelEffort,updateEffortUI,agentPlannerCandidates,agentWorkerCandidates,applySidebarVisibility};\n${marker}`);
let workspaceExists=true,longApproval=false;let localFailure=false;const localCalls=[];let proxyGate=null;let subscriptionModelsDelay=0;const runtimeFixtures=new Map();let runtimeSerial=0;let fixtureFile=Array.from({length:650},(_,i)=>'FILE_LINE_'+(i+1)).join('\n')+'\nFILE_LAST_LINE_650';
const requests=[];let stateData={keys:[],chats:[],prefs:{onboarded:true,lang:'ru',showSnow:false,agentTools:false,projects:[],autoFailover:false}};
let claudeFixtureActive=false,claudeFixturePolls=0,claudeFixtureFail=false,claudeFixtureConnected=false;
let nativeConnected=false,nativeLogin='off',agentStarted=false,attemptPolls=0;
const server=http.createServer(async(req,res)=>{
  const url=new URL(req.url,'http://localhost');let body='';for await(const chunk of req)body+=chunk;
  requests.push({url:url.pathname,method:req.method,body});
  function json(data){res.setHeader('content-type','application/json');res.end(JSON.stringify(data))}
  if(url.pathname==='/api/info')return json({isDesktop:true,version:'2.5.0'});
  if (url.pathname === '/api/auth/site/restore') return json({ ok: true, account: null, profileVersion: '1' });
  if(url.pathname==='/api/state') {if(req.method==='POST') {stateData=JSON.parse(body);return json({ok:true})}return json({ok: true, profileVersion: '1', data: stateData})}
  if(url.pathname==='/api/proxy'){if(proxyGate)await proxyGate;
    const p=JSON.parse(body);if(p.url?.startsWith('http://127.0.0.1:11434')){const path=new URL(p.url).pathname;localCalls.push({path,body:p.bodyText});const data=path==='/api/tags'?{models:[{name:'gemma4:latest'},{name:'other:latest'}]}:localFailure?{error:'fixture model unavailable'}:{model:'gemma4:latest',message:{content:'LOCAL_ONLY_REPLY'},prompt_eval_count:3,eval_count:4};return json({status:localFailure&&path==='/api/chat'?503:200,body:JSON.stringify(data)})}const match=(p.headersText||'').match(/test-status-(\d+)/);
    if(match)return json({status:Number(match[1]),body:JSON.stringify({error:{message:'Test provider error'}})});
    if(p.bodyText?.includes('SECOND_AGENT_29')){const b=JSON.parse(p.bodyText),hasResult=b.messages.some(m=>m.content?.includes('[Tool result:'));return json({status:200,body:JSON.stringify({choices:[{message:{content:hasResult?'**SECOND_AGENT_DONE**':'<tool_call>{\"name\":\"write_file\",\"arguments\":{\"path\":\"second29.txt\",\"content\":\"SECOND_AGENT_FILE\"}}</tool_call>'}}]})})}
    return json({status:200,body:JSON.stringify({choices:[{message:{content:'Test response'}}],data:[{id:'gpt-test'}]})});
  }
  if(url.pathname==='/api/opencode/start'){agentStarted=true;return json({running:true,installed:true,port:4096})}
  if(url.pathname==='/api/opencode/status')return json({running:agentStarted,installed:true,port:4096});
  if(url.pathname==='/api/agents/status')return json({opencode:{installed:true,runtime:true,running:agentStarted}});
  if(url.pathname==='/api/subscriptions/status'){if(claudeFixtureActive)++claudeFixturePolls;if(claudeFixtureActive&&!claudeFixtureFail&&claudeFixturePolls>=3){claudeFixtureConnected=true;claudeFixtureActive=false}return json({ok:true,providers:{openai:{connected:nativeConnected,label:'Fixture ChatGPT'},anthropic:{connected:claudeFixtureConnected,cliInstalled:claudeFixtureConnected}},login:{status:nativeLogin},claudeLogin:claudeFixtureConnected?{status:'connected'}:claudeFixtureActive?{status:claudeFixtureFail?'error':claudeFixturePolls===1?'installing':'waiting',message:claudeFixturePolls===1?'Устанавливаю Claude Code…':'Ожидаю вход Claude…',log:'Official installer fixture log',error:claudeFixtureFail?'Fixture download failure':''}:{status:'off'}});}
  if(url.pathname==='/api/subscriptions/start'){if(JSON.parse(body).provider==='anthropic'){claudeFixtureActive=true;claudeFixturePolls=0;return json({ok:true,status:'installing'})}nativeLogin='connected';nativeConnected=true;return json({ok:true,url:'https://auth.openai.com/oauth/authorize?fixture=true',status:'waiting'})}
  if(url.pathname==='/api/subscriptions/models'){if(subscriptionModelsDelay)await new Promise(resolve=>setTimeout(resolve,subscriptionModelsDelay));return json(url.searchParams.get('provider')==='anthropic'?{ok:true,models:['claude-sonnet-5-5','claude-opus-5-5'],names:{'claude-sonnet-5-5':'Sonnet 5.5','claude-opus-5-5':'Opus 5.5'},aliases:{sonnet:'claude-sonnet-5-5',opus:'claude-opus-5-5'}}:{ok:true,models:['gpt-fixture-subscription']});}
  if(url.pathname==='/api/subscriptions/request')return json({ok:true,text:'DIRECT_SUBSCRIPTION_REPLY'});
  if(url.pathname==='/api/subscriptions/disconnect'){nativeConnected=false;nativeLogin='off';return json({ok:true})}
  if(url.pathname==='/api/runtime/start'){const args=JSON.parse(body),id='runtime-'+(++runtimeSerial);runtimeFixtures.set(id,{args,status:args.kind==='terminal'?'running':args.mode==='Plan'?'completed':'approval',text:args.kind==='terminal'?'CMD_READY':args.mode==='Plan'?'READ_ONLY_ANALYSIS':'',approved:false});return json({ok:true,id})}
  if(url.pathname==='/api/runtime/poll'){const f=runtimeFixtures.get(url.searchParams.get('id'));const offset=Number(url.searchParams.get('offset'))||0;return json({...(f.args.kind==='terminal'?{dataBase64:Buffer.from(f.text.slice(offset)).toString('base64'),offset:f.text.length}:{}),ok:true,status:f.status,text:f.text,approval:f.status==='approval'?{id:'approval-fixture',tool:'Write',input:longApproval?{command:'powershell '+('VeryLongCommandArgument'.repeat(1000)),cwd:'C:\\fixture',details:'DETAILS_'.repeat(3000)}:{file_path:'fixture.txt'}}:null,trace:[],usage:{}})}
  if(url.pathname==='/api/runtime/answer'){const args=JSON.parse(body),f=runtimeFixtures.get(args.id);f.approved=args.allow;f.status='completed';f.text=args.allow?'OFFICIAL_AGENT_ALLOWED':'OFFICIAL_AGENT_DECLINED';return json({ok:true})}
  if(url.pathname==='/api/runtime/write'){const args=JSON.parse(body),f=runtimeFixtures.get(args.id);f.text+=(args.raw?'':'\n')+args.text;return json({ok:true})}
  if(url.pathname==='/api/runtime/stop'){const f=runtimeFixtures.get(JSON.parse(body).id);if(f)f.status='stopped';return json({ok:true})}
  if(url.pathname==='/api/ws/tool'){const args=JSON.parse(body);if(args.tool==='list_dir')return json(args.path==='notes.txt'?{ok:false,error:'Not a directory'}:{ok:true,entries:[{name:'notes.txt',directory:false}]});if(args.tool==='read_file')return json({ok:true,content:fixtureFile});if(args.tool==='write_file'){fixtureFile=args.content;return json({ok:true})}return json({ok:true})}
  if(url.pathname==='/api/export')return json({ok:true,path:'C:\\fixture\\export.json'});
  if(url.pathname.endsWith('/status'))return json({running:false,installed:false});
  if(url.pathname==='/api/ws/info')return json({ok:true,exists:workspaceExists,root:workspaceExists?(url.searchParams.get('root')||'C:\\test-workspace'):''});
  if(url.pathname==='/api/ws/pick'){workspaceExists=true;return json({ok:true,exists:true,root:'C:\\chosen-workspace'})}
  if(url.pathname.startsWith('/api/'))return json({ok:true});
  if(url.pathname.startsWith('/assets/')){
    const name=url.pathname.slice(8);const path=web+'/' +(['file-support.js','desktop-features.js','plugin-catalog.js','workbench.js','obsidian.js'].includes(name)?name:'vendor/'+name);
    if(!fs.existsSync(path)){res.statusCode=404;return res.end()}
    res.setHeader('content-type',name.endsWith('.css')?'text/css':'application/javascript');return res.end(fs.readFileSync(path));
  }
  res.setHeader('content-type','text/html');res.end(instrumented);
});
(async()=>{
 await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
 const browser=await chromium.launch({executablePath:'C:/Program Files/Google/Chrome/Application/chrome.exe',headless:true,env:{...process.env,TEMP:process.cwd()+"/tests/results",TMP:process.cwd()+"/tests/results"}});
 const context=await browser.newContext({viewport:{width:1440,height:1000}}); const page=await context.newPage();const errors=[];page.setDefaultTimeout(15000);
 page.on('pageerror',err=>errors.push(err.message));
 let oauthConnected=false;const oauthRequests=[];
 await page.route('**/*',route=>{
   const url=new URL(route.request().url());if(url.hostname==='127.0.0.1'&&url.port===String(server.address().port))return route.continue();
   oauthRequests.push({path:url.pathname,method:route.request().method(),body:route.request().postData()});
   let data={data:[],providers:[],healthy:false};
   if(url.pathname==='/provider/auth')data={openai:[{type:'api',label:'API key'},{type:'oauth',label:'ChatGPT subscription'}]};
   if(url.pathname.endsWith('/oauth/authorize'))data={url:'https://example.test/sign-in',method:'code',instructions:'Paste the test code'};
   if(url.pathname.endsWith('/oauth/callback')){oauthConnected=true;data=true}
   if(url.pathname==='/api/integration/openai')data={data:{connections:oauthConnected?[{type:'credential',label:'Test account'}]:[]}};
   if(url.pathname==='/api/integration/xai')data={data:{methods:[{id:'device-test',type:'oauth',label:'Device code'}],connections:[]}};
   if(url.pathname==='/api/integration/xai/connect/oauth')data={data:{attemptID:'fixture-attempt',user_code:'ABCD-EFGH',url:'https://example.test/device',instructions:'Enter the device code',mode:'auto',interval:1,time:{expires:Date.now()+60000}}};
   if(url.pathname==='/api/integration/attempt/fixture-attempt')data={data:{status:++attemptPolls>=4?'complete':'pending'}};
   return route.fulfill({status:200,contentType:'application/json',body:JSON.stringify(data)});
 });
 try {
  await page.goto('http://127.0.0.1:'+server.address().port);await page.waitForFunction(()=>window.testApp&&!document.getElementById('appSplash'));await page.locator('#onboardingModal').waitFor({state:'hidden'});
  assert.deepEqual(errors,[]); console.log('PASS app boots without JS exceptions');
  let groups=0;const results=[];const pass=(name,data)=>{groups++;results.push({name,data});console.log('PASS '+name)};
  const dock=page.locator('#workbenchDock'),starter=page.locator('.quick-starter').first();
  async function settled(){await page.waitForFunction(()=>!document.getElementById('workbenchDock').classList.contains('is-moving'))}
  const readStarter=()=>starter.evaluate(e=>{const s=getComputedStyle(e),i=getComputedStyle(e.querySelector('svg'));return {transform:s.transform,icon:i.transform,opacity:getComputedStyle(e,'::before').opacity,height:e.offsetHeight,width:e.offsetWidth,x:e.offsetLeft,y:e.offsetTop}});
  const before=await readStarter();await starter.hover();await page.waitForTimeout(280);const hovered=await readStarter();assert.notEqual(hovered.transform,before.transform);assert.notEqual(hovered.icon,before.icon);assert.equal(Number(hovered.opacity),1);assert.equal(hovered.height,before.height);assert.equal(hovered.width,before.width);assert.equal(hovered.y,before.y);await page.mouse.move(10,60);await page.waitForTimeout(280);assert.equal((await readStarter()).transform,before.transform);pass('hover highlights and moves the row/icon smoothly without layout shifts; leaving reverses it');
  await starter.click();assert.equal(await page.locator('#promptInput').inputValue(),await starter.getAttribute('data-prompt'));
  await page.locator('.quick-starter').nth(1).click();await page.locator('#keysModal.is-visible').waitFor();await page.evaluate(()=>testApp.hideModalShell(document.getElementById('keysModal')));await page.waitForTimeout(550);await page.locator('.quick-starter').nth(2).click();assert.equal(await page.locator('#promptInput').inputValue(),await page.locator('.quick-starter').nth(2).getAttribute('data-prompt'));pass('all three starters retain their actions');
  await page.keyboard.press('Tab');await starter.focus();await page.keyboard.press('Shift');assert.equal(await starter.evaluate(e=>e.matches(':focus-visible')),true);assert.ok((await starter.evaluate(e=>getComputedStyle(e).boxShadow))!=='none');pass('keyboard focus remains visible');
  const samples=await page.evaluate(async()=>{
    const d=document.getElementById('workbenchDock'),f=d.querySelector('.workbench-frame'),main=document.getElementById('mainCanvas');
    async function record(action){const rows=[];action();const start=performance.now();while(performance.now()-start<550){await new Promise(requestAnimationFrame);rows.push({time:performance.now()-start,width:d.getBoundingClientRect().width,frame:f.getBoundingClientRect().width,main:main.getBoundingClientRect().width,hidden:d.hidden,moving:d.classList.contains('is-moving')})}return rows}
    return {opening:await record(()=>dictatorWorkbench.open()),closing:await record(()=>dictatorWorkbench.close())};
  });
  for(const [kind,rows]of Object.entries(samples)){const visible=rows.filter(r=>!r.hidden),full=Math.max(...visible.map(r=>r.width));assert.ok(visible.some(r=>r.width>8&&r.width<full-8),kind+' has intermediate widths');assert.ok(Math.max(...visible.map(r=>r.frame))-Math.min(...visible.map(r=>r.frame))<1,'inner surface stays fixed');for(let i=1;i<rows.length;i++)assert.ok(kind==='opening'?rows[i].width>=rows[i-1].width-1:rows[i].width<=rows[i-1].width+1,kind+' monotonic width');if(kind==='closing'){const last=visible.at(-1);assert.ok(last.width<8,'no large final close snap: '+last.width)}}
  assert.equal(await dock.evaluate(e=>e.hidden&&e.inert&&!document.body.classList.contains('workbench-open')),true);pass('desktop panel animates layout in both directions while its content stays full width',samples);
  await page.evaluate(async()=>{for(let i=0;i<13;i++){document.getElementById('workbenchToggleBtn').click();await new Promise(r=>setTimeout(r,25))}});await settled();assert.equal(await dock.getAttribute('aria-hidden'),'false');assert.equal(await dock.evaluate(e=>!e.hidden&&!e.inert&&e.classList.contains('is-open')),true);await page.waitForTimeout(750);assert.equal(await dock.evaluate(e=>e.hidden),false);
  await page.evaluate(()=>dictatorWorkbench.openNotes());await page.locator('.obsidian-view').waitFor();assert.equal(await page.locator('.workbench-tab [aria-selected=true]').innerText(),'Заметки');await page.evaluate(()=>dictatorWorkbench.close());await page.waitForTimeout(70);await page.evaluate(()=>dictatorWorkbench.openNotes());await settled();await page.locator('.obsidian-view').waitFor();assert.equal(await page.locator('.workbench-tab [aria-selected=true]').innerText(),'Заметки');pass('rapid toggles and interrupted close keep Notes visible with no stale timer or blocked input');
  const preferred=await dock.boundingBox();await page.setViewportSize({width:390,height:740});await page.waitForTimeout(100);await page.setViewportSize({width:1440,height:1000});await page.waitForFunction(w=>Math.abs(document.getElementById('workbenchDock').getBoundingClientRect().width-w)<1,preferred.width);assert.equal(await page.evaluate(()=>testApp.state.workbenchWidth),undefined);pass('responsive window changes preserve the default panel width without persisting a clamped value');
  await page.mouse.move(10,60);await page.locator('.workbench-grip').hover();await page.mouse.down();const drag=[];for(const x of [1000,900,1100,800,1020]){await page.mouse.move(x,350);await page.waitForTimeout(20);drag.push(await dock.evaluate(e=>({width:e.getBoundingClientRect().width,frame:e.querySelector('.workbench-frame').getBoundingClientRect().width,animations:e.getAnimations().length,resizing:e.classList.contains('is-resizing')})))}await page.mouse.up();assert.ok(drag.every(r=>Math.abs(r.width-r.frame)<1&&r.animations===0&&r.resizing),JSON.stringify(drag));assert.equal(await dock.evaluate(e=>e.classList.contains('is-resizing')),false);pass('video regression: dragged panel and inner frame track each other exactly without easing lag');
  await page.locator('.workbench-grip').focus();await page.keyboard.press('ArrowLeft');await page.waitForTimeout(450);const resized=await dock.boundingBox();await page.locator('.workbench-grip').press('ArrowRight');await page.waitForTimeout(450);const restored=await dock.boundingBox();assert.ok(resized.width>restored.width);pass('panel resize still works after animation');
  await page.evaluate(()=>dictatorWorkbench.add('terminal'));await settled();assert.equal(await page.locator('.workbench-terminal').count(),1);await page.evaluate(()=>dictatorWorkbench.close());await settled();await page.evaluate(()=>dictatorWorkbench.open());await settled();assert.equal(await page.locator('.workbench-terminal').count(),1);pass('PowerShell tab survives close/reopen without being recreated');
  await page.evaluate(()=>dictatorWorkbench.add('browser'));await settled();await page.locator('.workbench-browser-surface').waitFor();await page.evaluate(()=>dictatorWorkbench.close());await settled();await page.evaluate(()=>dictatorWorkbench.openNotes());await settled();pass('browser and Notes tabs remain usable after panel transitions');
  await page.setViewportSize({width:390,height:740});await settled();const compact=await dock.boundingBox();assert.ok(compact.x>=0&&compact.x+compact.width<=391);const mobile=await page.evaluate(async()=>{const d=document.getElementById('workbenchDock');dictatorWorkbench.close();await new Promise(r=>setTimeout(r,80));const closing=getComputedStyle(d).transform;dictatorWorkbench.open();await new Promise(r=>setTimeout(r,80));return {closing,opening:getComputedStyle(d).transform,visible:!d.hidden}});assert.notEqual(mobile.closing,'none');assert.equal(mobile.visible,true);await settled();assert.equal(await dock.evaluate(e=>e.inert),false);pass('narrow-window overlay slides and reverses without viewport overflow');
  await page.evaluate(()=>dictatorWorkbench.close());await page.waitForTimeout(60);await page.setViewportSize({width:1440,height:1000});await settled();assert.equal(await dock.evaluate(e=>e.hidden),true);await page.evaluate(()=>dictatorWorkbench.openNotes());await settled();assert.equal(await dock.evaluate(e=>e.hidden),false);pass('resizing across layout breakpoint during close leaves a consistent state');
  await page.emulateMedia({reducedMotion:'reduce'});await page.evaluate(()=>dictatorWorkbench.close());assert.equal(await dock.evaluate(e=>e.hidden),true);await starter.hover();const reduced=await readStarter();assert.equal(reduced.transform,'none');assert.equal(reduced.icon,'none');await page.evaluate(()=>dictatorWorkbench.openNotes());assert.equal(await dock.evaluate(e=>e.hidden),false);assert.equal(await dock.evaluate(e=>getComputedStyle(e).transitionDuration),'0s');pass('reduced-motion removes sliding/icon movement and closes immediately');
  await page.emulateMedia({reducedMotion:'no-preference'});await page.evaluate(()=>{dictatorWorkbench.close();document.getElementById('agentsToggleBtn').click()});await page.waitForTimeout(500);assert.equal(await dock.evaluate(e=>e.hidden),true);assert.equal(await page.evaluate(()=>document.body.classList.contains('workbench-open')),false);assert.deepEqual(errors,[]);pass('Agents panel handoff leaves no hidden workbench layout or JavaScript errors');
  await page.evaluate(()=>dictatorWorkbench.openNotes());await settled();await page.screenshot({path:'tests/results/motion-2.12.2.png'});
  fs.writeFileSync('tests/results/motion-2.12.2-results.json',JSON.stringify({passed:true,groups,errors,results},null,2));
 }catch(error){console.error(errors);await page.screenshot({path:'tests/results/motion-2.12.2-failure.png'});throw error}finally{await browser.close();server.close()}
})().catch(error=>{console.error(error);server.close();process.exitCode=1});
