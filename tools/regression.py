"""Scan only runtime candidates. One result per content hash, with separate phase counts."""
import argparse
from collections import Counter
import concurrent.futures as futures
import hashlib
import json
from pathlib import Path
import re
import subprocess
import time

ROOT = Path(__file__).resolve().parents[1]


def collect(folder):
    files = []
    for version in ("3.8", "4.2"):
        for file in (folder / version).glob("*/*"):
            if file.is_file() and re.search(r"\.(json|skel)(?:\.(?:bytes|skel|txt))?$", file.name, re.I):
                files.append(file)
    groups = {}
    for path in sorted(files):
        key = hashlib.sha256(path.read_bytes()).hexdigest()
        groups.setdefault(key, []).append(path)
    return groups


def worker(exe, group, verify):
    proc = None
    try:
        for key, files in group:
            if proc is None:
                proc = subprocess.Popen([exe, "--batch"] + (["--verify"] if verify else []), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        encoding="utf8", creationflags=subprocess.CREATE_NO_WINDOW)
            proc.stdin.write(str(files[0]) + "\n")
            proc.stdin.flush()
            line = proc.stdout.readline()
            if line:
                result = json.loads(line)
            else:
                result = {"path": str(files[0]), "crash": proc.wait()}
                proc = None
            yield dict(result, sha256=key, copies=len(files))
    finally:
        if proc is not None:
            proc.stdin.close()
            proc.wait()


def summary(rows):
    return dict(total=len(rows), identified=sum("version" in r for r in rows),
                parsed=sum("bones" in r for r in rows),
                complete=sum("bones" in r and not r["missing"] for r in rows),
                sampled=sum("draws" in r for r in rows),
                consistent=sum("visible" in r for r in rows), visible=sum(r.get("visible", False) for r in rows),
                crashes=sum("crash" in r for r in rows),
                errors=dict(Counter(r["error"] for r in rows if "error" in r)))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, default=ROOT / "SpineSampleProject")
    parser.add_argument("--exe", type=Path, default=ROOT / "build/bin/spinecheck.exe")
    parser.add_argument("--output", type=Path, default=ROOT / "build/reports/corpus.jsonl")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--verify", action="store_true")
    args = parser.parse_args()
    groups = list(collect(args.root).items())
    print("files", sum(len(files) for _, files in groups), "unique", len(groups), flush=True)
    start = time.monotonic()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with futures.ThreadPoolExecutor(max_workers=args.jobs) as pool, args.output.open("w", encoding="utf8") as output:
        jobs = [pool.submit(list, worker(args.exe, groups[i::args.jobs],args.verify)) for i in range(args.jobs)]
        rows = []
        for job in futures.as_completed(jobs):
            rows.extend(job.result())
        for row in sorted(rows, key=lambda r: r["path"]):
            output.write(json.dumps(row, ensure_ascii=False) + "\n")
    print(summary(rows))
    print("seconds", round(time.monotonic() - start, 2))
    if any("crash" in r for r in rows):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
