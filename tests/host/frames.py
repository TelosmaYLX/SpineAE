"""Image assertions for the private AE project, independent of the test driver."""
from pathlib import Path
from PIL import Image
import numpy as np
import json


def check_frames(directory: Path, layers_only=False):
    results = {}

    def read(name):
        with Image.open(directory/(name+".png")) as image:
            rgba = np.array(image.convert("RGBA"),dtype=np.float32)
        if not np.count_nonzero(rgba[:,:,3]):
            raise ValueError(f"{name} is empty")
        rgba[:,:,:3] *= rgba[:,:,3:]/255.
        return rgba

    def compare(a,b,peak=0,mean=0,changed=False):
        x,y=read(a),read(b)
        pixels=(x[:,:,3]>0)|(y[:,:,3]>0)
        diff=np.abs(x[pixels]-y[pixels])
        result=dict(peak=float(diff.max()),mean=float(diff.mean()),pixels=int(pixels.sum()),
                    changed=int(np.count_nonzero(diff.max(axis=1))))
        results[f"{a}-{b}"]=result
        if changed:
            if result["changed"]<100:
                raise ValueError(f"Expected visible differences in {a}/{b}")
        elif result["peak"]>peak or result["mean"]>mean:
            raise ValueError(f"Mismatch in {a}/{b}: {result}")

    compare("whole","split",5,.05)
    compare("combined","linked",5,.05)
    if layers_only:
        compare("whole","duplicate",1,.01)
        compare("beforeOpen","afterOpen")
        compare("wholeCPU","splitCPU",1,.01)
        compare("whole","wholeCPU",1,.01)
        # Quantizing four straight 8-bit layers clips signed edge colors.
        compare("whole8","split8",12,.12)
        for i in range(1,5):
            read(f"part{i}")
        (directory/"frames.json").write_text(json.dumps(results,indent=2))
        return results
    for bpc in ("8","16","32"):
        compare("white"+bpc,"cpu"+bpc,1,.01)
    compare("combined","without")
    compare("combined","guides")
    compare("walk","run",changed=True)
    compare("run","cycle",1,.01)
    with Image.open(directory/"cleared.png") as cleared:
        if cleared.convert("RGBA").getbbox():
            raise ValueError("Cleared layer still draws pixels")
    compare("physics","physcpu",1,.01)
    compare("follow","skin",changed=True)
    compare("particles","plain",changed=True)
    follow=read("follow")
    y,x=np.where(np.all(follow[:,:,:3]>245,axis=2))
    if not x.size or abs(x.mean()+.5-284)>1 or abs(y.mean()+.5-108.6)>1:
        raise ValueError("Follower is off the sampled point")
    (directory/"frames.json").write_text(json.dumps(results,indent=2))
    return results
