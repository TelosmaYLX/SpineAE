"""Build the resource with Adobe's PiPLtool without changing files in the SDK."""
from pathlib import Path
import subprocess
import sys

cl, sdk, source, output = map(Path, sys.argv[1:5])
flags = ["/DSAE_CUDA_ENABLED"] if sys.argv[5] == "1" else []
rr, rrc = output.with_suffix(".rr"), output.with_suffix(".rrc")
with rr.open("wb") as stream:
    subprocess.run([cl, "/nologo", "/EP", "/TC", *flags, "/I", sdk/"Headers", "/I", output.parent, source], stdout=stream, check=True)
# PiPLtool splits even quoted absolute paths at spaces.
subprocess.run([sdk/"Resources/PiPLtool.exe", rr.name, rrc.name], cwd=output.parent, check=True)
with output.open("wb") as stream:
    subprocess.run([cl, "/nologo", "/EP", "/TC", "/DMSWindows", rrc], stdout=stream, check=True)
rr.unlink()
rrc.unlink()
