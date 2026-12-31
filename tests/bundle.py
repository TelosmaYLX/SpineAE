"""Inspect the signed pair as AE will see it, without importing any build modules."""
import os
from pathlib import Path
import plistlib
import re
import struct
import subprocess
import sys

if not __debug__:
    raise SystemExit("Bundle verification requires Python assertions. Disable -O and PYTHONOPTIMIZE.")


def pipls(file):
    # Rez -useDF writes a classic big-endian resource map into the data fork.
    blob = file.read_bytes()
    data, directory = struct.unpack_from(">II", blob)
    types = directory + struct.unpack_from(">H", blob, directory + 24)[0]
    for i in range(struct.unpack_from(">H", blob, types)[0] + 1):
        tag, last, refs = struct.unpack_from(">4sHH", blob, types + 2 + 8*i)
        if tag != b"PiPL":
            continue
        for j in range(last + 1):
            number, offset = struct.unpack_from(">h2xI", blob, types + refs + 12*j)
            start = data + (offset & 0xffffff)
            size, version, count = struct.unpack_from(">III", blob, start)
            assert version == 0
            pos = start + 12
            props = {}
            for _ in range(count):
                vendor, key, index, length = struct.unpack_from(">4s4sII", blob, pos)
                assert vendor == b"8BIM" and index == 0 and key not in props
                pos += 16
                props[key] = blob[pos:pos+length]
                pos += (length + 3) & ~3
            assert pos == start + 4 + size
            yield number, props


def dependencies(path, arch, core):
    subprocess.run(["xcrun", "lipo", path, "-verify_arch", arch], check=True)
    output = subprocess.check_output(["xcrun", "otool", "-L", path], text=True)
    libs = [line.strip().split(" (compatibility version")[0] for line in output.splitlines()[1:]]
    for lib in libs:
        assert lib == "@rpath/" + core.name or lib.startswith(("/usr/lib/", "/System/Library/")), lib
    return libs


def check_metal(core, expected_library):
    # Verify the exact build output even on runners without a Metal device.
    library = Path(expected_library).read_bytes()
    assert library.startswith(b"MTLB") and library in core.read_bytes(), "Missing compiled Metal library"
    for entry in (b"spineRasterPlain", b"spineRasterGrouped"):
        assert entry in library, entry


def effect_settings(header, metal):
    # Select the same conditional definitions as the effect and its Rez input.
    command = ["xcrun", "--sdk", "macosx", "clang", "-dM", "-E", "-x", "c"]
    if metal:
        command.append("-DSAE_GPU_ENABLED=1")
    output = subprocess.check_output([*command, header], text=True)
    defines = dict(re.findall(r"^#define (SAE_\w+) (\S+)", output, re.MULTILINE))
    names = ("SAE_VERSION_NUMBER", "SAE_AE_OUT", "SAE_VIEW_OUT", "SAE_AE_OUT2")
    values = {name: int(defines[name], 0) for name in names}
    # PF_OutFlag2_SUPPORTS_GPU_RENDER_F32 in AE_Effect.h
    assert bool(values["SAE_AE_OUT2"] & (1 << 25)) == metal
    return values


def check(package, version, arch, version_header, metal_config, config):
    library = metal_config.read_text(encoding="utf-8").strip()
    settings = effect_settings(version_header, bool(library))
    core = package / "SpineAE.plugin/Contents/Frameworks/libSpineAECore.dylib"
    if config == "Release":
        # Include local definitions so an accidentally unstripped core fails CI.
        symbols = subprocess.check_output(["xcrun", "nm", "-U", "-j", core], text=True).splitlines()
        assert sorted(symbols) == ["_saeDispatch", "_saeStart"], (len(symbols), symbols[:5])
    metal = any("/Metal.framework/" in lib for lib in dependencies(core, arch, core))
    assert metal == bool(library), "Metal linkage differs from the build settings"
    if metal:
        check_metal(core, library)
    code = {"arm64": b"ma64", "x86_64": b"mi64"}[arch]
    for name, kind, entries in (
        ("SpineAEConsole", "AEgx", {16000: ("EntryPointFunc", None)}),
        ("SpineAE", "eFKT", {16001: ("EffectMain", "SpineAE"), 16002: ("ViewMain", "SpineAE View")}),
    ):
        bundle = package / (name + ".plugin")
        contents = bundle / "Contents"
        subprocess.run(["codesign", "--verify", "--deep", "--strict", bundle], check=True)
        info = plistlib.loads((contents / "Info.plist").read_bytes())
        assert info["CFBundleExecutable"] == name and info["CFBundleVersion"] == version
        assert info["CFBundleShortVersionString"] == version
        assert info["CFBundlePackageType"] == kind and info["CFBundleSignature"] == "FXTC"
        assert (contents / "PkgInfo").read_bytes() == (kind + "FXTC").encode()
        resources = dict(pipls(contents / "Resources" / (name + ".rsrc")))
        assert resources.keys() == entries.keys(), resources.keys()
        for number, (symbol, match) in entries.items():
            props = resources[number]
            assert props[b"kind"] == kind.encode()
            assert props[code] == bytes([len(symbol)]) + symbol.encode()
            if match:
                assert props[b"eMNA"] == bytes([len(match)]) + match.encode()
                flags = "SAE_VIEW_OUT" if symbol == "ViewMain" else "SAE_AE_OUT"
                for key, macro in ((b"eVER", "SAE_VERSION_NUMBER"), (b"eGLO", flags), (b"eGL2", "SAE_AE_OUT2")):
                    value, = struct.unpack(">I", props[key])
                    assert value == settings[macro], (match, key, hex(value), hex(settings[macro]))
        binary = contents / "MacOS" / name
        assert os.access(binary, os.X_OK), binary
        assert "@rpath/" + core.name in dependencies(binary, arch, core)


if __name__ == "__main__":
    check(Path(sys.argv[1]), sys.argv[2], sys.argv[3], Path(sys.argv[4]), Path(sys.argv[5]), sys.argv[6])
