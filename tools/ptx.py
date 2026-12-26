"""Compile the shared sample program offline. Only PTX goes into the plug-in."""
import ctypes as c
import os
import sys
from pathlib import Path

dll, root, output = map(Path, sys.argv[1:])
with os.add_dll_directory(str(dll.parent)):
    builtins = c.WinDLL(str(next(dll.parent.glob("nvrtc-builtins64_12*.dll"))))
    nvrtc = c.WinDLL(str(dll))
    nvrtc.nvrtcGetErrorString.restype = c.c_char_p

    def check(code):
        if code:
            raise RuntimeError(nvrtc.nvrtcGetErrorString(code).decode())

    def strings(items):
        return (c.c_char_p*len(items))(*items)

    def fetch(fn):
        size = c.c_size_t()
        check(getattr(nvrtc, fn+"Size")(program, c.byref(size)))
        buf = c.create_string_buffer(size.value)
        check(getattr(nvrtc, fn)(program, buf))
        return buf.raw

    program = c.c_void_p()
    render = root/"src/render"
    names = [b"sae/primitives.h", b"pixel.h", b"blend.h"]
    contents = [(root/"include/sae/primitives.h").read_bytes(), (render/"pixel.h").read_bytes(), (render/"blend.h").read_bytes()]
    check(nvrtc.nvrtcCreateProgram(c.byref(program), (render/"cuda/kernel.cu").read_bytes(), b"kernel.cu",
                                   len(names), strings(contents), strings(names)))
    try:
        options = [b"--std=c++17", b"--gpu-architecture=compute_75", b"--fmad=false"]
        error = nvrtc.nvrtcCompileProgram(program, len(options), strings(options))
        if error:
            print(fetch("nvrtcGetProgramLog").decode(errors="replace"))
            check(error)
        ptx = fetch("nvrtcGetPTX")
        with output.open("w", encoding="ascii", newline="\n") as f:
            f.write("static constexpr unsigned char ptx[] = {\n")
            for i in range(0, len(ptx), 32):
                f.write(",".join(map(str, ptx[i:i+32]))+",\n")
            f.write("};\n")
    finally:
        nvrtc.nvrtcDestroyProgram(c.byref(program))
