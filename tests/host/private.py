"""Exercise only an owned byte copy, leaving installed AE and its plug-ins untouched."""
from pathlib import Path
from contextlib import contextmanager
import argparse
import os
import shutil
import subprocess
import uuid
import time
import hashlib
import winreg

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT/"build"
COPIES = BUILD/"qa-host"


def installed(name):
    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\Adobe\After Effects") as root:
        for i in range(winreg.QueryInfoKey(root)[0]):
            with winreg.OpenKey(root, winreg.EnumKey(root, i)) as key:
                path = Path(winreg.QueryValueEx(key, "InstallPath")[0])
                if path.parent.name == name:
                    return path
    raise FileNotFoundError(f"{name} not found. Specify --adobe.")


def private(year, prefix, clean=False):
    name = ("CC " if year == 2019 else "") + str(year)
    folder = f"Adobe After Effects {name}"
    source = (prefix/folder/"Support Files" if prefix else installed(folder)).resolve(strict=True)
    target = COPIES/str(year)
    marker = target/".spineae-copy"
    if (target.resolve().parent != COPIES or COPIES.resolve() != COPIES
            or source in target.parents or not (source/"AfterFX.exe").is_file()):
        raise RuntimeError("Invalid private host path")
    if target.exists():
        if marker.read_text(encoding="utf8") != str(source):
            raise RuntimeError(f"Unrecognized copy {target}")
        if clean:
            shutil.rmtree(target)
            return
    elif clean:
        return
    else:
        target.mkdir(parents=True)
        marker.write_text(str(source), encoding="utf8")
        print("Copy", name, flush=True)
        extra_ignores = [p.strip() for p in os.getenv("SAE_QA_IGNORE_PLUGINS", "").split(";") if p.strip()]
        shutil.copytree(source, target/"Support Files", ignore=shutil.ignore_patterns(
            "SpineAE.aex", "ImporterSpine.prm", "SpineConsole.aex", "SpineQA.aex", *extra_ignores))
    folder = target/"Support Files"
    if not (folder/"AfterFX.exe").is_file():
        raise RuntimeError("Incomplete host copy, clean it before retrying")
    return folder


def deploy(folder, driver=False):
    target = folder/"Plug-ins/SpineAE-QA"
    target.mkdir(parents=True, exist_ok=True)
    for old in ("SpineConsole.aex", "runtime/SpineAE38.dll", "runtime/SpineAE42.dll"):
        (target/old).unlink(missing_ok=True)
    src=ROOT/"dist/SpineAE.aex"
    dst=target/src.name
    shutil.copy2(src,dst)
    if hashlib.sha256(src.read_bytes()).digest()!=hashlib.sha256(dst.read_bytes()).digest():
        raise RuntimeError("Host copy mismatch")
    qa = target/"SpineQA.aex"
    if driver:
        shutil.copy2(BUILD/"qa"/qa.name, qa)
    else:
        qa.unlink(missing_ok=True)


def start(folder, args, env, log):
    options = subprocess.STARTUPINFO()
    options.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    options.wShowWindow = 0
    return subprocess.Popen([folder/"AfterFX.exe", "-m", *args], cwd=folder, env=env, startupinfo=options,
                            stdout=log, stderr=subprocess.STDOUT)


@contextmanager
def relocated(base, out):
    """Only move the generated sample, ensuring resolution cannot fall back to its old path."""
    original, moved = base/"素材", out/"素材"
    if (base.parent!=BUILD/"reports" or BUILD/"reports" not in out.parents or original.resolve()!=original
            or moved.resolve()!=moved or moved.exists() or (out/"check.aep").exists()
            or not (original/"spineboy-pro.json").is_file()):
        raise ValueError("Expected a fresh private fixture")
    out.mkdir(parents=True,exist_ok=True)
    project = Path(shutil.copy2(base/"check.aep",out/"check.aep"))
    original.rename(moved)
    try:
        yield project
    finally:
        moved.rename(original)
        project.unlink()


def check_shaft(free,adaptive,travel):
    # Derive the straight part from the free capture, excluding the arrowhead.
    def columns(pixels):
        result={}
        for x,y in pixels:
            result.setdefault(x,[]).append(y)
        return [result[x] for x in sorted(result)]
    rest=columns(free)
    thickness=len(rest[0])
    length=next(i for i,ys in enumerate(rest) if len(ys)!=thickness)
    bent=columns(adaptive)[:length]
    if len(bent)!=length or max(abs(len(ys)-thickness) for ys in bent)>2:
        raise RuntimeError("The shaft pinches or stretches")
    def middle(ys):
        return (min(ys)+max(ys))/2
    center=list(map(middle,bent))
    bend=middle(rest[0])-min(center)
    step=thickness//2
    kink=max(abs(center[i-step]+center[i+step]-2*center[i]) for i in range(step,length-step))
    # A rigid or nearly stationary image would trivially pass the curvature test.
    if bend<travel/2 or kink>step/3:
        raise RuntimeError(f"Unexpected adaptive bend {bend}px or sharp corner {kink}px")
    print(f"Adaptive shaft: rise {bend}px, peak second difference {kink}px at {step}px")


def smoke(run_driver, out, scene):
    from PIL import Image
    if out.resolve()!=out or out.parent!=BUILD/"reports":
        raise ValueError("Invalid QA output")
    if scene=="multi":
        shutil.copytree(ROOT/"tests/projects/multi",out/"multi",dirs_exist_ok=True)
        shutil.copyfile(ROOT/"tests/projects/4.2-curve.spine",out/"multi/动画.SPINE")
        shutil.copyfile(ROOT/"tests/projects/images/tile.png",out/"multi/images/tile.png")
        for name in ("check.aep","multi.aep","multi_before.png","multi_switched.png","multi_undo.png","multi_open.png","multi_reordered.png"):
            (out/name).unlink(missing_ok=True)
        run_driver(out,scene)
        def frame(name):
            with Image.open(out/f"multi_{name}.png") as im:
                return im.convert("RGBA")
        def colors(im):
            pixels=im.get_flattened_data() if hasattr(im,"get_flattened_data") else im.getdata()
            kite=sum(a>200 and r<80 and g>80 and b>120 for r,g,b,a in pixels)
            star=sum(a>200 and r>200 and g>80 and b<110 for r,g,b,a in pixels)
            return kite>20,star>20
        before=frame("before")
        if colors(before)!=(True,True) or colors(frame("switched"))!=(False,True):
            raise RuntimeError("Wrong kite or star pixels after import or switch")
        for name in ("undo","open","reordered"):
            if frame(name).tobytes()!=before.tobytes():
                raise RuntimeError(f"Project rendering changed after {name}")
        return
    if scene=="control-clicks":
        if not Path(os.getenv("SAE_QA_ASSET","")).is_file():
            raise ValueError("Set SAE_QA_ASSET to a skeleton with two active bones")
        return run_driver(out,scene)
    if scene=="playback":
        import statistics
        if not Path(os.getenv("SAE_QA_ASSET","")).is_file():
            raise ValueError("Set SAE_QA_ASSET to an animated Spine skeleton")
        if os.getenv("SAE_QA_SECOND") and not Path(os.environ["SAE_QA_SECOND"]).is_file():
            raise ValueError("Set SAE_QA_SECOND to a second animated skeleton")
        count=int(os.getenv("SAE_QA_FRAMES","240"))
        fps=int(os.getenv("SAE_QA_FPS","30"))
        if not 1<=fps<=99:
            raise ValueError("Set SAE_QA_FPS between 1 and 99")
        if not 2<=count<=360:
            raise ValueError("Set SAE_QA_FRAMES between 2 and 360")
        run_driver(out,scene)
        rows=[line.split() for line in (out/"playback.tsv").read_text().splitlines()]
        if len(rows)!=count:
            raise RuntimeError("Incomplete playback")
        still=len({row[2] for row in rows})==1
        if still!=bool(os.getenv("SAE_QA_STATIC")):
            raise RuntimeError("Playback did not advance" if still else "Static frame changed")
        if (out/"reopened.tsv").read_text().split()[2]!=rows[0][2]:
            raise RuntimeError("First frame changed after reopening")
        if os.getenv("SAE_QA_COLD")=="1":
            run_driver(out,"playback-open")
            cold=[line.split() for line in (out/"cold.tsv").read_text().splitlines()]
            if [r[2] for r in cold]!=[r[2] for r in rows]:
                raise RuntimeError("Playback changed after a cold open")
            print(f"First cold frame {cold[0][1]} ms")
        times=[float(row[1]) for row in rows[1:]]
        slow=sum(t>1000/fps for t in times)
        mean=statistics.mean(times)
        print(f"First frame {rows[0][1]} ms, subsequent mean {mean:.2f} ms ({1000/mean:.2f} fps), "
              f"median {statistics.median(times):.2f} ms, P95 {sorted(times)[(95*len(times)-1)//100]:.2f} ms, "
              f"max {max(times):.2f} ms, over 1/{fps} s: {slow}/{len(times)}, "
              f"at least 100 ms: {sum(t>=100 for t in times)}/{len(times)}")
        return
    if scene=="audio":
        import json, math, struct, wave
        sounds=out/"声音"
        sounds.mkdir(parents=True,exist_ok=True)
        with wave.open(str(sounds/"click.wav"),"wb") as wav:
            wav.setparams((2,2,48000,0,"NONE",""))
            wav.writeframes(b"".join(struct.pack("<h",round(8000*math.sin(i*math.pi/48)))*2 for i in range(4800)))
        Image.new("RGBA",(32,32),"green").save(out/"tile.png")
        rig={"skeleton":{"spine":"4.2.43","width":32,"height":32,"audio":"声音/"},
             "bones":[{"name":"root"}],"slots":[{"name":"s","bone":"root","attachment":"tile"}],
             "skins":[{"name":"default","attachments":{"s":{"tile":{"width":32,"height":32}}}}],
             "events":{"tap":{"audio":"click.wav"},"soft":{"audio":"click"},"silent":{}},
             "animations":{"idle":{"bones":{"root":{"translate":[{},{"time":1,"x":1}]}},
                            "events":[{"time":.2,"name":"tap","volume":.5,"balance":-.5},
                                      {"time":.2,"name":"soft","volume":1,"balance":1},
                                      {"time":.4,"name":"silent"},
                                      {"time":.6,"name":"tap","volume":.25,"balance":0}]}}}
        rig["events"]["missing"]={"audio":"not-present.wav"}
        rig["animations"]["unavailable"]={"events":[{"time":.1,"name":"tap"},{"time":.5,"name":"missing"}]}
        (out/"rig.json").write_text(json.dumps(rig,ensure_ascii=False),encoding="utf8")
        run_driver(out,scene)
        return
    if scene in ("textures","placement","placement32"):
        import json
        out.mkdir(parents=True,exist_ok=True)
        atlas_img=Image.new("RGBA",(128,128),(0,0,0,0))
        atlas_img.paste(Image.new("RGBA",(60,60),(0,255,0,255)),(0,0))
        atlas_img.paste(Image.new("RGBA",(60,60),(0,0,255,128)),(64,0))
        atlas_img.paste(Image.new("RGBA",(40,40),(255,255,0,255)),(0,64))
        atlas_img.save(out/"rig.png")
        (out/"rig.atlas").write_text(
            "rig.png\nsize: 128,128\nfilter: Nearest,Nearest\npma: false\n"
            "back\n  bounds: 0,0,60,60\n  offsets: 30,30,120,120\n  rotate: 90\n"
            "front\n  bounds: 64,0,60,60\n  offsets: 0,0,60,60\n"
            "deform\n  bounds: 0,64,40,40\n  offsets: 20,20,80,80\n  rotate: 90\n",
            encoding="utf8")
        rig={
            "skeleton":{"spine":"4.2.43","width":300,"height":160},
            "bones":[{"name":"root"}],
            "slots":[
                {"name":"back","bone":"root","attachment":"back"},
                {"name":"front","bone":"root","attachment":"front"},
                {"name":"deform","bone":"root","attachment":"deform"},
            ],
            "skins":[{"name":"default","attachments":{
                "back":{"back":{"x":0,"y":0,"width":120,"height":120}},
                "front":{"front":{"x":0,"y":0,"width":120,"height":120}},
                "deform":{"deform":{"type":"mesh",
                    "uvs":[0,0, 1,0, 1,1, 0,1],
                    "triangles":[0,1,2, 0,2,3],
                    "vertices":[110,40, 190,40, 190,-40, 110,-40],
                    "hull":4}},
            }}],
            "animations":{"idle":{}}
        }
        if scene!="textures":
            mesh=rig["skins"][0]["attachments"]["deform"]["deform"]
            mesh.update(uvs=mesh["uvs"]+[.5,.5],vertices=mesh["vertices"]+[150,0],
                        triangles=[0,1,4, 1,2,4, 2,3,4, 3,0,4])
            keys=[{},{"time":.5,"offset":8,"vertices":[0,25]},{"time":1}]
            rig["animations"]["idle"]={"attachments":{"default":{"deform":{"deform":{"deform":keys}}}}}
        (out/"rig.json").write_text(json.dumps(rig),encoding="utf8")
        if scene!="textures":
            frames=["free","adaptive","keyed","split","reopen","restore"]
            for name in frames+["freeRest"]:
                (out/(name+".png")).unlink(missing_ok=True)
            (out/"placement.aep").unlink(missing_ok=True)
            (out/"demo.aep").unlink(missing_ok=True)
            run_driver(out,scene)
            def red_pixels(name):
                with Image.open(out/(name+".png")) as im:
                    rgba=im.convert("RGBA")
                    # AE scales RGB in 32 bpc PNG captures. Alpha still measures arrow coverage.
                    return {(x,y) for y in range(im.height) for x in range(im.width)
                            for r,g,b,a in [rgba.getpixel((x,y))] if a>200 and r>8*max(g,b)}
            free,adaptive,keyed,split,reopen,restore=map(red_pixels,frames)
            if free!=red_pixels("freeRest"):
                raise RuntimeError("Interior deformation moved a free replacement")
            if not free or max(x for x,y in free)-min(x for x,y in free)<140:
                raise RuntimeError("Free image cropped to original 80px mesh")
            if not adaptive or len(free^adaptive)<300 or not keyed or len(keyed^adaptive)<300:
                raise RuntimeError("Missing deformation or placement")
            check_shaft(free,adaptive,keys[1]["vertices"][1])
            if split!=keyed or reopen!=keyed or restore:
                raise RuntimeError("Split, reopen or unbind mismatch")
            print("Placement OK. Red pixel counts",len(free),len(adaptive),len(keyed))
            return
        pairs=("orig","ref","uncrop02","uncrop10","oor","trim02","trim10","restored","split02","mesh10","reopened10")
        names=[base+"_"+backend for base in pairs for backend in ("gpu","cpu")]
        for n in names+["bpc16_cpu","bpc32_cpu"]:
            (out/(n+".png")).unlink(missing_ok=True)
        (out/"textures.aep").unlink(missing_ok=True)
        run_driver(out,scene)
        def load(n):
            with Image.open(out/(n+".png")) as im:
                if im.size!=(640,360):
                    raise RuntimeError(f"Unexpected texture frame size for {n}: {im.size}")
                return im.convert("RGBA")
        def diff_max(a,b):
            pa,pb=a.tobytes(),b.tobytes()
            return max(abs(x-y) for x,y in zip(pa,pb))
        for base in pairs:
            d=diff_max(load(base+"_gpu"),load(base+"_cpu"))
            if d>1:
                raise RuntimeError(f"GPU/CPU mismatch on {base}: max diff {d}")
        if diff_max(load("ref_gpu"),load("orig_gpu"))>1:
            raise RuntimeError("Zero-temp-file reference comp diverged from original art")
        if diff_max(load("restored_gpu"),load("orig_gpu"))>1:
            raise RuntimeError("Restored frame diverged from original art")
        u02=load("uncrop02_gpu")
        p_corner=u02.getpixel((278,138))
        p_center=u02.getpixel((320,180))
        if p_corner[0]<100 or p_corner[1]>5 or p_center[0]>5 or p_center[1]>5:
            raise RuntimeError(f"Uncropped t=0.2s wrong pixels: corner={p_corner} center={p_center}")
        u10=load("uncrop10_gpu")
        if u10.getpixel((320,180))[0]<100 or u10.getpixel((278,138))[0]>5:
            raise RuntimeError(f"Dynamic precomp did not advance: center={u10.getpixel((320,180))} corner={u10.getpixel((278,138))}")
        oor=load("oor_gpu").getpixel((320,180))
        if oor[0]>5 or oor[1]>5 or oor[2]<100:
            raise RuntimeError(f"Expected only the blue foreground outside the source duration: {oor}")
        t02,t10=load("trim02_gpu"),load("trim10_gpu")
        if t02.getpixel((278,138))[0]>5 or t10.getpixel((320,180))[0]<100:
            raise RuntimeError(f"Trimmed mode failed: t02={t02.getpixel((278,138))} t10={t10.getpixel((320,180))}")
        if diff_max(load("bpc16_cpu"),load("uncrop02_cpu"))>2:
            raise RuntimeError("16bpc mismatch")
        b32=load("bpc32_cpu")
        c32,m32=b32.getpixel((278,138)),b32.getpixel((320,180))
        if c32[0]<5 or abs(c32[0]-c32[2])>2 or c32[1]>2 or m32[0]>2 or m32[2]<5:
            raise RuntimeError(f"32bpc pixels mismatch: corner={c32} center={m32}")
        if diff_max(load("split02_gpu"),u02)>2:
            raise RuntimeError("Split-layer residual compositing diverged from unsplit")
        m10=load("mesh10_gpu")
        if m10.getpixel((470,180))[0]<200 or m10.getpixel((470,180))[1]>5:
            raise RuntimeError(f"MeshAttachment replacement failed: {m10.getpixel((470,180))}")
        if diff_max(load("reopened10_gpu"),m10)>2:
            raise RuntimeError("Reopened project diverged")
        print(f"Texture replacement OK. {len(pairs)} GPU/CPU pairs, 16 and 32 bpc CPU")
        return
    if scene=="color":
        import json
        out.mkdir(parents=True,exist_ok=True)
        rig={"skeleton":{"spine":"4.2.43","width":32,"height":32},"bones":[{"name":"root"}],
             "slots":[{"name":"s","bone":"root","attachment":"tile"}],
             "skins":[{"name":"default","attachments":{"s":{"tile":{"width":32,"height":32}}}}],
             "animations":{"idle":{}}}
        from PIL import ImageCms
        profile=ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
        # Swap the profile's red/green primaries and the WebP samples. Ignoring the
        # embedded ICC would now visibly differ from the native sRGB reference.
        swapped=bytearray(profile)
        tags={profile[i:i+4]:i for i in range(132,132+12*int.from_bytes(profile[128:132],"big"),12)}
        r,g=tags[b"rXYZ"],tags[b"gXYZ"]
        swapped[r+4:r+12],swapped[g+4:g+12]=profile[g+4:g+12],profile[r+4:r+12]
        swapped[84:100]=bytes(16)
        # WIC can report both EXIF color space and an embedded profile.
        exif=Image.Exif()
        exif[0x8769]={0xa001:1}
        Image.new("RGB",(8,8),(96,128,48)).save(out/"contexts.jpg",icc_profile=bytes(swapped),exif=exif)
        (out/"embedded.icc").write_bytes(swapped)
        for ext in ["png","webp","tga"]:
            directory=out/ext
            directory.mkdir(exist_ok=True)
            rgb=(96,128,48) if ext=="webp" else (128,96,48)
            Image.new("RGB",(32,32),rgb).save(directory/("tile."+ext),lossless=True,
                                             icc_profile=bytes(swapped) if ext=="webp" else profile)
            (directory/"rig.json").write_text(json.dumps(rig),encoding="utf8")
        for n in [301,303]:
            (out/f"color{n}.png").unlink(missing_ok=True)
        run_driver(out,scene)
        comparisons=[]
        for n in [301,303]:
            with Image.open(out/f"color{n}.png") as image:
                samples=[image.convert("RGBA").getpixel((i*100,180)) for i in range(1,5)]
                if samples[0][3]!=255 or any(max(abs(a-b) for a,b in zip(samples[0],v))>1 for v in samples[1:]):
                    raise RuntimeError(f"Color mismatch {n}: {samples}")
                comparisons.append(samples[0])
        if comparisons[0]==comparisons[1]:
            raise RuntimeError("Native linear reference did not change")
        print("Matched native footage",comparisons)
        return
    if scene=="collected":
        out=out.with_name(out.name.removesuffix("-collected")+"-native")
        original,hidden=out/"素材",out/"offline"
        if not (out/"Collected/check.aep").is_file() or hidden.exists() or original.resolve()!=original:
            raise RuntimeError("Collect the native QA scene into Collected first")
        (out/"collected.png").unlink(missing_ok=True)
        (out/"replaced.png").unlink(missing_ok=True)
        with Image.open(original/"spineboy.png") as page:
            Image.new("RGBA",page.size,(255,0,255,255)).save(out/"replacement.png")
        original.rename(hidden)
        try:
            run_driver(out,scene)
            with Image.open(out/"original.png") as a, Image.open(out/"collected.png") as b:
                if not a.getbbox() or a.convert("RGBA").tobytes()!=b.convert("RGBA").tobytes():
                    raise ValueError("Native collected render differs")
            print("Collected PNG identical")
            with Image.open(out/"replaced.png") as r:
                red,green,blue=r.convert("RGB").split()
                if green.getbbox() or not red.getbbox() or red.tobytes()!=blue.tobytes():
                    raise ValueError("AE footage replacement was not rendered")
            print("AE replacement visible")
        finally:
            hidden.rename(original)
        return
    if scene=="open":
        base=out.with_name(out.name.removesuffix("-open"))
        with relocated(base,out):
            (out/"opened.png").unlink(missing_ok=True)
            run_driver(out,scene)
            with Image.open(base/"saved.png") as a, Image.open(out/"opened.png") as b:
                if a.convert("RGBA").tobytes()!=b.convert("RGBA").tobytes():
                    raise ValueError("Reopened project image differs")
        return
    if scene=="standalone":
        import json
        for version,color in [("3.8.99","red"),("4.2.43","lime")]:
            directory = out/version
            directory.mkdir(exist_ok=True)
            Image.new("RGBA",(40,40),color).save(directory/"tile.png")
            attachments = {"slot":{"tile":{"width":40,"height":40}},
                           "curve":{"curve":{"type":"path","vertexCount":6,"lengths":[200,0],
                                    "vertices":[-120,-80,-100,-80,-30,-10,30,-150,100,-80,120,-80]}},
                           "clip":{"clip":{"type":"clipping","vertexCount":3,
                                   "vertices":[-200,10,-120,85,-80,10]}},
                           "pin":{"pin":{"type":"point","x":140,"y":-75}}}
            rig = {"skeleton":{"spine":version,"width":40,"height":40},
                   "bones":[{"name":"root"},
                            {"name":"左臂_L","parent":"root","length":150,"rotation":18,"color":"ff7800ff"},
                            {"name":"Forearm","parent":"左臂_L","x":150,"length":120,"rotation":-45},
                            {"name":"Controller","parent":"root","x":-125,"y":-45,"color":"42daffff"}],
                   "slots":[{"name":k,"bone":"root","attachment":next(iter(v))}
                            for k,v in attachments.items()],
                   "skins":[{"name":"default","attachments":attachments}],
                   "animations":{"idle":{"bones":{"root":{"translate":[{},{"time":0.8,"x":80}]}}}}}
            (directory/"rig.json").write_text(json.dumps(rig),encoding="utf8")
        # Extra version lines use just the tile, keeping the guide checks independent.
        for version in ("3.5.51","3.6.32","3.7.90","4.0.31","4.1.17","4.3.75-beta","5.0.00-beta"):
            directory=out/version
            directory.mkdir(exist_ok=True)
            Image.new("RGBA",(40,40),"red").save(directory/"tile.png")
            skin={"slot":attachments["slot"]}
            tile={"skeleton":{"spine":version,"width":40,"height":40},
                  "bones":[{"name":"root"}],"slots":rig["slots"][:1],
                  "skins":{"default":skin} if version.startswith("3.") else [{"name":"default","attachments":skin}],
                  "animations":{"idle":{}}}
            if version.startswith(("3.5.", "3.6.")):
                def move(x):
                    return {"bones":{"root":{"translate":[{"x":x}]}}}
                tile["animations"]={"idle":move(12),"plus":move(36)}
            if version.startswith("5.0."):
                # Yellow DIFFERENCE green is red. Normal would give green.
                Image.new("RGBA",(40,40),"white").save(directory/"tile.png")
                tile["groups"]=[{"name":"both","combine":True}]
                tile["slots"]=[{"name":"slot","bone":"root","attachment":"tile","groups":["both"],"color":"ffff00ff"},
                               {"name":"over","bone":"root","attachment":"tile","groups":["both"],"color":"00ff00ff",
                                "blend":"difference"}]
                skin["over"]=skin["slot"]
            (directory/"rig.json").write_text(json.dumps(tile),encoding="utf8")
        image=out/"standalone.png"
        image.unlink(missing_ok=True)
        for name in ("names","paths","phase","repeat","wrap","again"):
            (out/(name+".png")).unlink(missing_ok=True)
        run_driver(out,scene)
        def pixels(name):
            with Image.open(out/(name+".png")) as frame:
                return frame.convert("RGBA").tobytes()
        if pixels("phase")==pixels("standalone") or pixels("standalone")!=pixels("wrap"):
            raise RuntimeError("Loop seam or frozen output")
        if pixels("phase")!=pixels("repeat") or pixels("phase")!=pixels("again"):
            raise RuntimeError("Repeated loop phase differs")
        for name in ("names","paths","guides"):
            if pixels(name)!=pixels("without"):
                raise RuntimeError(f"View overlay changed the rendered frame ({name})")
        with Image.open(image) as frame:
            # Compare with native solids in the same output color space.
            for x in range(80,561,80):
                actual,expected=frame.getpixel((x,300)),frame.getpixel((180,80))
                if actual!=expected:
                    raise RuntimeError(f"Runtime tile at x={x}: {actual}, expected {expected}")
            # At 50% weight the additive delta is +18. Overwrite would move +12.
            for x in (80,160):
                if frame.getpixel((x+35,300))!=frame.getpixel((180,80)) or frame.getpixel((x-6,300))[0]:
                    raise RuntimeError(f"Legacy additive position at x={x}")
            for x,channel in [(180,0),(320,1)]:
                expected=frame.getpixel((x,80))
                actual=frame.getpixel((x,180))
                if actual[channel]==0 or actual!=expected:
                    raise RuntimeError(f"Mixed composition at {x}: {actual}, expected {expected}")
        return
    assets = out/"素材"
    assets.mkdir(exist_ok=True)
    points = out/"points"
    points.mkdir(exist_ok=True)
    image = Image.new("RGBA",(2,1))
    image.putdata([(255,50,20,255),(20,50,255,255)])
    image.save(points/"shape.png")
    if scene=="constraints":
        import json
        rig={"skeleton":{"spine":"4.2.43"},
             "bones":[{"name":"root"},{"name":"a","parent":"root","length":10},
                      {"name":"b","parent":"root","length":10},{"name":"t","parent":"root","x":30}],
             "slots":[{"name":"rail","bone":"root","attachment":"curve"},{"name":"tile","bone":"b","attachment":"shape"}],
             "path":[{"name":"follow","bones":["a","b"],"target":"rail","order":0,"spacing":10,
                      "positionMode":"fixed","spacingMode":"fixed"}],
             "transform":[{"name":"lock","target":"t","bones":["b"],"order":1,"mixX":1,"mixY":1}],
             "skins":[{"name":"default","attachments":{"tile":{"shape":{"width":16,"height":16}},
                      "rail":{"curve":{"type":"path","closed":False,"constantSpeed":True,"vertexCount":6,
                          "lengths":[90,90],"vertices":[0,0,0,0,30,0,60,0,90,0,90,0]}}}}],
             "events":{"beat":{"audio":"beat.wav"}},
             "animations":{"idle":{"events":[{"name":"beat","time":0.25,"int":7,"float":0.125,"string":"go",
                                              "volume":0.75,"balance":-0.5}]}}}
        rig["bones"].append({"name":"guide","parent":"root"})
        rig["slots"].append({"name":"cut","bone":"root","attachment":"polygon"})
        rig["skins"][0]["attachments"]["cut"]={"polygon":{"type":"clipping","vertexCount":3,
            "vertices":[0,0,30,0,0,20]}}
        rig["slots"].append({"name":"ring","bone":"guide","attachment":"loop"})
        rig["skins"][0]["attachments"]["ring"]={"loop":{"type":"path","closed":True,"vertexCount":9,
            "lengths":[30,60,90],"vertices":[-6,4,0,0,10,0,20,0,30,0,30,10,20,20,10,20,0,20]}}
        rig["animations"]["idle"]["bones"]={"guide":{"translate":[{"time":0},{"time":0.25,"x":25}]}}
        rig["bones"].append({"name":"ramp","parent":"root"})
        rig["animations"]["idle"]["bones"]["ramp"]={"translate":[{"time":2/30},{"time":5/30,"x":30}]}
        rig["animations"]["idle"]["slots"]={"cut":{"attachment":[{"time":0,"name":"polygon"},
            {"time":0.09,"name":None},{"time":0.15,"name":"polygon"}]}}
        rig["bones"].append({"name":"railMotion","parent":"root"})
        rig["slots"][0]["bone"]="railMotion"
        rig["animations"]["travel"]={"bones":{"railMotion":{"translate":[{},{"time":.1},
            {"time":.4,"x":60,"y":30},{"time":1,"x":60,"y":30}]}}}
        rig["slots"].append({"name":"missing","bone":"root","attachment":"absent"})
        rig["skins"][0]["attachments"]["missing"]={"absent":{"width":16,"height":16}}
        (points/"path.json").write_text(json.dumps(rig),encoding="utf8")
        missing={"skeleton":rig["skeleton"],"bones":[rig["bones"][0]],"slots":[rig["slots"][-1]],
                 "skins":[{"name":"default","attachments":{"missing":rig["skins"][0]["attachments"]["missing"]}}],
                 "animations":{"idle":{}}}
        (points/"missing.json").write_text(json.dumps(missing),encoding="utf8")
        for i in range(6):
            (out/f"constraint{i}.png").unlink(missing_ok=True)
        failed=out/"missing-source.png"
        failed.unlink(missing_ok=True)
        run_driver(out,scene)
        with Image.open(failed) as frame:
            if frame.convert("RGBA").getchannel("A").getbbox():
                raise RuntimeError("Missing skeleton rendered nontransparent pixels")
        for i,expected in enumerate([(350,180),(400,210),(440,210),(400,210),(380,210),(330,180)]):
            with Image.open(out/f"constraint{i}.png") as f:
                box=f.convert("RGB").getbbox()
                if not box or abs((box[0]+box[2])/2-expected[0])>1 or abs((box[1]+box[3])/2-expected[1])>1:
                    raise RuntimeError(f"constraint {i}: {box}, expected center {expected}")
        return
    if scene=="controllers":
        import json
        rig={"skeleton":{"spine":"4.2.43"},"bones":[{"name":"root"},
             {"name":"target","parent":"root","x":80,"y":44},
             {"name":"all","parent":"control31","rotation":25,"shearY":15},
             {"name":"spring","parent":"all","length":30}],
             "physics":[{"name":"follow","order":1,"bone":"spring","x":1,"y":1,"rotate":1,
                         "inertia":0.8,"fps":120,"damping":0.95}],
             "transform":[{"name":"partial","target":"target","bones":["all"],
                           "mixX":0.5,"mixY":0.5,"mixRotate":0,"mixScaleX":0,"mixShearY":0}],
             "slots":[{"name":"tile","bone":"spring","attachment":"shape"}],
             "skins":[{"name":"default","attachments":{"tile":{"shape":{"width":100,"height":60}}}}],
             "animations":{"idle":{}}}
        rig["bones"][1:1]=[{"name":f"control{i}","parent":"root"} for i in range(1,33)]
        (points/"all.json").write_text(json.dumps(rig),encoding="utf8")
        for i in [*range(160,177),"Moving","Held","Cancel"]:
            (out/f"ctrl{i}.png").unlink(missing_ok=True)
        run_driver(out,scene)
        def capture(i):
            with Image.open(out/f"ctrl{i}.png") as f:
                if not f.convert("RGB").getbbox():
                    raise RuntimeError("Empty controller frame")
                return f.convert("RGBA").tobytes()
        if capture("Moving") in (capture(165),capture("Held")):
            raise RuntimeError("Controller failed to redraw between two held drag positions")
        if capture("Held")!=capture(166) or capture("Cancel")!=capture(165):
            raise RuntimeError("Gizmo preview diverged from commit or cancel")
        if capture(160)!=capture(162) or capture(164)!=capture(165):
            raise RuntimeError("Controller changed the untouched pose")
        if capture(162)==capture(164) or capture(165)==capture(166):
            raise RuntimeError("Placement or controller ignored")
        if capture(166)!=capture(167) or capture(168)!=capture(169):
            raise RuntimeError("Reparenting changed the bone pose")
        if capture(167)==capture(168) or capture(169)==capture(170):
            raise RuntimeError("Custom parent ignored")
        # A static controller edit changes all frames equally, including those
        # rendered just after a checkpoint and then revisited out of order.
        if capture(171)==capture(172) or any(capture(i)!=capture(172) for i in (173,174,175)):
            raise RuntimeError("Static bone edit introduced a physics impulse")
        if capture(176)==capture(175):
            raise RuntimeError("Last controller did not move the mesh")
        return
    for file in ("spineboy-pro.json", "spineboy.atlas", "spineboy.png"):
        shutil.copy2(ROOT/"SpineSampleProject/3.8/spineboy__export"/file,assets/file)
    (out/"check.aep").unlink(missing_ok=True)
    (out/"advanced.aep").unlink(missing_ok=True)
    if scene=="all":
        (out/"cleared.png").unlink(missing_ok=True)
    if scene in ("native","direct"):
        shutil.copy2(ROOT/"SpineSampleProject/3.8/spineboy__export/spineboy-pro.skel",assets/"spineboy-pro.skel")
    if scene=="direct":
        for name in ("direct_before.png","direct_after.png","direct_undo.png","direct_redo.png"):
            (out/name).unlink(missing_ok=True)
    if scene=="motion":
        for name in ("move","settle","revisit","detour","restored","static","expression","parent","move-off","angle","parent-angle",
                     "turn-off","nested","nested-static","orbit","anchor","move-ramp","turn-ramp","nested-ramp",
                     "move-ramp-off","turn-ramp-off","nested-ramp-off"):
            (out/(name+".png")).unlink(missing_ok=True)
    if scene=="arrange":
        for name in ("mix.png","cut.png","auto-cut.png","auto-mix.png","first.png","repeat.png","different.png","sequence.png",
                     "spring.png","spring-cut.png","later.png","later-cut.png","spring-authored.png"):
            (out/name).unlink(missing_ok=True)
    if scene=="transform":
        for view in ("base","flipx","flipy","rot45"):
            for backend in ("cpu","gpu"):
                (out/f"t_{view}_{backend}.png").unlink(missing_ok=True)
    run_driver(out,scene)
    if scene=="direct":
        def frame(name):
            with Image.open(out/name) as im:
                rgba=im.convert("RGBA")
                if not rgba.getbbox():
                    raise RuntimeError("Empty direct frame: "+name)
                return rgba.tobytes()
        before,after,undone,redone=map(frame,("direct_before.png","direct_after.png","direct_undo.png","direct_redo.png"))
        if before!=after or before!=undone or before!=redone:
            raise RuntimeError("Direct/collected/undo/redo renders differ")
        print("Direct mode & collect-to-AE & undo/redo identical")
    if scene=="transform":
        for view in ("base","flipx","flipy","rot45"):
            with Image.open(out/f"t_{view}_cpu.png") as cpu, Image.open(out/f"t_{view}_gpu.png") as gpu:
                if not cpu.getbbox() or cpu.convert("RGBA").tobytes()!=gpu.convert("RGBA").tobytes():
                    raise RuntimeError(f"Empty or mismatched transform frame: {view}")
    if scene=="motion":
        def frame(name):
            with Image.open(out/(name+".png")) as f:
                return f.convert("RGBA")
        def center(name):
            a=frame(name).getchannel("R").getbbox()
            if not a:
                raise ValueError("Missing tile: "+name)
            return (a[0]+a[2])/2
        print("Motion centers",[(name,center(name)) for name in ("move","settle","static","expression","parent","move-off")])
        if abs(center("static")-440)>1 or center("move")>=center("static")-5:
            raise ValueError("Missing position inertia")
        if frame("detour").tobytes()==frame("move").tobytes():
            raise ValueError("Stale pose after editing an intermediate position key")
        for a,b in (("move","revisit"),("move","restored"),("move","expression"),("move","parent"),("static","move-off"),
                    ("move-ramp-off","move-off"),("turn-ramp-off","turn-off"),("nested-ramp-off","move-off"),
                    ("angle","parent-angle"),("move","nested"),("static","nested-static"),
                    ("move-ramp","nested-ramp"),("orbit","anchor")):
            if frame(a).tobytes()!=frame(b).tobytes():
                raise ValueError(f"Motion mismatch {a} vs {b}")
        if frame("angle").tobytes()==frame("turn-off").tobytes():
            raise ValueError("Missing rotation inertia")
        for ramp,on,off in (("move-ramp","move","move-off"),("turn-ramp","angle","turn-off")):
            if frame(ramp).tobytes() in (frame(on).tobytes(),frame(off).tobytes()):
                raise ValueError("Missing influence keyframe interpolation: "+ramp)
    if scene=="arrange":
        def pixels(name):
            with Image.open(out/name) as frame:
                return frame.convert("RGBA").tobytes()
        for name in ("spring","later"):
            with Image.open(out/(name+".png")) as ref, Image.open(out/(name+"-cut.png")) as cut:
                # One animation with the same root poses is the continuous reference.
                # At the cut, an unconstrained tile would be centered at 320+90.
                area=ref.convert("RGBA").getchannel("R").getbbox()
                if not area or (name=="spring" and (area[0]+area[2])/2>=400):
                    raise ValueError(f"Missing reference spring lag at {name}: {area}")
                if ref.convert("RGBA").tobytes()!=cut.convert("RGBA").tobytes():
                    raise ValueError(f"Discontinuous physics at {name}")
        with Image.open(out/"spring-authored.png") as frame:
            area=frame.convert("RGBA").getchannel("R").getbbox()
            if not area or abs((area[0]+area[2])/2-410)>1:
                raise ValueError("Authored zero mix must place the tile at the hard-cut root")
        first=pixels("first.png")
        if first==pixels("different.png") or first!=pixels("repeat.png") or first!=pixels("sequence.png"):
            raise ValueError("Single or multi-clip sequence failed to repeat")
        if pixels("auto-cut.png")!=pixels("cut.png"):
            raise ValueError("Adjacent clips must render exactly like a hard cut")
        if pixels("auto-mix.png")!=pixels("mix.png"):
            raise ValueError("Half-second overlap must render like a manual half-second transition")
        if pixels("mix.png")==pixels("cut.png"):
            raise ValueError("Transition and hard cut rendered identical frames")
    if scene=="layers":
        from frames import check_frames
        print("Layer checks",check_frames(out,layers_only=True))
    if scene=="all":
        from frames import check_frames
        print("Image checks",len(check_frames(out)))


class HostSession:
    """Send the next scene only after the previous project closed and its checks passed."""
    def __init__(self, folder):
        self.folder = folder
        self.process = None
        self.token = uuid.uuid4().hex
        self.request = BUILD/"reports"/(self.token+".next")

    def send(self, message):
        temp = self.request.with_suffix(".tmp")
        temp.write_text(message, encoding="utf8")
        temp.replace(self.request)

    def close(self):
        if not self.process:
            return
        try:
            if self.process.poll() is None:
                self.send("quit")
            code = self.process.wait(timeout=25)
            print("AE", code, flush=True)
            if code:
                raise RuntimeError(f"AE exited with code {code}")
        finally:
            if self.process.poll() is None:
                self.process.kill()
                self.process.wait()
            self.request.unlink(missing_ok=True)
            self.process = None

    def run(self, out, scene):
        if scene=="playback-open":
            self.close()  # A cold reopen measures startup with a fresh AE process.
        receipt = out/"trace.txt"
        receipt.unlink(missing_ok=True)
        for name in ("empty", "walk", "cycle", "cleared", "run", "split", "whole", "linked", "combined", "guides", "without",
                     "white8", "white16", "white32", "cpu8", "cpu16", "cpu32",
                     "saved", "physics", "physcpu", "follow", "skin", "particles", "plain",
                     "beforeOpen", "afterOpen", "duplicate", "whole8", "split8", "wholeCPU", "splitCPU", "part1", "part2", "part3", "part4"):
            (out/(name+".png")).unlink(missing_ok=True)
        if self.process is None:
            env = dict(os.environ, SAE_QA_TOKEN=self.token, SAE_QA_OUT=str(out),
                       SAE_SAMPLES=str(ROOT/"SpineSampleProject"), SAE_QA_SCENE=scene,
                       SAE_QA_NEXT=str(self.request))
            with (out/"ae.log").open("wb") as log:
                self.process = start(self.folder, [], env, log)
        else:
            self.send(scene+"\n"+out.name)
        print(scene, "PID", self.process.pid, flush=True)
        (out/"pid").write_text(str(self.process.pid))
        timeout = 210 if scene=="all" else 150
        deadline = time.monotonic()+timeout
        while self.process.poll() is None:
            if receipt.is_file() and receipt.read_bytes().splitlines()[-1:]==[b"READY"]:
                break
            if time.monotonic()>=deadline:
                raise subprocess.TimeoutExpired(scene,timeout)
            time.sleep(.1)
        if not receipt.is_file():
            raise RuntimeError("No receipt")
        data = receipt.read_text(encoding="utf-8-sig")
        print(data, flush=True)
        if "PASS" not in data or (scene not in ("open","collected","playback-open") and "播放速度" not in data and "Playback Speed" not in data) or "READY" not in data or "ERROR " in data:
            raise RuntimeError("Smoke test failed")
        if os.getenv("SAE_QA_OPENCL")=="1" and scene not in ("open","collected","playback-open") and "Mercury OpenCL" not in data:
            raise RuntimeError("Expected Mercury OpenCL")


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("year", type=int, choices=range(2019, 2028))
    p.add_argument("action", choices=["copy", "clean", "smoke"])
    p.add_argument("--scene",nargs="+",choices=["all","audio","color","constraints","controllers","control-clicks","native","collected","direct","multi","points","open","standalone","arrange","motion","update","layers","transform","playback","textures","placement","placement32"],default=["all"])
    p.add_argument("--adobe", type=Path)
    a = p.parse_args()
    host = private(a.year, a.adobe, a.action == "clean")
    if a.action == "smoke":
        deploy(host, driver=True)
        session = HostSession(host)
        try:
            for scene in a.scene:
                out = BUILD/"reports"/(f"ae{a.year}"+("-"+scene if scene!="all" else ""))
                out.mkdir(parents=True, exist_ok=True)
                smoke(session.run, out, scene)
        finally:
            session.close()
