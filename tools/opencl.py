"""Bundle the shared shader sources for compilation by the selected OpenCL device."""
from pathlib import Path
import re
import sys

root, output = map(Path, sys.argv[1:])
render = root/"src/render"


def expand(path):
    def include(match):
        name = match[1]
        for base in (path.parent, render, root/"include"):
            if (base/name).is_file():
                return expand(base/name)
        raise FileNotFoundError(name)
    source = path.read_text(encoding="utf8").replace("#pragma once", "")
    return re.sub(r'^#include "([^"]+)"', include, source, flags=re.M)


source = expand(render/"opencl/kernel.cl")
with output.open("w", encoding="utf8", newline="\n") as f:
    f.write("static constexpr char kernelSource[] =\n")
    # Keep individual raw string literals below MSVC's limit.
    for i in range(0, len(source), 8192):
        f.write('R"CLC(' + source[i:i+8192] + ')CLC"\n')
    f.write(";\n")
