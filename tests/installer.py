"""Exercise the distributed launcher against disposable After Effects folders."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

DIST = Path(__file__).resolve().parents[1] / "dist"


def host(parent, name):
    folder = parent / name / "Support Files"
    folder.mkdir(parents=True)
    (folder / "AfterFX.exe").touch()
    return folder / "Plug-ins/SpineAE.aex"


with tempfile.TemporaryDirectory(prefix="SpineAE [安装] & test ") as temp:
    root = Path(temp)
    shutil.copyfile(DIST / "Install.cmd", root / "Install.cmd")
    source = root / "SpineAE.aex"
    source.write_bytes(b"new")
    adobe = root / "Adobe"
    first = host(adobe, "Adobe After Effects 2099")
    second = host(adobe, "Adobe After Effects 2098")
    stale = adobe / "Adobe After Effects 2097"
    stale.mkdir()

    def run(*args, stdin=b"", success=True):
        result = subprocess.run([os.environ["COMSPEC"], "/d", "/c", r"..\Install.cmd", *args],
                                cwd=adobe, env={**os.environ, "PROGRAMW6432": temp},
                                input=stdin, capture_output=True, timeout=20)
        assert (result.returncode == 0) == success, result
        return result.stdout

    listing = run("-List")
    assert b"[1] Adobe After Effects 2099 " in listing and b"[2] Adobe After Effects 2098 " in listing, listing
    assert b"Adobe After Effects 2097" not in listing
    run(stdin=b"\r\n")
    run("2097", success=False)
    run(stale, success=False)
    assert not first.exists() and not second.exists()

    run(stdin=b"99\r\n2\r\n")
    assert second.read_bytes() == b"new" and not first.exists()
    first.parent.mkdir()
    first.write_bytes(b"old")
    with first.open("rb") as locked:
        run("2099", success=False)
        assert locked.read() == b"old"
    run("2099")
    assert first.read_bytes() == b"new" and not list(root.rglob("*.tmp"))
    with first.open("rb") as locked:
        run("2099")  # An identical file must not be replaced.
        assert locked.read() == b"new"

    beta = host(adobe, "Adobe After Effects 2099 Beta")
    run("2099", success=False)
    assert not beta.exists()
    run(beta.parents[2])
    assert beta.read_bytes() == b"new"
    source.unlink()
    run(beta.parents[1], success=False)
    assert beta.read_bytes() == b"new"
