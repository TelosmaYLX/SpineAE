"""Run with spinecheck and at least two distinct single-skeleton projects with images/."""
from pathlib import Path
from time import perf_counter
import json
import shutil
import subprocess
import sys
import tempfile
import zlib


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


# Two-bone rigs saved from synthetic inputs, with relative image paths.
fixtures = Path(__file__).with_suffix("")
versions = ["3.7.94", "3.8.99", "4.0.64", "4.1.24", "4.2.43", "4.3.26"]
bundled = len(sys.argv) == 2
if bundled:
    pair = fixtures / "multi" / "pair.spine"
    names = json.loads(subprocess.check_output([sys.argv[1], "--skeletons", pair]))
    assert names == ["kite", "星星"]
    for name, action in zip(names, (["glide", 1.0], ["旋转", 1.5])):
        report = json.loads(subprocess.check_output([sys.argv[1], "--skeleton", name, pair]))
        assert report["skeleton"] == name and report["actions"] == [action]
        assert report["visible"] and not report["missing"]
projects = sorted(fixtures.glob("*.spine")) if bundled else [Path(arg).resolve(strict=True) for arg in sys.argv[2:]]
if len(projects) < 2:
    raise SystemExit("Usage: python tests/projects.py spinecheck.exe [first.spine second.spine ...]")
with subprocess.Popen([sys.argv[1], "--batch", "--verify"], stdin=subprocess.PIPE,
                      stdout=subprocess.PIPE, encoding="utf8") as process:
    expected = []
    for path in projects:
        expected.append(inspect(process, path))
        if inspect(process, path) != expected[-1]:
            raise AssertionError(f"Repeated read changed: {path}")
    if bundled:
        assert [r["projectVersion"] for r in expected] == versions
        for row in expected:
            assert row["bones"] == 2 and row["triangles"] == row["slots"]*2
            assert ["slide", 1.0] in row["actions"]
        assert [round(e[2], 2) for e in expected[1]["events"]] == [0.3, 0.6]
        assert ["bounce", 2.0] in expected[3]["actions"]
        assert expected[-1]["slots"] == 2
    if expected[0] == expected[1]:
        raise AssertionError("Use two distinguishable projects for the save test")

    with tempfile.TemporaryDirectory() as tmp:
        target = Path(tmp) / "保存测试.spine"
        images = target.parent / "images"
        if bundled:
            # Keep a valid file header while breaking the compressed stream or
            # truncating the graph itself. The next valid read must still work.
            data = projects[-1].read_bytes()
            raw = zlib.decompress(data, -15)
            stream = zlib.compressobj(wbits=-15)
            short = stream.compress(raw[:len(raw)//2]) + stream.flush()
            for broken in (data[:-5], short):
                target.write_bytes(broken)
                process.stdin.write(f"{target}\n")
                process.stdin.flush()
                assert json.loads(process.stdout.readline()).get("error")
        for index in (0, -1 if bundled else 1, 0):
            source = projects[index]
            if images.exists():
                shutil.rmtree(images)
            shutil.copytree(source.parent / "images", images)
            shutil.copyfile(source, target)
            if inspect(process, target) != expected[index]:
                raise AssertionError(f"Stale or different data after saving {source}")
if process.returncode:
    raise SystemExit(process.returncode)
