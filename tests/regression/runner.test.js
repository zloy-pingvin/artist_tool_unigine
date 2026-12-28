'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const os=require('node:os');
const {createHash}=require('node:crypto');
const {selectCases,passedCases,decode,cutoutResults,compareScene,execute,editorBatches,classifyErrors}=require('./run-mcp.js');
const {tests,parseRun,outcome,delta,review,empty}=globalThis.ARTIST_RUNS;
const {inventory,modules,verifyBuild,referenceFor,preflight}=require('./builds.js');
const version=require('../../artist_tool.json').Version;

test('selection validates the entire request before any RPC',()=>{
  assert.equal(selectCases('SKFDP').length,tests.length);
  assert.equal(selectCases('S').length,21);
  assert.equal(selectCases('SKFDP','ROAD,ROAD-01').length,selectCases('SKFDP','ROAD').length);
  for(const key of ['ROAD-999','ROAD,TYPO','ROAD;other','ROAD,','WIRE-29'])
    assert.throws(()=>selectCases('S',key));
  assert.throws(()=>selectCases('all'));
});

test('rerun never silently drops a missing or changed previous pass',()=>{
  assert.throws(()=>passedCases(null));
  const base={results:{}};
  assert.throws(()=>passedCases(base));
  const [a,b]=tests;
  base.results[a.id]={spec:a.spec,status:'pass'};
  base.results[b.id]={spec:b.spec,status:'partial'};
  assert.equal(passedCases(base),a.id);
  base.results[a.id].spec='obsolete';
  assert.throws(()=>passedCases(base));
  base.results['UNKNOWN-01']=base.results[a.id];
  delete base.results[a.id];
  assert.throws(()=>passedCases(base));
});

test('rejects stale, ambiguous, malformed and cross-project replies',()=>{
  const ctx={world:'empty_cpp.world',data:path.resolve('data'),hash:'abc'};
  const token='fedcba9876543210',ids=['ROAD-09'];
  const packet=extra=>({text:'ATREG1 '+token+' '+JSON.stringify({
    protocol:1,world:ctx.world,data:ctx.data,dll:ctx.hash,results:{},...extra
  })});
  assert.deepEqual(decode([packet()],token,ids,ctx),{});
  for(const obj of [{world:'other.world'},{data:'.'},{dll:'old'},{protocol:2},{error:'busy'},{pending:true},
    {results:{'APP-01':{status:'pass',note:'unexpected'}}},{results:{'ROAD-09':{status:'pass',note:''}}}])
    assert.throws(()=>decode([packet(obj)],token,ids,ctx));
  assert.throws(()=>decode([packet(),packet()],token,ids,ctx));
  assert.throws(()=>decode([packet({pending:true})],token,ids,{...ctx,editorPoll:true}),/статус/);
  assert.throws(()=>decode([packet()],'0000000000000000',ids,ctx));
});

test('Cutout requires both native results and propagates errors',()=>{
  const cluster={text:'Artist Tool cutout test: PASS'};
  const clutter={text:'Artist Tool clutter test: PASS (10 / 2 / 4 / 0 / 2 / 10)'};
  assert.equal(cutoutResults([cluster,{text:'Artist Tool clutter test: PASS ('}])['CUT-17'].status,'fail');
  assert.throws(()=>cutoutResults([cluster]));
  assert.equal(cutoutResults([cluster,clutter])['CUT-17'].status,'pass');
  assert.equal(cutoutResults([{text:'Artist Tool cutout test: undo'},clutter])['CUT-12'].status,'blocked');
  assert.equal(cutoutResults([{text:'Artist Tool cutout test: recut twice'},clutter])['CUT-12'].status,'fail');
  const marker={text:'Artist Tool cutout cases: CUT-03 CUT-04 CUT-06 CUT-09 PASS'};
  assert.equal(cutoutResults([marker,cluster,clutter])['CUT-06'].status,'pass');
  assert.equal(cutoutResults([cluster,clutter])['CUT-06'].status,'partial');
  assert.equal(cutoutResults([cluster,{text:'Artist Tool clutter test: FAIL'}])['CUT-08'].status,'fail');
});

test('curve, point and file changes are independent of node count and sorting',()=>{
  const base={schema:1,meta:{world:'w'},curves:[{node:'fences',id:10,sha256:'c',children:4,
    positions:[{id:2,hash:'y'},{id:1,hash:'x'}]}],assets:[{file:'roads/r.mesh',hash:'a'}]};
  const next=structuredClone(base);
  next.curves[0].positions.reverse();
  assert.equal(compareScene(next,base).status,'partial');
  assert.equal(compareScene(next,null).status,'blocked');
  assert.equal(compareScene({...next,curves:[]},base).status,'fail');
  assert.equal(compareScene({...next,assets:[]},base).status,'fail');
  assert.equal(compareScene(next,{...base,assets:[]}).status,'blocked');
  assert.equal(compareScene(next,{...base,meta:{world:'other'}}).status,'blocked');
  for(const change of [s=>s.curves[0].positions[0].hash='z',s=>s.curves[0].sha256='b',
    s=>s.curves[0].node='renamed',s=>s.assets[0].hash='b',s=>s.assets.push({file:'unknown',hash:'x'})]){
    const modified=structuredClone(next);
    change(modified);
    assert.equal(compareScene(modified,base).status,'fail');
  }
});

test('release summary separates regressions, lost coverage and missing evidence',()=>{
  const prev=empty(),next=empty();
  const [a,b,c]=tests;
  for(const t of tests)for(const r of [prev,next])r.results[t.id]={spec:t.spec,status:'pass',note:''};
  assert.equal(review(next,prev).verdict,'incomplete');
  const files=inventory(false);
  const inv={files,release:'d'.repeat(64),sdk:'c'.repeat(64),...modules(files,ARTIST_TESTS)};
  prev.inventory=inv;next.inventory=structuredClone(inv);
  assert.equal(review(next,prev).verdict,'incomplete');
  prev.hash=next.hash='a'.repeat(64);
  assert.equal(review(next,prev).verdict,'incomplete');
  next.hash='b'.repeat(64);
  assert.equal(review(parseRun(next),parseRun(prev)).verdict,'passed');
  assert.equal(review(next,prev).criticalTotal,64);
  assert.deepEqual(review(next,prev).criticalOpen,[]);
  assert.equal(review(next,prev,[a]).verdict,'incomplete');
  prev.results[a.id].status='partial';next.results[a.id].status='fail';
  prev.results[b.id].status='partial';next.results[b.id].status='todo';
  prev.results[c.id].status='fail';next.results[c.id].status='partial';
  const summary=review(next,prev);
  assert.deepEqual(summary.criticalOpen,[a,b,c].filter(t=>'SK'.includes(t.tier)).map(t=>t.id));
  assert.equal(summary.verdict,'failed');
  assert.deepEqual(summary.groups[0].regressions,[a.id]);
  assert.deepEqual(summary.groups[0].lost,[b.id]);
  assert.deepEqual(summary.groups[0].unresolved,[c.id]);
  next.inventory.files['src/road/RoadSurfaceEditor.cpp']='a'.repeat(64);
  const changes=review(next,prev).groups;
  assert.ok(changes.find(g=>g.code==='SURF').direct.length);
  assert.ok(!changes.find(g=>g.code==='PHYS').files.length);
  next.interrupted='world changed';
  assert.equal(review(next,prev).verdict,'stopped');
});

test('editor commands use registered IDs only and keep long jobs separate',()=>{
  const info={commands:'ROAD-01,ROAD-02',drops:'PHYS-01,PHYS-02',terrain:'SURF-01,LAND-01'};
  const wanted=new Set(['ROAD-02','LAND-01','PHYS-02','PHYS-01','SURF-01','OBJ-03']);
  assert.deepEqual(editorBatches(info,wanted),[['ROAD-02'],['PHYS-01'],['PHYS-02'],['SURF-01','LAND-01']]);
  const maps=['LAND-21','LAND-23','LAND-25','LAND-26'];
  assert.deepEqual(editorBatches({...info,terrain:[...maps,'LAND-01'].join(',')},new Set(['LAND-01',...maps])),
    [['LAND-01'],...maps.map(id=>[id])]);
  assert.deepEqual(editorBatches({...info,preview:'WIRE-30,BAKE-10'},new Set(['WIRE-30','BAKE-10'])),[['WIRE-30'],['BAKE-10']]);
  assert.throws(()=>editorBatches({...info,preview:'ROAD-02'},wanted),/ID/);
  assert.deepEqual(editorBatches({...info,clutter:'UNP-03,UNP-06'},new Set(['UNP-03','UNP-06'])),[['UNP-03'],['UNP-06']]);
  assert.throws(()=>editorBatches({...info,terrain:'PHYS-01'},wanted),/ID/);
  assert.throws(()=>editorBatches({...info,drops:'FAKE-99'},wanted),/ID/);
  const ctx={world:'empty_cpp.world',data:'data',hash:'a'};
  const rows=[{text:'ATREG1 token '+JSON.stringify({...ctx,dll:'a',protocol:1,pending:true})}];
  assert.throws(()=>decode(rows,'token',['ROAD-02'],ctx));
  assert.equal(decode(rows,'token',['ROAD-02'],{...ctx,editorPoll:true}),null);
});

test('known negative tests do not mask other editor errors',()=>{
  const line="00:00:02 ERROR:\tMesh::load_mesh(): can't open \"artist_e2e_"+'1'.repeat(32)+"/missing.mesh\" file\n";
  assert.equal(classifyErrors(line,new Set()).unexpected.length,1);
  const r=classifyErrors(line.repeat(3)+'00:00:03 ERROR:\tBaker: invalid source\n',new Set(['WIRE-18','BAKE-16']));
  assert.equal(r.ignored['WIRE-18'],2);
  assert.equal(r.unexpected.length,2);
  assert.equal(review(parseRun({...empty(),unexpectedErrors:2}),null).verdict,'failed');
});

test('only the single missing fixture archive is expected during LAND-25',()=>{
  const line="00:00:02 ERROR:\tArtist Tool: Missing or damaged cutout for artist_e2e_missing_archive: "+
    'a'.repeat(64)+".bin. No clusters changed. Undo deletion and restore the archive.\n";
  const ids=new Set(['LAND-25']);
  const ru=line.replace('Missing or damaged cutout for artist_e2e_missing_archive','Нет файла вырезания для artist_e2e_missing_archive или он повреждён')
    .replace('No clusters changed','Кластеры не изменены');
  for(const sample of [line,ru]){
    assert.equal(classifyErrors(sample,new Set()).unexpected.length,1);
    const r=classifyErrors(sample.repeat(2)+sample.replace('artist_e2e_missing_archive','trees')+
      sample.replace('.bin. ','.bin. Another error. '),ids);
    assert.equal(r.ignored['LAND-25'],1);
    assert.equal(r.unexpected.length,3);
  }
});

test('losing an editor check cannot be hidden behind a passing unit test',()=>{
  const prev=empty(),next=empty();
  const [a,b]=tests;
  for(const t of [a,b])for(const r of [prev,next])r.results[t.id]={spec:t.spec,status:'pass',note:''};
  prev.editorTests=[a.id,b.id];next.editorTests=[b.id];
  assert.equal(delta(a,parseRun(next),parseRun(prev)),'lost');
  assert.equal(review(next,prev).editorPassed,1);
  assert.equal(review(next,prev).editorTotal,1);
  assert.throws(()=>parseRun({...next,editorTests:[b.id,b.id]}));
  assert.throws(()=>parseRun({...next,editorTests:['FAKE-01']}));
});

test('preflight compares a different build of the same world and never cherry-picks a green run',t=>{
  const tmp=fs.mkdtempSync(path.join(os.tmpdir(),'artist-reference-'));
  t.after(()=>fs.rmSync(tmp,{recursive:true,force:true}));
  function make(number,world,hash,changes={}){
    const dir=path.join(tmp,'2026-01-01T10-10-10-00'+number+'Z-aaaaaa');
    fs.mkdirSync(dir);
    const write=(file,obj)=>fs.writeFileSync(path.join(dir,file),JSON.stringify(obj));
    write('run.json',{hash,inventory:{},editorTests:changes.editorTests});
    write('scene.json',{meta:{world,dll:hash}});
    write('summary.json',{verifiedScene:true,suite:'SKFDP',...changes});
    return path.join(dir,'run.json');
  }
  make(0,'WORLD','a');
  const previous=make(1,'WORLD','b',{failed:['OBJ-02']});
  make(2,'WORLD','c',{only:'OBJ'});
  make(3,'WORLD','d',{stopped:'lost MCP'});
  make(4,'OTHER','e');
  make(5,'WORLD','active');
  const commands=make(6,'WORLD','f',{editorTests:['ROAD-01']});
  assert.equal(referenceFor(tmp,'active','world',true),commands);
  assert.equal(referenceFor(tmp,'active','world'),previous);
  assert.equal(referenceFor(tmp,'active','unknown'),undefined);
  assert.throws(()=>preflight({only:'ROAD',suite:'SKFDP'}));
  assert.throws(()=>preflight({suite:'S'}));
});

test('build verification rejects stale sources, a different DLL, and a release with a test command',t=>{
  const tmp=fs.mkdtempSync(path.join(os.tmpdir(),'artist-build-'));
  t.after(()=>fs.rmSync(tmp,{recursive:true,force:true}));
  function make(dev,content,stale=false){
    const dir=path.join(tmp,dev?'dev':'prod');
    fs.mkdirSync(dir,{recursive:true});
    const file=path.join(dir,'plugin.dll');
    fs.writeFileSync(file,content);
    const files=inventory(dev);
    if(stale)delete files['src/road/RoadBuilder.cpp'];
    const dll=createHash('sha256').update(content).digest('hex');
    fs.writeFileSync(path.join(dir,'artist-tool-Release.json'),JSON.stringify({dev:+dev,double:1,version,files,dll,sdk:'a'.repeat(64)}));
    return file;
  }
  const opts={artifact:make(true,'dev'),release:make(false,'production')};
  const hash=createHash('sha256').update('dev').digest('hex');
  const run=()=>verifyBuild(opts,hash,{version,precision:'double'},ARTIST_TESTS);
  assert.equal(run().sdk,'a'.repeat(64));
  fs.appendFileSync(opts.release,'modified');
  assert.throws(run,/DLL/);
  make(false,'production',true);
  assert.throws(run,/RoadBuilder.cpp/);
  make(false,'artist_tool_regression');
  assert.throws(run,/команда Dev/);
  make(false,Buffer.from('artist_tool_test_road_cutout','utf16le'));
  assert.throws(run,/команда Dev/);
});

function fixture(t) {
  const project=fs.mkdtempSync(path.join(os.tmpdir(),'artist-run-'));
  t.after(()=>fs.rmSync(project,{recursive:true,force:true}));
  const data=path.join(project,'data'),out=path.join(project,'reports');
  fs.mkdirSync(data);
  const world='empty_cpp.world',dll=path.join(project,'plugin_double_x64.dll');
  fs.writeFileSync(dll,'test fixture');
  fs.writeFileSync(path.join(data,world),'temporary test');
  const hash=createHash('sha256').update('test fixture').digest('hex');
  const state={results:{},world,query:0,nodes:0};
  async function rpc(name,args){
    if(name==='world_action')return {loaded:true,world_path:state.world,nodes_in_hierarchy:2,nodes_including_reference_content:2};
    if(name==='history')return {open_transactions:state.open||0};
    if(name==='selection')return {nodes:[]};
    if(name==='list_nodes')return {nodes:[{id:state.changed&&state.nodes++?2:1}]};
    if(name!=='run_console')throw Error('Unexpected '+name);
    if(args.discover)return {commands:[{name:'artist_tool_regression'}]};
    const [,token,ids]=args.command.split(' ');
    if(ids!=='INFO'){
      state.query++;
      if(state.error)throw Error('MCP timeout');
    }
    const result={world,data,protocol:1,dll:state.hash||hash,engine:'2.22',sdk:'2.22',precision:'double',version,
      results:ids==='INFO'?{}:state.results};
    return {output:[{text:'ATREG1 '+token+' '+JSON.stringify(result)}]};
  }
  async function run(only='ROAD-09',baseline){
    const code=await execute({world,project,dll,only,out,suite:'SKFDP',baseline},rpc);
    const dir=path.join(out,fs.readdirSync(out).sort().at(-1));
    const file=path.join(dir,'run.json');
    const read=n=>fs.readFileSync(path.join(dir,n),'utf8');
    return {code,file,active:parseRun(JSON.parse(read('run.json'))),summary:JSON.parse(read('summary.json')),html:read('report.html')};
  }
  return {state,run};
}

test('standalone HTML safely embeds results and distinguishes partial from missing',async t=>{
  const {state,run}=fixture(t);
  state.results={'ROAD-09':{status:'partial',note:'</script><script>unexpected()</script>'}};
  const r=await run('ROAD-09,ROAD-10');
  assert.equal(r.code,2);
  assert.equal(r.summary.counts.pass,0);
  assert.deepEqual(r.summary.partial,['ROAD-09']);
  assert.deepEqual(r.summary.missing,['ROAD-10']);
  assert.equal(r.active.results['ROAD-10'].status,'todo');
  assert.ok(!r.html.includes('<script>unexpected()')&&!r.html.includes('<script src='));
  const payload=JSON.parse(r.html.match(/id="embedded">(.+?)<\/script>/)[1]);
  assert.deepEqual(parseRun(payload.active),r.active);
  // Execute just our offline report against a minimal, non-interactive document.
  const vm=require('node:vm');
  class Element {
    children=[];style={};value='';classList={toggle(){}};
    setAttribute(){}
    append(...items){this.children.push(...items)}
    replaceChildren(...items){this.children=items}
    add(item){if(!this.children.length)this.value=item.value;this.append(item)}
  }
  const dom=Object.fromEntries([...r.html.matchAll(/<\w+ [^>]*\bid="(\w+)"/g)].map(m=>[m[1],new Element()]));
  dom.embedded.textContent=JSON.stringify(payload);
  const page=vm.createContext({
    document:{getElementById:id=>dom[id],createElement:()=>new Element(),createTextNode:text=>text},
    location:{pathname:'/report.html'},Option:class {constructor(text,value){this.value=value}}
  });
  for(const script of r.html.matchAll(/<script>([\s\S]*?)<\/script>/g))vm.runInContext(script[1],page,{timeout:2000});
  assert.equal(dom.reviewTitle.children[0].textContent,'Проверка неполная');
  assert.equal(dom.reviewBody.children.filter(row=>row.className==='groupLine').length,ARTIST_TESTS.length);
  assert.equal(dom.list.children.length,ARTIST_TESTS.length);
  assert.equal(dom.stats.children[2].children[0].textContent,'1');
  assert.equal(dom.count.textContent,'Пройдено 0 / '+tests.length+' · видно '+tests.length);
});

test('a later failure is a regression only for comparable assertions',async t=>{
  const {state,run}=fixture(t);
  state.results={'ROAD-09':{status:'pass',note:'OK'}};
  const first=await run();
  assert.equal(first.code,0);
  state.results['ROAD-09'].status='fail';
  const next=await run('ROAD-09',first.file);
  assert.equal(next.code,1);
  assert.deepEqual(next.summary.regressions,['ROAD-09']);
  const c=tests.find(c=>c.id==='ROAD-09');
  assert.equal(outcome(next.active,c),'fail');
  first.active.results[c.id].spec='obsolete';
  assert.equal(delta(c,next.active,first.active),'changed');
});

for(const [field,value] of [['hash','old'],['world','other.world'],['open',1],['error',true],['changed',true]])
  test('stops without false passes on '+field,async t=>{
    const {state,run}=fixture(t);
    state[field]=value;
    state.results={'ROAD-09':{status:'pass',note:'OK'}};
    const r=await run();
    assert.equal(r.code,3);
    assert.equal(r.summary.counts.pass,0);
    assert.equal(r.summary.counts.blocked,1);
    assert.ok(r.summary.stopped);
    if(['hash','world','open'].includes(field))assert.equal(state.query,0);
  });
