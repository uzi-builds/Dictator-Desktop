// Run from the project root after a build, with no external model calls.
const assert=require('node:assert/strict'),http=require('node:http'),path=require('node:path');
const fs=require('node:fs'),cp=require('node:child_process');
const root=fs.mkdtempSync(path.join(require('os').tmpdir(),'Dictator-OC-smoke-'));
const exe='opencode/runtime/node_modules/opencode-ai/bin/opencode.exe';
fs.mkdirSync(path.join(root,path.dirname(exe)),{recursive:true});
fs.copyFileSync(exe,path.join(root,exe));
fs.copyFileSync('dist/WebView2Loader.dll',path.join(root,'WebView2Loader.dll'));
const vs=cp.execFileSync(path.join(process.env['ProgramFiles(x86)'],'Microsoft Visual Studio/Installer/vswhere.exe'),
 ['-latest','-products','*','-requires','Microsoft.VisualStudio.Component.VC.Tools.x86.x64','-property','installationPath'],{encoding:'utf8'}).trim();
const bat=path.join(root,'build.cmd');
fs.writeFileSync(bat,['@echo off','call "'+vs+'\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul','if errorlevel 1 exit /b 1',
 'cl /nologo /utf-8 /O1 /EHsc /std:c++17 /DUNICODE /D_UNICODE /I"deps\\webview2\\build\\native\\include" tests\\opencode-cli-tests.cpp dist\\resource.res /Fo"'+root+'\\test.obj" /Fe:"'+root+'\\test.exe" /link /SUBSYSTEM:CONSOLE ws2_32.lib winhttp.lib comdlg32.lib shell32.lib ole32.lib user32.lib gdi32.lib advapi32.lib crypt32.lib',
 'exit /b %errorlevel%'].join('\r\n'));
cp.execFileSync(process.env.ComSpec,['/d','/c',bat],{stdio:'inherit'});
let received=0;
const server=http.createServer((req,res)=>{
 let raw='';req.on('data',d=>raw+=d);req.on('end',()=>{
 const body=JSON.parse(raw);
 assert.equal(body.model,'deepseek-v4.1-flash-free');
 if(body.messages.at(-1).content==='synthetic quota'){
   received++;
   res.writeHead(429,{'Content-Type':'application/json','Retry-After':'60'});
   return res.end(JSON.stringify({error:{message:'Free usage limit reached. Free models work in OpenCode.',type:'rate_limit_error'}}));
 }
 assert.equal(body.messages.at(-1).content,'synthetic fixture');
 assert(!body.tools?.length);received++;
 const send=data=>res.write('data: '+JSON.stringify(data)+'\n\n');
 res.writeHead(200,{'Content-Type':'text/event-stream'});
 send({id:'s',model:body.model,object:'chat.completion.chunk',created:Math.floor(Date.now()/1000),choices:[{index:0,delta:{role:'assistant',content:'Response from synthetic fixture'},finish_reason:null}]});
 send({id:'s',model:body.model,object:'chat.completion.chunk',created:Math.floor(Date.now()/1000),choices:[{index:0,delta:{},finish_reason:'stop'}],usage:{prompt_tokens:2,completion_tokens:3,total_tokens:5}});
 res.end('data: [DONE]\n\n');});});
server.listen(0,'127.0.0.1',()=>{
 const p=cp.spawn(path.join(root,'test.exe'),[String(server.address().port)],{cwd:root,windowsHide:true,stdio:'inherit',timeout:115000});
 p.on('exit',code=>{
  server.close();assert.equal(code,0);assert.equal(received,2);
  console.log('PASS isolated OpenCode with loopback-only fake provider, no inherited API keys/tools');
 });
});
