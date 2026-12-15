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
  if(url.pathname==='/api/ollama/start')return json({ok:true,servers:[{url:'http://127.0.0.1:11434',models:[{name:'gemma4:latest'},{name:'other:latest'}]}]});
  if(url.pathname==='/api/proxy'){if(proxyGate)await proxyGate;
    const p=JSON.parse(body);if(p.url?.startsWith('http://127.0.0.1:11434')){const path=new URL(p.url).pathname;localCalls.push({path,body:p.bodyText});const data=path==='/api/tags'?{models:[{name:'gemma4:latest'},{name:'other:latest'}]}:localFailure?{error:'fixture model unavailable'}:{model:'gemma4:latest',message:{content:'LOCAL_ONLY_REPLY'},prompt_eval_count:3,eval_count:4};return json({status:localFailure&&path==='/api/chat'?503:200,body:JSON.stringify(data)})}const match=(p.headersText||'').match(/test-status-(\d+)/);
    if(match)return json({status:Number(match[1]),body:JSON.stringify({error:{message:'Test provider error'}})});
    if(p.url==='https://openrouter.ai/api/v1/key')return json({status:200,body:JSON.stringify({data:{label:'fixture'}})});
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
  if(url.pathname==='/api/runtime/write'){const args=JSON.parse(body),f=runtimeFixtures.get(args.id);f.text+=(args.raw?'':'\n')+(args.bytesBase64?Buffer.from(args.bytesBase64,'base64').toString('utf8'):args.text);return json({ok:true})}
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
  await page.goto('http://127.0.0.1:'+server.address().port);await page.waitForFunction(()=>window.testApp);await page.waitForTimeout(1000);
  assert.deepEqual(errors,[]); console.log('PASS app boots without JS exceptions');
  if(process.env.TEST_PLUGINS){
    nativeConnected=claudeFixtureConnected=true;
    await require('./plugin-catalog-smoke.cjs')({page,requests,errors,state:()=>stateData});
    return;
  }
  if(process.env.TEST_DEVICE_SAVE){
    page.setDefaultTimeout(7500);
    const $=s=>page.locator(s);
    let authStarts=0;
    await page.route('**/api/auth/site/start',route=>{++authStarts;return route.fulfill({json:{ok:false,error:'email_registration_unavailable'}})});
    const name='Device Tester', email='tester@synthetic.invalid';
    await $('#accountBtn').click();
    await $('#accName').fill(name);await $('#accEmail').fill(email);
    await $('#accSaveBtn').click();
    await page.waitForTimeout(650);
    console.log('Save',await page.evaluate(()=>({open:!!document.querySelector('#accountModal.is-visible'),label:document.querySelector('#accountNameLabel').textContent,notice:document.querySelector('#accAuthError').textContent})),stateData.prefs.account?.name);
    assert.equal(await $('#accountModal').isVisible(),false,'guest Save must close the account form');
    assert.equal(authStarts,0);
    assert.equal(stateData.prefs.account?.name,name);
    assert.equal(stateData.prefs.account?.email,email);
    assert.equal(!!stateData.prefs.account?.website,false);
    assert.equal(!!stateData.prefs.account?.verified,false);
    await page.reload();await page.waitForFunction(()=>window.testApp);
    await page.waitForFunction(n=>document.querySelector('#accountNameLabel').textContent===n,name,{timeout:6000});
    await $('#accountBtn').click();
    assert.equal(await $('#accName').inputValue(),name);assert.equal(await $('#accEmail').inputValue(),email);
    console.log('PASS guest Save and reload via account modal without any backend login');
    await $('#accCloseBtn').click();
    await $('#footerSettingsBtn').click();
    await $('.settings-tab-btn[data-tab="integrations"]').click();
    await $('#intgAccountBtn').click();
    assert.equal(await $('#accName').inputValue(),name);
    await $('[data-acc-provider="dictator"]').click();
    await $('#accAuthError').waitFor({state:'visible'});
    await page.waitForFunction(()=>document.querySelector('#accAuthError').textContent.match(/не включена|не создан|not active|not created/i),null,{timeout:5000});
    assert.equal(authStarts,1);assert.equal(stateData.prefs.account.name,name);
    assert.equal(!!stateData.prefs.account.website,false);
    console.log('PASS settings profile and unavailable cloud sign-up leave local profile intact');
    await $('#accEmail').fill('bad-email');
    await $('#accSaveBtn').click();
    assert.equal(await $('#accountModal').isVisible(),true);
    await $('#accEmail').fill('');
    await $('#accName').fill('Retry Tester');
    let failures=0;
    const failWrite=route=>{
      const r=route.request();
      if(r.method()==='POST'&&r.postDataJSON().prefs?.account?.name==='Retry Tester'){
        ++failures;return route.fulfill({status:500,json:{ok:false,error:'storage_unavailable'}});
      }
      return route.continue();
    };
    await page.route('**/api/state',failWrite);
    await $('#accSaveBtn').click();
    await page.waitForTimeout(650);
    assert.ok(failures>0,'must try persisting');
    assert.equal(await $('#accountModal').isVisible(),true,'write failure must keep editor open');
    assert.equal(await $('#accAuthError').isVisible(),true,'write failure must give feedback');
    assert.equal(stateData.prefs.account.name,name);
    assert.equal(await $('#accountNameLabel').textContent(),name);
    await page.unroute('**/api/state',failWrite);
    await $('#accSaveBtn').click();
    await $('#accountModal').waitFor({state:'hidden'});
    assert.equal(stateData.prefs.account.name,'Retry Tester');
    assert.equal(authStarts,1);
    console.log('PASS device profile: malformed email, write failure, retry and name-only save');
    await page.goto('about:blank');
    stateData={keys:[],chats:[],prefs:{onboarded:false,lang:'ru',showSnow:false,agentTools:false,projects:[],autoFailover:false}};
    await page.goto('http://127.0.0.1:'+server.address().port);
    await $('#onbName').waitFor({state:'visible'});
    await $('#onbName').fill('Local First Run');await $('#onbEmail').fill('');
    await $('#onbNextBtn').click();await $('#onbSkipBtn').click();
    await $('#onboardingModal').waitFor({state:'hidden'});await page.waitForTimeout(600);
    assert.equal(stateData.prefs.account.name,'Local First Run');assert.equal(stateData.prefs.onboarded,true);
    assert.equal(!!stateData.prefs.account.verified,false);assert.equal(authStarts,1);
    assert.deepEqual(errors,[]);
    console.log('PASS first-run name only → skip setup without cloud, password or key');return;
  }
  if(process.env.TEST_SESSION_RESTORE){
    let retry=true, reads=0, writes=0, logins=0;
    const fixture={signedIn:true,verified:true,website:true,provider:'github',email:'fixture@example.test',sub:'synthetic-restore',name:'Saved Fixture'};
    await page.route('**/api/auth/site/restore',route=>route.fulfill({json:retry?
      {ok:false,retryable:true,error:'network_unavailable',profileVersion:'1'}:
      {ok:true,account:fixture,profileVersion:'1'}}));
    await page.route('**/api/auth/site/start',route=>{++logins;return route.abort()});
    await page.route('**/api/state',route=>{
      if(route.request().method()==='POST'){++writes;return route.fulfill({json:{ok:true}})}
      ++reads;return route.fulfill({json:{ok:true,profileVersion:'1',data:{keys:[],chats:[],prefs:{onboarded:true,lang:'en'}}}});
    });
    await page.reload();
    const button=page.locator('#onbRetrySession');
    await button.waitFor({state:'visible'});
    assert.equal(reads,0);assert.equal(writes,0);assert.equal(logins,0);
    retry=false;await button.click();
    await page.waitForFunction(()=>window.testApp?.state.account?.sub==='synthetic-restore'&&window.testApp?.state.onboarded===true);
    await page.locator('#onboardingModal').waitFor({state:'hidden'});
    assert.ok(reads>0);assert.equal(logins,0);
    assert.deepEqual(errors,[]);
    console.log('PASS saved session retry through actual startup UI, no sign-in or storage writes on temporary failure.');
    return;
  }
  // Primary entry: real onboarding DOM and HTTP state store; only identity provider is synthetic.
  if(process.env.TEST_SKIP){
    const fixture={signedIn:true,verified:true,website:true,provider:'github',email:'fixture@example.test',sub:'synthetic-onboarding'};
    let loggedIn=false,cancelled=false;const starts=[];
    await page.route('**/api/auth/site/**',async route=>{
      const req=route.request(),u=new URL(req.url()),op=u.pathname.split('/').pop();
      const reply=json=>route.fulfill({json});
      if(op==='restore')return reply({ok:true,account:loggedIn?fixture:null,profileVersion:'1'});
      if(op==='start'){starts.push(req.postDataJSON().provider);assert(starts.length===1||cancelled);return reply({ok:true,state:'state-'+req.postDataJSON().provider,expiresAt:Date.now()+30000})}
      if(op==='cancel'){await new Promise(r=>setTimeout(r,140));cancelled=req.postDataJSON().state==='state-google';return reply({ok:true})}
      if(op==='status'){loggedIn=u.searchParams.get('state')==='state-github';return reply({ok:true,account:loggedIn?fixture:null})}
      return route.abort();
    });
    await page.evaluate(()=>{testApp.state.onboarded=false;testApp.state.keys=[];testApp.state.directSubscriptions={};testApp.openOnboarding()});
    const skip=page.locator('#onbSkipBtn');
    assert.equal(await skip.isVisible(),false);
    await page.locator('#onbNextBtn').click();assert.equal(await skip.isVisible(),false);
    await page.locator('[data-onb-provider="google"]').click();
    await page.waitForFunction(()=>document.querySelector('#onbAuthStatus').textContent.includes('браузере'));
    await page.locator('[data-onb-provider="google"]').click();
    assert(!cancelled);assert.deepEqual(starts,['google']);
    await page.locator('[data-onb-provider="github"]').click();
    await skip.waitFor({state:'visible'});assert.ok(cancelled && loggedIn);assert.deepEqual(starts,['google','github']);
    await page.locator('#onbBackBtn').click();assert.equal(await skip.isVisible(),false);
    await page.locator('#onbNextBtn').click();await skip.click();
    await page.waitForTimeout(650);
    assert.equal(await page.locator('#onboardingModal').isVisible(),false);
    assert.equal(stateData.prefs.onboarded,true);assert.equal(stateData.prefs.agentTools,false);
    assert.deepEqual(stateData.prefs.onboardingSetup,{skipped:true,claude:false,opencode:false,builtin:false});
    assert.ok(!stateData.keys.some(k=>k.secret && !k.secret.startsWith('@')));
    await page.reload();await page.waitForFunction(()=>window.testApp);await page.waitForTimeout(1100);
    assert.equal(await page.locator('#onboardingModal').isVisible(),false);
    assert.equal(await page.evaluate(()=>testApp.state.onboarded && testApp.state.account?.verified),true);
    assert.deepEqual(errors,[]);
    console.log('PASS account gate, cancelled Google, GitHub return, Back, keyless agent skip and reload');return;
  }
  if(process.env.AUDIT_UI){const audit={};for(const lang of ['ru','en']){await page.evaluate(l=>testApp.applyLanguage(l),lang);await page.waitForTimeout(100);audit[lang]=await page.evaluate(lang=>{const out=new Set(),walk=document.createTreeWalker(document.body,NodeFilter.SHOW_TEXT);let n;while(n=walk.nextNode()){const p=n.parentElement;if(!p||p.closest('script,style,pre,code,textarea,.no-i18n,.msg-prose,.msg-user-bubble'))continue;const text=n.nodeValue.trim();if(text.length>2&&(lang==='ru'?/[a-zA-Z]{3}/.test(text)&&!/[а-яА-ЯёЁ]/.test(text):/[а-яА-ЯёЁ]/.test(text)))out.add(lang==='en'?String(n._i18nOrig||text):text);}return [...out].sort()},lang);}fs.writeFileSync('tests/results/locale-audit28.json',JSON.stringify(audit,null,2));console.log('PASS locale inventory',Object.fromEntries(Object.entries(audit).map(([k,v])=>[k,v.length])));return;}
  if(!process.env.ONLY_27){
  await page.evaluate(()=>testApp.openOnboarding()); await page.waitForTimeout(100);
  assert.equal(await page.locator('#onboardingModal').evaluate(e=>e.parentElement===document.body&&!e.closest('[inert]')),true);
  assert.equal(await page.locator('#appShellWrap').evaluate(e=>e.inert),true);
  await page.locator('#onbName').fill('Regression Tester');
  for(let i=0;i<35;i++)await page.keyboard.press('Tab');
  assert.equal(await page.evaluate(()=>document.getElementById('onboardingModal').contains(document.activeElement)),true);
  await page.evaluate(()=>testApp.openKeysModal());await page.waitForTimeout(100);
  assert.equal(await page.locator('#onboardingModal').evaluate(e=>e.inert),true);
  assert.equal(await page.locator('#keysModal').evaluate(e=>e.inert),false);
  await page.keyboard.press('Escape');await page.waitForTimeout(600);
  assert.equal(await page.locator('#onboardingModal').evaluate(e=>e.inert),false);
  await page.evaluate(()=>testApp.hideModalShell(document.getElementById('onboardingModal')));await page.waitForTimeout(600);
  console.log('PASS onboarding controls, background inert, Tab trap, nested dialog restore');
  await page.evaluate(()=>{const a=testApp;a.state.keys=[{id:'test-key',provider:'openai',label:'Test',secret:'test-secret',validation:{status:'connected',models:['gpt-test']},customModel:'gpt-test'}];a.state.activeKeyId='test-key';a.state.activeModel='gpt-test';a.state.showPaidModels=true;a.state.openCodeStatusKnown=true;a.state.antigravityStatusKnown=true;a.state.claudeStatusKnown=true;a.state.openCodeRunning=false;a.state.antigravityRunning=false;a.state.claudeRunning=false;a.state.projects=[{id:'p1',name:'Regression project',instructions:'PROJECT_RULE_123',files:[{name:'notes.txt',content:'CONTEXT_456'}],keyId:'test-key',model:'gpt-test',workspace:'C:\\test-workspace'}];a.state.chats=[{id:'normal',title:'Normal',messages:[]},{id:'project-old',projectId:'p1',title:'Existing project chat',messages:[{role:'user',content:'old'}]}];a.state.activeChatId='normal';a.openProjectWorkspace('p1')});
  await page.waitForTimeout(150);
  assert.equal(await page.locator('#emptyHero').isVisible(),false);assert.equal(await page.locator('#bottomArea').isVisible(),false);
  await page.evaluate(()=>testApp.renderMessages());assert.equal(await page.locator('#emptyHero').isVisible(),false);
  assert.equal(new URL(page.url()).pathname,'/projects/p1');
  await page.locator('#projToggleInstrBtn').click();assert.equal(await page.locator('#projInstrPreview').isVisible(),false);
  await page.locator('#projInstrTextarea').fill('discard');await page.locator('#projCancelInstrBtn').click();
  assert.equal(await page.locator('#projInstrPreview').innerText(),'PROJECT_RULE_123');
  await page.locator('#projToggleInstrBtn').click();await page.locator('#projInstrTextarea').fill('PROJECT_RULE_123 saved');await page.locator('#projSaveInstrBtn').click();
  assert.equal(await page.locator('#projInstrPreview').innerText(),'PROJECT_RULE_123 saved');
  console.log('PASS project-only screen; instruction edit, cancel and persist');
  await page.locator('#sidebarProjectsTabBtn').click();await page.locator('.hub-proj-card[data-proj-id="p1"]').click();await page.waitForTimeout(600);
  assert.equal(await page.locator('#projectWorkspaceView').isVisible(),true);assert.equal(new URL(page.url()).pathname,'/projects/p1');
  await page.locator('.proj-open-chat[data-chat-id="project-old"]').click();assert.equal(await page.locator('#projectChatBanner').isVisible(),true);
  await page.locator('#projectChatBanner').click();console.log('PASS project directory routing and existing project chat context');
  await page.locator('#projKeyPickerBtn').click();assert.equal(await page.locator('#keyMenu').isVisible(),true);await page.locator('#projKeyPickerBtn').click();
  await page.locator('#projModelPickerBtn').click();assert.equal(await page.locator('#modelMenu').isVisible(),true);await page.locator('#projModelPickerBtn').click();
  assert.equal(await page.locator('#projEffortWrap').isVisible(),false);await page.evaluate(()=>document.getElementById('projEffortBtn').click());assert.equal(await page.locator('#effortMenu').isVisible(),false);
  await page.locator('#projContextFileInput').setInputFiles({name:'context.md',mimeType:'text/markdown',buffer:Buffer.from('FILE_UPLOAD_789')});
  await page.waitForFunction(()=>testApp.state.projects[0].files.length===2);
  await page.locator('#projWorkspaceFolderBtn').click();await page.waitForFunction(()=>testApp.state.projects[0].workspace==='C:\\chosen-workspace');
  await page.locator('#projPromptInput').fill('new project request');await page.locator('#projPromptInput').press('Enter');
  await page.waitForFunction(()=>!testApp.state.isGenerating && testApp.state.chats.length===3);
  const result=await page.evaluate(()=>({chat:testApp.state.chats[0],old:testApp.state.chats.find(c=>c.id==='project-old'),project:testApp.state.projects[0]}));
  assert.equal(result.chat.projectId,'p1');assert.equal(result.old.messages.length,1);
  const llm=requests.filter(r=>r.url==='/api/proxy').map(r=>JSON.parse(r.body)).find(r=>r.method==='POST'&&r.url.includes('/chat/completions'));
  assert.ok(llm,'LLM request exists');assert.ok(llm.bodyText.includes('PROJECT_RULE_123 saved'));assert.ok(llm.bodyText.includes('CONTEXT_456'));assert.ok(llm.bodyText.includes('FILE_UPLOAD_789'));
  assert.equal(await page.locator('#projectChatBanner').isVisible(),true);
  assert.equal(await page.locator('#chatList [data-chat-id="project-old"]').count(),0);
  console.log('PASS project selectors, attachments, workspace, Enter, new project chat and outgoing context');
  await page.evaluate(()=>testApp.openSettingsModal('import'));await page.waitForTimeout(650);
  const before=await page.locator('#saveSettingsBtn').boundingBox();await page.locator('#settingsContentArea').evaluate(e=>e.scrollTop=e.scrollHeight);
  const after=await page.locator('#saveSettingsBtn').boundingBox();assert.equal(before.y,after.y);
  await page.locator('#closeSettingsFooterBtn').click();await page.waitForTimeout(600);
  console.log('PASS fixed Save and Exit');
  const imports=await page.evaluate(()=>{
    const a=testApp;
    return [a.parseImportConversations([{title:'ChatGPT',create_time:1700000000,current_node:'b',mapping:{a:{parent:null,message:{author:{role:'user'},content:{parts:['question']}}},b:{parent:'a',message:{author:{role:'assistant'},content:{parts:['```js\\nanswer\\n```']}}}}}]),a.parseImportConversations([{name:'Claude',chat_messages:[{sender:'human',text:'Hi',created_at:'2025-01-01'},{sender:'assistant',content:[{type:'text',text:'Hello'}]}]}]),a.parseImportConversations({info:{title:'OpenCode',time:{created:1700000000000}},messages:[{info:{role:'user'},parts:[{type:'text',text:'user code'}]},{info:{role:'assistant'},parts:[{type:'text',text:'assistant code'}]}]})];
  });
  assert.deepEqual(imports.map(x=>x[0].messages.length),[2,2,2]);assert.equal(imports[2][0].title,'OpenCode');console.log('PASS ChatGPT / Claude / OpenCode export parsing');
  const validations=await page.evaluate(async()=>{
    const results=[];
    for(const status of [401,403,429,500])results.push(await testApp.validateKeyRemote({provider:'openai',secret:'test-status-'+status}));
    results.push(await testApp.validateKeyRemote({provider:'anthropic',secret:'test-valid'}));
    results.push(await testApp.validateKeyRemote({provider:'openrouter',secret:'test-valid'}));
    return results;
  });
  assert.deepEqual(validations.map(x=>x.status),['error','error','error','error','connected','connected']);
  assert.ok(validations[4].models.includes('gpt-test'));
  console.log('PASS provider key checks: 401 / 403 / 429 / 500, Anthropic catalog and OpenRouter key payload');
  await page.evaluate(()=>testApp.executeAgentTool('read_file',{path:'notes.txt',tool:'run_command',cmd:'echo invalid'},new AbortController().signal));
  assert.equal(JSON.parse(requests.filter(r=>r.url==='/api/ws/tool').at(-1).body).tool,'read_file');console.log('PASS tool arguments cannot override the approved tool');
  const zip=require('fflate');
  const docx=zip.zipSync({'word/document.xml':Buffer.from('<w:document xmlns:w="test"><w:body><w:p><w:r><w:t>DOCX_CONTEXT_TEST</w:t></w:r></w:p></w:body></w:document>')});
  const exportJson=JSON.stringify([{name:'ZIP_IMPORT_TEST',created_at:'2025-01-01',chat_messages:[{sender:'human',text:'Question',created_at:'2025-01-01T10:00:00Z'},{sender:'assistant',text:'```js\nconst answer = 42;\n```',created_at:'2025-01-01T10:01:00Z'}]}]);
  const zipExport=zip.zipSync({'export/conversations.json':Buffer.from(exportJson)},{level:6});
  const extracted=await page.evaluate(async({docx,archive})=>{
    const text=await DictatorFiles.readText(new File([Uint8Array.from(docx)],'test.docx'));
    const file=new File([Uint8Array.from(archive)],'export.zip');await testApp.handleImportFile(file);await testApp.handleImportFile(file);
    return {text,chats:testApp.state.chats.filter(c=>c.title==='ZIP_IMPORT_TEST'),report:document.getElementById('importResult').textContent};
  },{docx:Array.from(docx),archive:Array.from(zipExport)});
  assert.equal(extracted.text,'DOCX_CONTEXT_TEST');assert.equal(extracted.chats.length,1);assert.equal(extracted.chats[0].messages[0].createdAt,1735725600000);assert.ok(extracted.chats[0].messages[1].content.includes('```js'));
  console.log('PASS DOCX extraction; deflated ZIP import, dates, code and duplicate detection');
  const pdfObjects=['<< /Type /Catalog /Pages 2 0 R >>','<< /Type /Pages /Kids [3 0 R] /Count 1 >>','<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>','<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>'];
  const stream='BT /F1 12 Tf 72 720 Td (PDF_CONTEXT_TEST) Tj ET';pdfObjects.push('<< /Length '+stream.length+' >>\nstream\n'+stream+'\nendstream');
  let pdf='%PDF-1.4\n';const offsets=[0];for(let i=0;i<pdfObjects.length;i++){offsets.push(Buffer.byteLength(pdf));pdf+=(i+1)+' 0 obj\n'+pdfObjects[i]+'\nendobj\n'}const xref=Buffer.byteLength(pdf);pdf+='xref\n0 6\n0000000000 65535 f \n'+offsets.slice(1).map(n=>String(n).padStart(10,'0')+' 00000 n \n').join('')+'trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n'+xref+'\n%%EOF';
  const pdfText=await page.evaluate(async pdf=>DictatorFiles.readText(new File([pdf],'test.pdf')) ,pdf);assert.ok(pdfText.includes('PDF_CONTEXT_TEST'));console.log('PASS PDF text extraction with bundled worker');
  await page.evaluate(()=>document.querySelector('#sidebarPluginsTabBtn').click());
  await page.locator('#hubTabPlugins .dc-card').first().waitFor();
  assert.ok(await page.locator('#hubTabPlugins .dc-card').count()>=8);
  await page.evaluate(()=>window.closeHubModal());
  console.log('PASS prompt plugin catalog opens offline');
  await page.evaluate(()=>{testApp.openOnboarding();testApp.setOnboardingStep(1);document.getElementById('onbUseOpenCode').checked=false;document.getElementById('onbUseBuiltin').checked=true;testApp.finishOnboarding()});
  assert.equal(await page.evaluate(()=>testApp.state.onboarded&&testApp.state.onboardingSetup.builtin&&testApp.state.agentTools),true);
  await page.waitForTimeout(650);console.log('PASS onboarding Done enables the configured built-in agent');
  assert.deepEqual(errors,[]);
  await page.evaluate(()=>testApp.openProjectWorkspace('p1'));await page.screenshot({path:'tests/results/project-desktop.png'});
  await page.setViewportSize({width:900,height:700});await page.screenshot({path:'tests/results/project-small.png'});
  await page.evaluate(()=>testApp.openSettingsModal('import'));await page.waitForTimeout(650);
  const footer=await page.locator('#saveSettingsBtn').boundingBox();assert.ok(footer.y>=0&&footer.y+footer.height<=700);
  console.log('PASS Settings footer stays in viewport at 900 × 700');
  await page.locator('#closeSettingsFooterBtn').click();await page.waitForTimeout(600);
  await page.evaluate(()=>testApp.activateChat('normal'));
  await page.locator('#toggleModeBtn').click();await page.locator('#modePopover [data-mode="Plan"]').click();
  assert.equal(await page.locator('#modeLabel').textContent(),'План');assert.equal(await page.locator('#modePopover').count(),0);
  await page.locator('#toggleModeBtn').click();await page.locator('#modePopover [data-mode="Ask"]').click();
  const toolRequestsBefore=requests.filter(r=>r.url==='/api/ws/tool').length;
  await page.locator('#promptInput').fill('Ask mode question');await page.locator('#promptInput').press('Enter');await page.waitForFunction(()=>!testApp.state.isGenerating&&testApp.state.chats.find(c=>c.id==='normal').messages.length===2);
  assert.equal(requests.filter(r=>r.url==='/api/ws/tool').length,toolRequestsBefore);
  await page.locator('#toggleModeBtn').click();await page.keyboard.press('Escape');assert.equal(await page.locator('#modePopover').count(),0);
  await page.locator('#toggleModeBtn').click();await page.locator('#menuHelpBtn').click();assert.equal(await page.locator('#modePopover').count(),0);
  await page.keyboard.press('Escape');await page.waitForTimeout(600);
  console.log('PASS mode popover selects Plan and closes on selection, Escape and outside click');
  await page.evaluate(()=>testApp.connectSubscription('openai'));
  await page.getByRole('button',{name:'Войти через OpenAI',exact:true}).click();
  await page.waitForFunction(()=>testApp.state.keys.some(k=>k.provider==='openai-subscription'));
  assert.equal(requests.filter(r=>r.url==='/api/subscriptions/start').length,1);
  assert.equal(oauthRequests.some(r=>r.path==='/provider/openai/oauth/authorize'),false);
  assert.equal(await page.evaluate(()=>testApp.state.keys.find(k=>k.provider==='openai-subscription').secret),'@dictator-vault');
  await page.waitForTimeout(650);console.log('PASS direct ChatGPT login uses Dictator endpoints and keeps tokens outside WebView');
  await page.evaluate(()=>{testApp.state.openCodeRunning=false;testApp.connectSubscription('xai')});
  await page.waitForSelector('[data-device-start]');await page.locator('[data-device-start]').click();await page.waitForSelector('[data-device-code]');
  assert.equal(await page.locator('[data-device-code]').textContent(),'ABCD-EFGH');
  await page.evaluate(()=>Object.defineProperty(navigator,'clipboard',{value:{writeText:async text=>{window.testCopied=text}},configurable:true}));
  await page.locator('[data-copy-device-code]').click();assert.equal(await page.evaluate(()=>window.testCopied),'ABCD-EFGH');
  await page.waitForFunction(()=>!Array.from(document.querySelectorAll('.modal-shell.is-visible')).some(e=>e.textContent.includes('Подключение Grok')));
  assert.ok(requests.some(r=>r.url==='/api/opencode/start'));assert.ok(attemptPolls>=2);await page.waitForTimeout(650);
  console.log('PASS automatic agent start, visible device code, copy and background attempt polling');
console.log('ACTION LINE 0');
  await page.evaluate(()=>{const a=testApp;a.state.agentTools=false;a.state.projects=[{id:'pa',name:'Alpha',instructions:'ALPHA_RULE',workspace:'C:\\alpha',files:[],model:'gpt-test',keyId:'test-key'},{id:'pb',name:'Beta',instructions:'',files:[]}];a.state.chats=[{id:'ca',title:'Chat Alpha',messages:[],createdAt:2},{id:'cb',title:'Chat Beta',projectId:'pa',messages:[],createdAt:1}];a.state.activeKeyId='test-key';a.state.activeModel='gpt-test';a.activateChat('ca')});
console.log('ACTION LINE 1');
  console.log('STAGE actions fixture ready');
console.log('ACTION LINE 2');
  const entity=()=>page.locator('[data-entity-type="chat"][data-entity-id="ca"]');
console.log('ACTION LINE 3');
  console.log('STAGE actions focus');await entity().focus();console.log('STAGE actions pin');await page.keyboard.press('p');assert.equal(await page.evaluate(()=>testApp.state.chats[0].pinned),true);
console.log('ACTION LINE 4');
  console.log('STAGE actions unread');await page.keyboard.press('u');assert.equal(await page.evaluate(()=>testApp.state.chats[0].unread),true);
console.log('ACTION LINE 5');
  console.log('STAGE actions rename');await page.keyboard.press('r');await entity().locator('input').fill('Renamed chat');await entity().locator('input').press('Enter');assert.equal(await page.evaluate(()=>testApp.state.chats[0].title),'Renamed chat');
console.log('ACTION LINE 6');
  console.log('STAGE actions renamed');
console.log('ACTION LINE 7');
  async function action(label){await entity().locator('.entity-more').click();await page.locator('.dict-menu').getByRole('menuitem',{name:label}).click()}
console.log('ACTION LINE 8');
  await entity().click({button:'right'});assert.equal(await page.locator('.dict-menu').getByRole('menuitem',{name:'Открыть в ›',exact:true}).isVisible(),true);await page.keyboard.press('Escape');
console.log('ACTION LINE 9');
  await action('Продолжить в проекте ›');await page.locator('.dict-menu').getByRole('menuitem',{name:'Beta',exact:true}).click();assert.equal(await page.evaluate(()=>testApp.state.chats[0].projectId),'pb');
console.log('ACTION LINE 10');
  await action('Вложить в ›');await page.locator('.dict-menu').getByRole('menuitem',{name:'▱ Alpha',exact:true}).click();
console.log('ACTION LINE 11');
  assert.equal(await page.evaluate(()=>testApp.state.chats[0].projectId),'pa');assert.equal(await entity().count(),1);
console.log('ACTION LINE 12');
  await action('Переместить в раздел ›');await page.locator('.dict-menu').getByRole('menuitem',{name:'Личное',exact:true}).click();
console.log('ACTION LINE 13');
  assert.equal(await page.evaluate(()=>testApp.state.chats[0].sectionId),'personal');assert.equal(await page.evaluate(()=>testApp.state.chats[0].projectId),'pa');
console.log('ACTION LINE 14');
  await action('Копировать ›');await page.locator('.dict-menu').getByRole('menuitem',{name:'ID',exact:true}).click();assert.equal(await page.evaluate(()=>window.testCopied),'ca');
console.log('ACTION LINE 15');
  const exportDone=page.waitForResponse(r=>new URL(r.url()).pathname==='/api/export');await action('Экспортировать');await exportDone;assert.ok(requests.some(r=>r.url==='/api/export'&&JSON.parse(r.body).content.includes('Renamed chat')));
console.log('ACTION LINE 16');
  await action('Открыть в ›');await page.locator('.dict-menu').getByRole('menuitem',{name:'Боковая панель',exact:true}).click();await page.locator('#workbenchDock').waitFor({state:'visible'});assert.equal(await page.evaluate(()=>testApp.state.activeChatId),'ca');await page.locator('#workbenchDock .workbench-rail > button').last().click();
console.log('ACTION LINE 17');
  for(const [label,target]of [['Проводник','explorer'],['IDE','ide']]){const opened=page.waitForResponse(r=>new URL(r.url()).pathname==='/api/entity/open');await action('Открыть в ›');await page.locator('.dict-menu').getByRole('menuitem',{name:label,exact:true}).click();await opened;assert.ok(requests.some(r=>r.url==='/api/entity/open'&&JSON.parse(r.body).target===target&&JSON.parse(r.body).path==='C:\\alpha'))}
console.log('ACTION LINE 18');
  await page.evaluate(()=>window.open=(url)=>{window.testOpenedURL=url;return null});await action('Открыть в ›');await page.locator('.dict-menu').getByRole('menuitem',{name:'Новая вкладка',exact:true}).click();assert.ok((await page.evaluate(()=>window.testOpenedURL)).endsWith('/chats/ca'));
console.log('ACTION LINE 19');
  await action('Окружение');await page.getByLabel('Инструкции',{exact:true}).fill('UPDATED_ALPHA_RULE');await page.getByRole('button',{name:'Сохранить',exact:true}).click();await page.waitForTimeout(650);assert.equal(await page.evaluate(()=>testApp.state.chats.find(c=>c.id==='ca').instructions),'UPDATED_ALPHA_RULE');
console.log('ACTION LINE 20');
  await page.evaluate(()=>testApp.openProjectWorkspace('pa'));await page.setViewportSize({width:1440,height:1000});await page.locator('#projActionsBtn').click();await page.screenshot({path:'tests/results/project-actions.png'});await page.keyboard.press('u');assert.equal(await page.evaluate(()=>testApp.state.projects[0].unread),true);await page.evaluate(()=>testApp.activateChat('ca'));
console.log('ACTION LINE 21');
  await entity().focus();await page.keyboard.press('a');assert.equal(await entity().count(),0);await page.locator('#sidebarArchiveBtn').click();assert.equal(await entity().count(),1);await entity().focus();await page.keyboard.press('a');await page.locator('#sidebarArchiveBtn').click();
console.log('ACTION LINE 22');
  await entity().focus();await page.keyboard.press('Backspace');await page.getByRole('button',{name:'Отмена',exact:true}).click();await page.waitForTimeout(650);assert.equal(await entity().count(),1);
console.log('ACTION LINE 23');
  await entity().focus();await page.keyboard.press('Backspace');await page.getByRole('button',{name:'Удалить',exact:true}).click();await page.waitForTimeout(650);assert.equal(await page.evaluate(()=>testApp.state.chats.some(c=>c.id==='ca')),false);assert.equal(new URL(page.url()).pathname,'/chats/cb');
console.log('ACTION LINE 24');
  assert.deepEqual(errors,[]);console.log('PASS Pin/Unread/Rename, hierarchy, sections, Copy/Share, side panel, environment, Archive and confirmed Delete');
console.log('ACTION LINE 25');
  }
  nativeConnected=true;
  // 2.7 regressions: navigation recovery, locale, popup bounds and route fidelity.
  await page.setViewportSize({width:1440,height:1000});
  await page.evaluate(()=>{testApp.state.sidebarVisible=true;testApp.applySidebarVisibility();testApp.applyLanguage('en')});
  assert.equal(await page.locator('#footerSettingsBtn').innerText(),'Settings');
  assert.equal(await page.locator('#sidebarArchiveBtn').innerText(),'▤ Archive');
  assert.equal(await page.locator('#sidebarArchiveBtn').evaluate(e=>e.compareDocumentPosition(document.getElementById('sidebarConnectionsBar'))&Node.DOCUMENT_POSITION_FOLLOWING),4);
  assert.equal(await page.locator('.macos-traffic-dot,.macos-traffic-lights').count(),0);
  await page.evaluate(()=>testApp.applyLanguage('ru'));
  assert.equal(await page.locator('#footerSettingsBtn').innerText(),'Настройки');
  assert.equal(await page.locator('#sidebarArchiveBtn').innerText(),'▤ Архив');
  await page.locator('#toggleSidebarDesktopBtn').click();assert.equal(await page.locator('#sidebar').isVisible(),false);
  assert.equal(await page.locator('#openSidebarBtn').isVisible(),true);await page.locator('#openSidebarBtn').click();assert.equal(await page.locator('#sidebar').isVisible(),true);
  await page.locator('#menuViewBtn').click();await page.locator('#viewMenu button').first().click();assert.equal(await page.locator('#sidebar').isVisible(),false);
  await page.locator('#menuViewBtn').click();await page.locator('#viewMenu button').last().click();assert.equal(await page.locator('#sidebar').isVisible(),true);
  await page.locator('#menuViewBtn').click();await page.keyboard.press('Escape');assert.equal(await page.locator('#viewMenu').count(),0);
  await page.setViewportSize({width:600,height:720});assert.equal(await page.locator('#openSidebarBtn').isVisible(),true);await page.locator('#openSidebarBtn').click();assert.equal(await page.locator('#sidebar').evaluate(e=>e.getBoundingClientRect().left>=0),true);await page.locator('#closeSidebarBtn').click();
  await page.setViewportSize({width:1440,height:1000});assert.equal(await page.locator('#sidebar').isVisible(),true);
  await page.evaluate(()=>{const input=document.getElementById('systemPromptInput');testApp.openSettingsModal(input.closest('[data-tab]').dataset.tab)});await page.locator('#systemPromptInput').fill('UNSAVED_SYSTEM_DRAFT');
  await page.evaluate(()=>{const node=document.createElement('span');node.textContent='Refresh';document.body.appendChild(node);setTimeout(()=>node.remove(),100)});await page.waitForTimeout(300);
  assert.equal(await page.locator('#systemPromptInput').inputValue(),'UNSAVED_SYSTEM_DRAFT');await page.keyboard.press('Escape');await page.waitForTimeout(600);
  const idleStart=requests.filter(r=>r.url==='/api/afk/status').length;await page.waitForTimeout(400);assert.ok(requests.filter(r=>r.url==='/api/afk/status').length-idleStart<3);
  console.log('PASS sidebar recovery, real View menu, responsive restore, RU/EN Archive/Settings and no decorative dots');
  await page.evaluate(()=>{const a=testApp;a.state.chats=[{id:'strict',title:'Strict route',messages:[]}];a.state.activeChatId='strict';a.state.activeProjectId=null;a.renderMessages()});
  for(const [width,height,zoom]of [[1440,1000,1],[900,700,1.25],[600,720,1.5]]){
    await page.setViewportSize({width,height});await page.evaluate(z=>document.body.style.zoom=String(z),zoom);
    await page.locator('#promptInput').fill('/');await page.locator('#promptInput').dispatchEvent('input');await page.waitForTimeout(100);
    assert.equal(await page.locator('#slashMenu').isVisible(),true);
    await page.locator('#slashMenu .slash-item').first().hover();
    const bounds=await page.locator('#slashMenu').evaluate(e=>{const r=e.getBoundingClientRect(),rows=[...e.querySelectorAll('.slash-item:not(.hidden)')].map(x=>x.getBoundingClientRect());return {left:r.left,right:r.right,top:r.top,bottom:r.bottom,width:innerWidth,height:innerHeight,row:rows[0].toJSON(),scroll:e.firstElementChild.scrollHeight>e.firstElementChild.clientHeight}});
    assert.ok(bounds.left>=-1&&bounds.right<=width+1&&bounds.top>=-1&&bounds.bottom<=height+1,JSON.stringify({width,height,zoom,bounds}));
    assert.ok(bounds.row.left>=bounds.left&&bounds.row.right<=bounds.right);
    await page.keyboard.press('ArrowDown');await page.keyboard.press('Escape');assert.equal(await page.locator('#slashMenu').isVisible(),false);
  }
  await page.evaluate(()=>document.body.style.zoom='');await page.setViewportSize({width:1440,height:1000});await page.locator('#promptInput').fill('');
  console.log('PASS slash hover/keyboard geometry at 100%, 125% and 150% scaling');

  await page.route('http://127.0.0.1:11434/**',route=>{const r=route.request(),path=new URL(r.url()).pathname;localCalls.push({path,body:r.postData()});const data=path==='/api/tags'?{models:[{name:'gemma4:latest'},{name:'other:latest'}]}:localFailure?{error:'fixture model unavailable'}:{model:'gemma4:latest',message:{content:'LOCAL_ONLY_REPLY'},prompt_eval_count:3,eval_count:4};return route.fulfill({status:localFailure&&path==='/api/chat'?503:200,contentType:'application/json',body:JSON.stringify(data)})});
  await page.evaluate(()=>{const a=testApp;a.state.keys=[{id:'local',provider:'ollama',label:'Ollama',secret:'',baseUrl:'http://127.0.0.1:11434/v1',customModel:'gemma 4'},{id:'cloud',provider:'openrouter',label:'Cloud fixture',secret:'cloud-fixture',customModel:'fixture/model:free',validation:{status:'connected',models:['fixture/model:free']}}];a.state.activeKeyId='local';a.state.activeModel='gemma 4';a.state.chats=[{id:'strict',title:'Strict route',messages:[{role:'user',content:'EARLY_INSTRUCTION\n  keep indentation'}],instructions:'CHAT_RULE\n  exact'}];a.state.activeChatId='strict';a.state.systemPrompt='SYSTEM_RULE\n  exact';a.state.projectMemory='';a.state.agentTools=false;a.state.modeIdx=a.MODES.indexOf('Agent');a.state.smartRetry=false;a.state.autoFailover=true;a.state.modelFallback=true;a.state.tokenWindow=true;a.state.tokenMinify=true;a.renderKeysUI();a.renderMessages()});
  const beforeCloud=oauthRequests.filter(r=>/chat\/completions|generateContent|responses/.test(r.path)).length;
  await page.locator('#promptInput').fill('Привет');await page.evaluate(()=>testApp.sendMessage());
  let payload=JSON.parse(localCalls.find(r=>r.path==='/api/chat').body);
  assert.equal(payload.model,'gemma4:latest');assert.equal(payload.stream,false);
  assert.ok(payload.messages[0].content.includes('SYSTEM_RULE\n  exact'));assert.ok(payload.messages[0].content.includes('CHAT_RULE\n  exact'));
  assert.equal(payload.messages[1].content,'EARLY_INSTRUCTION\n  keep indentation');assert.ok(!payload.messages[0].content.includes('DICTATOR_ZIP'));
  assert.equal(await page.evaluate(()=>testApp.state.chats[0].messages.at(-1).content),'LOCAL_ONLY_REPLY');
  assert.equal(payload.options.num_gpu,undefined);
  await page.evaluate(()=>testApp.openKeysModal('ollama'));await page.locator('#savedKeysList .ollama-compute').selectOption('cpu');assert.equal(await page.evaluate(()=>testApp.state.keys[0].ollamaCpu),true);
  await page.evaluate(()=>testApp.callLLM(testApp.state.keys[0],'gemma 4',[{role:'user',content:'CPU_LIMIT_210'}],null,{maxTokens:32}));
  const cpuPayload=JSON.parse(localCalls.filter(r=>r.path==='/api/chat').at(-1).body);assert.equal(cpuPayload.options.num_gpu,0);assert.equal(cpuPayload.options.num_predict,32);assert.equal(cpuPayload.model,'gemma4:latest');
  await page.locator('#savedKeysList .ollama-compute').selectOption('auto');assert.equal(await page.evaluate(()=>testApp.state.keys[0].ollamaCpu),false);
  await page.evaluate(()=>testApp.hideModalShell(document.getElementById('keysModal')));await page.waitForTimeout(300);
  console.log('PASS explicit Ollama CPU/Auto choice is persisted and token limits reach the same local model');
  localFailure=true;await page.locator('#promptInput').fill('Привет ещё раз');await page.evaluate(()=>testApp.sendMessage());
  assert.equal(oauthRequests.filter(r=>/chat\/completions|generateContent|responses/.test(r.path)).length,beforeCloud);
  assert.equal(await page.evaluate(()=>testApp.state.activeKeyId),'local');assert.equal(await page.evaluate(()=>testApp.state.activeModel),'gemma 4');
  assert.ok((await page.locator('#messagesWrap').innerText()).includes('fixture model unavailable'));
  const route=await page.evaluate(()=>({planners:testApp.agentPlannerCandidates(testApp.state.keys[0],'gemma 4').map(x=>x.key.id),workers:testApp.agentWorkerCandidates(testApp.state.keys[0],'gemma 4').map(x=>x.key.id)}));assert.deepEqual(route,{planners:['local'],workers:['local']});
  console.log('PASS Agent uses exact Ollama technical ID and preserves instructions; errors never request a cloud model');
  await page.evaluate(()=>{const a=testApp;a.state.activeKeyId='cloud';a.state.activeModel='fixture/model:free';a.state.showPaidModels=false;a.renderKeysUI();});
  const selection=await page.evaluate(()=>({key:testApp.state.activeKeyId,model:testApp.state.activeModel,paid:testApp.state.showPaidModels,temp:testApp.state.temperature}));
  await page.evaluate(()=>Promise.all([dictatorFeatures.refreshDirect(false),dictatorFeatures.refreshDirect(true)]));
  assert.deepEqual(await page.evaluate(()=>({key:testApp.state.activeKeyId,model:testApp.state.activeModel,paid:testApp.state.showPaidModels,temp:testApp.state.temperature})),selection);
  assert.ok(requests.filter(r=>r.url==='/api/subscriptions/models').length>=2);
  await page.evaluate(()=>{const a=testApp;a.PROVIDERS.openrouter.models=Array.from({length:60},(_,i)=>'fixture/model-'+i+':free');a.renderModelsUI();document.getElementById('modelMenu').classList.remove('hidden')});
  assert.equal(await page.locator('#modelMenu button[title]').count(),0);
  await page.locator('#modelMenu').evaluate(e=>e.scrollTop=180);const oldScroll=await page.locator('#modelMenu').evaluate(e=>e.scrollTop);
  await page.evaluate(()=>testApp.renderModelsUI());assert.equal(await page.locator('#modelMenu').evaluate(e=>e.scrollTop),oldScroll);
  for(const width of [400,600,900]){await page.setViewportSize({width,height:700});await page.waitForTimeout(70);const box=await page.locator('#modelMenu').boundingBox();assert.ok(box.x>=-1&&box.x+box.width<=width+1&&box.y>=31&&box.y+box.height<=701,JSON.stringify({box,details:await page.locator('#modelMenu').evaluate(e=>({style:e.style.cssText,transform:getComputedStyle(e).transform,w:innerWidth,client:document.documentElement.clientWidth}))}));}
  await page.setViewportSize({width:1440,height:1000});
  await page.locator('#modelMenu').getByRole('button',{name:'fixture/model-9:free',exact:true}).click();
  assert.equal(await page.evaluate(()=>testApp.state.activeModel),'fixture/model-9:free');assert.equal(await page.evaluate(()=>testApp.state.showPaidModels),false);
  await page.evaluate(()=>{testApp.state.keys.find(k=>k.id==='cloud').validation={status:'error',models:[]};testApp.renderKeysUI()});
  assert.equal(await page.evaluate(()=>testApp.state.activeKeyId),'cloud');assert.equal(await page.evaluate(()=>testApp.state.activeModel),'fixture/model-9:free');
  // Separate exact provider+model effort keys; rendering must not alter generation settings.
  await page.evaluate(()=>{const a=testApp;a.state.activeModel='vendor-a/gpt-5.2';a.setModelEffort('high');a.state.activeModel='vendor-b/gpt-5.2';a.setModelEffort('low')});
  assert.equal(await page.evaluate(()=>testApp.state.modelEfforts['openrouter::vendor-a/gpt-5.2']),'high');assert.equal(await page.evaluate(()=>testApp.state.modelEfforts['openrouter::vendor-b/gpt-5.2']),'low');
  await page.evaluate(async()=>{const a=testApp;a.state.projects=[{id:'instructions',name:'Instructions',instructions:'PROJECT_EXACT\n  preserve',files:[{name:'context.txt',content:'CONTEXT_EXACT'}]}];a.state.chats[0].projectId='instructions';a.state.keys.find(k=>k.id==='cloud').validation={status:'connected'};a.state.activeModel='fixture/model:free';
    for(const provider of ['openrouter','anthropic','gemini'])await a.callLLM({id:'wire-'+provider,provider,secret:'fixture',label:'Fixture'},provider==='gemini'?'gemini-fixture':'fixture/model',Array.from({length:12},(_,i)=>({role:i%2?'assistant':'user',content:i===0?'OLDEST_EXACT\n  rule':'message '+i})),null,{systemPrompt:'AGENT_EXTRA',chat:a.state.chats[0]});
    await a.callLLM({id:'wire-sub',provider:'openai-subscription',subscription:'openai',secret:'@dictator-vault'},'gpt-fixture-subscription',[{role:'user',content:'SUB_USER_EXACT'}],null,{chat:a.state.chats[0]});
  });
  const wire=requests.filter(r=>r.url==='/api/proxy').map(r=>JSON.parse(r.body)).filter(r=>r.bodyText&&r.bodyText.includes('OLDEST_EXACT'));
  assert.equal(wire.length,3);for(const r of wire){const body=JSON.parse(r.bodyText),system=body.system||body.systemInstruction?.parts[0]?.text||body.messages?.[0]?.content;for(const instruction of ['SYSTEM_RULE\n  exact','CHAT_RULE\n  exact','PROJECT_EXACT\n  preserve','CONTEXT_EXACT','AGENT_EXTRA'])assert.ok(system.includes(instruction),instruction);const list=body.contents||body.messages;assert.ok(JSON.stringify(list).includes('OLDEST_EXACT'));assert.ok(list.length>=12);}
  const subWire=JSON.parse(requests.findLast(r=>r.url==='/api/subscriptions/request').body);assert.ok(subWire.system.includes('PROJECT_EXACT\n  preserve'));assert.equal(subWire.messages[0].content,'SUB_USER_EXACT');
  console.log('PASS API and subscription payloads keep global/chat/project instructions, context and full transcript');
  // Missing Claude installs inside the login dialog, keeps failure logs, and retries.
  await page.evaluate(()=>{window.open=()=>null;testApp.connectSubscription('anthropic')});
  claudeFixtureFail=true;
  await page.getByRole('button',{name:'Войти через Claude Code',exact:true}).click();
  await page.waitForFunction(()=>document.querySelector('[data-direct-status]')?.textContent.includes('Fixture download failure'));
  assert.ok((await page.locator('[data-install-log]').innerText()).includes('Official installer fixture log'));
  assert.equal(await page.getByRole('button',{name:'Войти через Claude Code',exact:true}).isEnabled(),true);
  claudeFixtureFail=false;const retryStarted=page.waitForResponse(r=>new URL(r.url()).pathname==='/api/subscriptions/start'&&r.request().method()==='POST');await page.getByRole('button',{name:'Войти через Claude Code',exact:true}).click();await retryStarted;
  assert.ok(requests.filter(r=>r.url==='/api/subscriptions/start'&&JSON.parse(r.body).provider==='anthropic').length>=2);
  await page.waitForFunction(()=>testApp.state.keys.some(k=>k.subscription==='anthropic'));
  await page.waitForTimeout(650);
  assert.equal(await page.locator('[data-direct-status]').count(),0);
  console.log('PASS Claude installation status/log, failed download retry and immediate subscription/model refresh');
  await page.screenshot({path:'tests/results/navigation-27.png'});
  console.log('PASS background catalog refresh keeps OpenRouter route, paid filter and temperature; list scroll and selection stay stable');

  // 2.8: official agent transport, permission decisions and an independent workspace.
  await page.evaluate(()=>{const a=testApp;a.state.agentWorkspace='C:\\fixture';a.state.keys=[{id:'cl28',provider:'claude-subscription',subscription:'anthropic',label:'Claude',secret:'@dictator-vault',customModel:'sonnet'},{id:'cloud28',provider:'openrouter',label:'OpenRouter',secret:'fixture',customModel:'fixture/model:free'}];a.state.activeKeyId='cl28';a.state.activeModel='sonnet';a.state.modeIdx=a.MODES.indexOf('Agent');a.state.agentTools=false;a.state.chats=[{id:'main28',title:'Main 28',messages:[],workspace:'C:\\fixture'}];a.state.activeChatId='main28';a.state.activeProjectId=null;a.renderKeysUI();a.renderMessages()});
  console.log('STAGE runtime main start');
  const startsBefore=requests.filter(r=>r.url==='/api/runtime/start').length;
  await page.locator('#promptInput').fill('Создай тестовый файл');const agentDone=page.evaluate(()=>testApp.sendMessage());
  await page.locator('.modal-shell.is-visible').getByRole('button',{name:'Разрешить один раз',exact:true}).click();await agentDone;
  assert.equal(JSON.parse(requests.filter(r=>r.url==='/api/runtime/start').at(-1).body).kind,'claude');
  assert.ok((await page.locator('#messagesWrap').innerText()).includes('OFFICIAL_AGENT_ALLOWED'));
  assert.ok(requests.some(r=>r.url==='/api/runtime/answer'&&JSON.parse(r.body).allow===true));
  console.log('STAGE runtime allowed');
  await page.locator('#promptInput').fill('Действие без разрешения');const deniedDone=page.evaluate(()=>testApp.sendMessage());await page.locator('.modal-shell.is-visible').getByRole('button',{name:'Разрешить один раз',exact:true}).waitFor();await page.keyboard.press('Escape');await deniedDone;
  assert.ok(requests.some(r=>r.url==='/api/runtime/answer'&&JSON.parse(r.body).allow===false));
  console.log('STAGE runtime denied');
  await page.evaluate(()=>testApp.state.modeIdx=testApp.MODES.indexOf('Ask'));const askStarts=requests.filter(r=>r.url==='/api/runtime/start').length;
  await page.locator('#promptInput').fill('Только ответ');await page.evaluate(()=>testApp.sendMessage());assert.equal(requests.filter(r=>r.url==='/api/runtime/start').length,askStarts);
  console.log('STAGE right panel');
  await page.evaluate(()=>testApp.state.modeIdx=testApp.MODES.indexOf('Agent'));
  const teamStart=requests.filter(r=>r.url==='/api/runtime/start').length;
  await page.locator('#promptInput').fill('/agent 2 Проверь и создай тестовый файл');const teamDone=page.evaluate(()=>testApp.sendMessage());
  await page.locator('.modal-shell.is-visible').getByRole('button',{name:'Разрешить один раз',exact:true}).click();await teamDone;
  const teamCalls=requests.filter(r=>r.url==='/api/runtime/start').slice(teamStart).map(r=>JSON.parse(r.body));assert.equal(teamCalls.filter(r=>r.mode==='Plan').length,2);assert.equal(teamCalls.filter(r=>r.mode==='Agent').length,1);assert.ok(teamCalls.every(r=>r.kind==='claude'&&r.model==='sonnet'));
  console.log('PASS explicit agent count uses read-only workers and one writer on the selected official model');

  async function pickInSecond(label,value){await page.getByLabel(label,{exact:true}).click();const menu=page.locator('.workbench-model-menu');await menu.locator('[data-choice='+JSON.stringify(value)+']').click();}
  await page.locator('#workbenchToggleBtn').click();await page.locator('#workbenchDock').waitFor({state:'visible'});
  await page.locator('#workbenchDock').getByRole('tab',{name:'Обзор',exact:true}).first().click();
  await page.locator('#workbenchDock').getByRole('button',{name:'＋ Второй чат',exact:true}).click();
  await pickInSecond('Провайдер второго чата','cloud28');await pickInSecond('Модель второго чата','fixture/model:free');
  let releaseProxy;proxyGate=new Promise(resolve=>releaseProxy=resolve);
  await page.getByLabel('Сообщение во втором чате…',{exact:true}).fill('SECOND_CHAT_FIXTURE');await page.locator('#workbenchDock').getByRole('button',{name:'Отправить',exact:true}).click();
  await page.waitForFunction(()=>dictatorWorkbench.tabs.some(t=>t.busy));
  const secondId=await page.evaluate(()=>testApp.state.chats.find(c=>c.messages.some(m=>m.content==='SECOND_CHAT_FIXTURE')).id);
  if(!requests.some(r=>r.url==='/api/proxy'&&r.body?.includes('SECOND_CHAT_FIXTURE')))await page.waitForRequest(r=>new URL(r.url()).pathname==='/api/proxy'&&r.postData()?.includes('SECOND_CHAT_FIXTURE'));
  await pickInSecond('Провайдер второго чата','cl28');
  await page.evaluate(id=>{testApp.activateChat(id);testApp.state.modeIdx=testApp.MODES.indexOf('Ask')},secondId);const beforeBlocked=requests.filter(r=>r.url==='/api/proxy').length;
  await page.locator('#promptInput').fill('QUEUED_CROSS_PANE');await page.evaluate(()=>testApp.sendMessage());
  assert.equal(requests.filter(r=>r.url==='/api/proxy').length,beforeBlocked);assert.equal(await page.evaluate(()=>testApp.state.chats.some(c=>c.messages.some(m=>m.content==='QUEUED_CROSS_PANE'))),false);
  await page.locator('#chatQueueView').getByText('QUEUED_CROSS_PANE',{exact:true}).waitFor();
  releaseProxy();proxyGate=null;
  await page.waitForFunction(id=>{const chat=testApp.state.chats.find(c=>c.id===id);return chat?.messages.length===4&&!testApp.state.isGenerating;},secondId,{timeout:10000});
  const turns=await page.evaluate(id=>testApp.state.chats.find(c=>c.id===id).messages,secondId);
  assert.ok(turns[1].model.startsWith('fixture/model:free ('));
  assert.equal(turns[2].content,'QUEUED_CROSS_PANE');
  assert.equal(turns[3].content,'DIRECT_SUBSCRIPTION_REPLY');
  await page.evaluate(()=>testApp.activateChat('main28'));
  assert.equal(await page.locator('#workbenchDock .workbench-send').isEnabled(),true);
  console.log('PASS cross-pane queue serializes sends and preserves each selected provider/model');
  assert.equal(await page.evaluate(()=>testApp.state.activeChatId),'main28');assert.equal(await page.evaluate(()=>testApp.state.activeKeyId),'cl28');assert.equal(await page.evaluate(()=>testApp.state.activeModel),'claude-sonnet-5-5');
  assert.ok((await page.locator('#workbenchDock').innerText()).includes('Test response'));
  await page.evaluate(()=>dictatorWorkbench.add('terminal'));await page.waitForFunction(()=>dictatorWorkbench.tabs.find(t=>t.kind==='terminal')?.runtimeId);
  await page.evaluate(()=>dictatorWorkbench.tabs.find(t=>t.kind==='terminal'&&t.runtimeId).terminal.focus());await page.keyboard.type('echo DOCK_TERMINAL_FIXTURE');await page.keyboard.press('Enter');
  await page.waitForFunction(()=>dictatorWorkbench.tabs.some(t=>t.terminal&&Array.from({length:t.terminal.buffer.active.length},(_,i)=>t.terminal.buffer.active.getLine(i)?.translateToString()).join('\n').includes('DOCK_TERMINAL_FIXTURE')));
  await page.evaluate(()=>dictatorWorkbench.add('file'));await page.locator('#workbenchDock').getByRole('button',{name:'notes.txt',exact:true}).click();await page.waitForSelector('#workbenchDock textarea');
  const fullFile=await page.getByLabel('Содержимое файла',{exact:true}).inputValue();assert.ok(fullFile.includes('FILE_LAST_LINE_650'));
  await page.getByLabel('Содержимое файла',{exact:true}).fill(fullFile+'\nEDITED');await page.locator('#workbenchDock').getByRole('button',{name:'Сохранить файл',exact:true}).click();
  await page.waitForFunction(()=>document.querySelector('#toastHost')?.textContent.includes('Файл сохранён')||document.body.textContent.includes('Файл сохранён'));
  assert.ok(requests.some(r=>r.url==='/api/ws/tool'&&JSON.parse(r.body).tool==='write_file'&&JSON.parse(r.body).content.includes('FILE_LAST_LINE_650')));
  await page.evaluate(()=>{testApp.state.liquidGlass=true;document.body.classList.add('liquid-glass');dictatorWorkbench.close()});
  await page.locator('#toggleModeBtn').click();assert.ok((await page.locator('#modePopover').boundingBox()).width<=271);assert.notEqual(await page.locator('#modePopover').evaluate(e=>getComputedStyle(e).backdropFilter),'none');
  assert.ok((await page.locator('#modePopover').innerText()).includes('Агент'));await page.screenshot({path:'tests/results/mode-glass-28.png'});await page.keyboard.press('Escape');
 await page.evaluate(()=>dictatorWorkbench.open());await page.waitForTimeout(500);await page.screenshot({path:'tests/results/workbench-28.png'});
  assert.ok(requests.filter(r=>r.url==='/api/runtime/start').length>startsBefore);
  console.log('PASS official Agent permissions/denial, Ask without tools, independent second chat, PowerShell, full file editing and compact Liquid Glass');

  // 2.9: permissions, workspace preflight, real dialog bounds and dock behavior.
  await page.evaluate(()=>{const a=testApp;a.state.chats=[{id:'access29',title:'Access 29',messages:[]}];a.state.projects=[];a.state.activeProjectId=null;a.state.activeChatId='access29';a.state.keys=[{id:'official29',provider:'claude-subscription',subscription:'anthropic',label:'Claude',customModel:'claude-sonnet-5-5',secret:'@dictator-vault'},{id:'api29',provider:'openrouter',label:'API 29',customModel:'fixture/model:free',secret:'fixture'}];a.state.activeKeyId='official29';a.state.activeModel='claude-sonnet-5-5';a.state.modeIdx=a.MODES.indexOf('Agent');a.state.agentWorkspace='';a.state.agentAccess='ask';a.renderKeysUI();a.renderMessages();dictatorWorkbench.close()});
  const attachBounds=await page.locator('#attachBtn').boundingBox(),accessBounds=await page.locator('#computerAccessBtn').boundingBox();assert.ok(accessBounds.x>=attachBounds.x+attachBounds.width);
  for(const [value,name]of [['auto','Автоматически в папке'],['full','Полный доступ'],['ask','Спрашивать']]){await page.locator('#computerAccessBtn').click();await page.locator('.access-menu').getByRole('menuitemradio',{name:new RegExp('^'+name)}).click();assert.equal(await page.evaluate(()=>testApp.state.agentAccess),value);assert.equal(await page.locator('#computerAccessBtn').getAttribute('data-access'),value);}
  workspaceExists=false;await page.locator('#promptInput').fill('OPTIONAL_FOLDER_210');const optionalSend=page.evaluate(()=>testApp.sendMessage());await page.locator('.modal-shell.is-visible').getByRole('button',{name:'Разрешить один раз',exact:true}).click();await optionalSend;assert.equal(JSON.parse(requests.filter(r=>r.url==='/api/runtime/start').at(-1).body).root,'');
  await page.locator('#computerAccessBtn').click();await page.locator('.access-menu').getByRole('menuitem',{name:/Рабочая папка/}).click();await page.waitForFunction(()=>testApp.state.chats.find(c=>c.id==='access29')?.workspace==='C:\\chosen-workspace');workspaceExists=true;
  longApproval=true;await page.locator('#promptInput').fill('LONG_APPROVAL_210');const approvedSend=page.evaluate(()=>testApp.sendMessage());await page.locator('.modal-shell.is-visible').getByRole('button',{name:'Разрешить один раз',exact:true}).waitFor();
  for(const [width,height]of [[1440,1000],[900,700],[390,740]]){await page.setViewportSize({width,height});const bounds=await page.locator('.modal-shell.is-visible .permission-card').evaluate(e=>{const r=e.getBoundingClientRect();return {rect:r.toJSON(),scroll:e.scrollWidth,client:e.clientWidth,buttons:[...e.querySelectorAll('button')].map(b=>b.getBoundingClientRect().toJSON())}});assert.ok(bounds.rect.left>=0&&bounds.rect.right<=width&&bounds.rect.top>=0&&bounds.rect.bottom<=height,JSON.stringify(bounds));assert.ok(bounds.scroll<=bounds.client+1);for(const b of bounds.buttons)assert.ok(b.top>=0&&b.bottom<=height&&b.right<=width);}
  await page.setViewportSize({width:1440,height:1000});await page.screenshot({path:'tests/results/permission29.png'});await page.locator('.modal-shell.is-visible').getByRole('button',{name:'Разрешить один раз',exact:true}).click();await approvedSend;longApproval=false;workspaceExists=true;
  assert.equal(JSON.parse(requests.filter(r=>r.url==='/api/runtime/start').at(-1).body).root,'C:\\chosen-workspace');
  console.log('PASS access control beside +, persisted policy, optional folder and explicit picker and bounded long approval at desktop/mobile sizes');
  for(const policy of ['ask','auto','full']){await page.evaluate(p=>testApp.state.agentAccess=p,policy);await page.locator('#promptInput').fill('POLICY_29_'+policy);const done=page.evaluate(()=>testApp.sendMessage());await page.locator('.modal-shell.is-visible').getByRole('button',{name:'Разрешить один раз',exact:true}).click();await done;assert.equal(JSON.parse(requests.filter(r=>r.url==='/api/runtime/start').at(-1).body).access,policy);}
  await page.evaluate(async()=>{await testApp.executeAgentTool('write_file',{path:'auto29.txt',content:'AUTO_FILE'},new AbortController().signal,{access:'auto',mode:'Agent'});});assert.equal(await page.locator('.modal-shell.is-visible').count(),0);
  const beforePlan=requests.filter(r=>r.url==='/api/ws/tool').length;const deniedPlan=await page.evaluate(()=>testApp.executeAgentTool('run_command',{cmd:'Write-Output SHOULD_NOT_RUN'},new AbortController().signal,{mode:'Plan',access:'full'}));assert.ok(deniedPlan.includes('read-only'));assert.equal(requests.filter(r=>r.url==='/api/ws/tool').length,beforePlan);
  console.log('PASS selected permissions reach official runtime; Auto handles file edits and Plan blocks commands even with Full access');
  await page.evaluate(()=>{testApp.state.agentAccess='auto';testApp.state.agentNativeTools=false;dictatorWorkbench.open()});await page.waitForTimeout(500);
  const dockColor=await page.locator('#workbenchDock .workbench-frame').evaluate(e=>getComputedStyle(e).background),mainColor=await page.locator('#mainCanvas').evaluate(e=>getComputedStyle(e).background);assert.equal(dockColor,mainColor);
  await page.waitForFunction(()=>!document.getElementById('workbenchDock').classList.contains('is-moving'));const transition=await page.locator('#workbenchDock').evaluate(e=>getComputedStyle(e).transitionDuration);assert.ok(transition.split(',').every(t=>parseFloat(t)===0));
  await page.locator('#workbenchDock').getByRole('tab',{name:'Обзор',exact:true}).first().click();await page.locator('#workbenchDock').getByRole('button',{name:'＋ Второй чат',exact:true}).click();await pickInSecond('Провайдер второго чата','api29');await pickInSecond('Модель второго чата','fixture/model:free');await pickInSecond('Режим второго чата','Agent');
  await page.getByLabel('Сообщение во втором чате…',{exact:true}).fill('SECOND_AGENT_29');await page.getByLabel('Сообщение во втором чате…',{exact:true}).press('Enter');await page.waitForFunction(()=>testApp.state.chats.some(c=>c.messages.some(m=>m.role==='assistant'&&m.content?.includes('SECOND_AGENT_DONE'))));
  const secondaryWrite=requests.filter(r=>r.url==='/api/ws/tool').map(r=>JSON.parse(r.body)).find(r=>r.content==='SECOND_AGENT_FILE');assert.ok(secondaryWrite);assert.equal(secondaryWrite.root,'C:\\chosen-workspace');assert.equal(secondaryWrite.access,'auto');assert.equal(await page.evaluate(()=>testApp.state.activeChatId),'access29');assert.ok(await page.locator('#workbenchDock strong').count()>0);
  await page.screenshot({path:'tests/results/second-chat29.png'});await page.evaluate(()=>dictatorWorkbench.close());await page.waitForTimeout(500);await page.locator('#workbenchDock').waitFor({state:'hidden',timeout:2000});await page.evaluate(()=>dictatorWorkbench.open());await page.locator('#workbenchDock').waitFor({state:'visible'});
  await page.evaluate(()=>dictatorWorkbench.add('terminal'));await page.waitForFunction(()=>dictatorWorkbench.tabs.filter(t=>t.kind==='terminal').at(-1)?.runtimeReady);await page.evaluate(()=>dictatorWorkbench.tabs.filter(t=>t.kind==='terminal').at(-1).terminal.focus());await page.keyboard.type('Write-Output POWERSHELL_UI_210');await page.keyboard.press('Enter');await page.waitForFunction(()=>dictatorWorkbench.tabs.some(t=>t.terminal&&Array.from({length:t.terminal.buffer.active.length},(_,i)=>t.terminal.buffer.active.getLine(i)?.translateToString()).join('\n').includes('POWERSHELL_UI_210')));await page.screenshot({path:'tests/results/powershell210.png'});
  console.log('PASS right panel matches main colors and animates; second Agent chat executes tools independently, renders markdown, and PowerShell accepts commands');

  await page.evaluate(async()=>{const a=testApp;a.state.keys.push({id:'legacy29',provider:'claude-subscription',subscription:'anthropic',label:'Claude',customModel:'sonnet',secret:'@dictator-vault'});a.state.activeKeyId='legacy29';a.state.activeModel='sonnet';await dictatorFeatures.refreshDirect(true);a.renderModelsUI();a.renderKeysUI();});
  // Paid subscriptions stay routable for existing chats but never appear in the main pickers.
  assert.equal(await page.evaluate(()=>testApp.state.activeModel),'claude-sonnet-5-5');
  assert.equal(await page.locator('#modelPickerLabel').innerText(),'Модель');
  const hiddenMenu=await page.locator('#modelMenu').textContent();assert.ok(hiddenMenu.includes('только во втором интерфейсе'));assert.ok(!hiddenMenu.includes('Opus 5.5'));
  assert.ok(!(await page.locator('#keyProviderMenu').innerText().catch(()=>'' )).includes('Claude subscription'));
  const savedPrefs=page.waitForRequest(r=>new URL(r.url()).pathname==='/api/state'&&r.method()==='POST');await page.evaluate(()=>testApp.saveAll());const saved=await savedPrefs;assert.equal(JSON.parse(saved.postData()).prefs.agentAccess,'auto');
  console.log('PASS Claude aliases resolve to versioned IDs while paid subscriptions stay hidden from main pickers; access policy is saved in native preferences');
  subscriptionModelsDelay=150;
  const pendingModels=page.waitForRequest(r=>new URL(r.url()).pathname==='/api/subscriptions/models');const refreshInFlight=page.evaluate(()=>dictatorFeatures.refreshDirect(true));await pendingModels;
  await page.evaluate(()=>dictatorFeatures.disconnectDirect('openai'));await refreshInFlight;subscriptionModelsDelay=0;
  assert.equal(await page.evaluate(()=>testApp.state.keys.some(k=>k.subscription==='openai')),false);assert.equal(await page.evaluate(()=>testApp.state.directSubscriptions.openai.connected),false);
  console.log('PASS disconnect during catalog refresh cannot restore a stale subscription key');

  // 2.10: obsolete UI removal, optional folders, instruction preservation and setup gating.
  assert.equal(await page.locator('#intgCroliDot,#intgCroliOpenBtn').count(),0);
  await page.evaluate(()=>{const a=testApp;a.state.chats=[{id:'instructions210',title:'Instructions',messages:[{role:'assistant',content:'VISIBLE_REPLY_210',agent:{planner:'HIDDEN_PLANNER_210',workers:[{ok:true,label:'HIDDEN_WORKER_210'}]}}]}];a.state.activeChatId='instructions210';a.state.projects=[];a.state.activeProjectId=null;a.renderMessages();dictatorWorkbench.close();});
  const visibleReply=await page.locator('#messagesWrap').innerText();assert.ok(visibleReply.includes('VISIBLE_REPLY_210'));assert.ok(!/🧩|HIDDEN_PLANNER|HIDDEN_WORKER/.test(visibleReply));
  for(const access of ['ask','auto','full']){await page.evaluate(async p=>{testApp.state.agentAccess=p;testApp.state.agentWorkspace='';testApp.state.chats[0].workspace='';await dictatorWorkbench.ensureWorkspace(testApp.state.chats[0]);},access);assert.equal(await page.locator('.modal-shell.is-visible').count(),0);}
  await page.evaluate(()=>{testApp.state.agentWorkspace='C:\\fixture';testApp.state.chats[0].workspace='C:\\fixture'});await page.locator('#computerAccessBtn').click();await page.locator('.access-menu').getByRole('menuitem',{name:'Профиль пользователя · без выбранной папки',exact:true}).click();assert.equal(await page.evaluate(()=>dictatorWorkbench.root(testApp.state.chats[0])),'');
  console.log('PASS Croli and planner banners removed; all access modes allow no selected folder and an existing folder can be cleared');
  await page.evaluate(async()=>{const a=testApp;a.state.systemPrompt='GLOBAL_210\n  EXACT';a.state.projectMemory='REFERENCE_210';a.state.memoryInject=true;a.state.projects=[{id:'p210',name:'P210',instructions:'PROJECT_210\n  EXACT',files:[{name:'reference.txt',content:'FILE_REFERENCE_210'}],keyId:'api210',model:'fixture/model:free'}];a.state.keys=[{id:'api210',provider:'openrouter',label:'Fixture',secret:'fixture',customModel:'fixture/model:free'}];a.state.activeKeyId='api210';a.state.activeModel='fixture/model:free';a.state.modeIdx=a.MODES.indexOf('Ask');a.state.agentTools=false;a.state.chats[0].projectId='p210';a.state.chats[0].instructions='CHAT_210\n  EXACT';a.renderKeysUI();for(const provider of ['openrouter','anthropic','gemini'])await a.callLLM({id:'instruction-'+provider,provider,secret:'fixture',label:'Instruction'},'fixture-model',[{role:'user',content:'USER_210'}],null,{chat:a.state.chats[0],systemPrompt:'HARNESS_EXTRA_210',mode:'Ask'});});
  const instructionRequests=requests.filter(r=>r.url==='/api/proxy').map(r=>JSON.parse(r.body)).filter(r=>r.bodyText?.includes('USER_210'));assert.equal(instructionRequests.length,3);for(const r of instructionRequests){const body=JSON.parse(r.bodyText),system=body.system||body.systemInstruction?.parts[0]?.text||body.messages?.[0]?.content;for(const value of ['GLOBAL_210\n  EXACT','PROJECT_210\n  EXACT','CHAT_210\n  EXACT','HARNESS_EXTRA_210'])assert.equal(system.split(value).length-1,1,value);}
  await page.evaluate(()=>testApp.openProjectWorkspace('p210'));await page.locator('#projToggleInstrBtn').click();await page.locator('#projInstrTextarea').fill('UNSAVED_PROJECT_DRAFT_210\n  PRESERVED');await page.locator('#projPromptInput').fill('PROJECT_SEND_210');await page.locator('#projSendBtn').click();await page.waitForFunction(()=>!testApp.state.isGenerating);assert.equal(await page.evaluate(()=>testApp.state.projects.find(p=>p.id==='p210').instructions),'UNSAVED_PROJECT_DRAFT_210\n  PRESERVED');assert.ok(requests.filter(r=>r.url==='/api/proxy').some(r=>JSON.parse(r.body).bodyText?.includes('UNSAVED_PROJECT_DRAFT_210')));
  console.log('PASS global/project/chat instructions arrive once in system fields and a project draft is saved before its first outgoing chat');
  agentStarted=false;await page.evaluate(async()=>{testApp.state.onboarded=false;testApp.state.openCodeRunning=false;testApp.state.agentWorkspace='';testApp.openOnboarding();testApp.setOnboardingStep(1);await testApp.refreshOnboardingAgents()});await page.locator('#onbUseOpenCode').check();await page.locator('#onbUseBuiltin').check();assert.equal(await page.locator('#onbNextBtn').isEnabled(),false);await page.evaluate(()=>testApp.finishOnboarding());assert.equal(await page.evaluate(()=>testApp.state.onboarded),false);
  await page.locator('#onbUseOpenCode').uncheck();await page.locator('#onbUseBuiltin').uncheck();
  assert.equal(await page.locator('#onbClaudeCard').isVisible(),false);
  assert.equal(await page.locator('#onbNextBtn').isEnabled(),false);
  await page.evaluate(()=>{testApp.state.keys[0].validation={status:'connected'};testApp.updateOnboardingSetupUI()});
  await page.locator('#onbUseBuiltin').check();assert.equal(await page.locator('#onbNextBtn').isEnabled(),true);await page.locator('#onbNextBtn').click();await page.waitForTimeout(600);assert.equal(await page.evaluate(()=>testApp.state.onboardingSetup.builtin),true);
  console.log('PASS Done requires a ready agent and paid Claude setup stays hidden from the main interface');
  await page.evaluate(()=>{for(let i=0;i<20;i++){dictatorWorkbench.open();dictatorWorkbench.close()}dictatorWorkbench.open()});await page.waitForTimeout(350);await page.locator('#workbenchDock').waitFor({state:'visible'});assert.equal(await page.locator('#workbenchDock').getAttribute('aria-hidden'),'false');await page.locator('#agentsToggleBtn').click();await page.waitForTimeout(450);await page.locator('#workbenchDock').waitFor({state:'hidden',timeout:2000});await page.locator('#workbenchToggleBtn').click();await page.waitForTimeout(300);assert.equal(await page.locator('#agentsPanel').isVisible(),false);await page.screenshot({path:'tests/results/panel210.png'});
  console.log('PASS rapid panel toggles and handoff to/from Agents leave one visible panel with stable layout');

  // 2.11: all composer routes stay independent; popovers escape scrolling containers.
  await page.evaluate(()=>{const a=testApp;a.state.projects=[{id:'p211',name:'P211',keyId:'one211',model:'fixture/one:free',instructions:'PROJECT_211'}];a.state.keys=[{id:'one211',provider:'openrouter',label:'One 211',secret:'fixture',customModel:'fixture/one:free',validation:{status:'connected'}},{id:'two211',provider:'custom',label:'Two 211',secret:'fixture',customModel:'fixture/two',baseUrl:'https://fixture.test/v1',validation:{status:'connected'}}];a.PROVIDERS.openrouter.models=['fixture/one:free','fixture/other:free'];a.PROVIDERS.custom.models=['fixture/two','fixture/other'];a.state.chats=[{id:'a211',title:'A211',keyId:'one211',model:'fixture/one:free',projectId:'p211',messages:[]},{id:'b211',title:'B211',keyId:'two211',model:'fixture/two',messages:[]}];a.state.activeKeyId='one211';a.state.activeModel='fixture/one:free';a.activateChat('a211');dictatorWorkbench.close();a.openProjectWorkspace('p211')});
  await page.locator('#projModelPickerBtn').click();assert.equal(await page.locator('#modelMenu').evaluate(e=>e.parentElement===document.body),true);
  const projectMenu=await page.locator('#modelMenu').boundingBox();assert.ok(projectMenu.height>100&&projectMenu.y>=39&&projectMenu.y+projectMenu.height<=1001,JSON.stringify(projectMenu));
  await page.locator('#modelMenu').getByRole('button',{name:'fixture/other:free',exact:true}).click();assert.equal(await page.evaluate(()=>testApp.state.projects[0].model),'fixture/other:free');assert.equal(await page.evaluate(()=>testApp.state.chats.find(c=>c.id==='a211').model),'fixture/one:free');
  await page.evaluate(()=>testApp.activateChat('a211'));assert.equal(await page.locator('#modelPickerLabel').innerText(),'fixture/one:free');await page.locator('#modelPickerBtn').click();await page.locator('#modelMenu').getByRole('button',{name:'fixture/other:free',exact:true}).click();assert.equal(await page.evaluate(()=>testApp.state.chats.find(c=>c.id==='a211').model),'fixture/other:free');
  await page.evaluate(()=>{testApp.activateChat('b211');testApp.saveAll()});assert.equal(await page.evaluate(()=>testApp.state.projects[0].keyId),'one211');assert.equal(await page.locator('#modelPickerLabel').innerText(),'fixture/two');await page.evaluate(()=>testApp.activateChat('a211'));assert.equal(await page.locator('#modelPickerLabel').innerText(),'fixture/other:free');
  console.log('PASS model choices persist independently for each chat/project and generic saves cannot overwrite a project route');
  for(const zoom of [1,1.25,1.5])for(const viewport of [{width:1440,height:1000},{width:600,height:740}]){await page.setViewportSize(viewport);await page.evaluate(z=>{document.body.style.zoom=String(z);testApp.openProjectWorkspace('p211')},zoom);await page.locator('#projModelPickerBtn').click();await page.waitForTimeout(200);const box=await page.locator('#modelMenu').boundingBox();assert.ok(box.height>60&&box.x>=-1&&box.y>=38&&box.x+box.width<=viewport.width+1&&box.y+box.height<=viewport.height+1,JSON.stringify({zoom,viewport,box}));await page.keyboard.press('Escape');assert.equal(await page.locator('#modelMenu').isVisible(),false);}
  await page.evaluate(()=>document.body.style.zoom='1');await page.setViewportSize({width:1440,height:1000});await page.evaluate(()=>testApp.activateChat('b211'));await page.locator('#modelPickerBtn').click();await page.keyboard.press('ArrowDown');assert.equal(await page.locator('#modelMenu').evaluate(e=>e.contains(document.activeElement)),true);await page.keyboard.press('Escape');assert.equal(await page.locator('#modelPickerBtn').evaluate(e=>document.activeElement===e),true);
  console.log('PASS main/project model popovers stay within viewport at 100/125/150 percent, support keyboard and restore focus');
  await page.evaluate(()=>dictatorWorkbench.add('chat','a211'));await pickInSecond('Модель второго чата','fixture/one:free');assert.equal(await page.evaluate(()=>testApp.state.chats.find(c=>c.id==='a211').model),'fixture/one:free');assert.equal(await page.evaluate(()=>testApp.state.activeModel),'fixture/two');assert.equal(await page.evaluate(()=>testApp.state.projects[0].model),'fixture/other:free');await pickInSecond('Провайдер второго чата','two211');await pickInSecond('Модель второго чата','fixture/other');assert.equal(await page.evaluate(()=>testApp.state.chats.find(c=>c.id==='a211').keyId),'two211');assert.equal(await page.evaluate(()=>testApp.state.activeKeyId),'two211');
  console.log('PASS second chat model search uses provider catalog and saves its own route without changing the main model/project');
  await page.evaluate(()=>{dictatorWorkbench.close();testApp.openSettingsModal()});await page.emulateMedia({reducedMotion:'reduce'});const motion=await page.locator('#settingsModal').evaluate(e=>getComputedStyle(e).transitionDuration);assert.ok(motion.split(',').every(t=>parseFloat(t)<=.001));await page.evaluate(()=>testApp.hideModalShell(document.getElementById('settingsModal')));await page.waitForTimeout(400);await page.emulateMedia({reducedMotion:'no-preference'});await page.evaluate(()=>{for(let i=0;i<30;i++){dictatorWorkbench.open();dictatorWorkbench.close()}dictatorWorkbench.open()});await page.waitForTimeout(450);assert.equal(await page.locator('#workbenchDock').getAttribute('aria-hidden'),'false');assert.equal(await page.locator('.modal-shell.is-visible').count(),0);assert.deepEqual(errors,[]);await page.screenshot({path:'tests/results/final211.png'});
  console.log('PASS interface motion respects reduced-motion and rapid switching leaves no stale overlay or blocked input');

  await page.evaluate(()=>{const a=testApp;dictatorWorkbench.close();a.openProjectWorkspace('p211');a.state.activeKeyId='one211';a.state.activeModel='fixture/unknown211';a.updateEffortUI();document.getElementById('projEffortBtn').click()});assert.equal(await page.locator('#projEffortWrap').isVisible(),false);assert.equal(await page.locator('#effortMenu').isVisible(),false);
  await page.evaluate(()=>{testApp.state.activeModel='vendor/gpt-5.2';testApp.updateEffortUI()});assert.equal(await page.locator('#projEffortWrap').isVisible(),true);await page.locator('#projEffortBtn').click();assert.ok(await page.locator('#effortMenu .effort-opt-btn').count()>0);await page.locator('#effortMenu [data-effort="high"]').click();assert.equal(await page.evaluate(()=>testApp.state.modelEfforts['openrouter::vendor/gpt-5.2']),'high');assert.equal(await page.locator('#effortMenu').isVisible(),false);
  console.log('PASS project effort control is hidden for models without variants and never opens an empty strip; supported models retain their effort selection');
  fs.writeFileSync('tests/results/ui-test-results.json',JSON.stringify({passed:true,errors,requests:requests.length},null,2));
 } catch(error) { console.error("PAGE ERRORS",errors); console.error("MENUS",await page.locator(".dict-menu").allTextContents()); await page.screenshot({path:"tests/results/failure.png"}); throw error; } finally {await browser.close();server.close()}
})().catch(err=>{console.error(err);server.close();process.exitCode=1});
