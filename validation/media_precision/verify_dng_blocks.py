"""Independent classic DNG CFA strip/tile encoder and isolated native block oracle."""
import argparse
import hashlib
import json
import math
import struct
import subprocess
import tempfile
from pathlib import Path


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def run(*command, good=True):
    p = subprocess.run(list(map(str, command)), capture_output=True, timeout=300)
    if good:
        require(p.returncode == 0, f"DNG blocks failed: {p.stderr[-2000:]!r}")
    else:
        require(p.returncode != 0 and not p.stdout, "Damaged DNG emitted evidence")
    return p.stdout


def jpeg(values, width, height, precision):
    # Single-component, predictor 1, canonical fixed-length DC Huffman table.
    # DNG >= 1.1 category 16 has no following difference bits.
    def segment(marker, data):
        return bytes([255, marker]) + struct.pack(">H", len(data)+2) + data
    out = bytearray(b"\xff\xd8")
    out += segment(196, bytes([0]+[17 if i==5 else 0 for i in range(1,17)]+list(range(17))))
    out += segment(195, struct.pack(">BHHBBBB", precision,height,width,1,1,17,0))
    out += segment(218, bytes([1,1,0,1,0,0]))
    pending = ""
    modulus = 1 << precision
    for y in range(height):
        for x in range(width):
            i = y*width+x
            prediction = values[i-1] if x else values[i-width] if y else modulus//2
            delta = (values[i]-prediction+modulus//2)%modulus-modulus//2
            if delta == -32768:
                pending += "10000"
            else:
                category = abs(delta).bit_length()
                pending += f"{category:05b}"
                if category:
                    n = delta if delta >= 0 else delta+(1<<category)-1
                    pending += f"{n:0{category}b}"
            while len(pending)>=8:
                value=int(pending[:8],2)
                pending=pending[8:]
                out.append(value)
                if value==255:
                    out.append(0)
    if pending:
        value=int(pending.ljust(8,"1"),2)
        out.append(value)
        if value==255:
            out.append(0)
    return bytes(out)+b"\xff\xd9"


def fixture(*,little,tiled,precision):
    w,h=19,11
    bw,bh=(8,6) if tiled else (w,4)
    nx,ny=(w+bw-1)//bw,(h+bh-1)//bh
    values=[(x+19*y)*7 for y in range(h) for x in range(w)]
    blocks=[]
    for iy in range(ny):
        for ix in range(nx):
            sh=bh if tiled else min(bh,h-iy*bh)
            block=[values[(iy*bh+y)*w+ix*bw+x] if iy*bh+y<h and ix*bw+x<w else 0
                   for y in range(sh) for x in range(bw)]
            blocks.append(jpeg(block,bw,sh,precision))
    order="<" if little else ">"
    tags={256:(4,[w]),257:(4,[h]),258:(3,[precision]),259:(3,[7]),262:(3,[32803]),
          277:(3,[1]),284:(3,[1]),33421:(3,[2,2]),33422:(1,[0,1,1,2]),
          50706:(1,[1,4,0,0]),50707:(1,[1,1,0,0])}
    offset_tag,count_tag=(324,325) if tiled else (273,279)
    if tiled:
        tags[322]=(4,[bw]);tags[323]=(4,[bh])
    else:
        tags[278]=(4,[bh])
    tags[offset_tag]=(4,[0]*len(blocks))
    tags[count_tag]=(4,[len(b) for b in blocks])
    offset=8+2+12*len(tags)+4
    def encoded(kind,items):
        return struct.pack(order+{1:"B",3:"H",4:"I"}[kind]*len(items),*items)
    ext={}
    for tag,(kind,items) in sorted(tags.items()):
        n=len(encoded(kind,items))
        if n>4:
            ext[tag]=offset
            offset+=n
    block_offsets=[]
    for block in blocks:
        block_offsets.append(offset)
        offset+=len(block)
    tags[offset_tag]=(4,block_offsets)
    result=bytearray((b"II" if little else b"MM")+struct.pack(order+"HIH",42,8,len(tags)))
    for tag,(kind,items) in sorted(tags.items()):
        data=encoded(kind,items)
        result+=struct.pack(order+"HHI",tag,kind,len(items))
        result+=struct.pack(order+"I",ext[tag]) if tag in ext else data.ljust(4,b"\0")
    result+=bytes(4)
    for tag,at in sorted(ext.items(),key=lambda x:x[1]):
        require(len(result)==at,"DNG table encoding geometry")
        result+=encoded(*tags[tag])
    for at,block in zip(block_offsets,blocks):
        require(len(result)==at,"DNG strip/tile encoding geometry")
        result+=block
    return bytes(result),w,h,values


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("cli","worker","output"):
        p.add_argument("--"+name,type=Path,required=True)
    a=p.parse_args()
    require(not a.output.exists(),"Existing DNG report")
    cli,worker=a.cli.resolve(strict=True),a.worker.resolve(strict=True)
    worker_hash=hashlib.sha256(worker.read_bytes()).hexdigest()
    cases=[]
    with tempfile.TemporaryDirectory(prefix="native-dng-blocks-") as d:
        root=Path(d);workspace=root/"workspace"
        run(cli,"workspace-init",workspace)
        for little in (False,True):
            for tiled in (False,True):
                for precision in (12,16):
                    source,w,h,values=fixture(little=little,tiled=tiled,precision=precision)
                    path=root/"fixture.dng";path.write_bytes(source)
                    command=(cli,"image-native-dng-blocks-jsonl-appcontainer",workspace,
                             worker,worker.stat().st_size,worker_hash,path)
                    page,footer=[json.loads(line) for line in run(*command).splitlines()]
                    require(footer["complete"] and footer["sample_domain"]=="native_dng_cfa_blocks" and
                            footer["source_sha256"]==hashlib.sha256(source).hexdigest(),"DNG completion evidence")
                    require((page["width"],page["height"],page["channels"],page["bits"],page["sample_format"])==
                            (w,h,1,16,1),"DNG original integer samples")
                    s=page["statistics"][0];mean=sum(values)/len(values)
                    variance=sum((x-mean)**2 for x in values)/len(values)
                    require(s["finite"]==len(values) and s["nonfinite"]==0 and
                            s["min"]==min(values) and s["max"]==max(values) and
                            math.isclose(s["mean"],mean,abs_tol=1e-9) and
                            math.isclose(s["variance"],variance,rel_tol=1e-10) and
                            s["horizontal_pairs"]==(w-1)*h and s["vertical_pairs"]==w*(h-1) and
                            s["horizontal_mad"]==7 and s["vertical_mad"]==133,
                            "DNG CFA precision or tile coverage mismatch")
                    require(path.read_bytes()==source,"DNG source changed")
                    path.write_bytes(source[:-1]);run(*command,good=False)
                    cases.append({"little_endian":little,"tiled":tiled,"precision":precision,"footer":footer})
    a.output.parent.mkdir(parents=True,exist_ok=True)
    a.output.write_text(json.dumps({"passed":True,"worker_sha256":worker_hash,"cases":cases},indent=2)+"\n",
                        encoding="utf-8")
    print(json.dumps({"passed":True,"cases":len(cases)}))


if __name__=="__main__":
    main()
