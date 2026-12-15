module.exports=async({page,assert,errors,getState,setState})=>{
 const url=page.url();page.setDefaultTimeout(5000);
 page.on('pageerror',err=>console.log(err.stack.slice(0,250)));
 const f=page.frameLocator('#ultraFrame'),l=s=>f.locator(s),click=s=>l(s).first().click(),name='#reminderName',time='#reminderTime',title='.reminder-title',toggle='.auto-switch';
 async function open(){
   if(!await page.locator('#ultraBackBtn').isVisible())await page.locator('#openUltraCodeBtn').click();
   await click('#btnAutomations'); await l('#btnAddAutomation').waitFor();
 }
 async function reload(){await page.reload();await page.waitForFunction(()=>!document.getElementById('appSplash'));await open()}
 const idle=()=>l('#btnAddAutomation:enabled').waitFor();
 const submit=async()=>{await click('#reminderSave');await idle()};
 await open();assert.equal(await l(title).count(),0);
 await click('#btnAddAutomation');await l(name).fill('   ');await click('#reminderSave');await l('#reminderError').waitFor();
 await click('#reminderCancel');assert.equal(await l(title).count(),0);
 const value='New chat <b>текст</b>';
 await click('#btnAddAutomation');await l(name).fill(value);await l(time).fill('04:13');await submit();
 assert.equal(await l(title).innerText(),value);
 await click(toggle);await idle();assert.equal(await l(toggle).getAttribute('aria-checked'),'false');
 await reload();assert.equal(await l(title).innerText(),value);assert.equal(await l(toggle).getAttribute('aria-checked'),'false');
 await click('[data-action=edit]');await l(name).fill('Проект');await l(time).fill('09:05');await submit();assert.equal(await l(title).innerText(),'Проект');
 console.log('PASS create, edit, literal text, toggle, cancel, reload');
 await page.evaluate(()=>DictatorHost.ultraSetLanguage('en'));
 assert.equal(await l('#btnAddAutomation').innerText(),'+ Reminder');assert.equal(await l(title).innerText(),'Проект');
 await page.evaluate(()=>DictatorHost.ultraSetLanguage('ru'));
 assert.equal(await l('#btnAddAutomation').innerText(),'+ Напоминание');
 const fake=async minute=>l('#btnAutomations').evaluate((node,m)=>{
    const w=node.ownerDocument.defaultView;
    const Real=w.realDate||w.Date; w.realDate=Real;
    w.Date=class extends Real{constructor(...a){super(...(a.length?a:[2030,1,7,9,m]))}static now(){return +new Real(2030,1,7,9,m)}};
    w.dispatchEvent(new Event('ultra-reminder-resume'))
 },minute);
 await fake(5);assert(!await l('#reminderNotice').isVisible());await fake(4);await click(toggle);await idle();
 await page.locator('#ultraBackBtn').click();await fake(5);assert(!getState().prefs.ultraReminders[0].last);
 await open();await l('#reminderNotice').waitFor();await idle();
 assert.equal(await l('#noticeBody').innerText(),'Проект');assert.equal(getState().prefs.ultraReminders[0].last,'2030-02-07');
 await click('#noticeDone');await fake(5);assert(!await l('#reminderNotice').isVisible());
 await reload();await fake(5);assert(!await l('#reminderNotice').isVisible());
 console.log('PASS live RU/EN, disabled, mode switch, due, dismissal, no repeat after reload');
 await page.route('**/api/state',async r=>r.fulfill({status:503,json:{ok:false}}));
 await click(toggle);await l('#reminderError').waitFor();assert.equal(await l(toggle).getAttribute('aria-checked'),'true');
 await page.unroute('**/api/state');
 assert.equal(await page.evaluate(()=>JSON.parse(localStorage.getItem('ai_chat_studio_prefs_v1')||'{}').ultraReminders),undefined);
 const saved=structuredClone(getState());const other=structuredClone(saved);delete other.prefs.ultraReminders;
 await page.route('**/api/state', r=>r.fulfill({json:r.request().method()==='POST'?{ok:true}:{ok:true,profileVersion:'1',data:other}}));
 await reload();assert.equal(await l(title).count(),0);
 await page.goto('about:blank');await page.unroute('**/api/state');setState(saved);
 await page.goto(url);await page.waitForFunction(()=>!document.getElementById('appSplash'));await open();assert.equal(await l(title).count(),1);
 await l('#btnAutomations').evaluate(node=>{
   const w=node.ownerDocument.defaultView,Real=w.Date,base=Real.now();
   w.Date=class extends Real{constructor(...a){super(...(a.length?a:[w.Date.now()]))}static now(){return +new Real(2030,1,8,9,4,59)+Real.now()-base}};
   w.dispatchEvent(new Event('ultra-reminder-resume'))
 });
 await l('#reminderNotice').waitFor();await idle();assert.equal(getState().prefs.ultraReminders[0].last,'2030-02-08');await click('#noticeDone');
 console.log('PASS automatic next minute rollover and next day dispatch');
 await click('[data-action=delete]');await click('[data-action=confirm]');await idle();await reload();assert.equal(await l(title).count(),0);
 assert.deepEqual(errors,['console: Failed to load resource: the server responded with a status of 503 (Service Unavailable)']);console.log('PASS rejected write, independent profile snapshots, confirmed deletion');
};