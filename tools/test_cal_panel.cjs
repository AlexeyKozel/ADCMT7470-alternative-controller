// Offline Chromium check. All requests are answered from this process.
const fs=require('node:fs'),assert=require('node:assert/strict');
const {chromium}=require('playwright');

(async()=>{
 const browser=await chromium.launch({executablePath:process.env.CHROME_BIN,headless:true});
 try {
  const page=await browser.newPage();
  let az='AUTO,AUTO,AUTO,AUTO,AUTO,AUTO';
  const state={boot:1,serial:'123456789',phase:'READY',zeros:1,mode:0,range:3,rear:0,plc:10,hz:50,
               az:1,count:1,capacity:10000,n:0,total:0,busy:0,trigger:0,ocomp:0,dcgen:2,ohmgen:2};
  const zero=[];
  for(let m=0;m<3;m++)for(let i=0;i<(m?7:5);i++)zero.push([m,i,123,0,-456,0]);
  const bank={...state,active:1,bank:2,external:1,dc:2,ohm:2,zero,off:[[16,1,2],[7,2,3]],
              cid:Object.fromEntries([...Array(17).keys(),21,22].map(k=>['C'+k,k+0.125]))};
  const net={boot:1,generation:'2',writable:1,trial:0,pending:0,manual:0,mac:'02:00:00:00:00:02',
    active:'bench',host:'bench',ip:'',mask:'',gateway:'',dns1:'',dns2:'',status:'DHCP 192.0.2.10 255.255.255.0 192.168.62.1 192.168.62.1 -'};
  let body,operator=false;
  const book={serial:state.serial,healthy:1,free:381,rows:[0,1,2].map(n=>[n+1,20000+n*10,0,'STD',10,7+n*7e-6,n?1:null,n?2:null,7,1,2])};
  page.on('dialog',d=>d.accept());
  await page.route('**/*',route=>{
   const path=new URL(route.request().url()).pathname;
   if(path==='/api/journal'){
    if(route.request().method()==='POST'){
     const [boot,serial,bank,n,d,k,s,a,v,U,f]=route.request().postData().split(',');
     book.rows.push([+n+1,+d,+k,s,+a,+v,+U||null,+f||null,9999,1,+bank])
    }
    return route.fulfill({json:book})
   }
   if(path==='/api/zero-cal'){
    if(route.request().method()==='POST'){
     assert(route.request().postData().includes(',3,4W without GUARD,0,SHORT,0,0'));
     Object.assign(state,{busy:1,request:12,acal:8,probes:400,review:1,web:1});
     return route.fulfill({json:state})
    }
    return route.fulfill({json:{boot:1,request:12,side:1,temperature:33,rows:zero.map(([m,i])=>[m,i,-18,0.125,1e-8])}})
   }
   if(path==='/api/zero-decision'){
    assert.equal(route.request().postData(),'1,12,1,1');
    const old=bank.bank;
    bank.bank=bank.external=state.zbank=old+1;
    bank.zgen=[1,old+1];bank.ztemp=[0,33];
    book.rows.push([book.rows.length+1,20003,3,'4W without GUARD',0,.125,null,null,0,old,old,old+1,33]);
    Object.assign(state,{busy:0,review:0,acal:0});
    return route.fulfill({json:state})
   }
   if(path==='/api/external'){
    const [boot,serial,b,n,d,k,s,a,v,U,f]=route.request().postData().split(',');
    assert.equal(v,'AUTO');assert.equal(+a,10);assert.equal(+k,0);
    book.rows.push([+n+1,+d,0,s,+a,7.15,+U,+f,7,1,+b,+b+1,23]);
    bank.external=bank.bank=bank.dc=state.dcgen=+b+1;bank.cid.C0=7.15;
    return route.fulfill({json:{...state,busy:1,acal:5,probes:0}})
   }
   if(path==='/api/access')return route.fulfill({json:{edit:operator}});
   if(path==='/api/login'||path==='/api/logout'){
    operator=path==='/api/login';
    return route.fulfill({json:{edit:operator}})
   }
   if(path==='/lxi/identification')return route.fulfill({contentType:'text/xml',body:'<LXIDevice><Model>7470M</Model><UserDescription>Bench</UserDescription><InstrumentAddressString>H</InstrumentAddressString><InstrumentAddressString>V</InstrumentAddressString><InstrumentAddressString>S</InstrumentAddressString></LXIDevice>'});
   if(path==='/'||path==='/lxi')return route.fulfill({contentType:'text/html',body:fs.readFileSync('firmware/panel.html')});
   if(path==='/api/discovery'&&route.request().method()==='POST'){
    body=route.request().postData();net.discovery=0;net.service='Standard 1';net.generation='3';
    return route.fulfill({json:net})
   }
   if(path==='/api/az'){
    if(route.request().method()==='POST'){
     az=route.request().postData();
     if(az==='AUTO')az='AUTO,AUTO,AUTO,AUTO,AUTO,AUTO'
    }
    return route.fulfill({body:az})
   }
   if(path==='/api/network'){
    if(route.request().method()==='POST'){
     body=route.request().postData();net.pending=1;net.manual=1;net.ip='10.1.1.2';net.mask='255.255.255.0'
    }
    return route.fulfill({json:net})
   }
   const data={'/api/state':state,'/api/discovery':{ready:1,hostname:'adcmt7470m-123456789.local',ip:'127.0.0.1',rx:3,tx:7},'/api/calibration':bank}[path];
   return route.fulfill({contentType:'application/json',body:data?JSON.stringify(data):''});
  });
  page.setDefaultTimeout(5000);
  Object.assign(state,{phase:'UNCALIBRATED',dcgen:0,ohmgen:0,zeroMask:0,zeros:0,ownerProfile:1,vref:7.2,rref:10000,vrefStatus:'NOMINAL',rrefStatus:'NOMINAL'});
  await page.goto('http://panel.invalid/');
  await page.waitForSelector('#initialSetup:visible');
  assert.equal(await page.locator('html').getAttribute('lang'),'en');
  assert.match(await page.textContent('#setupStep'),/external calibration/);
  assert.deepEqual(await page.locator('main > nav button').allTextContents(),
    ['Instrument','Measurements','Calibration','Diagnostics','Network','Operator']);
  assert(await page.isDisabled('#run'));
  await page.click('#setupNext');
  assert(await page.isEnabled('#acalAll'));
  assert(await page.isDisabled('#acalDC'));
  Object.assign(state,{dcgen:2,ohmgen:2,zeroMask:1});
  await page.waitForFunction(()=>document.querySelector('#setupNext').textContent.includes('REAR'));
  await page.click('#setupNext');
  assert.equal(await page.inputValue('#zeroSide'),'1');
  assert(await page.isDisabled('#zeroRun'));
  assert(await page.isEnabled('#run'));
  Object.assign(state,{zeros:1,zeroMask:3,vrefStatus:'CALIBRATED'});
  await page.waitForFunction(()=>document.querySelector('#setupNext').textContent.includes('OHM'));
  await page.click('#setupNext');
  assert.equal(await page.inputValue('#refKind'),'1');
  await page.selectOption('#refKind','0');
  Object.assign(state,{phase:'READY',rrefStatus:'CALIBRATED'});
  await page.waitForSelector('#initialSetup',{state:'hidden'});
  await page.click('#home');
  assert.equal(await page.textContent('#display'),'—');
  assert.match(await page.textContent('#kind'),/DCV.*Waiting/);
  for(const width of [390,1280]){
   await page.setViewportSize({width,height:900});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),'layout at '+width);
   if(process.env.PANEL_PREVIEW)await page.screenshot({path:'build/web-en-'+width+'.png',fullPage:true});
  }
  await page.click('#diag');
  await page.waitForFunction(()=>document.querySelector('#azInfo').textContent.includes('Read from instrument'));
  await page.locator('#azRows input').nth(1).fill('0');
  await page.locator('#azRows input').nth(4).fill('100000');
  await page.click('#azApply');
  await page.waitForFunction(()=>document.querySelector('#azInfo').textContent==='Applied');
  assert.equal(az,'AUTO,0,AUTO,AUTO,100000,AUTO');
  await page.click('#azReset');
  await page.waitForFunction(()=>!document.querySelector('#azReset').disabled);
  assert.equal(az,'AUTO,AUTO,AUTO,AUTO,AUTO,AUTO');
  await page.waitForFunction(()=>document.querySelector('#lanInfo').textContent.includes('adcmt7470m-123456789.local'));
  await page.click('#calTab');
  await page.waitForSelector('#prediction b');
  const [download]=await Promise.all([page.waitForEvent('download'),page.click('a[download="7470M-history.json"]')]);
  assert(download.url().startsWith('blob:'));
  assert.equal(download.suggestedFilename(),'7470M-history.json');
  assert.deepEqual(JSON.parse(fs.readFileSync(await download.path(),'utf8')),book);
  assert((await page.textContent('#prediction')).includes('36.525'));
  assert.equal(await page.textContent('#display'),'—');
  assert.match(await page.textContent('#kind'),/DCV.*Waiting/);
  for(const width of [390,1280]){
   await page.setViewportSize({width,height:820});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth))
  }
  assert((await page.textContent('#prediction')).includes('Unknown'));
  const checkFit=await page.evaluate(()=>{
   const row=d=>[1,d,0,'A',10,7,2,2];
   const fit=trend([row(0),row(1),row(2),row(2)]);
   return [fit.reference(3),fit.slope,trend([row(1),row(1),row(2)])]
  });
  assert(Math.abs(checkFit[0]-7/3)<1e-12 && checkFit[1]===0 && checkFit[2]===null);
  await page.selectOption('#refKind','1');
  assert(await page.isHidden('#drift'));
  await page.fill('#standard','R-01');
  await page.fill('#assigned','10000');
  await page.click('#manualMet summary');
  await page.fill('#observed','9999.5');
  await page.click('#recordMet');
  await page.waitForSelector('#metTable tbody tr');
  assert((await page.textContent('#metTable')).includes('Unknown'));
  assert.equal(book.rows.at(-1)[5],9999.5);
  await page.click('#toAcal');
  const waitRows=n=>page.waitForFunction(count=>document.querySelectorAll('#calTables tbody tr').length===count,n);
  await waitRows(59);
  await page.waitForFunction(()=>document.querySelector('#lanInfo').textContent.includes('adcmt7470m-123456789.local'));
  const rows=await page.locator('#calTables tbody tr').allTextContents();
  assert(rows[39].includes('10 MΩ')&&rows[39].includes('123'));
  assert(rows[58].includes('10 MΩ')&&rows[58].includes('-456'));
  state.ohmgen=bank.ohm=bank.bank=3;
  bank.relativeOhm={anchors:{pairs:8,start:294900000,end:294900100,ppm:0.339098}};
  for(let i=54;i<57;i++)bank.off.push([i,123,456,1e-6,1e-12]);
  await waitRows(63);
  assert((await page.locator('#calTables').textContent()).includes('0.33910'));
  assert((await page.locator('#calTables').textContent()).includes('10 mA'));
  await page.click('#lan');
  await page.waitForSelector('#netSave:enabled');
  assert(await page.isDisabled('#netIp'));
  await page.fill('#serviceLabel','Standard 1');
  await page.selectOption('#mdnsSwitch','0');
  await page.click('#applyService');
  await page.waitForFunction(()=>document.querySelector('#serviceMsg').textContent.includes('disabled'));
  assert.equal(body,'1,2,0,Standard 1');
  assert((await page.textContent('#netLive')).includes(net.mac));
  await page.selectOption('#netManual','1');
  await page.fill('#netIp','10.1.1.2');
  await page.fill('#netMask','255.255.255.0');
  await page.click('#netSave');
  await page.waitForSelector('#netCancel:visible',{timeout:3000});
  assert.equal(body,'1,3,bench,1,10.1.1.2,255.255.255.0,-,-,-');
  assert.equal(await page.textContent('#display'),'—');
  assert.match(await page.textContent('#kind'),/DCV.*Waiting/);
  for(const width of [390,1280]){
   await page.setViewportSize({width,height:820});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth))
  }
  await page.click('#home');
  for(const mode of ['1','2']){
   await page.selectOption('#mode',{index:+mode});
   for(const limit of ['0','1','2','3','4','5','6','7']){
    await page.selectOption('#range',limit);
    assert.equal(await page.isEnabled('#ocomp'),+limit>0&&+limit<=4);
   }
  }
  net.pending=0;
  await page.goto('https://panel.invalid/lxi');
  await page.waitForSelector('#wAddress code');
  assert.equal(await page.locator('#wAddress code').count(),3);
  assert((await page.textContent('#wIdentity')).includes('7470M'));
  assert.equal(await page.textContent('#display'),'—');
  assert.match(await page.textContent('#kind'),/DCV.*Waiting/);
  for(const width of [390,1280]){
   await page.setViewportSize({width,height:820});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth))
  }
  await page.click('#home');await page.waitForSelector('#run:enabled');
  await page.click('#calTab');await waitRows(63);assert(await page.isEnabled('#acalAll'));assert(await page.isDisabled('#autoMet'));
  await page.click('#lan');await page.waitForSelector('#netLive b');assert(await page.isDisabled('#netSave'));
  await page.click('#access');await page.fill('#pw','example');await page.click('#enter');
  await page.waitForSelector('#leave:visible');
  await page.click('#calTab');assert(await page.isEnabled('#acalAll'));
  await page.click('#toMet');
  await page.selectOption('#refKind','0');
  await page.fill('#standard','V-001');await page.fill('#assigned','10');
  await page.fill('#unc','0.5');await page.fill('#coverage','2');
  await page.click('#autoMet');
  await page.waitForFunction(()=>document.querySelector('#metMessage').textContent.includes('Applied'));
  assert((await page.textContent('#metRefs')).includes('7.15'));
  await page.selectOption('#zeroSide','1');
  await page.selectOption('#zeroShort','4W without GUARD');
  await page.click('#zeroRun');
  await page.waitForSelector('#zeroApply:visible');
  assert.equal(await page.locator('#zeroResult tbody tr').count(),19);
  await page.click('#zeroApply');
  await page.waitForFunction(()=>document.querySelector('#zeroNote').textContent.includes('REAR applied'));
  assert((await page.textContent('#zeroHistory')).includes('without GUARD'));
  await page.click('#lan');await page.waitForSelector('#netSave:enabled');
  await page.click('#access');await page.click('#leave');await page.waitForSelector('#leave',{state:'hidden'});
  await page.click('#calTab');assert(await page.isEnabled('#acalAll'));assert(await page.isDisabled('#autoMet'));
  console.log('Welcome, guest measurements/ACAL, operator external calibration and LAN, logout OK');
  console.log('Calibration tables 59/63, anchors, FRONT/REAR and OCOMP limits OK');
 } finally {await browser.close()}
})().catch(err=>{console.error(err);process.exitCode=1});
