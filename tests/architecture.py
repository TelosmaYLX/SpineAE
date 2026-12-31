"""Check module dependency boundaries without a separate build tool."""
from pathlib import Path
import re

ROOT=Path(__file__).resolve().parents[1]
# Public contracts and sibling directories that each private module may import.
ALLOWED={
    "assets":{"sae/language.h","sae/assets.h","sae/parallel.h","sae/versions.inc"},
    "time":{"sae/language.h","sae/time.h"},
    "engine":{"sae/language.h","sae/engine.h","sae/geometry.h","sae/versions.inc"},
    "runtime":{"sae/language.h","sae/runtime.h"},
    "render":{"sae/language.h","sae/primitives.h","sae/parallel.h","sae/render.h","sae/gpu.h"},
    "ae/model":{"sae/language.h","sae/engine.h","sae/geometry.h","sae/render.h"},
    "ae/shared":{"model"},
    "ae/panel":{"model","shared/text.h","shared/window.h"},
    "ae/effect":{"shared","model","sae/gpu.h","sae/render.h"},
    "ae/project":{"shared","model"},
    "ae/console":{"shared","model","project","panel"},
}
HOST={"ae/shared","ae/effect","ae/project","ae/console"}
errors=[]


def violation(path,reason):
    errors.append(f"{path.relative_to(ROOT)}: {reason}")


def inspect(path,module):
    text=path.read_text(encoding="utf8")
    for dep in re.findall(r'^\s*#\s*(?:include|import)\s*[<"]([^">]+)',text,flags=re.M):
        dep=dep.replace("\\","/")
        first=dep.split("/")[0]
        if first=="spine" and module!="runtime":
            violation(path,"only the adapter can use upstream Spine")
        if dep.startswith(("AE_","AEConfig","entry.h","SPBasic")) and module not in HOST:
            violation(path,"AE SDK outside a host module")
        if dep.lower()=="windows.h" and module in {"public","ae/model","time"}:
            violation(path,"Windows type in a portable contract")
        if module=="public":
            continue
        if dep.startswith("."):
            target=(path.parent/dep).resolve()
            if not target.is_relative_to(ROOT/"src"/module):
                if not target.is_relative_to(ROOT/"src/ae"):
                    violation(path,dep)
                    continue
                dep=target.relative_to(ROOT/"src/ae").as_posix()
                first=dep.split("/")[0]
        if first in ("tests","tools") or "tests/" in dep or "tools/" in dep:
            violation(path,dep)
        if first=="sae" or "ae/"+first in ALLOWED:
            if "ae/"+first!=module and dep not in ALLOWED[module] and first not in ALLOWED[module]:
                violation(path,dep)
    if module=="ae/effect" and path.name=="picker.cpp" and re.search(r'\bPF_InvalidateRect\s*\(',text):
        violation(path,"request overlay redraw via PF_OutFlag_REFRESH_UI (AE 25 :: 101 during bone drag)")
    if module=="ae/effect" and path.name=="picker.cpp" and re.search(r"\bset_cursor\s*=",text):
        violation(path,"leave the composition cursor to AE during bone manipulation")
    if path.name!="host.cpp" and re.search(r'\bAEGP_ExecuteScript\s*\(',text):
        violation(path,"route ExtendScript through shared/host.cpp runScript so errors never trigger AE modal alerts")
    if module not in HOST and re.search(r'\b(AEGP_|PF_Cmd_|PF_InData\b)',text):
        violation(path,"AE API behind the wrong boundary")
    if module!="ae/project" and re.search(r'\bAEGP_(?:SetStreamValue|SetKeyframeValue|AddKeyframes|CreateNullInComp|ApplyEffect|StartUndoGroup)\b',text):
        violation(path,"AE write outside project operations")


for path in (ROOT/"src").rglob("*"):
    if path.suffix not in {".cpp",".mm",".h",".cu",".cl",".metal",".r"}:
        continue
    parts=path.relative_to(ROOT/"src").parts
    module="/".join(parts[:2]) if parts[0]=="ae" else parts[0]
    if module not in ALLOWED:
        violation(path,"assign module responsibility")
    else:
        inspect(path,module)
for path in (ROOT/"include/sae").glob("*.h"):
    inspect(path,"public")
if errors:
    raise SystemExit("\n".join(errors))
print("Module ownership OK")
