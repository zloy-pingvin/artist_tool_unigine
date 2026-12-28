// Run from the project directory. Only the local MCPBridge is used.
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const {parseArgs, isDeepStrictEqual} = require('node:util');
const {setTimeout: delay} = require('node:timers/promises');
require('./matrix.js');
require('./results.js');
const {tests, suites, empty, parseRun, delta,review} = globalThis.ARTIST_RUNS;
const {sha,verifyBuild,preflight}=require('./builds.js');
const read = f => fs.readFileSync(f,'utf8').replace(/^\uFEFF/,'');
const readJSON = f => JSON.parse(read(f));
const unique = () => crypto.randomBytes(8).toString('hex');
const normalize = p => process.platform==='win32' ? path.resolve(p).toLowerCase() : path.resolve(p);
const command = 'artist_tool_regression';

function bridge(port) {
  if (!Number.isInteger(port) || port<1 || port>65535) throw Error('Неверный порт');
  let id=0;
  return async (name,args={})=>{
    const seq=++id;
    const response=await fetch('http://127.0.0.1:'+port+'/mcp',{
      method:'POST',redirect:'error',signal:AbortSignal.timeout(30000),
      headers:{'Content-Type':'application/json','Accept':'application/json, text/event-stream'},
      body:JSON.stringify({jsonrpc:'2.0',id:seq,method:'tools/call',params:{name,arguments:args}})
    });
    if(!response.ok) throw Error(name+' HTTP '+response.status);
    const msg=await response.json();
    if(msg.id!==seq || msg.error || msg.result?.isError) throw Error(name+' '+JSON.stringify(msg.error||msg.result).slice(0,400));
    const data=JSON.parse(msg.result.content[0].text);
    if(!data.success) throw Error(name+' '+JSON.stringify(data).slice(0,400));
    return data;
  };
}

function selectCases(suite,only) {
  if(!Object.hasOwn(suites,suite)) throw Error('Неверный набор '+suite);
  const items=tests.filter(c=>suite.includes(c.tier));
  if(!only) return items;
  const keys=only.split(',');
  const match=(c,key)=>key===c.g.code||key===c.id;
  for(const key of keys) if(!items.some(c=>match(c,key))) throw Error('В выбранном наборе отсутствует '+key);
  return items.filter(c=>keys.some(k=>match(c,k)));
}

function passedCases(baseline) {
  if(!baseline)throw Error('Для --rerun-passed нужен --baseline');
  const ids=Object.keys(baseline.results).filter(id=>baseline.results[id].status==='pass');
  if(!ids.length)throw Error('Эталон не содержит пройденных проверок');
  for(const id of ids){
    if(tests.find(c=>c.id===id)?.spec!==baseline.results[id].spec)
      throw Error('Сценарий '+id+' изменён или отсутствует. Запустите всю матрицу.');
  }
  return ids.join(',');
}

function editorBatches(info,selected){
  const seen=new Set(), batches=[];
  const sections=[['commands',4],['drops',1],['terrain',12]];
  if(info.clutter!==undefined)sections.push(['clutter',1]);
  if(info.preview!==undefined)sections.push(['preview',1]);
  for(const [field,size] of sections){
    const ids=info[field]?.split(',')||[];
    if(!ids.length)throw Error('Нет списка команд E2E '+field);
    for(const id of ids){
      if(seen.has(id)||!tests.some(c=>c.id===id))throw Error('Неверный ID команды E2E '+id);
      seen.add(id);
    }
    // Destructive format and recovery checks each need a fresh private map.
    const isolated=new Set(['LAND-21','LAND-23','LAND-25','LAND-26']);
    const enabled=ids.filter(id=>selected.has(id)&&!isolated.has(id));
    for(let i=0;i<enabled.length;i+=size)batches.push(enabled.slice(i,i+size));
    for(const id of ids)if(isolated.has(id)&&selected.has(id))batches.push([id]);
  }
  return batches;
}

// Inspect only messages emitted during this run. A test of failed import or
// rollback deliberately produces an engine error. Match that particular path
// and operation rather than suppressing all errors from that subsystem.
function classifyErrors(text,ids){
  const expected=[
    ['LAND-25',/^Artist Tool: (?:Missing or damaged cutout for artist_e2e_missing_archive|Нет файла вырезания для artist_e2e_missing_archive или он повреждён): [a-f0-9]{64}\.bin\. (?:No clusters changed|Кластеры не изменены)\. Undo deletion and restore the archive\.$/,1],
    ['BAKE-15',/^Baker: failed to copy texture to ".*[\\/]Editor-[\w-]+[\\/]other\.png"/,1],
    ['FILES-03',/^Artist Tools: external change in .*\.artist-test-[\w-]+[\\/]b\.mesh, edit skipped\./,1],
    ['WIRE-18',/^Mesh::(?:info_mesh|load_mesh)\(\): can't open "artist_e2e_[0-9a-f]{32}\/missing\.mesh" file/,2],
    ['BAKE-14',/^Baker: A baked map would overwrite a texture of the high-poly:/,1],
    ['BAKE-16',/^Baker: A bake group has no high-poly or no low-poly set\./,2]
  ];
  const ignored={},unexpected=[];
  for(const [,msg] of text.matchAll(/^\d\d:\d\d:\d\d ERROR:\s*([^\r\n]*)/gm)){
    const match=expected.find(([id,pattern,max])=>ids.has(id)&&pattern.test(msg)&&(ignored[id]||0)<max);
    if(match)ignored[match[0]]=(ignored[match[0]]||0)+1;
    else unexpected.push(msg.slice(0,320));
  }
  return {ignored,unexpected};
}

function logSince(file,offset,ids){
  const n=fs.statSync(file).size-offset;
  if(n<0||n>32*1024*1024)throw Error('Журнал редактора заменён или превышен лимит чтения');
  const fd=fs.openSync(file,'r'),buf=Buffer.alloc(n);
  try{
    let read=0;
    while(read<n){
      const count=fs.readSync(fd,buf,read,n-read,offset+read);
      if(!count)throw Error('Не удалось дочитать журнал редактора');
      read+=count;
    }
  }finally{fs.closeSync(fd)}
  return classifyErrors(buf.toString(),ids);
}

function decode(output,token,requested,ctx) {
  const marker='ATREG1 '+token+' ';
  const rows=output.map(row=>row.text).filter(s=>s.startsWith(marker));
  if(rows.length!==1) throw Error('Нет однозначного ответа Dev-сборки на '+requested.join(','));
  const r=JSON.parse(rows[0].slice(marker.length));
  if(r.error) throw Error(r.error);
  if(r.protocol!==1 || r.world!==ctx.world || normalize(r.data)!==normalize(ctx.data) || r.dll!==ctx.hash)
    throw Error('В MCP другой проект, мир или DLL. Проверьте загрузку сборки.');
  if(r.pending!==undefined){
    if(r.pending!==true||!ctx.editorPoll||!requested.length||r.results!==undefined)
      throw Error('Неоднозначный статус выполнения Dev-команды');
    return null;
  }
  if(!requested.length) return r;
  if(!r.results || typeof r.results!=='object' || Array.isArray(r.results)) throw Error('Неверный формат отчёта');
  for(const [id,v] of Object.entries(r.results))
    if(!requested.includes(id)||!['pass','partial','fail','blocked'].includes(v?.status)||!v.note||typeof v.note!=='string')
      throw Error('Некорректный результат '+id);
  return r.results;
}

async function current(call,ctx) {
  const w=await call('world_action',{action:'info'});
  if(!w.loaded||w.world_path!==ctx.world) throw Error('Ожидался открытый мир '+ctx.world);
  return w;
}
async function snapshot(call,ctx) {
  const world=await current(call,ctx);
  const h=await call('history',{action:'status'});
  if(h.open_transactions) throw Error('Открыта транзакция редактора');
  const sel=await call('selection',{action:'get'});
  const nodes=[];
  for(;;){
    const page=await call('list_nodes',{limit:2000,offset:nodes.length});
    if(!Array.isArray(page.nodes)||(!page.nodes.length&&page.has_more))throw Error('Неполный список нод MCP');
    nodes.push(...page.nodes);
    if(!page.nodes.length || page.has_more===false || (page.has_more==null && page.nodes.length<2000)) break;
    if(nodes.length>world.nodes_including_reference_content) throw Error('Нестабильная пагинация MCP');
  }
  if(new Set(nodes.map(n=>n.id)).size!==nodes.length)throw Error('Повтор нод в выдаче MCP');
  return {nodes:nodes.sort((a,b)=>a.id-b.id),count:world.nodes_in_hierarchy,all:world.nodes_including_reference_content,
    selection:sel.nodes.map(n=>n.id),history:[h.actions_registered_by_this_server,h.undo_calls,h.redo_calls],
    temporary:fs.readdirSync(ctx.data).filter(n=>/^artist_e2e_[a-f0-9]{32}/i.test(n)).sort(),
    file:sha(ctx.worldFile)};
}

// Compare the saved fixture through MCP, including node data and point transforms.
// Never use a path from a reference file to read from the project.
async function sceneSnapshot(call,ctx,snap) {
  const curves=[],assets=[],points=[];
  const children=new Map();
  for(const n of snap.nodes){
    if(!children.has(n.parent_id))children.set(n.parent_id,[]);
    children.get(n.parent_id).push(n);
  }
  const size=ctx.batch||1;
  async function readBatch(nodes,apply){
    for(let i=0;i<nodes.length;i+=size){
      const batch=nodes.slice(i,i+size);
      let hashes;
      if(ctx.batch){
        const token=unique();
        if(!batch.every(n=>Number.isSafeInteger(n.id)&&n.id>0))throw Error('Неверный ID точки');
        const request=command+' '+token+' XML-'+batch.map(n=>n.id).join(',');
        hashes=decode((await call('run_console',{command:request})).output,token,[],ctx).nodes;
        if(!hashes || Object.keys(hashes).length!==batch.length)throw Error('Неполный ответ по кривым');
      }
      for(const n of batch){
        let value=hashes?.[n.id];
        if(!value||ctx.verifyXML){
          const data=await call('node_xml',{action:'get',node:n.id,max_length:0});
          if(data.node_id!==n.id||!data.xml||!data.xml.trimEnd().endsWith('</node>'))
            throw Error('Нет полного XML ноды '+n.id);
          const digest=crypto.createHash('sha256').update(data.xml).digest('hex').toUpperCase();
          const reference=[digest,/<artist_tool_(road|path|wire)>/.test(data.xml)];
          if(hashes&&!isDeepStrictEqual(value,reference))throw Error('Результат не совпал с node_xml для ноды '+n.id);
          value=reference;
        }
        if(!Array.isArray(value)||!/^[A-F0-9]{64}$/.test(value[0])||typeof value[1]!=='boolean')throw Error('Повреждён ответ по ноде '+n.id);
        apply(n,...value);
      }
    }
  }
  const roots=snap.nodes.filter(n=>n.type==='NodeDummy'&&
    (children.get(n.id)?.some(k=>k.name==='mesh'||k.name==='path')||/^(road|path_placer|wires)(_\d+)*$/.test(n.name)));
  await readBatch(roots,(n,hash,isCurve)=>{
    const direct=children.get(n.id)||[];
    const curve=direct.find(k=>k.name==='path');
    if(!isCurve)return;
    const positions=curve?(children.get(curve.id)||[]).map(pt=>({id:pt.id})):[];
    points.push(...positions);
    curves.push({id:n.id,node:n.name,sha256:hash,children:direct.length+positions.length,positions});
  });
  await readBatch(points,(pt,hash)=>{pt.hash=hash});
  function collect(dir) {
    for(const entry of fs.readdirSync(dir,{withFileTypes:true})){
      const file=path.join(dir,entry.name);
      if(entry.isDirectory())collect(file);
      else if(entry.isFile()&&/\.(mesh|lmap)$/i.test(file))
        assets.push({file:path.relative(ctx.data,file).split(path.sep).join('/'),hash:sha(file).toUpperCase()});
    }
  }
  for(const name of ['roads','wires','landscape']){
    const dir=path.join(ctx.data,name);
    if(fs.existsSync(dir))collect(dir);
  }
  return {schema:1,meta:{world:snap.file.toUpperCase(),dll:ctx.hash,nodes:snap.nodes.length},curves,assets};
}

function compareScene(scene,base) {
  if(!base || !base.curves?.length || !base.assets?.length || base.meta?.world!==scene.meta.world)
    return {status:'blocked',note:'Нужны кривые, меши и снимок эталонной сборки с той же версией мира.'};
  const changes=[];
  function compare(a,b,name) {
    const remaining=new Map(b.map(item=>[name(item),item]));
    for(const item of a){
      const key=name(item);
      if(!isDeepStrictEqual(remaining.get(key),item))changes.push(key);
      remaining.delete(key);
    }
    changes.push(...remaining.keys());
  }
  const curves=s=>s.curves.map(({id,node,sha256,children,positions})=>({
    id,node,sha256,children,positions:[...positions].sort((a,b)=>a.id-b.id)
  }));
  const files=s=>s.assets.map(({file,hash})=>({file:file.replaceAll('\\','/'),hash}));
  // The original PowerShell capture only queried generated names. New snapshots include renamed curves.
  const legacy=base.schema===undefined&&base.curves.every(c=>Array.isArray(c.keys));
  const comparable=legacy?scene.curves.filter(c=>/^(road|path_placer|wires)(_\d+)*$/.test(c.node)):scene.curves;
  compare(curves({curves:comparable}),curves(base),c=>c.node+' #'+c.id);
  compare(files(scene),files(base),a=>a.file);
  if(changes.length)return {status:'fail',note:'Различий со снимком '+changes.length+'. '+changes.slice(0,10).join(', ')};
  return {status:'partial',note:'Сверены XML кривых ('+comparable.length+'), точек ('+
    comparable.reduce((n,c)=>n+c.positions.length,0)+') и SHA-256 файлов ('+scene.assets.length+'). '+
    (legacy?'В первом снимке были только стандартные имена. ':'')+'Повторное сохранение мира и слоя не выполнялось.'};
}

function cutoutResults(output) {
  const lines=output.map(x=>x.text.trim());
  const a=lines.filter(x=>x.startsWith('Artist Tool cutout test: '));
  const b=lines.filter(x=>x.startsWith('Artist Tool clutter test: '));
  if(a.length!==1||b.length!==1) throw Error('Неполный ответ проверки Cutout');
  const ok=a[0]==='Artist Tool cutout test: PASS';
  const clutter=/^Artist Tool clutter test: PASS \(\d+(?: \/ \d+){5}\)$/.test(b[0]);
  const result={'CUT-17':{status:ok&&clutter?'pass':'fail',note:[a[0],b[0]].join(' · ')}};
  if(lines.includes('Artist Tool cutout cases: CUT-03 CUT-04 CUT-06 CUT-09 PASS')){
    for(const [id,note] of Object.entries({
      'CUT-03':'Ширина 4 м, четыре дерева, отступы +1, 0, −1 и −2 м. Проверен возврат всех деревьев.',
      'CUT-04':'Три дерева на −3, 0, +3 м. Проверены вырезы при 2 и 4 м, возврат всех трёх.',
      'CUT-06':'Две дороги скрывают одно дерево. Оба порядка освобождения возвращают его ровно один раз.',
      'CUT-09':'Смена общего бита 7 на 8, оба порядка удаления и сохранение ручного бита 2.'
    }))result[id]={status:'pass',note};
  }else if(!ok){
    for(const id of ['CUT-03','CUT-04','CUT-06','CUT-09'])
      if(a[0].includes(id)) result[id]={status:'fail',note:a[0]};
  }
  if(!ok)result['CUT-12']={status:/recut (merged cluster|duplicate|twice|undo redo|restore once)/.test(a[0])?'fail':'blocked',note:a[0]};
  else {
    result['CUT-12']={status:'pass',note:'Подтверждены учёт дублей, пустой повторный Recut и однократное восстановление деревьев.'};
    for(const [id,note] of Object.entries({
      'CUT-02':'Проверены вырез на оси и пропуск отключённого кластера.',
      'CUT-05':'Проверены снятие выреза, смещение и Undo/Redo на временных нодах.',
      'CUT-06':'Два владельца одного выреза, проверен один порядок освобождения.',
      'CUT-07':'Auto расширяет удаление со стороны сильного перепада.',
      'CUT-11':'Временные узлы, повторное получение деревьев художника и две дороги. Операция по всему миру не запущена.',
      'CUT-14':'Проверен пакетный откат архива Recut без сохранения и повторной загрузки слоя.',
      'CUT-15':'Для отсутствующего архива проверен отказ до применения операций.',
      'CUT-10':'Проверены границы и штриховка декали на изгибах с положительным и отрицательным отступом. Переключение видов не проверено.',
      'CUT-18':'Проверена точность архива 10 000 экземпляров. Замер массовой операции не выполнялся.'
    })) result[id]??={status:'partial',note};
  }
  result['CUT-08']={status:clutter?'partial':'fail',note:b[0]};
  return result;
}

// Albedo is returned after rendering. Match the request in the log after a fresh
// INFO marker so the previous frame or a cached console answer cannot pass.
async function sampleAlbedo(call,ctx,radius,u=.42){
  const camera=await call('viewport_action',{action:'get_camera'});
  const x=Math.floor(camera.width*u),y=Math.floor(camera.height*.8);
  if(!(x>=3&&y>=3))return {status:'blocked',note:'Нет активного вьюпорта.'};
  await current(call,ctx);
  const token=unique();
  decode((await call('run_console',{command:command+' '+token+' INFO'})).output,token,[],ctx);
  const request='artist_tool_albedo_pick '+x+' '+y+' '+radius;
  await call('run_console',{command:request});
  const prefix='artist_tool albedo at '+x+' '+y+': ';
  for(let i=0;i<20;i++){
    await delay(180);
    const lines=(await call('read_console_log',{limit:35})).lines.map(l=>l.text.trim());
    const marker=lines.findLastIndex(l=>l.includes('ATREG1 '+token+' '));
    const start=lines.findLastIndex(l=>l.endsWith('# '+request));
    if(marker<0||start<=marker)continue;
    const line=lines.slice(start+1).find(l=>l.startsWith(prefix));
    if(!line)continue;
    const data=line.slice(prefix.length);
    if(!data.startsWith('rgb '))return {status:'blocked',note:line};
    const parsed=/^rgb (\d+) (\d+) (\d+) brightness ([\d.]+) darkest ([\d.]+) under30 (\d+)\/(\d+) metalness [\d.]+ roughness [\d.]+/.exec(data);
    if(!parsed||+parsed[7]!==((radius*2+1)**2)||+parsed[6]>+parsed[7]||parsed.slice(1,6).some(n=>!(+n>=0&&+n<=255)))
      return {status:'fail',note:line};
    return {status:'partial',note:line};
  }
  return {status:'blocked',note:'Нет свежего кадра для пробы альбедо.'};
}

function standalone(run,baseline,suite) {
  // A report gets its own storage key and can be opened offline even if the source tree changes.
  const payload=JSON.stringify({active:run,reference:baseline,suite}).replaceAll('<','\\u003c');
  const source=read(path.join(__dirname,'index.html'));
  if(!source.includes('<!-- embedded-report -->')) throw Error('Нет шаблона отчёта');
  return source.replace(/<script src="(matrix|results)\.js"><\/script>/g,(_,name)=>'<script>'+read(path.join(__dirname,name+'.js'))+'</script>')
    .replace('<!-- embedded-report -->',()=>'<script type="application/json" id="embedded">'+payload+'</script>');
}

function reason(c) {
  if(c.id==='APP-02')return 'Для проверки запуска без мира нужен отдельный этап до открытия тестовой сцены.';
  if(c.id==='APP-11')return 'Нужна вторая сцена с совпадающими именами объектов и переключение между мирами.';
  if(['APP-04','APP-05','APP-12'].includes(c.id))return 'Нужны два последовательных запуска Dev в одном процессе редактора.';
  if(c.id==='APP-13')return 'Нужна контролируемая замена DLL во время модального диалога редактора.';
  if(c.id==='APP-14')return 'Нужен изолированный отказ загрузки DLL и повторные попытки загрузчика.';
  if(c.id==='APP-16')return 'Нужны два вьюпорта с разными камерами и проверка переключения фокуса.';
  if(c.id==='DBG-03')return 'Для сброса всех настроек нужен изолированный пользовательский профиль.';
  if(c.id==='DBG-04')return 'Проверка изоляции настроек требует второго проекта.';
  if(c.tier==='P')return 'Для нагрузочного теста не подготовлен воспроизводимый набор данных.';
  return 'Для '+c.id+' в загруженной Dev-сборке нет автоматической проверки.';
}

async function execute(options,call) {
  const {world,suite}=options;
  const baseline=options.baseline?parseRun(readJSON(options.baseline)):null;
  if(options['rerun-passed']&&baseline?.editorTests&&!options.e2e)throw Error('Для повтора команд эталона добавьте --e2e');
  if(options['rerun-passed']&&(options.only||suite!=='SKFDP'))throw Error('Используйте --rerun-passed без --only и --suite');
  const only=options['rerun-passed']?passedCases(baseline):options.only;
  const selected=selectCases(suite,only);
  const project=path.resolve(options.project);
  const data=path.join(project,'data'), worldFile=path.resolve(data,world);
  if(!worldFile.startsWith(data+path.sep)||!world.endsWith('.world')) throw Error('Нужен путь к .world внутри data');
  const binary=options.dll || path.join(project,'bin/plugins/zloy_pingvin/artist_tool/zloy_pingvinartist_tool_editorplugin_double_x64.dll');
  const hash=sha(binary);
  const ctx={world,worldFile,data,hash};
  const version=readJSON(path.join(__dirname,'../../artist_tool.json')).Version;
  const run=Object.assign(empty(),{
    build:options.build||version+' · '+hash.slice(0,10),
    hash,binary:path.basename(binary),tester:'MCP · Dev',engine:options.engine||'UNIGINE · Dev',
    fixture:world+' · '+sha(worldFile).slice(0,12),exportedAt:new Date().toISOString()
  });
  const dir=path.resolve(options.out||path.join(project,'..','artist_tool_build','regression-runs'),
    run.exportedAt.replace(/[:.]/g,'-')+'-'+unique().slice(0,6));
  if(normalize(dir).startsWith(normalize(data)+path.sep))throw Error('Не сохраняйте отчёт в data');
  fs.mkdirSync(dir,{recursive:true});
  console.log(dir);
  const save=(file,v)=>fs.writeFileSync(path.join(dir,file),typeof v==='string'?v:JSON.stringify(v,null,2));
  const events=[];
  const trace=entry=>fs.appendFileSync(path.join(dir,'progress.jsonl'),JSON.stringify(entry)+'\n');
  const selectedIds=new Set(selected.map(c=>c.id));
  const counts={pass:0,fail:0,partial:0,blocked:0,missing:0};
  const result=new Map();
  let stopped='',before,after,operation='Проверка редактора',logOffset,logErrors;
  const editorLog=path.join(project,'bin','editor_log.txt');
  const started=Date.now();
  // Keep stdout machine-readable. The running operation is also useful if
  // the editor stops answering while an asynchronous command is in flight.
  const progress=()=>{
    const seconds=Math.round((Date.now()-started)/1000);
    console.error('['+seconds+' с] '+operation);
  };
  const ticker=require.main===module&&options.preflight?setInterval(progress,5000):null;
  const record=(id,entry)=>{
    if(!selectedIds.has(id))return;
    if(result.has(id))throw Error('Повтор результата '+id);
    result.set(id,entry);
  };
  async function send(ids,editor=false) {
    await current(call,ctx);
    if(editor){
      const state=await call('history',{action:'status'});
      if(state.open_transactions)throw Error('В редакторе открыта транзакция перед E2E');
    }
    const token=unique();
    let request=(editor?'E2E-':'')+(ids.join(',')||'INFO');
    const deadline=Date.now()+120000;
    for(;;){
      const response=await call('run_console',{command:command+' '+token+' '+request});
      const reply=decode(response.output,token,ids,{...ctx,editorPoll:editor});
      if(reply!==null)return reply;
      if(Date.now()>deadline)throw Error('Таймаут выполнения команд E2E');
      await delay(request==='POLL'?120:35);
      request='POLL';
    }
  }
  try{
    await current(call,ctx);
    const discovered=(await call('run_console',{discover:'artist_tool'})).commands.map(c=>c.name);
    if(!discovered.includes(command)) throw Error('Не загружена Dev-сборка с '+command);
    const info=await send([]);
    if(info.curveBatch===10)ctx.batch=10;
    ctx.verifyXML=!!options['verify-xml'];
    if(ctx.verifyXML&&!ctx.batch)throw Error('Нет команды пакетного сравнения XML');
    if(!options.engine){
      const log=path.join(project,'bin','editor_log.txt');
      let graphics='';
      if(fs.existsSync(log)){
        const fd=fs.openSync(log,'r'),header=Buffer.alloc(16384);
        try{fs.readSync(fd,header,0,header.length,0)}finally{fs.closeSync(fd)}
        const api=header.toString().match(/Renderer API:\s*([^\r\n\0]+)/)?.[1]?.trim();
        if(api)graphics=' '+api.replace(/^Direct3D (\d+)\.0$/,'DX$1');
      }
      run.engine='UNIGINE '+info.engine+graphics+' · Release '+info.precision+' · Dev Pages';
    }
    events.push({info});
    before=await snapshot(call,ctx);
    const artifact=options.artifact;
    const same=!artifact||sha(artifact)===hash;
    const old=fs.readdirSync(path.dirname(binary)).filter(n=>n.startsWith(path.basename(binary)+'.old'));
    events.push({installed:hash,artifact:artifact?path.basename(artifact):null,matchesArtifact:artifact?same:null,old});
    const expected=path.basename(binary).includes('_double_')?'double':'float';
    const valid=same&&info.version===version&&info.engine&&info.engine===info.sdk&&info.precision===expected;
    record('APP-15',{status:!valid||old.length?'fail':artifact?'pass':'partial',
      note:!valid?'Проверьте версию, артефакт, SDK и точность. Подробности в evidence.json.':
        old.length?'Остались старые DLL. '+old.join(', '):
        'Версия '+info.version+', SDK '+info.sdk+', '+info.precision+'. '+(artifact?'Загруженная и установленная Dev совпадают с артефактом сборки.':'Отдельный артефакт не передан.')});
    if(!valid)throw Error('Не совпали сборка, версия, SDK или точность');
    operation='Сверка Dev и Release';
    run.inventory=verifyBuild(options,hash,info,globalThis.ARTIST_TESTS);
    let batches=[];
    if(options.e2e){
      if(info.editorTests!==4 || world!=='empty_cpp.world' || path.basename(project)!=='empty_cpp' || !artifact)
        throw Error('Для --e2e нужны empty_cpp.world, Dev с тестами команд и --artifact или --preflight');
      batches=editorBatches(info,selectedIds);
      if(!fs.existsSync(editorLog))throw Error('Для E2E нужен журнал редактора '+editorLog);
      logOffset=fs.statSync(editorLog).size;
      run.editorTests=[];
    }
    let scene;
    if(selectedIds.has('FILES-01')){
      operation='FILES-01';
      scene=await sceneSnapshot(call,ctx,before);
      const ref=options['scene-baseline'] || (options.baseline&&path.join(path.dirname(options.baseline),'scene.json'));
      const other=ref&&(options['scene-baseline']||fs.existsSync(ref))?readJSON(ref):null;
      if(other&&baseline?.hash&&other.meta?.dll?.toLowerCase()!==baseline.hash.toLowerCase())
        throw Error('Снимок сцены не относится к выбранному эталону.');
      record('FILES-01',compareScene(scene,other));
    }
    const cutIds=['CUT-02','CUT-03','CUT-04','CUT-05','CUT-06','CUT-07','CUT-08','CUT-09','CUT-10','CUT-11','CUT-12','CUT-14','CUT-15','CUT-17','CUT-18'];
    if(selected.some(c=>cutIds.includes(c.id))&&discovered.includes('artist_tool_test_road_cutout')){
      operation='CUT-17';
      trace({start:operation});
      await current(call,ctx);
      const cut=await call('run_console',{command:'artist_tool_test_road_cutout'});
      const data=cutoutResults(cut.output);
      for(const [id,v] of Object.entries(data)) record(id,v);
      for(const id of cutIds) if(!result.has(id)) record(id,{status:'blocked',note:'Базовая проверка Cutout не подтвердила этот сценарий.'});
      events.push({cutout:cut.output});
      trace({end:operation,results:data});
    }
    if(['COLOR-01','COLOR-02','COLOR-03'].some(id=>selectedIds.has(id))&&discovered.includes('artist_tool_albedo_pick')){
      operation='COLOR-01';
      const pixel=await sampleAlbedo(call,ctx,0);
      events.push({pixel});
      record('COLOR-01',{...pixel,note:pixel.note+' Освещение не менялось.'});
      if(selectedIds.has('COLOR-02')){
        operation='COLOR-02';
        const samples=[pixel,await sampleAlbedo(call,ctx,0,.46),await sampleAlbedo(call,ctx,0,.5)];
        events.push({samples});
        record('COLOR-02',samples.find(v=>v.status==='fail')||samples.find(v=>v.status==='blocked')||
          {status:'partial',note:'Три отдельных замера из разных координат. У каждой пробы свой ответ после команды. Клавиши и небо не проверялись.'});
      }
      if(selectedIds.has('COLOR-03')){
        operation='COLOR-03';
        const area=pixel.status==='partial'?await sampleAlbedo(call,ctx,2):pixel;
        events.push({area});
        record('COLOR-03',{...area,note:area.note+' Контрастная граница не проверена.'});
      }
    }
    // Never run untrusted script from the catalogue. The plugin recognizes only its compiled tests.
    for(const g of globalThis.ARTIST_TESTS) {
      const ids=selected.filter(c=>c.g===g&&!result.has(c.id)).map(c=>c.id);
      for(let i=0;i<ids.length;i+=6) {
        const batch=ids.slice(i,i+6);
        const t=Date.now();
        operation=batch.join(', ');
        trace({start:operation});
        const results=await send(batch);
        for(const [id,v] of Object.entries(results)) record(id,v);
        events.push({batch,ms:Date.now()-t,results});
        trace({end:operation,...events.at(-1)});
      }
    }
    if(options.e2e){
      // These tests really use Editor Undo. Keep the action on a separate,
      // explicitly requested path and preserve failures from the lower level.
      for(const batch of batches){
        operation='E2E '+batch.join(', ');
        trace({start:operation});
        const t=Date.now();
        const actual=await send(batch,true);
        if(batch.some(id=>!actual[id]))throw Error('Нет ответа E2E по '+batch.filter(id=>!actual[id]).join(', '));
        for(const [id,v] of Object.entries(actual)){
          run.editorTests.push(id);
          const prev=result.get(id);
          if(prev?.status==='fail')continue;
          result.set(id,{...v,note:'E2E · '+v.note});
        }
        events.push({editorBatch:batch,ms:Date.now()-t,results:actual});
        trace({end:operation,...events.at(-1)});
      }
    }
    operation='Контроль состояния после прогона';
    await delay(350);
    after=await snapshot(call,ctx);
    if(!isDeepStrictEqual(before.temporary,after.temporary))throw Error('Изменился список временных каталогов E2E. '+after.temporary.join(', '));
    if(scene && !isDeepStrictEqual(scene,await sceneSnapshot(call,ctx,after)))
      throw Error('Во время тестов изменились точки, настройки кривых или файлы проекта.');
    const finalInfo=await send([]);
    if(!isDeepStrictEqual(info,finalInfo)||!isDeepStrictEqual(run.inventory,verifyBuild(options,hash,finalInfo,globalThis.ARTIST_TESTS)))
      throw Error('Во время прогона сменилась сборка или исходники.');
    const changed=Object.keys(before).filter(key=>!isDeepStrictEqual(before[key],after[key]));
    if(sha(binary)!==hash)changed.push('DLL');
    if(changed.length){
      const details=Object.fromEntries(changed.filter(key=>key!=='nodes'&&key!=='DLL').map(key=>[key,[before[key],after[key]]]));
      if(changed.includes('nodes')){
        const byId=new Map(after.nodes.map(n=>[n.id,n]));
        details.nodes=before.nodes.filter(n=>!isDeepStrictEqual(n,byId.get(n.id))).slice(0,10)
          .map(n=>({id:n.id,fields:Object.keys(n).filter(key=>!isDeepStrictEqual(n[key],byId.get(n.id)?.[key]))}));
      }
      events.push({changed,details});
      throw Error('Во время прогона изменились '+changed.join(', ')+'. Подробности в evidence.json.');
    }
    if(scene)save('scene.json',scene);
    if(logOffset!==undefined){
      logErrors=logSince(editorLog,logOffset,selectedIds);
      if(result.get('LAND-25')?.status==='pass'&&!logErrors.ignored['LAND-25'])
        result.set('LAND-25',{status:'fail',note:'Редактор не сообщил о недоступном архиве тестового кластера.'});
      events.push({logErrors});
      run.unexpectedErrors=logErrors.unexpected.length;
    }
  } catch(e) {
    stopped=operation+'. '+e.message;
    trace({stopped});
    run.interrupted=stopped;
    console.error(stopped);
  } finally {
    if(ticker)clearInterval(ticker);
  }
  const regressions=[];
  for(const c of tests) {
    let v=result.get(c.id);
    let status='todo',note='';
    if(selectedIds.has(c.id)){
      v ||= stopped?{status:'blocked',note:stopped}:{status:'missing',note:reason(c)};
      if(stopped && v.status!=='fail')v={status:'blocked',note:'Прогон не подтверждён. '+stopped};
      counts[v.status]++;
      status=v.status==='missing'?'todo':v.status;
      note=v.note;
    }
    run.results[c.id]={spec:c.spec,status,note};
    if(delta(c,run,baseline)==='regression')regressions.push(c.id);
  }
  const report=review(run,baseline,selected);
  const summary={suite,only,selected:selected.length,counts,regressions,stopped,ms:Date.now()-started,verdict:report.verdict,
    reference:options.baseline?path.resolve(options.baseline):null,buildHash:run.hash,releaseHash:run.inventory?.release,
    xmlBatch:ctx.batch||1,xmlCompared:!!(ctx.verifyXML&&selectedIds.has('FILES-01')&&!stopped),
    notRechecked:selected.filter(c=>delta(c,run,baseline)==='lost').map(c=>c.id),
    byGroup:globalThis.ARTIST_TESTS.map(g=>{
      const items=selected.filter(c=>c.g===g);
      const count=s=>items.filter(c=>run.results[c.id].status===s).length;
      return {code:g.code,selected:items.length,pass:count('pass'),partial:count('partial'),fail:count('fail'),blocked:count('blocked'),missing:count('todo')};
    }).filter(g=>g.selected),
    editorTests:run.editorTests,editorPassed:report.editorPassed,editorTotal:report.editorTotal,logErrors,
    nodesBefore:before?.nodes.length,nodesAfter:after?.nodes.length,
    verifiedScene:!!after&&isDeepStrictEqual(before,after)&&!stopped,
    missing:selected.filter(c=>run.results[c.id].status==='todo').map(c=>c.id),
    partial:selected.filter(c=>run.results[c.id].status==='partial').map(c=>c.id),
    blocked:selected.filter(c=>run.results[c.id].status==='blocked').map(c=>c.id),
    failed:selected.filter(c=>run.results[c.id].status==='fail').map(c=>c.id)};
  save('summary.json',summary);
  save('review.json',report);
  save('evidence.json',events);
  save('run.json',run);
  save('report.html',standalone(run,baseline,suite));
  const attention=report.groups.filter(g=>g.priority<2).map(g=>g.code);
  const edited=report.groups.filter(g=>g.direct.length).map(g=>g.code);
  const criticalOpen=report.criticalOpen.length,criticalTotal=report.criticalTotal;
  if(options.preflight){
    if(!stopped){
      for(const issue of report.issues)console.error(issue);
      if(regressions.length)console.error('Новые сбои по сравнению с эталоном — '+regressions.join(', '));
      const lost=report.groups.flatMap(g=>g.lost);
      if(lost.length)console.error('Потеряно покрытие — '+lost.join(', '));
      if(report.removed.length)console.error('Исчезли из матрицы — '+report.removed.join(', '));
    }
    for(const id of summary.failed)console.error(id+' · '+run.results[id].note);
    for(const message of logErrors?.unexpected||[])console.error('Editor · '+message);
    if(!stopped)console.error('Прошли '+counts.pass+' из '+selected.length+
      '. Частично '+counts.partial+', без проверки '+counts.missing+', заблокировано '+counts.blocked+', ошибок '+counts.fail+
      '. Время '+(summary.ms/1000).toFixed(1)+' с.');
  }
  console.log(JSON.stringify({counts,editorPassed:report.editorPassed,editorTotal:report.editorTotal,regressions,attention,edited,criticalOpen,criticalTotal,stopped,ms:summary.ms,verdict:report.verdict}));
  const strict=options.release&&selected.length===tests.length;
  return stopped?3:counts.fail||run.unexpectedErrors?1:
    counts.pass!==selected.length||summary.notRechecked.length||(strict&&report.verdict!=='passed')?2:0;
}

if(require.main===module) (async()=>{
  const flags=Object.fromEntries(['project','world','port','only','suite','dll','artifact','build','engine','out','baseline','scene-baseline'].map(k=>[k,{type:'string'}]));
  flags['rerun-passed']={type:'boolean'};
  flags.release={type:'string'};
  flags['release-manifest']={type:'string'};
  flags.preflight={type:'boolean'};
  flags.e2e={type:'boolean'};
  flags['verify-xml']={type:'boolean'};
  const {values}=parseArgs({options:flags});
  const options={project:process.cwd(),world:'empty_cpp.world',suite:'SKFDP',...values};
  process.exitCode=await execute(values.preflight?preflight(options):options,bridge(Number(values.port||8765)));
})().catch(e=>{console.error(e.message);process.exitCode=3});
module.exports={selectCases,passedCases,decode,cutoutResults,compareScene,execute,editorBatches,classifyErrors};
