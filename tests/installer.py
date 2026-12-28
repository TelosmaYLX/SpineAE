"""Exercise the command-line installer against disposable After Effects folders."""
from pathlib import Path
import ctypes
import os
import shutil
import subprocess
import tempfile

DIST = Path(__file__).resolve().parents[1] / "dist"
ADMIN = bool(ctypes.windll.shell32.IsUserAnAdmin())


def host(parent, name):
    folder = parent / name / "Support Files"
    folder.mkdir(parents=True)
    (folder / "AfterFX.exe").touch()
    return folder / "Plug-ins/SpineAE.aex"


with tempfile.TemporaryDirectory(prefix="SpineAE [安装] & test ") as temp:
    root = Path(temp)
    # The public launcher must be self-contained, with no code inlined by the local build.
    launcher = DIST / "Install.cmd"
    assert launcher.read_bytes().splitlines() == (DIST.parent / "tools/Install.cmd").read_bytes().splitlines()
    shutil.copyfile(launcher, root / "Install.cmd")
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
    assert b"Adobe After Effects 2099\\Support Files\\Plug-ins" in listing, listing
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
        run("2099", success=False)  # A locked file still blocks an identical reinstall.
        assert locked.read() == b"new"
    original = first.stat().st_ino
    run("2099")
    assert first.stat().st_ino != original and first.read_bytes() == b"new"

    beta = host(adobe, "Adobe After Effects 2099 Beta")
    run("2099", success=False)
    assert not beta.exists()
    run(beta.parents[2])
    assert beta.read_bytes() == b"new"
    source.unlink()
    run(beta.parents[1], success=False)
    assert beta.read_bytes() == b"new"

    # Simulate denied writes and canceled consent in the disposable CMD without opening UAC.
    source.write_bytes(b"replacement")
    script = root / "Install.cmd"
    stub = script.read_bytes()
    launch = b"$child = [Diagnostics.Process]::Start($request)"
    assert stub.count(launch) == 1
    stub = stub.replace(b"Install-SpineAE $folder $destination $hash", b"throw [UnauthorizedAccessException]::new()")
    stub = stub.replace(launch, b"""
            if (!$request.UseShellExecute -or $request.Verb -ne 'runas' -or
                $request.WorkingDirectory -ne $base -or $request.FileName -ne $env:SPINEAE_SETUP -or
                $request.Arguments -ne ('"{0}"' -f $env:SPINEAE_TARGET)) { throw 'Invalid elevation request' }
            throw [ComponentModel.Win32Exception]::new(1223)
    """)
    script.write_bytes(stub)
    canceled = subprocess.run([os.environ["COMSPEC"], "/d", "/c", r"..\Install.cmd", beta.parents[1]],
                              cwd=adobe, capture_output=True, timeout=20)
    # An already elevated shell reports the original permission error without asking again.
    assert canceled.returncode == (1 if ADMIN else 1223), canceled
    assert beta.read_bytes() == b"new"
