const fs=require('fs'),path=require('path'),http=require('http'),cp=require('child_process'),crypto=require('crypto');
const project=path.resolve(__dirname,'..');
const root=path.join(project,'tests/results/live-cli-'+Date.now());fs.mkdirSync(root+'/package',{recursive:true});
fs.writeFileSync(root+'/package/package.json',JSON.stringify({name:'dictator-smoke-plugin',version:'1.0.0',type:'module',main:'index.js'}));
fs.writeFileSync(root+'/package/index.js','export const DictatorSmokePlugin = async () => ({})\n');
const pack=cp.spawnSync(process.execPath,[path.join(path.dirname(process.execPath),'node_modules/npm/bin/npm-cli.js'),'pack','--ignore-scripts','--pack-destination',root],{cwd:root+'/package',encoding:'utf8'});
if(pack.status!==0)throw Error(pack.stderr);const tar=fs.readFileSync(root+'/dictator-smoke-plugin-1.0.0.tgz');
const requests=[];let child;
const server=http.createServer((req,res)=>{
 requests.push(req.url);const base='http://127.0.0.1:'+server.address().port;
 if(req.url.startsWith('/-/npm/v1/security/')){res.setHeader('content-type','application/json');return res.end('{}')}
 if(req.url.includes('.tgz')){res.setHeader('content-type','application/octet-stream');return res.end(tar)}
 res.setHeader('content-type','application/json');res.end(JSON.stringify({name:'dictator-smoke-plugin','dist-tags':{latest:'1.0.0'},versions:{'1.0.0':{name:'dictator-smoke-plugin',version:'1.0.0',type:'module',main:'index.js',dist:{tarball:base+'/dictator-smoke-plugin/-/dictator-smoke-plugin-1.0.0.tgz',shasum:crypto.createHash('sha1').update(tar).digest('hex')}}}}));
});
server.listen(0,'127.0.0.1',()=>{
 for(const name of ['config','data','cache','state','data/opencode'])fs.mkdirSync(root+'/'+name,{recursive:true});
 fs.mkdirSync(root+'/workspace',{recursive:true});fs.writeFileSync(root+'/workspace/opencode.json','{"$schema":"https://opencode.ai/config.json"}\n');
 const env={...process.env,OPENCODE_DB:root+'/data/opencode/opencode.db',XDG_CONFIG_HOME:root+'/config',XDG_DATA_HOME:root+'/data',XDG_CACHE_HOME:root+'/cache',XDG_STATE_HOME:root+'/state',OPENCODE_CONFIG:'',OPENCODE_CONFIG_CONTENT:'{}',OPENCODE_DISABLE_MODELS_FETCH:'1',OPENCODE_DISABLE_UPDATE:'1',npm_config_registry:'http://127.0.0.1:'+server.address().port,NPM_CONFIG_REGISTRY:'http://127.0.0.1:'+server.address().port};
 child=cp.spawn(path.join(project,'opencode/runtime/node_modules/opencode-ai/bin/opencode.exe'),['plugin','dictator-smoke-plugin@1.0.0','--force','--pure'],{cwd:root+'/workspace',env,windowsHide:true});
 let output='';child.stdout.on('data',d=>output+=d);child.stderr.on('data',d=>output+=d);
 const timer=setTimeout(()=>child.kill(),60000);
 child.on('exit',code=>{clearTimeout(timer);const config=fs.readFileSync(root+'/workspace/opencode.json','utf8');fs.writeFileSync(path.join(project,'tests/results/live-cli-result.json'),JSON.stringify({code,output:output.replace(/\u001b\[[0-9;]*m/g,''),requests,config},null,2));console.log(JSON.stringify({code,requests,config,output:output.replace(/\u001b\[[0-9;]*m/g,'').slice(-2500)}));server.close();process.exitCode=code===0?0:1});
});
