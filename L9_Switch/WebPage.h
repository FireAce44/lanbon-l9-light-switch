// WebPage.h -- the L9 switch control page, served from flash at "/" (password-gated, see Web.ino).
// One page per switch: power switch + timer, power meter, presence, IDE broadcast, firmware upload.
#pragma once

static const char D2_PAGE[] PROGMEM = R"rawliteral(<!doctype html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>L9 switch</title><style>
:root{--bg:#0f141b;--card:#171f2b;--card2:#1c2635;--line:#27344a;--ink:#dde6f2;--dim:#7d8ca3;--blue:#4c9aff;--on:#38d39f;--bad:#ff6b6b;--warn:#ffd24a}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--ink);font:15px system-ui,Segoe UI,sans-serif}
header{padding:16px 18px;background:linear-gradient(135deg,#17294a,#12203a);border-bottom:1px solid #26416b;display:flex;align-items:center;gap:12px}
header h1{font-size:19px;margin:0;flex:1}
#sub{color:var(--dim);font-size:12px;text-align:right}
#dot{width:11px;height:11px;border-radius:50%;background:var(--bad);box-shadow:0 0 8px currentColor;color:var(--bad)}
#dot.ok{background:var(--on);color:var(--on)}
main{max-width:1320px;margin:0 auto;padding:14px;columns:3 330px;column-gap:14px}
.card{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:16px;margin:0 0 14px;break-inside:avoid;display:inline-block;width:100%}
h2{margin:0 0 12px;font-size:12px;letter-spacing:.1em;text-transform:uppercase;color:var(--blue)}
.big{display:flex;align-items:center;gap:16px}
#sw{width:116px;height:116px;border-radius:50%;border:3px solid #34476a;background:#202c40;color:var(--dim);font-size:22px;font-weight:800;cursor:pointer;transition:.15s}
#sw.on{background:#12382f;border-color:var(--on);color:var(--on);box-shadow:0 0 22px rgba(56,211,159,.35)}
#sw:disabled{opacity:.4;cursor:not-allowed}
.bigtxt{font-size:34px;font-weight:800}.unit{font-size:15px;color:var(--dim);font-weight:600}
.kv{display:grid;grid-template-columns:auto 1fr;gap:5px 14px}.kv b{color:var(--dim);font-weight:600}
.row{display:flex;flex-wrap:wrap;gap:8px;align-items:center;margin:10px 0 0}
button.b{background:#243249;color:var(--ink);border:1px solid #355074;border-radius:9px;padding:9px 13px;font-weight:700;cursor:pointer}
button.b:hover{background:#2c3e5c}button.dng{background:#4a1f26;border-color:#7a2d38}
input[type=number],input[type=text],select{background:#111925;color:var(--ink);border:1px solid #2f4263;border-radius:8px;padding:8px 10px;font:inherit}
input[type=number]{width:96px}input[type=text]{width:190px}
label{display:flex;align-items:center;gap:8px}
.note{color:var(--dim);font-size:12px;margin:8px 0 0;line-height:1.45}
#msg{position:fixed;left:50%;bottom:14px;transform:translateX(-50%);max-width:90vw;background:#1c2635;border:1px solid #355074;border-radius:9px;padding:8px 14px;color:var(--warn);font-size:13px;text-align:center;box-shadow:0 4px 18px rgba(0,0,0,.5)}
#msg:empty{display:none}
#idle{background:#3a2f12;border-bottom:1px solid #6b5518;color:var(--warn);text-align:center;padding:7px 12px;font-size:13px}
.tm{font-size:15px;color:var(--on);font-weight:700}
.pres{display:flex;align-items:center;gap:10px}.pd{width:16px;height:16px;border-radius:50%;background:#2a3547}.pd.on{background:#ff8a4c;box-shadow:0 0 12px #ff8a4c}
progress{width:100%;height:10px}
summary{cursor:pointer;color:var(--blue);font-size:12px;letter-spacing:.1em;text-transform:uppercase;font-weight:700}
#log{background:#0b1018;border:1px solid #27344a;border-radius:8px;padding:8px;height:240px;overflow:auto;font:12px/1.4 ui-monospace,Consolas,monospace;white-space:pre-wrap;margin:10px 0 0}
</style></head><body>
<header><div id="dot"></div><h1 id="name">L9 switch</h1><div id="sub">connecting...</div></header>
<div id="idle" hidden>Paused: no activity for 5 minutes, so this page has stopped asking the switch for updates. Move the mouse or tap to resume.</div>
<main>
<section class="card"><h2>Switch</h2>
<div class="big"><button id="sw" onclick="tog()">--</button>
<div><div class="tm" id="tleft"></div><div class="note" id="swnote"></div></div></div>
<div class="row"><span class="note" style="margin:0">Run for</span>
<button class="b" onclick="run(15)">15 min</button><button class="b" onclick="run(30)">30 min</button>
<button class="b" onclick="run(60)">1 h</button><button class="b" onclick="run(120)">2 h</button></div>
<div class="row"><input type="number" id="tmin" min="1" max="1440" placeholder="min">
<button class="b" onclick="run(+$('tmin').value)">Run for N min</button>
<button class="b dng" onclick="cmd({timer:0})">Cancel timer</button></div>
<div class="note">Timer: switch ON now, OFF automatically when it ends. Switching it off by hand cancels the timer;
"Cancel timer" keeps the switch on. The timer runs on the switch itself, so it still ends if Wi-Fi drops,
and a reboot always leaves the relay off.</div></section>
<section class="card"><h2>Power meter</h2>
<div><span class="bigtxt" id="w">--</span> <span class="unit">W</span></div>
<div class="kv" style="margin-top:8px"><b>Pulse rate</b><span id="hz">--</span><b>Pulses counted</b><span id="pc">--</span><b>Calibration</b><span id="cal">--</span></div>
<div class="row"><input type="number" id="kw" min="1" step="any" placeholder="known W">
<button class="b" onclick="calib()">Calibrate to this load</button>
<button class="b" onclick="cmd({cal_reset:true})">Reset</button></div>
<div class="note">Reads watts only while a load runs through the relay. Switch a lamp or fan of known wattage on, wait a few seconds, enter its watts, press Calibrate. Saved on the switch.</div></section>
<section class="card"><h2>Presence</h2>
<div class="pres"><div class="pd" id="pd"></div><div><b id="pt">--</b><div class="note" id="pa" style="margin:0"></div></div></div>
<div class="note" id="pk"></div></section>
<section class="card"><h2>Lock</h2>
<div class="row" style="margin-top:0"><button class="b" id="lk1" onclick="cmd({lock:1})">Lock ON</button>
<button class="b" id="lk2" onclick="cmd({lock:2})">Lock OFF</button>
<button class="b" id="lk0" onclick="cmd({lock:0})">Unlock</button></div>
<div class="note" id="lknote">Pins the relay on (a party) or off. While locked, the screen, this page, the timer and Sens On cannot change it. A reboot or a firmware update clears the lock.</div></section>
<section class="card"><h2>Sens On &amp; theme</h2>
<label><input type="checkbox" id="sens" onchange="cmd({sens:this.checked})"> Sens On: motion turns the relay on</label>
<div class="row"><span class="note" style="margin:0">Stay on for</span><input type="number" id="smin" min="1" max="60" placeholder="min" onchange="setSmin()"></div>
<div class="note">When on, the radar switching the relay on (while it is off) runs it for this many minutes (1 to 60). Motion keeps pushing the end out,
so it switches off this long after the LAST motion. Switching off by hand blocks the sensor until the room has been clear for 15 s.</div>
<div class="row"><span class="note" style="margin:0">Screen colour</span>
<button class="b" id="th0" onclick="cmd({theme:0})">Orange</button><button class="b" id="th1" onclick="cmd({theme:1})">Green</button>
<button class="b" id="th2" onclick="cmd({theme:2})">Blue</button><button class="b" id="th3" onclick="cmd({theme:3})">Grey</button></div></section>
<section class="card"><h2>Name</h2>
<div class="row" style="margin-top:0"><input type="text" id="nm" maxlength="24" placeholder="e.g. Bathroom fan">
<button class="b" onclick="setName()">Save name</button></div>
<div class="note">Shown in the header. The network name (<span id="host"></span>) stays the same.</div></section>
<section class="card"><h2>Broadcast to Arduino IDE</h2>
<label><input type="checkbox" id="ota" onchange="setOta(this.checked)"> Broadcast to IDE (remote flash)</label>
<div class="note">On: this switch shows up in the IDE's Tools &gt; Port list as a network port (password: the admin one).
Off: it stops broadcasting and cannot be flashed from the IDE, but this page still works. Applied live, no reboot.</div></section>
<section class="card"><h2>Firmware upload</h2>
<div class="note" style="margin:0 0 8px">Choose the <b>.ino.bin</b> (Sketch &gt; Export Compiled Binary), not bootloader or partitions.</div>
<div class="row" style="margin-top:0"><input type="file" id="bin" accept=".bin"></div>
<div class="row"><button class="b" onclick="flash()">Upload &amp; flash</button>
<button class="b dng" onclick="reboot()">Reboot</button></div>
<progress id="prog" value="0" max="100" hidden></progress><div id="fmsg" class="note"></div>
<div class="note">The switch turns its relay OFF before any update starts.</div></section>
<section class="card"><h2>Device</h2><div class="kv" id="dev"></div></section>
<section class="card"><details id="logd"><summary>Log &amp; console</summary>
<pre id="log"></pre>
<div class="row"><input type="text" id="cmd" maxlength="120" placeholder="type a command, e.g. help" style="flex:1;min-width:0">
<button class="b" onclick="sendCmd()">Send</button><button class="b" onclick="$('log').textContent=''">Clear view</button></div>
<div class="note">There is no USB serial on this unit: its messages and commands are here. The log is a rolling 8 kB kept in RAM, so a reboot empties it.
The page only fetches it while this card is open, the tab is visible and you are active.</div></details></section>
<div id="msg"></div>
</main><script>
const $=id=>document.getElementById(id);
let S={},busy=0;
async function j(u,o){const r=await fetch(u,o);let d={};try{d=await r.json()}catch(e){}d._s=r.status;return d}
function say(s){$('msg').textContent=s;clearTimeout(say.t);say.t=setTimeout(()=>$('msg').textContent='',6000)}
async function cmd(o){busy++;try{const d=await j('/api/cmd',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(o)});
  if(d._s===401){say('Wrong password');return}
  if(d.msg)say(d.msg);paint(d)}catch(e){say('No answer from the switch')}finally{busy--}}
function tog(){cmd({power:!S.on})}
function run(m){if(!(m>=1)){say('Enter minutes (1-1440)');return}cmd({power:true,timer:Math.round(m)})}
function calib(){const w=+$('kw').value;if(!(w>0)){say('Enter the known load in watts');return}cmd({cal_watts:w})}
function setName(){const v=$('nm').value.trim();if(!v){say('Enter a name');return}cmd({name:v})}
function setOta(on){cmd({ota:on})}
function setSmin(){const m=+$('smin').value;if(!(m>=1&&m<=60)){say('Enter 1 to 60 minutes');return}cmd({smin:Math.round(m)})}
async function reboot(){if(!confirm('Reboot the switch? The relay goes OFF.'))return;await j('/api/reboot',{method:'POST'});say('Rebooting...');waitBack()}
function fmt(s){s=Math.max(0,Math.round(s));const h=Math.floor(s/3600),m=Math.floor(s%3600/60),r=s%60;return h?h+' h '+m+' min':m?m+' min '+r+' s':r+' s'}
function paint(s){
  if(s.fw===undefined)return;S=s;
  $('name').textContent=s.name;document.title=s.name;$('host').textContent=s.host+'.local';
  $('dot').className=s.wifi?'ok':'';$('sub').textContent=s.ip+' \u00b7 v'+s.fw;
  const sw=$('sw');sw.className=s.on?'on':'';sw.textContent=s.on?'ON':'OFF';sw.disabled=!s.armed||s.lock>0;
  for(let i=0;i<3;i++)$('lk'+i).style.outline=(s.lock===i)?'2px solid var(--blue)':'none';
  $('lknote').textContent=s.lock===1?'LOCKED ON. Nothing can switch it off until you press Unlock (or it reboots).':
    s.lock===2?'LOCKED OFF. Nothing can switch it on until you press Unlock (or it reboots).':
    'Pins the relay on (a party) or off. While locked, the screen, this page, the timer and Sens On cannot change it. A reboot or a firmware update clears the lock.';
  $('tleft').textContent=s.lock>0?'':s.timer>0?((s.tmin?s.tmin+' min timer: ':'')+'off in '+fmt(s.timer)):(s.on?'Always on':'');
  $('swnote').textContent=!s.armed?'Relay not armed':s.lock===1?'Locked on':s.lock===2?'Locked off':s.sense?'Relay is on (motion)':s.on?'Relay is on':'Relay is off';
  $('w').textContent=s.watts.toFixed(1);$('hz').textContent=s.hz.toFixed(2)+' Hz';
  $('pc').textContent=s.pulses;$('cal').textContent=s.cal===1?'factory formula (uncalibrated)':'x'+s.cal.toFixed(4);
  $('pd').className='pd'+(s.presence?' on':'');$('pt').textContent=s.presence?'Presence detected':'No presence';
  $('pa').textContent=s.presence?'':(s.pres_age>=0?('Last seen '+fmt(s.pres_age)+' ago'):'');
  $('pk').textContent=s.radar==='i2c'?'Radar: I2C, programmed at start-up':s.radar==='i2c-fail'?'Radar: I2C found but set-up failed (type xbr in the console)':'Radar: plain presence pin';
  if(document.activeElement!==$('ota'))$('ota').checked=s.ota;
  if(document.activeElement!==$('sens'))$('sens').checked=s.sens;
  if(document.activeElement!==$('smin'))$('smin').value=s.smin;
  for(let i=0;i<4;i++)$('th'+i).style.outline=(s.theme===i)?'2px solid var(--blue)':'none';
  if(document.activeElement!==$('nm')&&!$('nm').value)$('nm').value=s.name;
  $('dev').innerHTML='<b>Firmware</b><span>v'+s.fw+'</span><b>IP</b><span>'+s.ip+'</span><b>WiFi signal</b><span>'+s.rssi+' dBm</span>'+
    '<b>IDE port</b><span>'+(s.ota?'broadcasting':'hidden')+'</span><b>Hub</b><span>'+(s.pi?'connected':'not used / not reachable')+'</span>'+
    '<b>Uptime</b><span>'+fmt(s.up)+'</span>'+
    '<b>Free heap</b><span>'+Math.round(s.heap/1024)+' kB</span><b>Flash</b><span>'+s.flash+' MB</span>';
}
// The page only talks to the switch while someone is really there: tab visible AND some input within 5 minutes.
// A hidden tab, or a visible one nobody is touching, sends nothing at all (the switch has no other use for it).
let lastAct=Date.now(),idle=false;
function wake(){lastAct=Date.now();if(idle){idle=false;$('idle').hidden=true;tick();pollLog()}}
['pointerdown','pointermove','keydown','wheel','touchstart','scroll'].forEach(e=>addEventListener(e,wake,{passive:true}));
setInterval(()=>{if(!idle&&Date.now()-lastAct>300000){idle=true;$('idle').hidden=false}},5000);
async function tick(){if(busy||document.hidden||idle)return;try{const d=await j('/api/state');if(d._s===401){$('sub').textContent='log in';return}paint(d)}catch(e){$('dot').className='';$('sub').textContent='offline'}}
async function flash(){
  const f=$('bin').files[0];if(!f){$('fmsg').textContent='Choose a .bin first';return}
  if(/bootloader|partitions/i.test(f.name)){$('fmsg').textContent='That is not the app image';return}
  if(!confirm('Flash '+f.name+' ('+Math.round(f.size/1024)+' kB)? The relay goes OFF first.'))return;
  const a=await j('/api/cmd',{method:'POST',headers:{'Content-Type':'application/json'},body:'{}'});
  if(a._s===401){$('fmsg').textContent='Wrong password';return}
  const x=new XMLHttpRequest(),fd=new FormData();fd.append('firmware',f,f.name);
  $('prog').hidden=false;$('prog').value=0;$('fmsg').textContent='Uploading...';
  x.upload.onprogress=e=>{if(e.lengthComputable)$('prog').value=100*e.loaded/e.total};
  x.onload=()=>{let d={};try{d=JSON.parse(x.responseText)}catch(e){}
    if(x.status===200){$('fmsg').textContent='Done. Rebooting...';waitBack()}
    else $('fmsg').textContent='Failed: '+(x.status===401?'wrong password':(d.msg||'HTTP '+x.status))};
  x.onerror=()=>{$('fmsg').textContent='Connection lost. Rebooting...';waitBack()};
  x.open('POST','/update');x.send(fd);
}
function waitBack(){let n=0;busy++;const t=setInterval(async()=>{try{const d=await j('/api/state');if(d.fw){clearInterval(t);busy--;$('fmsg').textContent='Back online, v'+d.fw;paint(d)}}catch(e){if(++n>60){clearInterval(t);busy--;$('fmsg').textContent='Not back after ~90 s'}}},1500)}
let logPos=0,logBusy=false;
async function pollLog(){
  if(document.hidden||idle||!$('logd').open||logBusy)return;
  logBusy=true;
  try{const r=await fetch('/api/log?from='+logPos);
    if(r.status===200){const n=+r.headers.get('X-Log-Next'),t=await r.text(),el=$('log');
      const atEnd=el.scrollTop+el.clientHeight>=el.scrollHeight-8;
      if(n<logPos)el.textContent='';
      logPos=n;
      if(t){el.textContent+=t;if(el.textContent.length>20000)el.textContent=el.textContent.slice(-12000);if(atEnd)el.scrollTop=el.scrollHeight}}
  }catch(e){}finally{logBusy=false}
}
async function sendCmd(){
  const v=$('cmd').value.trim();if(!v)return;
  if(/["\\]/.test(v)){say('No quotes or backslashes in a command');return}
  const d=await j('/api/console',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({cmd:v})});
  if(d._s===401){say('Wrong password');return}
  if(d._s!==200){say(d.msg||'Command failed');return}
  $('cmd').value='';pollLog();setTimeout(pollLog,400);
}
$('cmd').addEventListener('keydown',e=>{if(e.key==='Enter')sendCmd()});
$('logd').addEventListener('toggle',()=>{if($('logd').open){logPos=0;$('log').textContent='';pollLog()}});
document.addEventListener('visibilitychange',()=>{if(!document.hidden){lastAct=Date.now();wake();tick();pollLog()}});
tick();setInterval(tick,1500);setInterval(pollLog,2000);
</script></body></html>)rawliteral";
