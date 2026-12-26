"""Fetch missing official inputs only. Never overwrite an existing runtime or sample."""
from pathlib import Path
from tempfile import TemporaryDirectory
import json
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]
REPO = "https://github.com/EsotericSoftware/spine-runtimes.git"


def fetch(folder):
    def git(*args):
        subprocess.run(["git", "-C", folder, "-c", "http.version=HTTP/1.1", *args], check=True)

    ready = False
    manifest = Path(__file__).with_name("spine-snapshots.txt")
    for row in manifest.read_text("ascii").splitlines():
        line, commit = row.split()
        module = "spine-c" if line in ("3.5", "3.6") else "spine-cpp"
        runtime = ROOT / "SpineOfficialRuntime" / line / module
        sample = ROOT / "SpineSampleProject" / line / "spineboy__export"
        blend = ROOT / "SpineSampleProject" / line / "blend__fixtures"
        fetch_blend = line == "5.0" and not blend.exists()
        if not runtime.exists() or not sample.exists() or fetch_blend:
            if not ready:
                git("init", "-q")
                git("remote", "add", "origin", REPO)
                git("sparse-checkout", "set", "spine-c/spine-c", "spine-cpp/spine-cpp",
                    "spine-cpp/include", "spine-cpp/src", "examples/spineboy/export", "tests/fixtures/blend")
                ready = True
            git("fetch", "--depth=1", "--filter=blob:none", "origin", commit)
            git("checkout", "--quiet", "--detach", commit)
            if not runtime.exists():
                shutil.copytree(folder / module, runtime)
            if not sample.exists():
                shutil.copytree(folder / "examples/spineboy/export", sample)
            if fetch_blend:
                blend.mkdir(parents=True)
                for name in ("blend-modes.json", "blend-modes.skel"):
                    shutil.copy2(folder / "tests/fixtures/blend" / name, blend / name)
        source = runtime / module if (runtime / module).is_dir() else runtime
        for path in (runtime / "LICENSE", source / "include/spine/spine.h", source / "src/spine",
                     sample / "spineboy.atlas", sample / "spineboy.png"):
            if not path.exists():
                raise FileNotFoundError(path)
        files = list(sample.glob("spineboy*.json"))
        if not files:
            raise FileNotFoundError(sample / "spineboy*.json")
        for path in files:
            tag = json.loads(path.read_text("utf-8-sig"))["skeleton"]["spine"]
            if not tag.startswith(line + ".") or not path.with_suffix(".skel").is_file():
                raise ValueError(f"Unexpected export {path} ({tag})")
        print(f"{line}  {module}  {len(files)} JSON/SKEL pairs")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="spineae-") as temp:
        fetch(Path(temp))
