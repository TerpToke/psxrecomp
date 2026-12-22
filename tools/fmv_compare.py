#!/usr/bin/env python3
"""Compare versions of the same movie frames by dragging across them in a browser.

    python fmv_compare.py --out compare.html Original=raw "Model A"=up/model-a

Each argument names a version and its folder. Frames are the PNG and JPEG files
with the same path in every folder (as `psxrecomp-fmv export` lays them out). The
page only links to them, so it stays where the pictures are.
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
#box{flex:1;min-height:0;display:flex;justify-content:center;align-items:center;padding:0 16px 16px}
#v{position:relative;height:100%;aspect-ratio:4/3;max-width:100%;cursor:ew-resize;touch-action:none;overflow:hidden}
#v img{position:absolute;inset:0;width:100%;height:100%;pointer-events:none;user-select:none}
#line{position:absolute;top:0;bottom:0;width:2px;background:#ffd84a;pointer-events:none}
</style>
<div id="bar"><label>Left <select id="L"></select></label><label>Right <select id="R"></select></label>
<button id="p">Previous</button><button id="n">Next</button><span id="t"></span><span>Drag across the picture to compare. Arrow keys change the frame.</span></div>
<div id="box"><div id="v"><img id="b" alt="right version"><img id="a" alt="left version"><div id="line"></div></div></div>
<script>
const V=@VERSIONS@,F=@FRAMES@;
const $=i=>document.getElementById(i);let k=0,x=.5;
for(const s of ["L","R"])V.forEach((v,i)=>$(s).add(new Option(v[0],i)));$("L").value=0;$("R").value=1;
function cut(){$("a").style.clipPath=`inset(0 ${100-x*100}% 0 0)`;$("line").style.left=x*100+"%"}
function show(){const f=F[k];for(const [i,s] of [["a","L"],["b","R"]]){const v=+$(s).value;$(i).src=`${V[v][1]}/${f}`;$(i).style.imageRendering=v?"auto":"pixelated"}
$("t").textContent=`${f} (${k+1} of ${F.length})`;cut()}
const go=d=>{k=(k+d+F.length)%F.length;show()};
$("p").onclick=()=>go(-1);$("n").onclick=()=>go(1);$("L").onchange=$("R").onchange=e=>{e.target.blur();show()};
onkeydown=e=>{if(e.key=="ArrowLeft")go(-1);if(e.key=="ArrowRight")go(1)};
const mv=e=>{const r=$("v").getBoundingClientRect();x=Math.min(1,Math.max(0,(e.clientX-r.left)/r.width));cut()};
$("v").onpointerdown=e=>{$("v").setPointerCapture(e.pointerId);mv(e)};$("v").onpointermove=e=>{if(e.buttons)mv(e)};show();
</script></html>
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("versions", nargs="+", metavar="NAME=FOLDER")
    args = ap.parse_args()
    versions, common = [], None
    for item in args.versions:
        name, eq, folder = item.partition("=")
        if not eq or not Path(folder).is_dir():
            ap.error(f"not NAME=FOLDER: {item}")
        files = {p.relative_to(folder).as_posix() for p in Path(folder).rglob("*")
                 if p.suffix.lower() in (".png", ".jpg")}
        common = files if common is None else common & files
        versions.append([name, quote(Path(os.path.relpath(folder, args.out.resolve().parent)).as_posix())])
    if len(versions) < 2 or not common:
        ap.error("needs two versions with frames in common")
    data = {"@VERSIONS@": versions, "@FRAMES@": sorted(common)}
    page = PAGE
    for key, value in data.items():
        page = page.replace(key, json.dumps(value).replace("<", "\\u003c"))
    args.out.write_text(page, encoding="utf-8")
    print(f"{args.out}: {len(common)} frames, {len(versions)} versions")


if __name__ == "__main__":
    main()
