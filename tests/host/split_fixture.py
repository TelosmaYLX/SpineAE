"""Build a reproducible 60-slot playback input from the read-only 4.2 sample."""
import json
from pathlib import Path


def main():
    root = Path(__file__).resolve().parents[2]
    source = root / "SpineSampleProject/4.2/spineboy__export"
    target = root / "build/review60"
    rig = json.loads((source / "spineboy-pro.json").read_bytes())
    skin = rig["skins"][0]["attachments"]
    slots = rig["slots"]
    assert len(slots) == 52
    # Append visible region attachments. Preserve the original draw order,
    # mesh topology, animations and atlas. No extra texture allocation.
    for slot in slots.copy():
        entries = skin.get(slot["name"], {})
        attachment = entries.get(slot.get("attachment"))
        if attachment is None or attachment.get("type", "region") != "region":
            continue
        name = f"extra{len(slots) - 52}"
        skin[name] = entries
        slots.append(dict(slot, name=name))
        if len(slots) == 60:
            break
    assert len(slots) == 60
    target.mkdir(parents=True, exist_ok=True)
    files = {"spineboy.json": json.dumps(rig).encode("utf8")}
    for name in ("spineboy.atlas", "spineboy.png"):
        files[name] = (source / name).read_bytes()
    for name, contents in files.items():
        path = target / name
        if path.exists():
            if path.read_bytes() != contents:
                raise FileExistsError(path)
        else:
            path.write_bytes(contents)
    print(target / "spineboy.json")


if __name__ == "__main__":
    main()
