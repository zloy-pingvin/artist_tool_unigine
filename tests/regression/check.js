// Optional, dependency-free CLI. Opening index.html does not require Node.
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const assert = require('node:assert/strict');
require('./matrix.js');
require('./results.js');
const {tiers, suites, tests, parseRun, delta, outcome, empty} = globalThis.ARTIST_RUNS;
const groups = globalThis.ARTIST_TESTS;

function validate() {
  const ids = new Set();
  const sources = new Set();
  for (const group of groups) {
    assert.match(group.code, /^[A-Z]+$/);
    assert.ok(group.setup && group.title && group.sources.length, group.code);
    assert.ok(group.cases.some(row => row[1] === 'S'), 'Нет быстрой проверки для ' + group.code);
    group.sources.forEach(name => sources.add(name));
    for (const row of group.cases) {
      const [id, tier] = row;
      assert.equal(row.length, 5, id);
      assert.ok(row.every(value => typeof value === 'string' && value.trim()), id);
      assert.match(id, new RegExp('^' + group.code + '-[0-9]{2,}$'));
      assert.ok(!ids.has(id), 'Повтор ID ' + id);
      assert.ok(Object.hasOwn(tiers, tier), 'Неизвестный набор ' + id);
      ids.add(id);
    }
  }
  assert.equal(new Set(groups.map(g => g.code)).size, groups.length, 'Повтор раздела');
  const root = path.resolve(__dirname, '../../src');
  if (fs.existsSync(root)) {
    const units = fs.readdirSync(root, {recursive:true})
      .filter(p => p.endsWith('.cpp') && !path.basename(p).startsWith('moc_'))
      .map(p => p.slice(0,-4).split(path.sep).join('/'));
    const untracked = units.filter(p => !sources.has(p));
    assert.deepEqual(untracked, [], 'Новые модули без раздела матрицы: ' + untracked.join(', '));
    const missing = [...sources].filter(p => !['.h','.cpp'].some(ext => fs.existsSync(path.join(root,p+ext))));
    if (missing.length) console.warn('Эта версия исходников не содержит часть модулей матрицы: ' + missing.join(', '));
    console.log('Файлов .cpp с привязкой к разделам: ' + units.length);
  }
  // Exercise the same comparisons as the browser with synthetic records only.
  const c = tests[0], a = empty(), b = empty();
  a.results[c.id] = {spec:c.spec, status:'pass', note:''};
  assert.equal(delta(c,b,a), 'lost');
  b.results[c.id] = {spec:c.spec, status:'fail', note:''};
  assert.equal(delta(c,b,a), 'regression');
  assert.equal(delta(c,a,b), 'fixed');
  b.results[c.id].status = 'blocked';
  assert.equal(delta(c,b,a), 'lost');
  b.results[c.id].spec = 'older test';
  assert.equal(outcome(b,c), 'todo');
  assert.equal(delta(c,a,b), 'changed');
  assert.throws(() => parseRun({schema:a.schema,results:{'APP-01':{status:'OK'}}}));
  console.log(groups.length + ' разделов, ' + tests.length + ' сценариев');
  console.log(Object.entries(suites).map(([k,v])=>v+' '+tests.filter(c=>k.includes(c.tier)).length).join(' · '));
}

function load(file) {
  const run = parseRun(JSON.parse(fs.readFileSync(file, 'utf8').replace(/^\uFEFF/,'')));
  assert.ok(run.build.trim(), 'Нет номера сборки в ' + file);
  return run;
}

function compare(baseFile, nextFile, suite='SKFDP') {
  assert.ok(Object.hasOwn(suites, suite), 'Допустимы S, SK, SKF, D, P и SKFDP');
  const a = load(baseFile), b = load(nextFile);
  console.log(a.build+' → '+b.build+' · '+suites[suite]);
  const selected = tests.filter(c => suite.includes(c.tier));
  const select = fn => selected.filter(fn).map(c=>c.id);
  const changes = kind => select(c=>delta(c,b,a)===kind);
  const regressions = changes('regression');
  const failed = select(c=>outcome(b,c)==='fail');
  const incomplete = select(c=>['todo','partial','blocked'].includes(outcome(b,c)));
  const excluded = select(c=>outcome(b,c)==='na');
  const removed = Object.keys(a.results).filter(id=>!tests.some(c=>c.id===id));
  const review=globalThis.ARTIST_RUNS.review(b,a,selected);
  if(b.editorTests)console.log('Команды в редакторе · пройдено '+review.editorPassed+' из '+review.editorTotal);
  for(const group of review.groups.filter(g=>g.direct.length))
    console.log(group.code+' · изменённые файлы — '+group.direct.join(', '));
  for(const message of review.issues)console.warn(message);
  if(review.criticalTotal)console.log('Быстрые и критичные проверки · не закрыто '+review.criticalOpen.length+' из '+review.criticalTotal);
  for (const [label, ids] of [
    ['Регрессии',regressions],['Все ошибки',failed],['Исправлено',changes('fixed')],
    ['Потеря покрытия',changes('lost')],['Ошибки без подтверждения',changes('unresolved')],['Новые или изменённые',changes('changed')],
    ['Неполные',incomplete],['Неприменимо',excluded],['Нет в новой матрице',removed]
  ]) if (ids.length) console.log(label+' ('+ids.length+') '+ids.join(' '));
  console.log('Пройдено '+select(c=>outcome(b,c)==='pass').length+' из '+selected.length);
  process.exitCode = b.interrupted ? 3 : failed.length || b.unexpectedErrors ? 1 :
    (incomplete.length || excluded.length || removed.length || (suite==='SKFDP'&&review.verdict!=='passed')) ? 2 : 0;
}

try {
  validate();
  const args = process.argv.slice(2);
  if (args.length === 2 || args.length === 3) compare(...args);
  else if (args.length) throw Error('node check.js [baseline.json candidate.json [S|SK|SKF|D|P|SKFDP]]');
} catch (error) {
  console.error(error.message);
  process.exitCode = 3;
}
