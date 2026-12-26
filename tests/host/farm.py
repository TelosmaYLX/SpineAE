"""Render the same saved comp twice in fresh render-only processes."""
from private import ROOT, BUILD, private, deploy, relocated
from contextlib import nullcontext
from pathlib import Path
from PIL import Image
import argparse
import hashlib
import subprocess
import time
import json
import re

def render(host, project, output, start, end, template, mfr, comp):
    if output.resolve()!=output or BUILD/"reports" not in output.parents:
        raise ValueError("Invalid QA output")
    output.mkdir(parents=True, exist_ok=True)
    for file in output.glob("frame_*.png"):
        file.unlink()
    command = ["pwsh.exe", "-NoProfile", "-NonInteractive", "-File", ROOT/"tools/SpineRender.ps1",
               "-Renderer", host/"aerender.exe", "-Project", project, "-comp", comp,
               "-s", str(start), "-e", str(end), "-OMtemplate", template,
               "-output", output/"frame_[#####].png", "-mfr", "ON" if mfr else "OFF", "90" if mfr else "100"]
    options = subprocess.STARTUPINFO()
    options.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    options.wShowWindow = 0
    clock = time.perf_counter()
    with (output/"render.log").open("wb") as log:
        p = subprocess.Popen(command, cwd=host, startupinfo=options, stdout=log, stderr=subprocess.STDOUT)
        print(output.name, "pid", p.pid, flush=True)
        code = p.wait(timeout=600)
    elapsed = time.perf_counter()-clock
    frames = sorted(output.glob("frame_*.png"))
    print("return", code, "time", round(elapsed,2), "frames", len(frames), flush=True)
    if code or len(frames) != end-start+1:
        raise RuntimeError(f"Check {output/'render.log'}")
    fingerprints = []
    for frame in frames:
        with Image.open(frame) as image:
            image = image.convert("RGBA")
            if not image.getbbox():
                raise RuntimeError(f"Empty frame {frame}")
            fingerprints.append(hashlib.sha256(image.tobytes()).hexdigest())
    if len(set(fingerprints)) < 2:
        raise RuntimeError("No motion")
    return dict(seconds=elapsed,frames=fingerprints)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("year", type=int, choices=range(2022,2028))
    p.add_argument("--adobe", type=Path)
    p.add_argument("--template", default="PNG序列", help="Local PNG sequence output module")
    p.add_argument("--start", type=int, default=2)
    p.add_argument("--end", type=int, default=50)
    p.add_argument("--project", type=Path)
    p.add_argument("--name", default="farm")
    p.add_argument("--comp", default="QA")
    p.add_argument("--relocate", action="store_true", help="Move the smoke test fixture with the project")
    a = p.parse_args()
    if not re.fullmatch(r"[a-zA-Z0-9_-]+", a.name) or a.start >= a.end:
        p.error("Invalid test name or frame range")
    folder = private(a.year, a.adobe)
    deploy(folder)
    base = BUILD/"reports"/f"ae{a.year}"
    project = (a.project or base/"check.aep").resolve(strict=True)
    out = base/a.name
    if a.relocate and (a.name=="farm" or project!=base/"check.aep"):
        p.error("Relocate only the original smoke fixture to a separate output")
    with relocated(base,out) if a.relocate else nullcontext(project) as project:
        serial = render(folder,project,out/"serial",a.start,a.end,a.template,False,a.comp)
        parallel = render(folder,project,out/"parallel",a.start,a.end,a.template,True,a.comp)
    mismatch = [a.start+i for i,(x,y) in enumerate(zip(serial["frames"],parallel["frames"])) if x!=y]
    data = dict(serial=serial,parallel=parallel,different=mismatch,comp=a.comp,
                start=a.start,end=a.end,relocated=a.relocate,template=a.template)
    if a.relocate:
        expected = json.loads((base/"farm/comparison.json").read_text())
        if expected["serial"]["frames"]!=serial["frames"]:
            raise RuntimeError("The relocated project rendered differently")
    (out/"comparison.json").write_text(json.dumps(data,indent=2))
    if mismatch:
        raise RuntimeError(f"Different frames: {mismatch}")
    print("PASS",len(serial["frames"]),"frame pairs")


if __name__ == "__main__":
    main()
