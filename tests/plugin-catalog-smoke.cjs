// Run via $env:TEST_PLUGINS='1'; node tests/ui-smoke.cjs
// The parent harness serves the desktop renderer and mocks every external request.
const assert=require('node:assert/strict');

module.exports=async({page,requests,errors,state})=>{
  page.setDefaultTimeout(7500);
  const github=[],wire=[];
  const guidance='Summarize in a table. Keep the numbers.';
  const source='https://github.com/test-org/skills/blob/main/brief/SKILL.md';
  let raw='---\nname: brief\ndescription: Brief summary\n---\n'+guidance;
  await page.route('https://raw.githubusercontent.com/**',r=>{
    github.push(r.request().url());
    assert.equal(r.request().headers().referer,undefined);
    assert.equal(r.request().headers()['x-dictator-profile'],undefined);
    return r.fulfill({body:raw,contentType:'text/plain',headers:{'Access-Control-Allow-Origin':'*'}});
  });
  await page.route('**/api/subscriptions/models*',r=>r.fulfill({json:{ok:true,models:[r.request().url().includes('anthropic')?'claude-sonnet-5-5':'gpt-6.3-astra']}}));
  await page.route('**/api/proxy',r=>{
    const args=r.request().postDataJSON();
    if(!args.bodyText?.includes('SKILL_INPUT'))return r.fallback();
    const data=JSON.parse(args.bodyText);
    wire.push({url:args.url,data});
    const result=args.url.endsWith('/messages')?{content:[{type:'text',text:'CLAUDE_OK'}]}:
       {output:[{type:'message',content:[{type:'output_text',text:'OPENAI_OK'}]}]};
    return r.fulfill({json:{status:200,body:JSON.stringify(result)}});
  });
  await page.evaluate(()=>{
    const {state:s}=testApp;
    const fixture=(id,provider,models)=>({id,provider,label:id,secret:'fixture-test',validation:{status:'connected',authenticated:true,models}});
    s.keys=[fixture('claude-test','anthropic',['claude-sonnet-5-5']),fixture('openai-test','openai',['gpt-6.3-astra','gpt-image-2.6-flare']),
      fixture('other-test','openrouter',['gpt-6.3-astra']),{...fixture('custom-host','openai',['gpt-6.3-astra']),baseUrl:'https://example.test/alternate'}];
    s.customPlugins=['legacy-plugin'];s.installedPlugins=['legacy-installed'];
    s.projectMemory='HISTORY_NOT_ALLOWED';s.agentTools=true;
    testApp.applyLanguage('ru');
  });
  const click=(root,name)=>root.getByRole('button',{name,exact:true}).click();
  const hub=page.locator('#hubTabPlugins');
  await page.locator('#sidebarPluginsTabBtn').click();
  assert.equal(await hub.locator('article').count(),16);
  await click(hub,'+ Из GitHub');
  const field=hub.locator('input');
  for(const url of ['https://example.test/owner/repo/blob/main/skill.md',source+'?foo',source.replace('SKILL.md','../SKILL.md'),source.replace('SKILL.md','run.js')]){
    await field.fill(url);await click(hub,'Предпросмотр');await hub.locator('.dc-err').waitFor();
  }
  assert.equal(github.length,0);
  const good=raw;
  await field.fill(source);
  for(raw of ['x'.repeat(17000),'---\nname: review\ndescription: demo\nallowed-tools: files\n---\nExample','<div>markup</div>']){
    await click(hub,'Предпросмотр');await hub.locator('.dc-err').waitFor();await field.waitFor();
  }
  raw=good;await click(hub,'Предпросмотр');await hub.locator('pre').waitFor();
  assert.equal(await hub.locator('pre').textContent(),good);
  assert.equal(github.at(-1),'https://raw.githubusercontent.com/test-org/skills/main/brief/SKILL.md');
  assert.equal(state().prefs.promptPlugins?.length||0,0);
  await page.route('**/api/state',r=>r.fulfill({status:503,json:{ok:false}}),{times:1});
  await click(hub,'Сохранить в профиле');await hub.locator('.dc-err').waitFor();
  assert.equal(await page.evaluate(()=>testApp.state.promptPlugins.length),0);
  await click(hub,'Сохранить в профиле');await hub.locator('article').waitFor();
  assert.equal(state().prefs.promptPlugins.length,1);
  assert.deepEqual(state().prefs.installedPlugins,['legacy-installed']);
  assert.deepEqual(state().prefs.customPlugins,['legacy-plugin']);
  assert.equal(wire.length,0);
  await click(hub,'Разово');
  const labels=await hub.locator('option').allTextContents();
  assert.equal(labels.length,2);
  assert.ok(labels.every(label=>!/(other-test|custom-host|image)/.test(label)));
  async function send(root,label,expected,button='Отправить в Ask') {
    await root.locator('select').selectOption({label});
    await root.locator('textarea').fill('SKILL_INPUT');
    await click(root,button);
    await root.locator('pre').last().filter({hasText:expected}).waitFor();
  }
  for(const label of labels)await send(hub,label,label.includes('Claude')?'CLAUDE_OK':'OPENAI_OK');
  assert.equal(wire.length,2);
  for(const {url,data} of wire) {
    assert.ok(['https://api.anthropic.com/v1/messages','https://api.openai.com/v1/responses'].includes(url));
    assert.equal(data.tools,undefined);assert.ok(!JSON.stringify(data).includes('HISTORY_NOT_ALLOWED'));
    const messages=data.messages||data.input;
    assert.equal(messages.length,1);assert.equal(messages[0].role,'user');
    const text=data.messages?messages[0].content:messages[0].content[0].text;
    assert.deepEqual(JSON.parse(text),{guidance,input:'SKILL_INPUT'});
  }
  console.log('PASS Main: stored reviewed snapshots only, rejected invalid imports, survived save failure, verified isolated OpenAI and Claude payloads');
  await page.reload();await page.waitForFunction(()=>window.testApp?.state.promptPlugins.length===1);
  await page.evaluate(()=>testApp.applyLanguage('en'));
  await page.locator('#openUltraCodeBtn').click();
  const frame=page.frameLocator('#ultraFrame'),studio=frame.locator('#pluginsList');
  await frame.locator('#btnPlugins').click();
  await studio.locator('article').first().waitFor();
  assert.equal(await studio.locator('article').count(),17);
  await studio.evaluate(async root=>{await Promise.all(root.closest('#pluginsView').getAnimations({subtree:true}).map(a=>a.finished.catch(()=>{})));});
  await page.screenshot({path:'tests/results/plugins-studio.png'});
  await studio.locator('input').fill('Diff review');
  const download=page.waitForEvent('download');
  await click(studio,'Download .md');
  const file=await download;
  assert.equal(file.suggestedFilename(),'Dictator-Diff review.md');
  assert.match(require('node:fs').readFileSync(await file.path(),'utf8'),/supplied diff/);
  await click(studio,'Use once');
  const builtinModel=(await studio.locator('option').allTextContents()).find(s=>s.includes('openai-test'));
  await send(studio,builtinModel,'OPENAI_OK','Send to Ask');
  assert.match(JSON.parse(wire.at(-1).data.input[0].content[0].text).guidance,/supplied diff/);
  await click(studio,'← Catalog');
  await studio.locator('input').fill('');
  await click(studio,'Mine');await click(studio,'Use once');
  assert.equal(await studio.locator('pre').first().textContent(),guidance);
  await page.screenshot({path:'tests/results/plugins-ask.png'});
  const subscriptions=(await studio.locator('option').allTextContents()).filter(s=>s.includes('Subscription'));
  assert.ok(subscriptions.some(s=>s.includes('ChatGPT')),JSON.stringify(subscriptions));
  assert.ok(subscriptions.some(s=>s.includes('Claude')),JSON.stringify(subscriptions));
  for (const family of ['Claude','ChatGPT']) {
    await send(studio,subscriptions.find(s=>s.includes(family)),'DIRECT_SUBSCRIPTION_REPLY','Send to Ask');
    const body=JSON.parse(requests.findLast(r=>r.url==='/api/subscriptions/request').body);
    assert.equal(body.provider,family==='Claude'?'anthropic':'openai');
    assert.equal(body.messages.length,1);assert.equal(body.messages[0].role,'user');
    assert.deepEqual(JSON.parse(body.messages[0].content),{guidance,input:'SKILL_INPUT'});
    assert.equal(body.tools,undefined);
  }
  await click(studio,'← Catalog');
  const askCount=()=>requests.filter(r=>r.url==='/api/subscriptions/request').length+wire.length;
  const before=askCount();
  await studio.getByRole('button',{name:'Enable for chats',exact:true}).press('Enter');
  assert.deepEqual(state().prefs.enabledPromptPlugins,[]);
  assert.equal(await studio.locator('pre').textContent(),guidance);
  await click(studio,'Enable for future messages');
  await studio.getByText('brief: enabled',{exact:true}).waitFor();
  assert.equal(askCount(),before);assert.deepEqual(state().prefs.enabledPromptPlugins,[source]);
  await page.reload();await page.waitForFunction(()=>window.testApp?.state.enabledPromptPlugins.length===1);
  await page.locator('#ultraFrame').waitFor();
  await frame.locator('#ucSkillBadge').waitFor();
  const badge=frame.locator('#ucSkillBadge');
  assert.match(await badge.textContent(),/brief/);
  await frame.locator('#btnNewChat').click();
  await frame.locator('#btnModelMenu').click();
  await frame.locator('#modelOptionsList .model-opt[data-key="openai-test"]').first().click();
  for(const key of ['plan','ask','chat']){
    await frame.locator('#btnModeSelect').click();
    await frame.locator('#modeOptionsList [data-key="'+key+'"]').click();
    assert.match(await badge.textContent(),key==='chat'?/^Skills: brief/:/^Skills skipped: brief/);
  }
  await frame.locator('#promptInput').fill('SKILL_INPUT from composer');
  await frame.locator('#btnSend').click();
  await frame.locator('#chatMessages').getByText('OPENAI_OK',{exact:true}).first().waitFor();
  assert.deepEqual(JSON.parse(wire.at(-1).data.input.at(-1).content[0].text),{input:'SKILL_INPUT from composer',optionalUserGuidance:[guidance]});
  const flags=async()=>page.evaluate(()=>{
    const h=window.DictatorHost;
    const m=h.ultraCatalog().models.find(m=>m.keyId==='openai-test'&&m.textAsk);
    return {stamp:h.promptSkillsStatus().stamp,model:m?.id};
  });
  const stamp=await flags();
  assert.ok(stamp.model);
  const sendMain=async args=>page.evaluate(async({args,stamp})=>{
    const model={provider:'chatgpt',keyId:'openai-test',model:stamp.model};
    const messages=[{role:'user',content:'SKILL_INPUT'}];
    const request={...model,mode:'Ask',imageRequested:false,skillStamp:stamp.stamp,messages,...args};
    try {
      const result=await window.DictatorHost.ultraChat(request);
      return {text:result.text,history:messages};
    } catch {return 'unavailable'}
  },{args,stamp});
  const result=await sendMain({});
  assert.equal(result.text,'OPENAI_OK');assert.deepEqual(result.history,[{role:'user',content:'SKILL_INPUT'}]);
  const payload=wire.at(-1).data;
  assert.equal(payload.input.length,1);
  assert.deepEqual(JSON.parse(payload.input[0].content[0].text),{input:'SKILL_INPUT',optionalUserGuidance:[guidance]});
  assert.ok(!payload.instructions?.includes(guidance));assert.ok(!payload.tools);
  assert.equal((await sendMain({provider:'claude',keyId:'claude-test',model:'claude-sonnet-5-5'})).text,'CLAUDE_OK');
  assert.deepEqual(JSON.parse(wire.at(-1).data.messages[0].content).optionalUserGuidance,[guidance]);
  const sent=askCount();
  for(const args of [{keyId:'missing'},{model:'gpt-unavailable'},{reviewedText:true},{provider:'claude'},
      {messages:[{role:'user',content:'SKILL_INPUT',attachments:[{kind:'text'}]}]}])
    assert.equal(await sendMain(args),'unavailable');
  assert.equal(askCount(),sent);
  await sendMain({skillStamp:undefined});assert.equal(wire.at(-1).data.input[0].content[0].text,'SKILL_INPUT');
  await badge.click();await click(studio,'Enabled (1)');
  await click(studio,'Disable');await click(studio,'Confirm disable');
  await studio.getByText('brief: disabled',{exact:true}).waitFor();
  assert.deepEqual(state().prefs.enabledPromptPlugins,[]);
  assert.equal(await sendMain({}),'unavailable'); // stale queued stamp after disable
  await click(studio,'Mine');await click(studio,'Remove');await click(studio,'Confirm removal');
  await studio.locator('article').first().waitFor();assert.equal(state().prefs.promptPlugins.length,0);
  assert.equal(github.length,4);
  assert.equal(requests.filter(r=>r.url.startsWith('/api/plugins/')||r.url==='/api/runtime/start'||r.url==='/api/ws/tool').length,0);
  assert.deepEqual(errors,[]);
  console.log('PASS UltraCode: shared profiles, both subscription payloads, removal; no CLI/plugin installer or tools');
};
