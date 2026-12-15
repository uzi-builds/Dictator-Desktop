// Called from TEST_ULTRA_OPENCODE=1 node tests/ultracode-smoke.cjs.
// Fake model responses only. Actual app HTML, composer, Agents, and tool permission UI.
const assert=require('node:assert/strict');
const fs=require('node:fs'),path=require('node:path');
module.exports=async({page,errors,requests})=>{
 page.setDefaultTimeout(7500);
 const ids=[...fs.readFileSync(path.resolve(__dirname,'../opencode_cli.h'),'utf8').matchAll(/"(opencode\/[a-z0-9.-]+-free)"/g)].map(m=>m[1]);
 assert.deepEqual(ids,['opencode/deepseek-v4.1-flash-free']);
 const starts=[],stops=[],jobs=new Map();
 let answer='ready';
 const mk=(name,args)=>'<tool_call>'+JSON.stringify({name,arguments:args})+'</tool_call>';
 await page.route('**/api/runtime/*',async r=>{
  const request=r.request(),url=new URL(request.url()),send=d=>r.fulfill({json:{ok:true,...d}});
  if(url.pathname.endsWith('/status'))return send({openCodeFreeModels:[...ids,'opencode/paid','opencode/mimo-v2.6-flash-free','opencode/nemotron-3.5-super-vl-free']});
  const body=request.postDataJSON();
  if(url.pathname.endsWith('/start')){
   assert.equal(body.kind,'opencode-cli');
   assert.deepEqual(Object.keys(body).sort(),['kind','model','prompt']);
   assert(ids.includes(body.model));
   const history=JSON.parse(body.prompt);
   const id='oc-'+starts.push(body);
   const last=history.at(-1).content;
   const text=last.startsWith('[Tool result:')?last:answer;
   jobs.set(id,answer.startsWith('opencode_')?{error:answer,status:'error'}:
      {text,status:answer==='waiting'?'running':'completed'});
   return send({id});
  }
  if(url.pathname.endsWith('/poll'))return send(jobs.get(body.id));
  if(url.pathname.endsWith('/stop'))stops.push(body.id);
  return send({});
 });
 await page.addInitScript(()=>{if(self===top)window.__dictatorDesktopProfile=true;});
 let recovering=true,saveReject=false;
 let guest={prefs:{lang:'ru',onboarded:false,agentTools:false}};
 const authStarts=[],guestSaves=[];
 await page.route('**/api/auth/site/*',r=>{
  if(!r.request().url().endsWith('/restore'))authStarts.push(r.request().url());
  return r.fulfill({json:recovering?{ok:false,retryable:true,error:'network_unavailable',profileVersion:'42'}:{ok:true,profileVersion:'42',account:null}});
 });
 await page.route('**/api/state',r=>{
  if(r.request().method()==='POST'){
   assert.equal(r.request().headers()['x-dictator-profile'],'42');
   if(saveReject)return r.fulfill({json:{ok:false}});
   guest=r.request().postDataJSON();guestSaves.push(guest);
  }
  return r.fulfill({json:{ok:true,profileVersion:'42',data:guest}});
 });
 await page.reload({waitUntil:'domcontentloaded'});
 await page.locator('#onbRetrySession').waitFor();
 const guestBtn=page.locator('#onbGuestUltra');
 assert(!await guestBtn.isVisible());
 assert.equal(guestSaves.length,0);
 recovering=false;
 await page.locator('#onbRetrySession').click();
 await guestBtn.waitFor();
 assert.equal(await guestBtn.innerText(),'Продолжить без аккаунта в UltraCode');
 assert.equal(starts.length,0);
 saveReject=true;
 await guestBtn.click();
 await page.locator('#onbStep0Error').waitFor();
 assert(await guestBtn.isVisible());
 assert.equal(starts.length,0);
 saveReject=false;
 await guestBtn.click();
 await page.locator('#ultraBackBtn').waitFor();
 assert.equal(guest.prefs.onboarded,true);
 assert.equal(guest.prefs.interfaceMode,'ultra');
 assert(!guest.prefs.account?.signedIn);
 assert(!guest.prefs.agentTools);
 assert.equal(starts.length,0);assert.deepEqual(authStarts,[]);
 await page.reload({waitUntil:'domcontentloaded'});
 await page.locator('#ultraBackBtn').waitFor();
 assert(!await guestBtn.isVisible());assert.deepEqual(authStarts,[]);
 assert.equal(starts.length,0);
 console.log('PASS guest first launch, saved-session retry protected, no auth, no model request, guest save failure and reload');

 const f=page.frameLocator('#ultraFrame'),el=sel=>f.locator(sel),send=el('#btnSend'),input=el('#promptInput');
 await el('#activeModelName').filter({hasText:'OpenCode'}).waitFor();
 await el('#openCodePrivacy').filter({hasText:'OpenCode'}).waitFor();
 await el('#btnOpenCodeStatus').click();
 await el('#modelOptionsList [data-id="'+ids[0]+'"]').waitFor();
 assert.equal(await el('#modelOptionsList .model-opt').count(),1);
 await el('#modelOptionsList [data-id="'+ids[0]+'"]').click();
 await el('#btnUltraAccess').click();
 assert.match(await el('#btnUltraWorkspace').innerText(),/без файлов и команд/);
 await el('#pcAccessMenu [data-policy=full]').click();
 assert.equal(await el('#activeModeLabel').innerText(),'Агент');
 answer='waiting';
 await input.fill('please stop');await send.click();
 await el('#chatMessages').getByText('waiting',{exact:true}).waitFor();
 assert.equal(await el('#chatMeta').innerText(),'OpenCode CLI • DeepSeek V4.1 Flash');
 await send.click();
 await el('#chatMessages .assistant-body').filter({hasText:/waiting\s+Остановлено/}).waitFor();
 assert.deepEqual(stops,['oc-1']);
 assert.match(starts[0].prompt,/No working folder is selected/);
 await el('#btnModeSelect').click();
 await el('#modeOptionsList [data-key="chat"]').click();
 answer='Prepare a task.\n[[agent-task]] Review the fixture';
 await input.fill('delegate');await input.press('Enter');
 await el('#chatMessages').getByRole('button',{name:'Подготовить задачу агенту'}).click();
 const pane=el('#drawerAgentsPane.is-open');
 assert.equal(await pane.locator('#agentPrompt').inputValue(),'Review the fixture');
 assert.equal(starts.length,2);
 assert.equal(starts[1].model,ids[0]);
 assert.match(starts[1].prompt,/agent-task/);
 answer='Delegated task accepted';
 await pane.locator('#btnSendAgent').click();
 await pane.getByText(answer,{exact:true}).waitFor();
 assert.equal(starts[2].model,ids[0]);
 console.log('PASS guest OpenCode picker, send, stop, and agent proposal requiring explicit user submit');
 const base={keyId:'ultra-opencode-cli',model:ids[0],messages:[{role:'user',content:'synthetic test'}],mode:'Agent',access:'full',workspace:'C:\\UltraCode-test'};
 const ask=args=>page.evaluate(async args=>window.DictatorHost.ultraChat(args),args);
 const tools=()=>requests.filter(r=>r.path==='/api/ws/tool');
 answer='opencode_quota';
 await assert.rejects(ask(base),/бесплатный лимит исчерпан/);
 await input.fill('quota test');await input.press('Enter');
 await el('#chatMessages .assistant-body').filter({hasText:/бесплатный лимит исчерпан/}).waitFor();
 assert.equal(await send.getAttribute('aria-label'),'Отправить');
 assert.deepEqual(stops,['oc-1']);
 await page.evaluate(()=>window.testUltraState.lang='en');
 await assert.rejects(ask({...base,mode:'Ask'}),/free usage limit reached/);
 answer='opencode_auth';await assert.rejects(ask({...base,mode:'Ask'}),/unauthenticated/);
 answer='opencode_network';await assert.rejects(ask({...base,mode:'Ask'}),/internet connection/);
 answer='opencode_timeout';await assert.rejects(ask({...base,mode:'Ask'}),/timed out/);
 await page.evaluate(()=>window.testUltraState.lang='ru');
 console.log('PASS guest CLI quota through chat + Agent, provider subtitle, no paid fallback, RU and EN diagnostics');
 for(const model of ids){
  answer=mk('read_file',{path:'fixture.txt'});
  assert.equal((await ask({...base,model,mode:'Ask'})).text,answer);
  assert.equal(starts.at(-1).model,model);
 }
 assert.equal(tools().length,0);
 for(const mode of ['Agent','Plan']){
   const reply=await ask({...base,workspace:'',mode});
   assert.equal(reply.text,answer);
   assert.equal(starts.at(-1).model,base.model);
   assert.match(starts.at(-1).prompt,/No working folder is selected/);
   if(mode==='Plan')assert.match(starts.at(-1).prompt,/proposed plan/);
   assert.equal(tools().length,0);
 }
 await assert.rejects(ask({...base,workspace:'C:\\unavailable-fixture'}),/недоступна|unavailable/);
 await assert.rejects(ask({...base,workspace:'.'}),/недоступна|unavailable/);
 assert.equal(tools().length,0);
 await assert.rejects(ask({...base,model:'opencode/paid'}),/недоступна|unavailable/);
 await assert.rejects(ask({...base,imageRequested:true}),/текст|text/);
 answer=mk('run_command',{cmd:'Get-Location'});
 assert.match((await ask({...base,mode:'Plan'})).text,/read-only/);
 const denied=ask(base);
 const permission=page.locator('.permission-card').last();
 await permission.getByRole('button',{name:'Отклонить'}).click();
 assert.match((await denied).text,/user denied/);
 assert.equal(tools().length,0);
 for(const [name,args] of [['read_file',{path:'fixture.txt'}],['write_file',{path:'fixture.txt',content:'hello'}],['run_command',{cmd:'Get-Location'}]]){
  answer=mk(name,args);
  const pending=ask(base);
  await permission.getByRole('button',{name:'Разрешить один раз'}).click();
  assert.match((await pending).text,/Workspace fixture/);
  const tool=tools().at(-1).payload;
  assert.equal(tool.tool,name);assert.equal(tool.access,'ask');assert.equal(tool.root,base.workspace);
 }
 assert.equal(tools().length,3);
 for(const model of ids){
   answer=mk('run_command',{cmd:'Get-Location'});
   const pending=ask({...base,model});
   await permission.getByRole('button',{name:'Разрешить один раз'}).click();
   assert.match((await pending).text,/Workspace fixture/);
   assert.equal(starts.at(-1).model,model);
   assert.equal(tools().at(-1).payload.access,'ask');
   console.log('PASS synthetic Agent model -> human approval -> mock Get-Location -> model:',model);
 }
 assert.equal(tools().length,3+ids.length);
 const families=[
   ['openai','gpt-6.2-sol','sk-'],['anthropic','claude-sonnet-5-5','sk-ant-'],
   ['gemini','gemini-3.8-flash','AIza'],['grok','grok-4.7','xai-']
 ];
 await page.evaluate(families=>{
   const state=window.testUltraState;
   state.keys=families.map(([provider,model,prefix])=>({id:'matrix-'+provider,provider,customModel:model,
     label:'synthetic',secret:prefix.padEnd(55,'z'),validation:{status:'connected',models:[]}}));
 },families);
 const matrix=await page.evaluate(async()=>window.DictatorHost.ultraStatus());
 let step=0;
 const providerCalls=[],bodies=[];
 await page.route('**/api/proxy',r=>{
   const req=r.request().postDataJSON();
   if(req.method!=='POST')return r.continue();
   const payload=JSON.parse(req.bodyText||'{}');
   const url=new URL(req.url);
   const p=url.pathname;
   providerCalls.push(payload.model||p);
   bodies.push(payload);
   const text=step++===0?mk('run_command',{cmd:'Get-Location'}):'Synthetic PC action approved.';
   const result=p.endsWith('/responses')?
     {output:[{type:'message',content:[{type:'output_text',text}]}]}:
     p.endsWith('/messages')?{content:[{text}]}:
     p.includes(':generateContent')?{candidates:[{content:{parts:[{text}]}}]}:
     {choices:[{message:{content:text}}]};
   return r.fulfill({json:{status:200,body:JSON.stringify(result),headers:{}}});
 });
 const texts=matrix.models.filter(m=>m.keyId.startsWith('matrix-')&&!m.imageOnly);
 assert.equal(texts.length,16);
 let pickerCalls=0;
 await page.route('**/api/ws/pick*',route=>{
   assert.equal(new URL(route.request().url()).searchParams.get('remember'),'0');
   pickerCalls++;return route.fulfill({json:{ok:true,exists:true,root:base.workspace}});
 });
 await el('#btnUltraAccess').click();await el('#btnUltraWorkspace').click();
 await page.waitForFunction(path=>DictatorHost.ultraWorkspace()===path,base.workspace);
 await page.evaluate(()=>window.testQueueSave());
 await page.evaluate(()=>window.testSaveDone);
 assert.equal(guest.prefs.ultraWorkspace,base.workspace);
 await page.evaluate(()=>window.testUltraState.agentWorkspace='C:\\other-fixture');
 for(const {keyId,id:model} of texts){
   const before=tools().length;
   for(const mode of ['Agent','Plan']){
     step=0;
     const reply=await ask({...base,keyId,model,mode,access:'full',workspace:''});
     assert.equal(reply.text,mk('run_command',{cmd:'Get-Location'}));
     assert.equal(step,1);assert.equal(tools().length,before);assert(providerCalls.at(-1).includes(model));
     assert.match(JSON.stringify(bodies.at(-1)),/No working folder is selected/);
     if(mode==='Plan')assert.match(JSON.stringify(bodies.at(-1)),/proposed plan/);
   }
 }
 console.log('PASS Agent/Plan with no folder despite Full, saved folder and other native root: same provider, no file/command tools');
 answer=mk('read_file',{path:'fixture.txt'});
 const sharedCli=ask({...base,workspace:undefined});
 await page.locator('.permission-card').last().getByRole('button',{name:'Разрешить один раз'}).click();
 assert.match((await sharedCli).text,/Workspace fixture/);
 assert.equal(tools().at(-1).payload.root,base.workspace);assert.equal(tools().at(-1).payload.access,'ask');
 for(const {keyId,id:model} of texts){
   assert(matrix.models.some(m=>m.id===model&&m.keyId===keyId&&!m.imageOnly));
   const before=tools().length;
   step=0;
   const pending=ask({...base,keyId,model,workspace:undefined,access:'ask'}).catch(error=>({error:String(error)}));
   await page.locator('.permission-card').filter({hasText:'Get-Location'}).last().getByRole('button',{name:'Разрешить один раз'}).click();
   const result=await pending;
   assert.equal(result.text,'Synthetic PC action approved.',result.error);
   assert.equal(tools().length,before+1);
   assert.equal(tools().at(-1).payload.access,'ask');
   assert.equal(tools().at(-1).payload.root,base.workspace);
   assert.equal(step,2);
   assert(providerCalls.at(-1).includes(model));
   console.log('PASS synthetic Agent model -> human approval -> mock Get-Location -> model:',model);
 }
 assert.equal(pickerCalls,1);
 await el('#btnUltraAccess').click();await el('#btnResetUltraWorkspace').click();
 assert.equal(await page.evaluate(()=>DictatorHost.ultraWorkspace()),'');
 assert.deepEqual(errors,[]);
 console.log('PASS one persistent folder across models, clearing and explicit per-turn blank, CLI stop, invalid workspace, scoped approvals and denial');
};
