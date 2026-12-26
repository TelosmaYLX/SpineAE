"""Optional reference test. No network. Requires esbuild, Chromium, Playwright, Pillow and NumPy."""
import argparse
import base64
import json
import shutil
from pathlib import Path
import subprocess
import tempfile

import numpy as np
from PIL import Image
from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[1]
CASES = [
    ("3.8/spineboy__export/spineboy-pro.json", "run", .35),
    ("3.8/spineboy__export/spineboy-pro.json", "shoot", .35),
    ("4.2/spineboy__export/spineboy-pro.json", "run", .35),
    ("4.2/spineboy__export/spineboy-pro.json", "shoot", .35),
]


def compare(page, tmp, path, action, time, paired_pma=False):
    file = ROOT/"SpineSampleProject"/path
    if paired_pma:
        tag = f"{file.stem}_{action}_{'42' if path.startswith('4.2') else '38'}"
        folder = tmp / tag
        folder.mkdir()
        shutil.copyfile(file, folder/file.name)
        for f in file.parent.glob("*-pma.*"):
            shutil.copyfile(f, folder/f.name)
        file = folder/file.name
    exe = ROOT/"build/bin/spinecheck.exe"
    metadata = json.loads(subprocess.check_output([exe, file]))
    atlas = file.with_name(metadata["atlas"]).read_text("utf-8-sig")
    w, h = 640, 480
    png = tmp/"cpu.png"
    output = subprocess.check_output([exe, "render", file, png, str(time), action, str(w), str(h), "1"]).decode()
    matrix = [float(x) for x in output.splitlines()[0].split()[1:]]
    pages = {f.name: base64.b64encode(f.read_bytes()).decode() for f in file.parent.glob("*.png") if f.name in atlas}
    args = dict(data=json.loads(file.read_bytes()), atlas=atlas, pages=pages, w=w, h=h, matrix=matrix[:3],
                pma=bool(matrix[3]), action=action, time=time, modern=path.startswith("4.2"))
    result = page.evaluate((ROOT / "tests/reference.js").read_text(encoding="utf8"), args)
    reference = np.frombuffer(base64.b64decode(result), np.uint8).reshape(h, w, 4)[::-1].astype(float)
    native = np.asarray(Image.open(png)).astype(float)
    native[:, :, :3] *= native[:, :, 3:4]/255
    active = np.maximum(native[:, :, 3], reference[:, :, 3]) > 0
    if not active.any() or not reference[:, :, 3].any():
        raise ValueError(f"{path} has no visible pixels")
    delta = np.abs(native[active]-reference[active])
    metrics = dict(file=file.name, pma=bool(matrix[3]), pixels=int(active.sum()), rgb_mae=round(delta[:, :3].mean().item(), 4),
                   alpha_mae=round(delta[:, 3].mean().item(), 4),
                   rgb_over_10=round((delta[:, :3].max(axis=1) > 10).mean().item(), 5))
    print(metrics, flush=True)
    return metrics


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--esbuild", default="esbuild")
    args = parser.parse_args()
    archive = ROOT/"SpineOfficialRuntime"
    modern = archive/"4.2/spine-ts"
    with tempfile.TemporaryDirectory() as scratch, sync_playwright() as pw:
        tmp = Path(scratch)
        bundle = tmp/"spine42.js"
        subprocess.run([args.esbuild, modern/"spine-webgl/src/index.ts", "--bundle", "--global-name=spine42",
                        "--alias:@esotericsoftware/spine-core="+str(modern/"spine-core/src/index.ts"),
                        "--outfile="+str(bundle)], check=True)
        browser = pw.chromium.launch(channel="chrome", headless=True, args=["--enable-unsafe-swiftshader"])
        page = browser.new_page()
        page.add_script_tag(path=archive/"3.8/spine-ts/build/spine-webgl.js")
        page.add_script_tag(path=bundle)
        rows = [compare(page, tmp, *case) for case in CASES]
        rows.extend(compare(page, tmp, *case, paired_pma=True) for case in CASES)
        browser.close()
    report = ROOT/"build/reports/webgl.json"
    report.parent.mkdir(parents=True, exist_ok=True)
    report.write_text(json.dumps(rows, ensure_ascii=False, indent=2), encoding="utf8")


if __name__ == "__main__":
    main()
