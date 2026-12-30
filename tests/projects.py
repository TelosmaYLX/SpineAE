"""Run with spinecheck and at least two distinct single-skeleton projects with images/."""
from pathlib import Path
from time import perf_counter
import json
import shutil
import subprocess
import sys
import tempfile
import zlib


def inspect(process, path):
    start = perf_counter()
    process.stdin.write(f"{path}\n")
    process.stdin.flush()
    row = process.stdout.readline()
    if not row:
        raise RuntimeError(f"spinecheck exited while reading {path}")
    report = json.loads(row)
    if (report.get("error") or report["format"] != "project" or not report["projectVersion"]
            or not report["bones"] or not report["visible"] or report["missing"] or not report["actions"]):
        raise AssertionError(report)
    print(f"{(perf_counter()-start)*1000:.1f} ms  {report['projectVersion']}  {path}", flush=True)
    del report["path"]
    return report


def compress(raw):
    stream = zlib.compressobj(wbits=-15)
    return stream.compress(raw) + stream.flush()


def compare(project, version, name=""):
    # Reference files are the editor's JSON exports of these synthetic projects.
    reference = fixtures / "exports" / version / ((name or project.stem) + ".json")
    args = [sys.argv[1], "--compare", project, reference]
    report = json.loads(subprocess.check_output(args + ([name] if name else [])))
    assert report["projectVersion"] == version and not report["issues"], report
    assert not report["missing"] and not report["missingExport"], report
    assert any(frame.get("visible") for frame in report["samples"]), report
    for frame in report["samples"]:
        assert frame["pose"] < 1e-4 and frame["draws"][0] == frame["draws"][1], (project, name, frame)
        assert frame.get("mae", 0) == 0, (project, name, frame)


# Two-bone rigs saved from synthetic inputs, with relative image paths.
fixtures = Path(__file__).with_suffix("")
versions = ["3.7.94", "3.8.99", "4.0.64", "4.1.24", "4.2.43", "4.3.26"]
bundled = len(sys.argv) == 2
if bundled:
    pair = fixtures / "multi" / "pair.spine"
    names = json.loads(subprocess.check_output([sys.argv[1], "--skeletons", pair]))
    assert names == ["kite", "星星"]
    for name, action in zip(names, (["glide", 1.0], ["旋转", 1.5])):
        report = json.loads(subprocess.check_output([sys.argv[1], "--skeleton", name, pair]))
        assert report["skeleton"] == name and report["actions"] == [action]
        assert report["visible"] and not report["missing"]
        compare(pair, "4.2.43", name)
        compare(pair.with_name("reverse.spine"), "4.2.43", name)
        for version in ("4.3.64-beta", "4.3.26"):
            compare(pair.with_name(version + ".spine"), version, name)
projects = sorted(fixtures.glob("*.spine")) if bundled else [Path(arg).resolve(strict=True) for arg in sys.argv[2:]]
if len(projects) < 2:
    raise SystemExit("Usage: python tests/projects.py spinecheck.exe [first.spine second.spine ...]")
with subprocess.Popen([sys.argv[1], "--batch", "--verify"], stdin=subprocess.PIPE,
                      stdout=subprocess.PIPE, encoding="utf8") as process:
    expected = []
    for path in projects:
        expected.append(inspect(process, path))
        if inspect(process, path) != expected[-1]:
            raise AssertionError(f"Repeated read changed: {path}")
    if bundled:
        assert [r["projectVersion"] for r in expected] == versions
        for project, version, row in zip(projects, versions, expected):
            compare(project, version)
            assert row["bones"] == 2 and row["triangles"] == row["slots"]*2
            assert ["slide", 1.0] in row["actions"]
        assert [round(e[2], 2) for e in expected[1]["events"]] == [0.3, 0.6]
        assert ["bounce", 2.0] in expected[3]["actions"]
        assert expected[-1]["slots"] == 2
    if expected[0] == expected[1]:
        raise AssertionError("Use two distinguishable projects for the save test")

    with tempfile.TemporaryDirectory() as tmp:
        target = Path(tmp) / "保存测试.spine"
        images = target.parent / "images"
        if bundled:
            # An image with Export unchecked must disappear from both the slot
            # and the attachment list. The 3.7 fixture contains just one region.
            rig = zlib.decompress(projects[0].read_bytes(), -15)
            region = bytes.fromhex("01 13 04 00 05 01 20 00 21 01 7e 00")
            assert rig.count(region) == 1
            disabled = rig.replace(region, region[:5] + b"\x00" + region[6:])
            target.write_bytes(compress(disabled))
            row = json.loads(subprocess.check_output([sys.argv[1], target]))
            assert row["pages"] == row["draws"] == 0 and not row["missing"] and not row["skins"], row

            # A MOV preset can occur before FPS. Include the codec name, quality,
            # audio setting, and a binary export preset with path options.
            settings = bytes.fromhex("24 26 01 02 03 01 6d 6f f6 60 01 04 1d 01 4a 50 45 c7 "
                                     "1e 82 01 21 01 4e 6f 6e e5 22 01 01 "
                                     "03 01 62 69 6e 61 72 f9 5a 01 02 04 01 61 6c ec 05 01 6f 6e e5")
            fps = bytes.fromhex("02 41 f0 00 00")
            assert rig[687:692] == fps
            preset = rig[:12] + bytes([rig[12]+1]) + rig[13:687] + settings + rig[687:]
            shutil.copytree(fixtures / "images", images)
            target.write_bytes(compress(preset))
            assert inspect(process, target) == expected[0]

            # 4.2 can save a PNG preset or a binary preset with nested texture
            # packing settings immediately before the project's frame rate.
            curve = zlib.decompress(projects[4].read_bytes(), -15)
            empty = bytes.fromhex("24 26 01 00") + fps
            assert curve.count(empty) == 1
            for entry in (
                "03 01 70 6e e7 5e 01 04 1c 01 20 3f 00 00 00 1e c8 01 21 80 04",
                "03 01 62 69 6e 61 72 f9 5a 01 02 03 64 01 02 0f 3f 66 66 66 0e 01 70 6e e7 06 01",
            ):
                settings = bytes.fromhex("24 26 01 01 " + entry) + fps
                target.write_bytes(compress(curve.replace(empty, settings)))
                assert inspect(process, target) == expected[4]

            # Schema 0 has no editor tag. One bone, one slot and one region
            # with a variable-length editor ID and a one-second rotation.
            early = bytes.fromhex(
                "00 01 05 00 0f 01 01 0b 01 08 00 02 01 01 72 69 e7 03 01 69 6d 61 67 65 f3 "
                "04 0f 01 01 0c 01 04 00 04 01 01 72 6f 6f f4 03 00 7f 82 01 "
                "05 0f 01 01 0d 01 04 00 04 01 01 62 6f 64 f9 02 08 7f 06 "
                "06 0f 01 01 0e 01 0f 00 0b 01 01 74 69 6c e5 "
                "02 40 00 00 00 03 40 40 00 00 04 3f 80 00 00 05 3f 80 00 00 06 41 70 00 00 "
                "07 00 00 00 00 08 00 09 42 00 00 00 0a 42 00 00 00 0b 00 0c 01 0d 00 7f 08 "
                "07 0f 01 01 12 01 03 00 04 01 01 73 70 69 ee 02 0f 01 01 13 01 04 00 11 "
                "01 08 02 0f 01 01 14 01 03 00 14 01 01 1a 02 0f 01 01 "
                "16 01 05 00 14 01 16 02 41 f0 00 00 03 41 20 00 00 08 01 01 "
                "03 0f 01 00 7f 02 01 00 02 41 f0 00 00 03 0a 04 00"
            )
            target.write_bytes(compress(early))
            row = inspect(process, target)
            assert row["projectVersion"] == "legacy" and row["actions"] == [["spin", 1.0]], row
            assert row["bones"] == row["slots"] == row["draws"] == 1, row

            # Slot 13 holds a signed preview frame. Frame 104 spans two bytes.
            # The following visibility flag still belongs to this slot.
            modern = zlib.decompress(projects[-1].read_bytes(), -15)
            slot = bytes.fromhex("0f 3d aa aa ab 0d 01 03 01 08")
            assert modern.count(slot) == 2
            hidden = modern.replace(slot, bytes.fromhex("0f 3d aa aa ab 0d d0 01 03 00 08"), 1)
            target.write_bytes(compress(hidden))
            ref = fixtures / "exports" / versions[-1] / "4.3-multi.json"
            args = [sys.argv[1], "--compare", target]
            mismatch = json.loads(subprocess.check_output(args + [ref]))
            assert mismatch["issues"] == ["slot visibility"], mismatch
            data = json.loads(ref.read_bytes())
            next(s for s in data["slots"] if s["name"] == "head")["visible"] = False
            reference = target.with_suffix(".json")
            reference.write_text(json.dumps(data), encoding="utf8")
            matched = json.loads(subprocess.check_output(args + [reference]))
            assert not matched["issues"] and all(s["draws"] == [1, 1] and s["mae"] == 0
                                                 for s in matched["samples"]), matched

            # The 32x32 loose PNG supersedes the old 16x16 size in the project.
            size = bytes.fromhex("0b 42 00 00 00 0c 42 00 00 00")
            assert rig.count(size) == 1
            target.write_bytes(compress(rig.replace(size, size.replace(b"\x42\x00", b"\x41\x80"))))
            ref = fixtures / "exports" / versions[0] / "3.7-anim.json"
            resized = json.loads(subprocess.check_output([sys.argv[1], "--compare", target, ref]))
            assert all(row["mae"] == 0 for row in resized["samples"]), resized

            # A copied project may still refer to a missing absolute image
            # directory. Prefer its local copy over an adjacent packed export.
            original = b"./images\xaf"
            assert rig.count(original) == 1
            moved = target.parent / "artwork"
            images.rename(moved)
            target.write_bytes(compress(rig.replace(original, b"Z:/missing-spineae-fixture/artwork\xaf")))
            atlas = target.with_name("export.atlas.txt")
            atlas.write_text("sheet.png\nsize:32,32\ntile\nbounds:0,0,32,32\n", encoding="utf8")
            shutil.copyfile(moved / "tile.png", target.with_name("sheet.png"))
            assert inspect(process, target) == expected[0]

            # An atlas is usable only when no loose images are present and
            # all required regions and pages are available.
            target.write_bytes(compress(rig))
            assert inspect(process, target) == dict(expected[0], atlas=atlas.name)
            duplicate = target.with_name("second.atlas")
            shutil.copyfile(atlas, duplicate)
            row = json.loads(subprocess.check_output([sys.argv[1], target]))
            assert not row["atlas"] and row["missing"] == ["tile"], row
            duplicate.unlink()
            target.write_bytes(compress(modern))
            row = json.loads(subprocess.check_output([sys.argv[1], target]))
            assert not row["atlas"] and set(row["missing"]) == {"tile", "ball"}, row
            with atlas.open("a", encoding="utf8") as stream:
                stream.write("ball\nbounds:0,0,32,32\n")
            images.mkdir()
            shutil.copyfile(moved / "ball.png", images / "ball.png")
            row = json.loads(subprocess.check_output([sys.argv[1], target]))
            assert not row["atlas"] and row["pages"] == 1 and row["missing"] == ["tile"], row
            target.write_bytes(compress(rig))
            target.with_name("sheet.png").unlink()
            row = json.loads(subprocess.check_output([sys.argv[1], target]))
            assert not row["atlas"] and row["missing"] == ["tile"], row

            # Keep a valid file header while breaking the compressed stream or
            # truncating the graph itself. The next valid read must still work.
            data = projects[-1].read_bytes()
            raw = zlib.decompress(data, -15)
            short = compress(raw[:len(raw)//2])
            for broken in (data[:-5], short):
                target.write_bytes(broken)
                process.stdin.write(f"{target}\n")
                process.stdin.flush()
                assert json.loads(process.stdout.readline()).get("error")
        for index in (0, -1 if bundled else 1, 0):
            source = projects[index]
            if images.exists():
                shutil.rmtree(images)
            shutil.copytree(source.parent / "images", images)
            shutil.copyfile(source, target)
            if inspect(process, target) != expected[index]:
                raise AssertionError(f"Stale or different data after saving {source}")
if process.returncode:
    raise SystemExit(process.returncode)
