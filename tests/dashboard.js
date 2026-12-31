// Run with Node.js. Only execute this test on the supplied, trusted dashboard.
const assert=require('node:assert/strict');
const doc=require('../FarmTB_NPK_ppm.json');
const c=doc.configuration;
assert(!/mg[ /_]kg/i.test(JSON.stringify(doc)));
assert.equal(Object.keys(c.states).length,12);
assert.equal(Object.keys(c.widgets).length,300);
for (let i=1;i<=12;i++) {
  const name='N'+String(i).padStart(2,'0');
  const state=c.states[i===1?'default':name];
  const configs=Object.keys(state.layouts.main.widgets).map(id=>c.widgets[id].config);
  assert.equal(configs.length,25);
  const keys=w=>w.datasources[0].dataKeys;
  const chart=configs.find(w=>w.title==='Soil N, P and K (ppm)');
  const table=configs.find(w=>w.title==='All readings');
  assert.equal(chart.units,'ppm');
  assert.deepEqual(keys(chart).map(d=>d.name),['n','p','k'].map(k=>name+'_'+k));
  for (const k of ['n','p','k']) {
    const key=name+'_'+k;
    const card=configs.find(w=>keys(w).length===1 && keys(w)[0].name===key);
    assert.equal(card.units,'ppm');
    assert.equal(keys(card)[0].units,'ppm');
    assert.equal(keys(chart).find(d=>d.name===key).units,'ppm');
    for (const prefix of ['','raw_']) {
      const label=keys(table).find(d=>d.name===name+'_'+prefix+k).label;
      assert.equal(label,(prefix?'Mean ':'')+k.toUpperCase()+' (ppm)');
    }
  }
  const actions=configs.find(w=>w.title==='Request a reading').actions.elementClick;
  for (const action of actions.filter(a=>a.type==='custom')) {
    const fn=new Function('widgetContext','entityId','$event',action.customFunction);
    if (action.name!=='ftCal') continue;
    const vm={dialogRef:{close(){}}};
    const dialog={customDialog(_,controller){controller(vm);return {subscribe(){}};}};
    const settings={accepted:true,node:i,raw:[31.1,25.3,1125.76,7.5,328,805,804],
        pairs:Array.from({length:7},()=>[1000,0]),version:3,goal:5,daily:288};
    let last;
    const ctx={http:{post(url,body){last=body;return {subscribe({next}){next(settings);}};}},
        servicesMap:new Map(),$scope:{$injector:{get(){return dialog;}}}};
    fn(ctx,'00000000-0000-0000-0000-000000000001',null);
    assert.equal(last.method,'getCalibration');
    assert.equal(last.params.node,i);
    for (const index of [4,5,6]) {
      vm.selectField(index);
      assert(vm.names[index].endsWith(' (ppm)'));
      const value=settings.raw[index].toFixed(3);
      assert.equal(vm.preview,'Last average '+value+' ppm → corrected '+value+' ppm');
    }
    vm.selectField(4);
    vm.changeGain('1.25');vm.changeOffset('-2');
    assert(vm.preview.endsWith('408.000 ppm'));
    vm.savePair();
    assert.equal(last.method,'setCorrection');
    assert.deepEqual(last.params,{version:3,node:i,index:4,gain:1250,offset:-2000});
  }
}
console.log('PASS: 12 states, 36 cards, charts, raw and corrected table labels, RPC calibration previews and writes (mock only).');
