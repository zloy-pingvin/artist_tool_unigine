// Read link-time inventories only. No path from a supplied manifest is opened.
'use strict';
const fs=require('node:fs');
const path=require('node:path');
const crypto=require('node:crypto');
const root=path.resolve(__dirname,'../..');
const read=f=>fs.readFileSync(f,'utf8').replace(/^\uFEFF/,'');
function sha(p) {
  const hash=crypto.createHash('sha256'),buf=Buffer.allocUnsafe(256*1024);
  const fd=fs.openSync(p,'r');
  try {
    let bytes;
    while((bytes=fs.readSync(fd,buf,0,buf.length,null))>0) hash.update(buf.subarray(0,bytes));
    return hash.digest('hex');
  } finally { fs.closeSync(fd) }
}

function inventory(dev){
  const files=['CMakeLists.txt','artist_tool.json'];
  for(const dir of ['cmake','src',...(dev?['tests/regression/native']:[])]){
    for(const entry of fs.readdirSync(path.join(root,dir),{recursive:true})){
      if(/\.(cmake|h|cpp|inl)$/.test(entry))files.push(dir+'/'+entry.split(path.sep).join('/'));
    }
  }
  return Object.fromEntries(files.sort().map(f=>[f,sha(path.join(root,f))]));
}

function changes(a,b){
  return Array.from(new Set([...Object.keys(a),...Object.keys(b)])).filter(f=>a[f]!==b[f]).sort();
}

function stamp(file,dev,description){
  const dir=path.dirname(path.resolve(file));
  const manifest=description||path.join(path.basename(dir)==='stage'?path.dirname(dir):dir,'artist-tool-Release.json');
  if(!fs.existsSync(manifest))throw Error('Нет описания сборки '+manifest+'. Перелинкуйте DLL через CMake.');
  const s=JSON.parse(read(manifest));
  if(s.dev!==Number(dev)||!s.version||!s.sdk||s.dll!==sha(file))throw Error('Не та конфигурация или DLL для '+manifest);
  const diff=changes(s.files,inventory(dev));
  if(diff.length)throw Error('После сборки изменились файлы. '+diff.slice(0,8).join(', '));
  return s;
}

// A changed shared implementation affects the modules which include its header.
// Keep the original file hashes in the report so added and deleted sources both count.
function modules(files,groups){
  const owned=new Map(),edges=new Map();
  for(const file of Object.keys(files)){
    if(!file.startsWith('src/'))continue;
    if(file.endsWith('.h'))owned.set(path.posix.basename(file),file.slice(4,-2));
  }
  for(const f of Object.keys(files)){
    if(!f.startsWith('src/'))continue;
    if(!edges.has(f))edges.set(f,new Set());
    for(const m of read(path.join(root,f)).matchAll(/^\s*#include\s+"([^"]+\.h)"/gm)){
      const dependency=owned.get(path.posix.basename(m[1]));
      if(dependency)edges.get(f).add(dependency);
    }
  }
  const touched=new Set();
  const byGroup=Object.fromEntries(groups.map(g=>{
    const deps=new Set(g.sources);
    for(const unit of g.sources)for(const d of edges.get('src/'+unit+'.cpp')||[])deps.add(d);
    const implementations=new Set(deps);
    for(const unit of deps)for(const d of edges.get('src/'+unit+'.h')||[])deps.add(d);
    const list=[];
    for(const unit of deps)for(const ext of ['.h','.cpp']){
      const file='src/'+unit+ext;
      if(files[file]&&(ext==='.h'||implementations.has(unit))){list.push(file);touched.add(file)}
    }
    return [g.code,list.sort()];
  }));
  const common=Object.keys(files).filter(f=>!touched.has(f)&&!f.startsWith('tests/')).sort();
  return {byGroup,common};
}

function verifyBuild(options,hash,info,groups){
  if(!options.release)return null;
  if(!options.artifact)throw Error('Для --release нужен --artifact с тестовой DLL из CMake.');
  const dev=stamp(options.artifact,true),prod=stamp(options.release,false,options['release-manifest']);
  const a=Object.fromEntries(Object.entries(dev.files).filter(([f])=>!f.startsWith('tests/')));
  if(dev.sdk!==prod.sdk)throw Error('Разные SDK у Dev и Release. Поведенческие проверки этой DLL не подтверждают данную сборку Release.');
  if(dev.dll!==hash||dev.dll===prod.dll||dev.version!==prod.version||
    dev.version!==info.version||dev.double!==prod.double||dev.double!==Number(info.precision==='double')||changes(a,prod.files).length)
    throw Error('Тестовая и релизная DLL собраны с разными параметрами или исходниками.');
  const release=fs.readFileSync(options.release);
  for(const name of ['artist_tool_regression','artist_tool_test_road_cutout']){
    if(release.includes(name)||release.includes(name,0,'utf16le'))
      throw Error('В релизной DLL обнаружена команда Dev '+name);
  }
  return {release:prod.dll,sdk:prod.sdk,files:prod.files,...modules(prod.files,groups)};
}

// Use only complete-catalogue runs of a different build on this exact world.
// Never discard a failure just because an older run has more green rows.
function referenceFor(dir,hash,world,e2e=false){
  if(!fs.existsSync(dir))return;
  for(const name of fs.readdirSync(dir).sort().reverse()){
    if(!/^\d{4}-\d\d-\d\dT[\d-]+Z-[a-f0-9]{6}$/.test(name))continue;
    const folder=path.join(dir,name);
    if(!fs.lstatSync(folder).isDirectory())continue;
    const files=['summary.json','run.json','scene.json'].map(n=>path.join(folder,n));
    if(!files.every(f=>fs.existsSync(f)&&fs.lstatSync(f).isFile()))continue;
    const summary=JSON.parse(read(files[0]));
    if(summary.stopped||summary.only||summary.suite!=='SKFDP'||!summary.verifiedScene)continue;
    const run=JSON.parse(read(files[1]));
    if(run.hash===hash||!run.inventory||run.interrupted||Array.isArray(run.editorTests)!==e2e)continue;
    const scene=JSON.parse(read(files[2]));
    if(scene.meta?.world!==world.toUpperCase()||scene.meta?.dll!==run.hash)continue;
    return files[1];
  }
}

function preflight(values){
  if(values.only||values['rerun-passed']||values.suite!=='SKFDP')throw Error('Перед релизом нужен полный каталог.');
  const project=path.resolve(values.project),builds=path.resolve(project,'../artist_tool_build');
  const name='zloy_pingvinartist_tool_editorplugin_double_x64.dll';
  const artifact=values.artifact||path.join(builds,'cmake/work_double_x64/stage',name);
  const release=values.release||path.join(builds,'mcp-regression/production/stage',name);
  const out=values.out||path.join(builds,'regression-runs');
  const file=path.resolve(project,'data',values.world);
  if(!file.startsWith(path.resolve(project,'data')+path.sep)||!file.endsWith('.world'))throw Error('Неверный путь к миру');
  const baseline=values.baseline||referenceFor(out,sha(artifact),sha(file),!!values.e2e);
  return {...values,artifact,release,out,baseline};
}
module.exports={sha,changes,modules,verifyBuild,inventory,preflight,referenceFor};
