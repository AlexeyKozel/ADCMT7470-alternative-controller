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
    active:'bench',host:'bench',ip:'',mask:'',gateway:'',dns1:'',dns2:'',status:'DHCP 192.0.2.10 255.255.255.0 192.0.2.1 192.0.2.1 -'};
  let body,operator=false;
  const book={serial:state.serial,healthy:1,free:381,rows:[0,1,2].map(n=>[n+1,20000+n*10,0,'STD',10,7+n*7e-6,n?1:null,n?2:null,7,1,2])};
  const clock={boot:1,writable:1,scope:'DEFAULT',primary:'a.example.org',secondary:'b.example.org',status:'SYNC',server:'192.0.2.1',rttNs:3120000,ageMs:2000,unix:{seconds:2000000000,nanoseconds:500000000,uncertaintyNs:1600000}};
  page.on('dialog',d=>d.accept());
  await page.route('**/*',route=>{
   const path=new URL(route.request().url()).pathname;
   if(path==='/api/live-stats'){
    const rows=state.lastOverload?['OL','OL','OL']:['1','OL','2'];
    return route.fulfill({body:['1,'+state.request+',3,3',JSON.stringify(state.stats),...rows].join('\n')+'\n'})
   }
   if(path==='/api/journal'){
    if(route.request().method()==='POST'){
     const [boot,serial,bank,n,d,k,s,a,v,U,f]=route.request().postData().split(',');
     book.rows.push([+n+1,+d,+k,s,+a,+v,+U||null,+f||null,9999,1,+bank])
    }
    return route.fulfill({json:book})
   }
   if(path.startsWith('/api/journal/')){
    const seq=Number(path.split('/').pop());
    return route.fulfill({json:{seq,kind:book.rows[seq-1][2],statistics:seq===1?null:{kept:12,skip:1,ticks3MHz:600000,sd:Array(19).fill(0.75)}}})
   }
   if(path==='/api/zero-cal'){
    if(route.request().method()==='POST'){
     assert(route.request().postData().includes(',3,4W without GUARD,0,SHORT,0,0'));
     assert(route.request().postData().startsWith('READ,12,'));
     Object.assign(state,{busy:1,request:12,acal:8,probes:520,review:1,web:1});
     return route.fulfill({json:state})
    }
    return route.fulfill({json:{boot:1,request:12,side:1,temperature:33,kept:12,skip:1,rows:zero.map(([m,i])=>[m,i,-18,0.125,1e-8,0.75])}})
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
   if(path==='/api/inl'){
    body=route.request().postData();
    const [boot,b,job,ticks,id,...data]=body.split(',');
    assert.equal(+boot,state.boot);assert.equal(+b,bank.bank);assert.equal(job,'ACAL');
    assert.equal(+!!state.inl,+(ticks==='OFF'));
    if(ticks==='OFF')bank.savedInl=bank.inl;else delete bank.savedInl;
    state.inl=+id||0;state.request++;state.zbank=++bank.bank;
    state.dcgen=state.ohmgen=bank.dc=bank.ohm=bank.bank;
    bank.inl=state.inl?{ticks:+ticks,id:+id,knots:data.reduce((a,v,i)=>{if(i%2)a.push([+data[i-1],+v]);return a},[])}:undefined;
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
    body=route.request().postData();net.discovery=0;net.service='Standard 1';net.generation=String(+net.generation+1);
    return route.fulfill({json:net})
   }
   if(path==='/api/az'){
    if(route.request().method()==='POST'){
     az=route.request().postData();
     if(az==='AUTO')az='AUTO,AUTO,AUTO,AUTO,AUTO,AUTO'
    }
    return route.fulfill({body:az})
   }
   if(path==='/api/time'){
    if(route.request().method()==='POST'){
     body=route.request().postData();
     const fields=body.split(','),save=fields[1]==='SAVE',reset=fields[1]==='DEFAULT';
     if(save||reset)net.generation=String(+net.generation+1);
     const [a,b]=reset?['a.example.org','b.example.org']:fields.slice(save?3:1);
     Object.assign(clock,{scope:reset?'DEFAULT':save?'SAVED':'SESSION',primary:a==='OFF'?'':a,secondary:b||'',status:a==='OFF'?'OFF':'WAIT',unix:null})
    }
    return route.fulfill({json:{...clock,generation:net.generation}})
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
  Object.assign(state,{zbank:bank.bank,inl:0,request:1});
  await page.click('#toInl');
  const sample={id:8306,ticks:600000,knots:[[0,0],[1228800000,81.92],[4294967295,0]],
    kind:'measured',measured:[[1224704000,2],[1228800000,1],[1232896000,-2]]};
  const preview=t=>page.setInputFiles('#inlFile',{name:'profile.json',mimeType:'application/json',buffer:Buffer.from(JSON.stringify(t))});
  await preview({...sample,ticks:500000});
  await page.waitForSelector('#inlError:not(:empty)');
  assert(await page.isDisabled('#inlSwitch'));
  await preview(sample);
  await page.waitForSelector('#inlSwitch[aria-checked="false"]:enabled');
  assert.equal(await page.locator('#inlPlot polyline').count(),3);
  assert.match(await page.textContent('#inlPoint'),/Correction -1.000 µV.*Residual 0.000 µV/);
  await page.selectOption('#inlSpan','0.12');
  assert.match(await page.textContent('#inlPoint'),/-50 mV/);
  await page.uncheck('#inlResidual');
  assert.equal(await page.locator('#inlPlot polyline').count(),2);
  await page.check('#inlResidual');
  for(const width of [390,1280]){
   await page.setViewportSize({width,height:820});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),'INL layout at '+width)
  }
  assert.equal(state.inl,0);
  const old=bank.bank;
  await page.click('#inlSwitch');
  await page.waitForSelector('#inlSwitch[aria-checked="true"]:enabled');
  assert.equal(body,[state.boot,old,'ACAL',600000,sample.id,...sample.knots.flat()].join(','));
  assert(await page.isVisible('#inlBanner'));
  for(const [zeroMask,warning] of [[1,' REAR zeros not set.'],[2,' FRONT zeros not set.'],
                                  [0,' FRONT and REAR zeros not set.'],[3,'']]){
   Object.assign(state,{zeroMask,zeros:Number(zeroMask===3)});
   await page.waitForFunction(text=>document.getElementById('inlBanner').textContent===text,
    'INL ON · #'+sample.id+' · Saved profile · Use 10 or 100 PLC at 50 Hz.'+warning);
  }
  await page.click('#inlClear');
  assert.equal(await page.locator('#inlPlot polyline').count(),1);
  assert.match(await page.textContent('#inlSource'),/Active/);
  await page.click('#inlSwitch');
  await page.waitForSelector('#inlSwitch[aria-checked="false"]:enabled');
  assert.match(await page.textContent('#inlSource'),/Saved/);
  assert.equal(body,[state.boot,old+1,'ACAL','OFF'].join(','));
  assert(await page.isHidden('#inlBanner'));
  // Use only the copy returned by the instrument, without a new file.
  assert.equal(await page.inputValue('#inlFile'),'');
  await page.click('#inlSwitch');
  await page.waitForSelector('#inlSwitch[aria-checked="true"]:enabled');
  assert.equal(body,[state.boot,old+2,'ACAL',600000,sample.id,...sample.knots.flat()].join(','));
  await page.click('#inlSwitch');
  await page.waitForSelector('#inlSwitch[aria-checked="false"]:enabled');
  assert.equal(body,[state.boot,old+3,'ACAL','OFF'].join(','));
  bank.bank=bank.dc=bank.ohm=state.dcgen=state.ohmgen=old;
  delete state.zbank;
  console.log('INL preview, signed correction, zoom, switch, saved table reuse and bypass OK');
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
  await page.waitForSelector('#ntpPrimary:enabled');
  assert.equal(await page.inputValue('#ntpBackup'),'b.example.org');
  assert((await page.textContent('#ntpStatus')).includes('Synchronized'));
  await page.fill('#ntpPrimary','192.0.2.2');
  assert.equal(await page.inputValue('#ntpScope'),'save');
  await page.click('#ntpApply');
  await page.waitForFunction(()=>document.querySelector('#ntpStatus').textContent.includes('Waiting'));
  assert.equal(body,'1,SAVE,2,192.0.2.2,b.example.org');
  await page.click('#ntpOff');
  await page.waitForFunction(()=>document.querySelector('#ntpStatus').textContent.includes('Off'));
  assert.equal(body,'1,SAVE,3,OFF');
  await page.click('#ntpDefault');
  await page.waitForFunction(()=>document.querySelector('#ntpPrimary').value==='a.example.org');
  assert.equal(body,'1,DEFAULT,4');
  await page.selectOption('#ntpScope','ram');
  await page.click('#ntpOff');
  await page.waitForFunction(()=>document.querySelector('#ntpStatus').textContent.includes('Off'));
  assert.equal(body,'1,OFF');
  await page.fill('#serviceLabel','Standard 1');
  await page.selectOption('#mdnsSwitch','0');
  await page.click('#applyService');
  await page.waitForFunction(()=>document.querySelector('#serviceMsg').textContent.includes('disabled'));
  assert.equal(body,'1,5,0,Standard 1');
  assert((await page.textContent('#netLive')).includes(net.mac));
  await page.selectOption('#netManual','1');
  await page.fill('#netIp','10.1.1.2');
  await page.fill('#netMask','255.255.255.0');
  await page.click('#netSave');
  await page.waitForSelector('#netCancel:visible',{timeout:3000});
  assert.equal(body,'1,6,bench,1,10.1.1.2,255.255.255.0,-,-,-');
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
  await page.click('#lan');await page.waitForSelector('#netLive b');assert(await page.isDisabled('#netSave'));assert(await page.isDisabled('#ntpPrimary'));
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
  assert.equal(await page.inputValue('#zeroPairs'),'10');
  await page.selectOption('#zeroPairs','12');
  await page.selectOption('#zeroShort','4W without GUARD');
  await page.click('#zeroRun');
  await page.waitForSelector('#zeroApply:visible');
  assert.equal(await page.locator('#zeroResult tbody tr').count(),19);
  assert((await page.textContent('#zeroResult')).includes('0.75000'));
  await page.click('#zeroApply');
  await page.waitForFunction(()=>document.querySelector('#zeroNote').textContent.includes('REAR applied'));
  assert((await page.textContent('#zeroHistory')).includes('without GUARD'));
  await page.selectOption('#sdEntry',String(book.rows.length));
  await page.waitForSelector('#sdTable tbody tr');
  assert.equal(await page.locator('#sdTable tbody tr').count(),19);
  assert((await page.textContent('#sdTable')).includes('4W Ω · 10 MΩ'));
  await page.selectOption('#sdEntry','1');
  await page.waitForFunction(()=>document.querySelector('#sdNote').textContent.includes('No paired'));
  assert.equal(await page.locator('#sdTable tbody tr').count(),0);
  await page.click('#lan');await page.waitForSelector('#netSave:enabled');
  await page.click('#access');
  await page.fill('#newPw','x');
  assert(await page.locator('#newPw').evaluate(e=>e.validity.valid && e.minLength<=1 && e.maxLength===128));
  await page.fill('#newPw','');
  assert(await page.locator('#newPw').evaluate(e=>e.validity.valueMissing));
  await page.click('#leave');await page.waitForSelector('#leave',{state:'hidden'});
  await page.click('#calTab');assert(await page.isEnabled('#acalAll'));assert(await page.isDisabled('#autoMet'));
  Object.assign(state,{n:3,total:3,request:101,resultMode:0,overload:1,lastOverload:1,value:null,stats:null});
  await page.waitForFunction(()=>document.querySelector('#display').textContent==='OL'&&document.querySelector('#stats').textContent.includes('0 / 3'));
  Object.assign(state,{request:102,lastOverload:0,value:2,stats:{n:2,min:1,max:2,mean:1.5,span:1,sd:.707}});
  await page.waitForFunction(()=>document.querySelector('#display').textContent.startsWith('+2')&&document.querySelector('#stats').textContent.includes('2 / 3'));
  console.log('All OL and mixed series, valid count and display OK');
  console.log('Welcome, guest measurements/ACAL, operator external calibration and LAN, logout OK');
  console.log('Calibration tables 59/63, anchors, FRONT/REAR and OCOMP limits OK');
 } finally {await browser.close()}
})().catch(err=>{console.error(err);process.exitCode=1});
