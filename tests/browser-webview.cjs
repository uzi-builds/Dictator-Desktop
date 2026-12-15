// Real, isolated WebView2 integration; no external test page or account.
const http=require('node:http'),{spawn}=require('node:child_process');
let page2=0;
const server=http.createServer((req,res)=>{
  req.url=req.url.split('?')[0];if(req.url!='/one'&&req.url!='/two')return res.writeHead(404).end();
  if(req.url==='/one')page2=0;
  const title=req.url==='/one'?'Page one':req.headers['cache-control']?.includes('max-age=0')||req.headers['cache-control']?.includes('no-cache')||++page2>2?'Page reloaded':'Page two';
  console.log(req.url,title);
  res.writeHead(200,{'Content-Type':'text/html','Cache-Control':'private,max-age=300'});
  res.end('<title>'+title+'</title><h1>'+title+'</h1>');
});
server.listen(0,'127.0.0.1',()=>{
  const proc=spawn('powershell.exe',['-NoProfile','-ExecutionPolicy','Bypass','-File','tests/run-profiles.ps1'],{cwd:require('path').join(__dirname,'..'),stdio:'inherit',windowsHide:true,env:{...process.env,DICTATOR_TEST_FIRST_RUN:'1',DICTATOR_BROWSER_FIXTURE_PORT:String(server.address().port)}});
  proc.once('exit',code=>{server.close();process.exitCode=code??1});
});
