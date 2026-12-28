globalThis.ARTIST_RUNS = (() => {
'use strict';
const schema='artist-tools-regression/1';
const groups=globalThis.ARTIST_TESTS;
const statusText={todo:'Не проверено',pass:'Пройдено',partial:'Частично',fail:'Ошибка',blocked:'Заблокировано',na:'Неприменимо'};
const tiers={S:'Быстрый',K:'Критичный',F:'Функции',D:'Стенд',P:'Нагрузка'};
const suites={'S':'Быстрый','SK':'Критичные','SKF':'Функции','D':'Стенд','P':'Нагрузка','SKFDP':'Все проверки'};
const fields=['build','engine','fixture','tester'];
const tests=groups.flatMap(g=>g.cases.map(([id,tier,title,steps,expect])=>({
  id,tier,title,steps,expect,g,search:[id,title,steps,expect,g.title,...g.sources].join(' ').toLowerCase(),
  spec:JSON.stringify([g.setup,title,steps,expect])
})));
function empty(){return {schema,build:'',engine:'',fixture:'',tester:'',hash:'',binary:'',results:{}}}
function outcome(run,c){const r=run?.results[c.id];return (r && r.spec===c.spec)?r.status:'todo'}
function delta(c,active,reference){
 if(!reference) return '';
 if(reference.results[c.id]?.spec!==c.spec) return 'changed';
 const a=outcome(reference,c),b=outcome(active,c);
 if((a==='pass'||a==='partial') && b==='fail') return 'regression';
 if(reference.editorTests?.includes(c.id)&&!active.editorTests?.includes(c.id)&&b!=='fail')return 'lost';
 if(a==='fail' && b==='pass') return 'fixed';
 if(a==='pass' && b!=='pass')return 'lost';
 if(a==='partial' && !['pass','partial'].includes(b))return 'lost';
 if(a==='fail' && b!=='fail')return 'unresolved';
 return '';
}
function review(active,reference,selected=tests){
 const current=active.inventory,previous=reference?.inventory;
 const diff=(a,b)=>[...new Set([...a,...b])].filter(f=>current.files[f]!==previous.files[f]).sort();
 const common=current&&previous?diff(current.common,previous.common):[];
 const issues=[];
 if(active.unexpectedErrors)issues.push('Новые ошибки в журнале редактора — '+active.unexpectedErrors+'. Подробности в summary.json');
 if(!reference)issues.push('Нет эталонной сборки');
 else {
  if(!active.hash||!reference.hash)issues.push('Не подтверждены хеши двух сборок');
  else if(active.hash===reference.hash)issues.push('Повтор той же DLL, сравнения между сборками нет');
  if(active.engine!==reference.engine)issues.push('Разные конфигурации движка');
  if(active.fixture!==reference.fixture)issues.push('Разные входные сцены');
  if(!!active.editorTests!==!!reference.editorTests)issues.push('Разные режимы проверки команд редактора');
  if(current&&previous&&current.sdk!==previous.sdk)issues.push('Сменился SDK');
  if(!current||!previous)issues.push('Нет данных для сравнения исходников двух сборок');
 }
 if(!current)issues.push('Нет подтверждения соответствия релизной DLL');
 const removed=Object.keys(reference?.results||{}).filter(id=>!tests.some(c=>c.id===id));
 const groupsReport=groups.map(g=>{
  const rows=selected.filter(c=>c.g===g);
  const ids=f=>rows.filter(f).map(c=>c.id);
  const status=s=>ids(c=>outcome(active,c)===s);
  const compare=s=>ids(c=>delta(c,active,reference)===s);
  const files=current&&previous?diff(current.byGroup[g.code]||[],previous.byGroup[g.code]||[]):[];
  const direct=files.filter(f=>g.sources.includes(f.slice(4).replace(/\.(cpp|h)$/,'')));
  const failed=status('fail'),lost=compare('lost'),unresolved=compare('unresolved'),blocked=status('blocked'),changed=compare('changed');
  const partial=status('partial'),missing=status('todo'),na=status('na');
  const priority=failed.length?0:lost.length||unresolved.length||blocked.length?1:files.length||changed.length?2:
    partial.length||missing.length||na.length?3:4;
  return {code:g.code,title:g.title,priority,files,direct,selected:rows.length,passed:status('pass').length,
    failed,lost,unresolved,blocked,changed,partial,missing,na,regressions:compare('regression'),fixed:compare('fixed'),
    critical:ids(c=>'SK'.includes(c.tier)&&outcome(active,c)!=='pass')};
 }).filter(g=>g.selected).sort((a,b)=>a.priority-b.priority||b.direct.length-a.direct.length||b.critical.length-a.critical.length);
 const incomplete=groupsReport.some(g=>g.passed!==g.selected||g.lost.length);
 const verdict=active.interrupted?'stopped':active.unexpectedErrors||groupsReport.some(g=>g.failed.length)?'failed':
  selected.length!==tests.length||issues.length||removed.length||incomplete?'incomplete':'passed';
 const criticalOpen=groupsReport.flatMap(g=>g.critical);
 const criticalTotal=selected.filter(c=>'SK'.includes(c.tier)).length;
 const editor=selected.filter(c=>active.editorTests?.includes(c.id));
 const editorPassed=editor.filter(c=>outcome(active,c)==='pass').length;
 return {verdict,issues,common,removed,criticalOpen,criticalTotal,editorPassed,editorTotal:editor.length,groups:groupsReport};
}
function parseRun(obj){
 if(obj?.schema!==schema || typeof obj.results!=='object' || !obj.results || Array.isArray(obj.results)) throw Error('Нужен JSON прогона Artist Tools.');
 const run=empty();
 for(const key of [...fields,'hash','binary']) if(typeof obj[key]==='string') run[key]=obj[key];
 if(typeof obj.interrupted==='string')run.interrupted=obj.interrupted;
 if(Number.isSafeInteger(obj.unexpectedErrors)&&obj.unexpectedErrors>=0)run.unexpectedErrors=obj.unexpectedErrors;
 if(obj.editorTests!==undefined){
  if(!Array.isArray(obj.editorTests)||new Set(obj.editorTests).size!==obj.editorTests.length||
     !obj.editorTests.every(id=>typeof id==='string'&&Object.hasOwn(obj.results,id)))throw Error('Повреждён список проверок E2E');
  run.editorTests=obj.editorTests.slice();
 }
 if(obj.inventory){
  const v=obj.inventory;
  const digest=x=>typeof x==='string'&&/^[a-f0-9]{64}$/.test(x);
  const files=a=>Array.isArray(a)&&a.every(f=>typeof f==='string'&&Object.hasOwn(v.files,f));
  if(!digest(v.release)||!digest(v.sdk)||!v.files||Array.isArray(v.files)||typeof v.files!=='object'||
     !Object.values(v.files).every(digest)||!files(v.common)||!v.byGroup||typeof v.byGroup!=='object'||
     Array.isArray(v.byGroup)||!Object.values(v.byGroup).every(files))throw Error('Повреждены данные сборки');
  run.inventory=v;
 }
 for(const [id,r] of Object.entries(obj.results)){
  if(!/^[A-Z]+-\d{2,}$/.test(id)||typeof r?.status!=='string'||!Object.hasOwn(statusText,r.status)||typeof r.spec!=='string'||typeof r.note!=='string') throw Error('Неверные данные проверки '+id);
  run.results[id]={spec:r.spec,status:r.status,note:r.note};
 }
 return run;
}
return {schema,statusText,tiers,suites,fields,tests,empty,outcome,delta,parseRun,review};
})();
