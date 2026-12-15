// Genuine UltraCode renderer and project controls; no real checkout, runtime, browser navigation or API keys.
'use strict';
const fs=require('node:fs'),path=require('node:path'),http=require('node:http'),assert=require('node:assert/strict');
const {chromium}=require('playwright-core');
const web=path.resolve(__dirname,'../web');
const nativeRoot='C:\\Fixture\\Demo Checkout';
const defaultRoot='C:\\Fixture\\Unrelated Global';
const expectedUrl='https://github.com/example-owner/demo.repo';
const index=fs.readFileSync(path.join(web,'index.html'),'utf8').replace(/window\.__ultraCodeB64 = "[^"]*"/,
  'window.__ultraCodeB64 = "'+fs.readFileSync(path.join(web,'ultracode.html')).toString('base64')+'"');
let saved={keys:[{id:'model-fixture',provider:'openai',label:'Fixture',secret:'synthetic-fixture-key',customModel:'gpt-5.3',validation:{status:'connected'}}],chats:[],prefs:{
  onboardingSetup:{skipped:true},onboarded:true,interfaceMode:'ultra',lang:'en',showSnow:false,ultraWorkspace:defaultRoot,ultraHistory:{projects:[{
    id:'proj_fixture',name:'Repository fixture',desc:'Scratch project',api:'OpenAI',model:'gpt-5.3',mode:'Agent',files:[],chats:[]
  }]}}};
const requests=[];
const server=http.createServer(async(req,res)=>{
  let body='';for await(const chunk of req)body+=chunk;
  const url=new URL(req.url,'http://127.0.0.1');
  const args=body?JSON.parse(body):{};
  const json=reply=>{res.setHeader('content-type','application/json');res.end(JSON.stringify(reply));};
  requests.push({url:url.pathname,args,profile:req.headers['x-dictator-profile']});
  if(url.pathname==='/api/info')return json({isDesktop:true,version:'0.1.6',legacyBridgesDisabled:true});
  if(url.pathname==='/api/auth/site/restore')return json({ok:true,account:null,profileVersion:'1'});
  if(url.pathname==='/api/state'){
    if(req.method==='POST')saved=args;
    return json({ok:true,profileVersion:'1',data:saved});
  }
  if(url.pathname==='/api/project/github/pick'){
    assert.equal(req.method,'POST');
    if(args.url.endsWith('/different'))return json({ok:false,error:'github_origin_mismatch'});
    if(args.url.endsWith('/cancelled'))return json({ok:false,cancelled:true});
    return json({ok:true,url:expectedUrl,root:nativeRoot});
  }
  if(url.pathname==='/api/project/github/open')return json({ok:true});
  if(url.pathname==='/api/runtime/start')return json({ok:true,id:'terminal-fixture'});
  if(url.pathname==='/api/runtime/poll')return json({ok:true,status:'running',offset:0,text:''});
  if(url.pathname==='/api/proxy')return json({status:200,body:JSON.stringify({data:[]})});
  if(url.pathname==='/api/subscriptions/status')return json({ok:true,providers:{}});
  if(url.pathname==='/api/agents/status')return json({ok:true,opencode:{installed:false,running:false}});
  if(url.pathname.startsWith('/api/'))return json({ok:true});
  if(url.pathname.startsWith('/assets/')){
    const name=path.basename(url.pathname);
    const file=[path.join(web,name),path.join(web,'vendor',name)].find(p=>fs.existsSync(p));
    if(!file){res.statusCode=404;return res.end();}
    res.setHeader('content-type',name.endsWith('.css')?'text/css':'application/javascript');
    return res.end(fs.readFileSync(file));
  }
  res.setHeader('content-type','text/html; charset=utf-8');
  return res.end(index);
});
(async()=>{
  fs.mkdirSync(path.join(__dirname,'results'),{recursive:true});
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  const port=server.address().port;
  const browser=await chromium.launch({executablePath:'C:/Program Files/Google/Chrome/Application/chrome.exe',headless:true,
    env:{...process.env,TEMP:path.join(__dirname,'results'),TMP:path.join(__dirname,'results')}});
  try {
    const page=await browser.newPage({viewport:{width:1440,height:1000}}),errors=[];
    page.setDefaultTimeout(9000);
    page.on('pageerror',err=>errors.push(err.message));
    await page.route('**/*',route=>{
      const u=new URL(route.request().url());
      return u.hostname==='127.0.0.1'&&Number(u.port)===port?route.continue():route.abort();
    });
    const origin='http://127.0.0.1:'+port;
    await page.goto(origin);
    const studio=page.frameLocator('#ultraFrame');
    const project=studio.getByText('Repository fixture',{exact:true}).first();
    await project.click();
    const status=studio.locator('#projGitHubStatus'),input=studio.locator('#projGitHubUrl'),connect=studio.locator('#btnProjGitHubConnect');
    await input.waitFor();
    assert.match(await studio.locator('#projGitHubHint').textContent(),/clone it using your own Git/i);
    await input.fill('https://github.com/example-owner/different');
    await connect.click();
    await status.getByText('The selected checkout does not match that repository.').waitFor();
    assert.equal(saved.prefs.ultraHistory.projects[0].workspace,undefined);
    await input.fill('https://github.com/example-owner/cancelled');
    await connect.click();
    await page.waitForFunction(()=>document.getElementById('ultraFrame').contentDocument.getElementById('btnProjGitHubConnect').disabled===false);
    assert.equal(saved.prefs.ultraHistory.projects[0].workspace,undefined);
    await input.fill('https://github.com/Example-Owner/Demo.Repo.git');
    const persisted=page.waitForRequest(r=>r.method()==='POST'&&r.url().endsWith('/api/state')&&r.postDataJSON()?.prefs?.ultraHistory?.projects?.[0]?.githubRepository===expectedUrl);
    await connect.click();
    await status.getByText('Linked: example-owner/demo.repo').waitFor();
    await persisted;
    assert.equal(await studio.locator('#btnProjChooseFolder').textContent(),nativeRoot);
    assert.equal(saved.prefs.ultraWorkspace,defaultRoot);
    assert.equal(requests.filter(r=>r.url==='/api/runtime/start').length,0);
    assert.equal(requests.filter(r=>r.url==='/api/project/github/open').length,0);
    assert(requests.filter(r=>r.url==='/api/project/github/pick').every(r=>r.profile==='1'));
    const opened=page.waitForResponse(r=>r.url().endsWith('/api/project/github/open'));
    await studio.locator('#btnProjGitHubOpen').click();
    await opened;
    assert.equal(requests.find(r=>r.url==='/api/project/github/open').args.url,expectedUrl);
    await studio.locator('#handleWorkspaceBar').dispatchEvent('mouseenter');
    const terminal=page.waitForRequest(r=>r.url().endsWith('/api/runtime/start')&&r.postDataJSON().kind==='terminal');
    await studio.locator('[data-ws="terminal"]').click();
    assert.equal((await terminal).postDataJSON().root,nativeRoot);
    await studio.locator('#btnCloseRightDrawer2').click();
    await page.evaluate(()=>{
      const fixture=window.DictatorHost;
      fixture.ultraChat=async args=>{window.modelFixture={workspace:args.workspace,mode:args.mode};return {ok:true,text:'Fixture response'};};
    });
    // Project routing never defaults to a paid key or the regular chat selection.
    await studio.locator('#btnProjApiCycle').click();
    await studio.locator('.proj-api-opt[data-val="ChatGPT"]').click();
    await studio.locator('#btnProjModelCycle').click();
    await studio.locator('.proj-mdl-opt').first().click();
    await studio.locator('#projPromptInput').fill('Use the selected checkout in this fixture.');
    await studio.locator('#btnProjSend').click();
    await studio.locator('#chatMessages').getByText('Fixture response').waitFor();
    assert.deepEqual(await page.evaluate(()=>window.modelFixture),{workspace:nativeRoot,mode:'Agent'});
    await page.reload();
    await studio.getByText('Repository fixture',{exact:true}).first().click();
    await studio.locator('#projGitHubStatus').getByText('Linked: example-owner/demo.repo').waitFor();
    await studio.locator('#btnProjGitHubDisconnect').click();
    assert.equal(await studio.locator('#btnProjChooseFolder').textContent(),nativeRoot);
    assert.deepEqual(errors,[]);
    console.log('PASS UltraCode GitHub project: checkout mismatch/cancel, persistence, no background action, explicit default-browser route, and project paths in terminal and Agent.');
  }finally{await browser.close();server.close();}
})().catch(err=>{console.error(err);server.close();process.exitCode=1;});
