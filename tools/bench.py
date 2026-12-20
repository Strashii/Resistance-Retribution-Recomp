#!/usr/bin/env python3
"""Unattended browser benchmark: python3 bench.py <port> <out.json> <budget> [stepA stepB] [extra query]
Launches a standalone Chrome with a throwaway profile (no saves touched), replays the scripted input
used by the native runner (Cross/Start presses by guest step), and measures steps [A,B)."""
import asyncio, json, subprocess, sys, tempfile, time, urllib.request, shutil, os
import websockets

port, out, budget = sys.argv[1], sys.argv[2], sys.argv[3]
A = int(sys.argv[4]) if len(sys.argv) > 4 else 11500
B = int(sys.argv[5]) if len(sys.argv) > 5 else 13500
extra = sys.argv[6] if len(sys.argv) > 6 else ""
URL = f"http://localhost:{port}/index.html?profile&budget={budget}{extra}"

HARNESS = r"""
(() => {
  const press=[[1750,15,0x4000],[1950,15,0x4000],[2150,15,0x8]];
  for(let f=2700;f<=5400;f+=150)press.push([f,10,0x4000]);
  for(let f=5700;f<=30000;f+=300)press.push([f,10,8]);
  const B=window.__B={steps:0,rec:[],audio:[],raf:[],start:performance.now()};
  let tries=0;
  (function hook(){
    if(!window.Module||!Module.pspFrame||!Module._pspweb_set_pad){ if(++tries<100000) return requestAnimationFrame(hook); return; }
    const oF=Module.pspFrame;
    Module.pspFrame=function(c,s,busy,ge){B.steps+=s||1;B.rec.push([performance.now(),B.steps,c,s,busy,ge]);return oF.apply(this,arguments)};
    const oP=Module._pspweb_set_pad;
    Module._pspweb_set_pad=function(b,x,y){let m=0;for(const p of press)if(B.steps>=p[0]&&B.steps<p[0]+p[1])m|=p[2];return oP(b|m,x,y)};
    window.dispatchEvent(new Event('keydown')); // starts the AudioWorklet (autoplay allowed by flag)
    setInterval(()=>{const t=document.getElementById('profile').textContent;const m=/audio (\d+) ms queued, (\d+) underruns/.exec(t);
      B.audio.push([performance.now(),B.steps,m?+m[1]:null,m?+m[2]:null,t])},1000);
  })();
  const loop=t=>{B.raf.push(t);requestAnimationFrame(loop)};requestAnimationFrame(loop);
  B.summary=(A,Bv)=>{
    const q=(a,p)=>{if(!a.length)return null;a=[...a].sort((x,y)=>x-y);return a[Math.min(a.length-1,Math.floor(p*a.length))]};
    const r=B.rec.filter(x=>x[1]>=A&&x[1]<Bv); if(r.length<2) return {error:'no data',n:r.length};
    const wall=(r[r.length-1][0]-r[0][0])/1000, steps=r[r.length-1][1]-r[0][1];
    const dt=[];for(let i=1;i<r.length;i++)dt.push(r[i][0]-r[i-1][0]);
    const au=B.audio.filter(x=>x[1]>=A&&x[1]<Bv&&x[2]!==null);
    const a0=au.length?au[0][3]:null,a1=au.length?au[au.length-1][3]:null;
    const rr=B.raf.filter(t=>t>=r[0][0]&&t<=r[r.length-1][0]);const rd=[];for(let i=1;i<rr.length;i++)rd.push(rr[i]-rr[i-1]);
    return {wall_s:+wall.toFixed(2),guest_steps:steps,steps_per_s:+(steps/wall).toFixed(2),sim_speed:+(steps/wall/59.94).toFixed(3),
      presented_fps:+(r.length/wall).toFixed(2),raf_hz:+(rr.length/wall).toFixed(1),
      cost_ms:{p50:q(r.map(x=>x[2]),.5),p95:q(r.map(x=>x[2]),.95),p99:q(r.map(x=>x[2]),.99)},
      main_busy_ms:{p50:q(r.map(x=>x[4]),.5),p95:q(r.map(x=>x[4]),.95),p99:q(r.map(x=>x[4]),.99)},
      frame_interval_ms:{p50:q(dt,.5),p95:q(dt,.95),p99:q(dt,.99)},
      raf_interval_ms:{p50:q(rd,.5),p95:q(rd,.95),p99:q(rd,.99)},
      main_util:+(r.reduce((s,x)=>s+x[4],0)/1000/wall).toFixed(3),
      ge_util:+(((r[r.length-1][5]-r[0][5])/1000)/wall).toFixed(3),
      audio_underruns:(a1!==null&&a0!==null)?a1-a0:null,audio_underruns_total:au.length?au[au.length-1][3]:null,
      audio_queued_ms:{min:au.length?Math.min(...au.map(x=>x[2])):null,mean:au.length?+(au.reduce((s,x)=>s+x[2],0)/au.length).toFixed(0):null,max:au.length?Math.max(...au.map(x=>x[2])):null},
      last_profile:B.audio.length?B.audio[B.audio.length-1][4]:null};
  };
})();
"""

async def main():
    prof = tempfile.mkdtemp(prefix="bench-chrome-")
    chrome = subprocess.Popen(["google-chrome-stable", f"--user-data-dir={prof}", "--remote-debugging-port=9333", "--remote-allow-origins=*",
        "--no-first-run", "--no-default-browser-check", "--autoplay-policy=no-user-gesture-required",
        "--disable-background-timer-throttling", "--disable-renderer-backgrounding",
        "--disable-backgrounding-occluded-windows", "--window-size=1000,700", "about:blank"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(60):
            try:
                tabs = json.load(urllib.request.urlopen("http://127.0.0.1:9333/json")); break
            except Exception: time.sleep(0.5)
        ws_url = next(t["webSocketDebuggerUrl"] for t in tabs if t["type"] == "page")
        async with websockets.connect(ws_url, max_size=2**27) as ws:
            n = 0
            async def call(method, **params):
                nonlocal n; n += 1; i = n
                await ws.send(json.dumps({"id": i, "method": method, "params": params}))
                while True:
                    m = json.loads(await ws.recv())
                    if m.get("id") == i: return m
            async def ev(expr):
                r = await call("Runtime.evaluate", expression=expr, returnByValue=True, awaitPromise=True)
                return r.get("result", {}).get("result", {}).get("value")
            await call("Page.enable"); await call("Runtime.enable")
            await call("Page.addScriptToEvaluateOnNewDocument", source=HARNESS)
            await call("Page.navigate", url=URL)
            t0 = time.time()
            while True:
                await asyncio.sleep(10)
                s = await ev("window.__B ? window.__B.steps : -1")
                print(f"[{time.time()-t0:5.0f}s] steps={s}", flush=True)
                if s is not None and s >= B: break
                if time.time() - t0 > 1500: print("timeout"); break
            res = await ev(f"JSON.stringify(window.__B.summary({A},{B}))")
            data = json.loads(res); data.update(budget=budget, url=URL, window=[A, B])
            json.dump(data, open(out, "w"), indent=1); print(json.dumps(data))
    finally:
        chrome.terminate(); time.sleep(1); shutil.rmtree(prof, ignore_errors=True)

asyncio.run(main())
