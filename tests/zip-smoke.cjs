const fs=require("node:fs"),assert=require("node:assert/strict"),vm=require("node:vm");const base=require('node:path').resolve(__dirname,'..');const zip=require(base+"/node_modules/fflate");
const source=fs.readFileSync(base+"/web/index.html","utf8");
const region=source.slice(source.indexOf("async function inflateRawBytes("),source.indexOf("window.dictatorAttachNative ="));
const read=vm.runInNewContext(region+";extractZipToText",{Blob,DecompressionStream,TextDecoder,L:(a,b)=>b});
(async()=>{
const fixture={"demo/main.txt":zip.strToU8("hello from an ordinary compressed ZIP"),"readme.txt":zip.strToU8("ordinary stored file")};
for(const level of [0,6]){
  const content=zip.zipSync(fixture,{level});const archive=new Blob([content]);archive.name="fixture.zip";
  const answer=await read(archive);assert.match(answer,/hello from an ordinary compressed ZIP/);assert.match(answer,/ordinary stored file/);
}
await assert.rejects(read({size:33*1024*1024,arrayBuffer(){throw Error("must not read")}}),/ZIP exceeds 32 MB/);
console.log("PASS stored and compressed normal ZIP imports; oversized input rejected before reading");
})().catch(err=>{console.error(err);process.exitCode=1;});