"""Run with spinecheck and at least two distinct single-skeleton projects with images/."""
from pathlib import Path
from time import perf_counter
import json
import shutil
import subprocess
import sys
import tempfile


def inspect(process, path):
    start = perf_counter()
    process.stdin.write(f"{path}\n")
    process.stdin.flush()
    row = process.stdout.readline()
    if not row:
        raise RuntimeError(f"spinecheck exited while reading {path}")
    report = json.loads(row)
    if (report.get("error") or report["format"] != "project" or not report["projectVersion"]
            or not report["bones"] or not report["visible"] or report["missing"] or not report["actions"]):
        raise AssertionError(report)
    print(f"{(perf_counter()-start)*1000:.1f} ms  {report['projectVersion']}  {path}", flush=True)
    del report["path"]
    return report


if len(sys.argv) < 4:
    raise SystemExit("Usage: python tests/projects.py spinecheck.exe first.spine second.spine [...]")
projects = [Path(arg).resolve(strict=True) for arg in sys.argv[2:]]
with subprocess.Popen([sys.argv[1], "--batch", "--verify"], stdin=subprocess.PIPE,
                      stdout=subprocess.PIPE, encoding="utf8") as process:
    expected = []
    for path in projects:
        expected.append(inspect(process, path))
        if inspect(process, path) != expected[-1]:
            raise AssertionError(f"Repeated read changed: {path}")
    if expected[0] == expected[1]:
        raise AssertionError("Use two distinguishable projects for the save test")

    with tempfile.TemporaryDirectory() as tmp:
        target = Path(tmp) / "保存测试.spine"
        images = target.parent / "images"
        for index in (0, 1, 0):
            source = projects[index]
            if images.exists():
                shutil.rmtree(images)
            shutil.copytree(source.parent / "images", images)
            shutil.copyfile(source, target)
            if inspect(process, target) != expected[index]:
                raise AssertionError(f"Stale or different data after saving {source}")
if process.returncode:
    raise SystemExit(process.returncode)
