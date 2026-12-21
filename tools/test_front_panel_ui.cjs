// Run from the repository root with Node.js, Playwright and local Chrome.
const {chromium}=require('playwright');
const assert=require('node:assert/strict');
const path=require('node:path');
const {pathToFileURL}=require('node:url');
(async()=>{
 const browser=await chromium.launch({channel:'chrome',headless:true});
 try {
 const p=await browser.newPage({viewport:{width:1180,height:875}});
 const errors=[];
 p.on('pageerror',e=>errors.push(String(e)));
 await p.goto(pathToFileURL(path.resolve('hardware/front_panel/preview.html')).href);
 const press=async(...keys)=>{for(const k of keys)await p.locator('[data-k="'+k+'"]').click()};
 const check=async expr=>assert.ok(await p.evaluate(expr),expr);
 const shot=async name=>p.locator('canvas').screenshot({path:'build/panel-'+name+'.png'});
 assert.equal(await p.locator('html').getAttribute('lang'),'en');
 assert.equal(await p.locator('label[for=scenario]').textContent(),'PS status');
 assert.equal(await p.locator('[data-k]').count(),19);
 await check('c.canvas.width===960&&c.canvas.height===320');
 await p.screenshot({path:'build/panelsim.png'});
 await shot('main');
 await check('s.view===0');
 await press('U');await check('s.view===3');await shot('overview');await press('D');
 await press('hold');
 await check('!converting(performance.now())');
 const dot=await p.evaluate(()=>{
   const pixel=t=>{takt(lastTime+t);return c.getImageData(46,88,1,1).data[1]>200};
   const held=pixel(10);
   key('hold');
   const levels=[held,pixel(10),pixel(202),pixel(210),pixel(420),pixel(510)];
   key('hold');
   return levels;
 });
 assert.deepEqual(dot,[false,true,false,true,false,true]);
 const fields=await p.evaluate(()=>{
   const original=s.x, result=[];
   s.x=10.1234999;
   // Let Chrome select its readback backend before taking the baseline.
   for(let i=0;i<4;i++){draw();c.getImageData(0,0,960,320)}
   for(const digits of [8,7,6,5,8]){
     s.digits=digits;draw();
     const region=(x,w)=>c.getImageData(x,60,w,220).data;
     const lit=(x,w)=>region(x,w).some((v,i)=>i%4===1&&v>150);
     // Compare lit segments, ignoring faint glow and antialiasing.
     const mask=(x,w)=>Array.from(region(x,w),v=>v>150);
     result.push([fmt(s.x),mask(0,610),mask(908,52),
                  [650,740,827].map(x=>lit(x,52))]);
   }
   s.x=original;draw();
   return result.map(([str,left,right,lit])=>[str,left.every((v,i)=>v===result[0][1][i]),
     right.every((v,i)=>v===result[0][2][i]),lit]);
 });
 assert.deepEqual(fields,[0,1,2,3,0].map(n=>['10.1234999'.slice(0,10-n).padEnd(10),true,true,
   [n<3,n<2,n<1]]));
 const sample=await p.evaluate('JSON.stringify([s.n,s.x,s.mean,s.ss])');
 await press('rate');
 await check('s.shift&&prof().rate===3');
 await press('L');
 await check('s.digits===7&&!s.shift&&prof().rate===3');
 assert.equal(await p.evaluate('JSON.stringify([s.n,s.x,s.mean,s.ss])'),sample);
 await p.keyboard.press('Shift+ArrowRight');
 await check('s.digits===8&&!s.shift');
 await press('rate','exit','L');
 await check('prof().rate===2&&s.n===0');
 await press('trig');
 await check('s.single&&s.n===0&&converting(lastTime+1)&&!converting(lastTime+duration())');
 await p.waitForFunction(()=>s.n===1&&!s.single);
 await check('s.n===1');
 await press('null','trig','sm','trig','guard','rear');
 await check('s.sm&&s.guard&&s.rear');
 await press('r2','up','down','auto');
 await check('s.m===1&&prof().auto');
 await press('r4','up','up','up','up','down','dc');
 await check('s.m===0');
 await p.click('#reset');
 await press('D');await shot('trend');
 await press('D');await shot('statistics');
 await press('menu','menu','D','menu','L','exit');
 await check('!s.depth&&prof().rate===3');
 await press('menu','menu','D','menu','L','menu');
 await check('!s.depth&&prof().rate===2');
 await press('menu','D','menu','D');await shot('menu');
 await press('D','menu','R','menu','r4');
 await check('s.off&&s.m===0');
 await press('menu');await check('!s.off&&s.depth===1');
 await press('exit');
 await p.selectOption('#scenario','remote');
 await press('r4','exit');await check('s.m===0&&!remote()');
 await p.selectOption('#scenario','llo');await press('exit');await check('remote()');
 for(const state of ['over','fault','lost','boot']){
   await p.selectOption('#scenario',state);await check('!s.n&&s.x===null');
 }
 await p.waitForTimeout(2600);await check('s.n>0&&sel.value==="run"');
 assert.deepEqual(errors,[]);
 console.log('7470M: 19 keys, precision, aperture, menu, display, remote and reboot OK');
 } finally {await browser.close()}
})().catch(err=>{console.error(err);process.exitCode=1});
