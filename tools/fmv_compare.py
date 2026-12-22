#!/usr/bin/env python3
"""Compare versions of the same movie frames by dragging across them in a browser.

    python fmv_compare.py --out compare.html [--fps 15] Original=raw "Model A"=up/model-a

Each argument names a version and its folder, the original first: it is shown
with hard pixels, the others smoothly. Frames are the PNG and JPEG files with the
same name in every folder (as `psxrecomp-fmv export` lays them out). Play runs
through them at --fps, without sound. The page only links to the pictures, so it
stays where they are.
"""
import argparse
import json
import os
from pathlib import Path
from urllib.parse import quote

PAGE = r"""<!DOCTYPE html><html lang="en"><meta charset="utf-8"><title>Movie frames</title>
<style>
body{margin:0;background:#15181a;color:#e9e6dc;font:16px system-ui;display:flex;flex-direction:column;height:100vh}
#bar{display:flex;gap:14px;align-items:center;padding:10px 16px;flex-wrap:wrap}
select,button{font:inherit;background:#262b2e;color:inherit;border:1px solid #465056;border-radius:6px;padding:6px 10px}
#s{flex:1;min-width:160px}
#box{flex:1;min-height:0;display:flex;justify-content:center;align-items:center;padding:0 16px 16px}
#v{position:relative;height:100%;aspect-ratio:4/3;max-width:100%;cursor:ew-resize;touch-action:none;overflow:hidden}
#v canvas{position:absolute;inset:0;width:100%;height:100%}
#line{position:absolute;top:0;bottom:0;width:2px;background:#ffd84a;pointer-events:none}
</style>
<div id="bar"><label>Left <select id="L"></select></label><label>Right <select id="R"></select></label>
<button id="play">Play</button><button id="p">Previous</button><button id="n">Next</button>
<input id="s" type="range" min="0" value="0" aria-label="Frame"><span id="t"></span></div>
<div id="box"><div id="v"><canvas id="b"></canvas><canvas id="a"></canvas><div id="line"></div></div></div>
<script>
const V=@VERSIONS@,F=@FRAMES@,FPS=@FPS@,AHEAD=24;
const $=i=>document.getElementById(i);let k=0,x=.5,timer=0,clock=0;
for(const s of ["L","R"])V.forEach((v,i)=>$(s).add(new Option(v[0],i)));$("L").value=0;$("R").value=1;$("s").max=F.length-1;
const cache=new Map();
function image(v,f){const u=`${V[v][1]}/${F[f]}${V[v][3]}`;let i=cache.get(u);
if(!i){i=new Image();i.src=u;i.decode().then(()=>{i.ok=1;if(!timer)draw()},()=>{i.ok=1;i.bad=1});cache.set(u,i);
if(cache.size>AHEAD*6)cache.delete(cache.keys().next().value)}return i}
function sides(f){return [+$("L").value,+$("R").value].map(v=>image(v,f))}
function cut(){$("a").style.clipPath=`inset(0 ${100-x*100}% 0 0)`;$("line").style.left=x*100+"%"}
function draw(){const s=sides(k);if(!s.every(i=>i.ok))return false;
["a","b"].forEach((id,n)=>{const c=$(id),i=s[n];if(i.bad)return;if(c.width!=i.naturalWidth||c.height!=i.naturalHeight){c.width=i.naturalWidth;c.height=i.naturalHeight}
c.getContext("2d").drawImage(i,0,0);c.style.imageRendering=V[+$(n?"R":"L").value][2]?"pixelated":"auto"});
$("t").textContent=`${F[k]} (${k+1} of ${F.length})`;$("s").value=k;return true}
function stop(){cancelAnimationFrame(timer);timer=0;$("play").textContent="Play"}
function tick(now){if(k>=F.length-1)return stop();for(let i=1;i<=AHEAD&&k+i<F.length;i++)sides(k+i);
if(now-clock>=1000/FPS&&sides(k+1).every(i=>i.ok)){clock=now-clock>2000/FPS?now:clock+1000/FPS;k++;draw()}timer=requestAnimationFrame(tick)}
function play(){if(timer)return stop();if(k>=F.length-1)k=0;clock=performance.now();$("play").textContent="Pause";timer=requestAnimationFrame(tick)}
const go=d=>{stop();k=(k+d+F.length)%F.length;draw()};
$("play").onclick=play;$("p").onclick=()=>go(-1);$("n").onclick=()=>go(1);$("s").oninput=()=>{stop();k=+$("s").value;draw()};
$("L").onchange=$("R").onchange=e=>{e.target.blur();draw()};
onkeydown=e=>{if(e.target.id=="s")return;if(e.key=="ArrowLeft")go(-1);if(e.key=="ArrowRight")go(1);if(e.key==" "){e.preventDefault();e.target.blur&&e.target.blur();play()}};
const mv=e=>{const r=$("v").getBoundingClientRect();x=Math.min(1,Math.max(0,(e.clientX-r.left)/r.width));cut()};
$("v").onpointerdown=e=>{$("v").setPointerCapture(e.pointerId);mv(e)};$("v").onpointermove=e=>{if(e.buttons)mv(e)};cut();draw();
</script></html>
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--fps", type=float, default=15)
    ap.add_argument("versions", nargs="+", metavar="NAME=FOLDER")
    args = ap.parse_args()
    versions, common = [], None
    for item in args.versions:
        name, eq, folder = item.partition("=")
        if not eq or not Path(folder).is_dir():
            ap.error(f"not NAME=FOLDER: {item}")
        files = {p.relative_to(folder).with_suffix("").as_posix(): p.suffix for p in Path(folder).rglob("*")
                 if p.suffix.lower() in (".png", ".jpg")}
        common = set(files) if common is None else common & set(files)
        suffixes = set(files.values())
        if len(suffixes) > 1:
            ap.error(f"{folder} mixes PNG and JPEG frames")
        versions.append([name, quote(Path(os.path.relpath(folder, args.out.resolve().parent)).as_posix()),
                         not versions, *suffixes])
    if len(versions) < 2 or not common:
        ap.error("needs two versions with frames in common")
    data = {"@VERSIONS@": versions, "@FRAMES@": sorted(common), "@FPS@": args.fps}
    page = PAGE
    for key, value in data.items():
        page = page.replace(key, json.dumps(value).replace("<", "\\u003c"))
    args.out.write_text(page, encoding="utf-8")
    print(f"{args.out}: {len(common)} frames, {len(versions)} versions")


if __name__ == "__main__":
    main()
