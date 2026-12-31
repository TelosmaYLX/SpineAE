"""Create a direct-install ZIP from the signed bundles of one native build."""
from pathlib import Path
import sys
from zipfile import ZIP_DEFLATED, ZipFile


def notices(paths):
    groups = {}
    for path in paths:
        # These ports only provide CMake build helpers. Neither is shipped.
        if path.stem in {"vcpkg-cmake", "vcpkg-cmake-config"}:
            continue
        text = path.read_bytes()
        if not text.strip():
            raise ValueError(f"Empty notice: {path.name}")
        groups.setdefault(text, []).append(path.stem)
    if not groups:
        raise ValueError("Missing license manifest entries")
    # Group only byte-identical notices. Preserve all component and version names.
    return b"\n\n".join(b"=== " + ", ".join(names).encode() + b" ===\n" + text
                        for text, names in groups.items())


def payload(root):
    # Keep build leftovers, debug files and Finder metadata out of the ZIP.
    for name in ("SpineAE", "SpineAEConsole"):
        contents = root / f"{name}.plugin" / "Contents"
        for file in ("Info.plist", "PkgInfo", "_CodeSignature/CodeResources",
                     f"MacOS/{name}", f"Resources/{name}.rsrc"):
            yield contents / file
    yield root / "SpineAE.plugin/Contents/Frameworks/libSpineAECore.dylib"


def pack(output, root, licenses, version, label, arch):
    instructions = f"""SpineAE {version} · macOS 14+ · {label.replace('-', ' ')} ({arch})

1. 保存工程并退出 After Effects。
2. 将整个 SpineAE 文件夹复制到 AE 安装目录的 Plug-ins 文件夹。升级时替换旧文件夹。
3. 重启 AE，在「窗口 → SpineAE」打开控制台。

两个 .plugin 需要放在一起。此版本使用临时签名，未经 Apple 公证。
启用 Metal 时，在「项目设置 → 视频渲染和效果」选择「Mercury GPU 加速 (Metal)」。

1. Save your project and quit After Effects.
2. Copy the entire SpineAE folder to Plug-ins in your AE installation. Replace the old folder when updating.
3. Restart AE and open Window → SpineAE.

Keep both .plugin bundles together. This build is signed ad hoc and has not been notarized by Apple.
To enable Metal, choose Mercury GPU Acceleration (Metal) under Project Settings → Video Rendering and Effects.
"""
    with ZipFile(output, "x", compression=ZIP_DEFLATED, compresslevel=9) as archive:
        for path in payload(root):
            if path.is_symlink() or not path.is_file():
                raise ValueError(f"Expected a regular file: {path}")
            # ZipFile.write preserves the native executable bits on macOS.
            archive.write(path, path.relative_to(root.parent))
        archive.writestr("Install.txt", instructions)
        archive.writestr("LICENSE.txt", notices(licenses))


if __name__ == "__main__":
    manifest = Path("build-mac/mac-licenses.txt").read_text(encoding="utf-8")
    pack(sys.argv[1], Path("dist/SpineAE"), map(Path, manifest.splitlines()), *sys.argv[2:])
