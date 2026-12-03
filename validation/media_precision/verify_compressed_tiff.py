"""Independent encoded TIFF/BigTIFF DEFLATE strip/tile and planar precision oracle."""
import argparse
import hashlib
import json
import math
import struct
import subprocess
import tempfile
import zlib
from pathlib import Path


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def run(*args, good=True):
    p = subprocess.run(list(map(str, args)), capture_output=True, timeout=300)
    if good:
        require(p.returncode == 0, f"Native TIFF command failed: {p.stderr[-2000:]!r}")
    else:
        require(p.returncode != 0 and not p.stdout, "Damaged TIFF emitted evidence")
    return p.stdout


def fixture(path, *, big, little, tiled, separate, bits):
    w, h, c = 34, 18, 3
    bw, bh = (16, 16) if tiled else (w, 7)
    nx, ny = (w + bw - 1)//bw, (h + bh - 1)//bh
    e = "<" if little else ">"
    fmt = "d" if bits == 64 else "I"
    step = 2**-38 if bits == 64 else 1
    base = [1., 2., 3.] if bits == 64 else [0xf0000000, 0xe0000000, 0xd0000000]
    def sample(x, y, channel):
        return base[channel] + (x + y*w)*step
    blocks = []
    for plane in range(c if separate else 1):
        for iy in range(ny):
            for ix in range(nx):
                rows = bh if tiled else min(bh,h-iy*bh)
                values = []
                for y in range(rows):
                    for x in range(bw):
                        gx,gy = ix*bw+x,iy*bh+y
                        for channel in ([plane] if separate else range(c)):
                            values.append(sample(gx,gy,channel) if gx<w and gy<h else 0)
                blocks.append(zlib.compress(struct.pack(e+fmt*len(values), *values),9))
    pointer = 8 if big else 4
    tags = {
        256:(4,[w]),257:(4,[h]),258:(3,[bits]*c),259:(3,[8]),262:(3,[2]),
        274:(3,[1]),277:(3,[c]),284:(3,[2 if separate else 1]),339:(3,[3 if bits==64 else 1]*c)
    }
    off_tag, count_tag = (324,325) if tiled else (273,279)
    if tiled:
        tags.update({322:(4,[bw]),323:(4,[bh])})
    else:
        tags[278]=(4,[bh])
    tags[off_tag]=(16 if big else 4,[0]*len(blocks))
    tags[count_tag]=(16 if big else 4,[len(b) for b in blocks])
    offset = (16+8+20*len(tags)+8) if big else (8+2+12*len(tags)+4)
    def encode(kind, values):
        return struct.pack(e+{3:"H",4:"I",16:"Q"}[kind]*len(values),*values)
    external = {}
    for tag,(kind,values) in sorted(tags.items()):
        raw = encode(kind,values)
        if len(raw)>pointer:
            external[tag]=offset
            offset += len(raw)
            offset += (-offset)%2
    offsets=[]
    for block in blocks:
        offsets.append(offset)
        offset += len(block)
    tags[off_tag]=(16 if big else 4,offsets)
    out = bytearray()
    out.extend(b"II" if little else b"MM")
    if big:
        out.extend(struct.pack(e+"HHHQ",43,8,0,16))
        out.extend(struct.pack(e+"Q",len(tags)))
    else:
        out.extend(struct.pack(e+"HI",42,8))
        out.extend(struct.pack(e+"H",len(tags)))
    pf = "Q" if big else "I"
    for tag,(kind,values) in sorted(tags.items()):
        raw=encode(kind,values)
        out.extend(struct.pack(e+"HH"+pf,tag,kind,len(values)))
        out.extend(struct.pack(e+pf,external[tag]) if tag in external else raw.ljust(pointer,b"\0"))
    out.extend(struct.pack(e+pf,0))
    for tag,at in sorted(external.items(),key=lambda pair:pair[1]):
        require(len(out)==at,"TIFF external table geometry")
        out.extend(encode(*tags[tag]))
        if len(out)%2: out.append(0)
    for at,b in zip(offsets,blocks):
        require(len(out)==at,"TIFF block geometry")
        out.extend(b)
    path.write_bytes(out)
    return w,h,c,step,base


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("cli","worker","output"):
        p.add_argument("--"+name,type=Path,required=True)
    a=p.parse_args()
    require(not a.output.exists(),"Existing TIFF report")
    cli,worker=a.cli.resolve(strict=True),a.worker.resolve(strict=True)
    digest=hashlib.sha256(worker.read_bytes()).hexdigest()
    cases=[]
    with tempfile.TemporaryDirectory(prefix="compressed-tiff-") as d:
        root=Path(d);workspace=root/"workspace"
        run(cli,"workspace-init",workspace)
        common=(cli,"image-native-compressed-tiff-jsonl-appcontainer",workspace,worker,
                worker.stat().st_size,digest)
        for big in (False,True):
            for little in (False,True):
                for tiled in (False,True):
                    for separate in (False,True):
                        for bits in (32,64):
                            path=root/"fixture.tiff"
                            w,h,c,step,base=fixture(path,big=big,little=little,tiled=tiled,separate=separate,bits=bits)
                            original=path.read_bytes()
                            rows=[json.loads(line) for line in run(*common,path).splitlines()]
                            require(len(rows)==2 and rows[-1]["complete"] and rows[-1]["source_sha256"]==
                                    hashlib.sha256(original).hexdigest(),"Incomplete compressed TIFF evidence")
                            page=rows[0]
                            require((page["width"],page["height"],page["channels"],page["bits"],page["sample_format"])==
                                    (w,h,c,bits,3 if bits==64 else 1) and page["native_bytes"]==w*h*c*bits//8,
                                    "Compressed TIFF native sample geometry")
                            for i,s in enumerate(page["statistics"]):
                                n=w*h
                                require(s["finite"]==n and s["nonfinite"]==0 and s["min"]==base[i] and
                                        s["max"]==base[i]+(n-1)*step and
                                        abs(s["mean"]-(base[i]+(n-1)*step/2))<=max(1e-8,step*.05) and
                                        math.isclose(s["variance"],(n*n-1)/12*step*step,rel_tol=.002) and
                                        s["horizontal_pairs"]==(w-1)*h and s["vertical_pairs"]==w*(h-1) and
                                        math.isclose(s["horizontal_mad"],step,rel_tol=1e-10) and
                                        math.isclose(s["vertical_mad"],w*step,rel_tol=1e-10),
                                        "Compressed TIFF analytical precision oracle mismatch")
                            require(path.read_bytes()==original,"Source altered")
                            path.write_bytes(original[:-1])
                            run(*common,path,good=False)
                            cases.append({"bigtiff":big,"little_endian":little,"tiled":tiled,
                                          "separate":separate,"bits":bits,"source_sha256":rows[-1]["source_sha256"]})
    a.output.parent.mkdir(parents=True,exist_ok=True)
    a.output.write_text(json.dumps({"passed":True,"worker_sha256":digest,"cases":cases},indent=2)+"\n",
                        encoding="utf-8")
    print(json.dumps({"passed":True,"cases":len(cases)}))


if __name__=="__main__":
    main()
