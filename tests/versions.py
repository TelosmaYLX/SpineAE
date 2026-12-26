"""Verify real JSON and binary exports in a single process across all configured versions."""
from pathlib import Path
import json
import subprocess
import sys
import tempfile

exe, root, *lines = sys.argv[1:]
paths = []
with tempfile.TemporaryDirectory() as temp:
    for line in lines:
        folder = Path(root) / line / "spineboy__export"
        files = sorted(folder.glob("spineboy*.json"))
        if not files:
            raise FileNotFoundError(folder)
        for path in files:
            paths.extend((path, path.with_suffix(".skel")))
        # An intact version tag followed by a truncated body must fail without killing the host.
        tag = json.loads(files[0].read_text("utf-8-sig"))["skeleton"]["spine"].encode()
        binary = paths[-1].read_bytes()
        cut = Path(temp) / (line + ".skel")
        cut.write_bytes(binary[:binary.index(tag)+len(tag)])
        paths.append(cut)

    result = subprocess.run([exe, "--batch", "--verify"], check=True, timeout=120,
                            input="".join(f"{p}\n" for p in paths).encode(), stdout=subprocess.PIPE)
    reports = [json.loads(row) for row in result.stdout.splitlines()]
    if len(reports) != len(paths):
        raise AssertionError("Incomplete verification")
    for path, report in zip(paths, reports):
        if path.parent == Path(temp):
            if not report.get("error") or not report.get("version", "").startswith(path.stem + "."):
                raise AssertionError(report)
            continue
        if (not report.get("visible") or not report["version"].startswith(path.parents[1].name + ".")
                or not report["bones"] or not report["draws"] or not report["actions"] or report["missing"]):
            raise AssertionError(report)
        if path.suffix == ".json":
            previous = report
        else:
            for field in ("version", "bones", "slots", "skins", "draws", "triangles"):
                if previous[field] != report[field]:
                    raise AssertionError((path, field, previous[field], report[field]))
    print(f"{len(lines)} runtimes, {len(paths)-len(lines)} renders, {len(lines)} rejected truncated files")
