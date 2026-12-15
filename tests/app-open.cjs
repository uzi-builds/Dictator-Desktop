module.exports=async({page,assert,errors})=>{
 page.setDefaultTimeout(7500);
 const reqs=[],provider=[];
 page.on('pageerror',err=>console.log(err.stack.slice(0,400)));
 page.on('request',req=>{if(/api\/(proxy|chat|agent\/run|opencode\/run)/.test(req.url()))provider.push(req.url())});
 let result='cancelled',held,wait;
 await page.route('**/api/desktop/confirm-app',async route=>{
   const req=route.request();
   reqs.push({body:req.postDataJSON(),profile:req.headers()['x-dictator-profile']});
   if(wait)await wait;
   await route.fulfill({json:{status:result}});
 });
 await page.locator('#openUltraCodeBtn').click();
 const f=page.frameLocator('#ultraFrame'),l=s=>f.locator(s),click=s=>l(s).first().click(),input=l('#promptInput');
 await input.waitFor();
 const count=async n=>{for(let i=0;i<60&&reqs.length<n;i++)await page.waitForTimeout(50);assert.equal(reqs.length,n)};
 const send=async text=>{await input.fill(text);await click('#btnSend')};
 const cleared=()=>l('#promptInput').evaluate(el=>new Promise((resolve,reject)=>{
  let tries=0;const timer=setInterval(()=>{if(!el.value){clearInterval(timer);resolve()}else if(++tries>80){clearInterval(timer);reject(Error('not cleared'))}},40)
 }));
 await click('#btnUltraAccess');await click('#pcAccessMenu [data-policy="full"]');
 await send('Открой браузер');await count(1);await l('#toast').waitFor();
 assert.equal(await input.inputValue(),'Открой браузер');assert.equal(await l('.ultra-browser').count(),0);
 result='panel';await input.press('Enter');await count(2);await cleared();
 const addr=l('.ultra-browser .workbench-browser-toolbar input');await addr.waitFor();
 assert.equal(await addr.inputValue(),'');assert.equal(reqs[0].body.app,'browser');
 console.log('PASS Full still requires confirmation; cancel keeps draft, empty browser on approval');
 await click('#btnCloseRightDrawer2');
 result='started';await send('Запусти блокнот');await count(3);await cleared();
 await send('Please open the calculator.');await count(4);await cleared();
 await send('Open File Explorer');await count(5);await cleared();
 assert.deepEqual(reqs.map(r=>r.body.app),['browser','browser','notepad','calculator','explorer']);
 assert(reqs.every(r=>r.profile==='1'&&Object.keys(r.body).sort().join()=='app,lang'));
 wait=new Promise(resolve=>held=resolve);
 await send('Open Notepad');await count(6);
 await input.fill('Draft stays');held();await page.waitForTimeout(220);
 assert.equal(await input.inputValue(),'Draft stays');
 wait=null;
 await send('Открой настройки Windows');await count(7);await cleared();
 await send('Open Bluetooth settings');await count(8);await cleared();
 assert.deepEqual(reqs.slice(6).map(r=>r.body.app),['settings','bluetooth']);
 assert.deepEqual(provider,[]);
 await send('Please explain how to open a browser');await page.waitForTimeout(200);assert.equal(reqs.length,8);
 await click('#btnModeSelect');await click('.mode-opt[data-key="chat"]');
 await send('Open calculator');await page.waitForTimeout(200);assert.equal(reqs.length,8);
 assert.deepEqual(errors,[]);
 console.log('PASS allowlist RU/EN, metadata only, stale draft preserved, no provider, normal chat not intercepted');
};