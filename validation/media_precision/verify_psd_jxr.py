"""Actual encoded PSD and WPF JPEG XR pixel and native-depth acceptance."""
import argparse
import hashlib
import json
import struct
import subprocess
import tempfile
import zlib
from pathlib import Path


def run(*args,good=True):
    p=subprocess.run(list(map(str,args)),capture_output=True,timeout=300)
    if good and p.returncode:
        raise RuntimeError(f"Codec operation failed: {p.stderr[-2000:]!r}")
    if not good and (p.returncode==0 or p.stdout):
        raise RuntimeError("Damaged file emitted success evidence")
    return p.stdout


def psd(w,h,bits,codec,version,values=None):
    # Independent planar composite writer, one repeated value per row/channel.
    sample_fmt={8:"B",16:"H",32:"f"}[bits]
    if values is None:
        values=(3,67,131) if bits==8 else (257,16385,65533) if bits==16 else (-.5,1.25,4.5)
    rows=[]
    for c in range(3):
        for _ in range(h):
            row=struct.pack(">"+sample_fmt,values[c])*w
            if codec==3:
                if bits==16:
                    words=struct.unpack(">"+"H"*w,row)
                    row=struct.pack(">"+"H"*w,words[0],*((words[i]-words[i-1])&65535 for i in range(1,w)))
                else:
                    if bits==32:
                        row=b"".join(row[c::4] for c in range(4))
                    row=bytes([row[0]])+bytes((row[i]-row[i-1])&255 for i in range(1,len(row)))
            if codec==1:
                row=b"".join(bytes([len(row[i:i+128])-1])+row[i:i+128] for i in range(0,len(row),128))
            rows.append(row)
    header=b"8BPS"+struct.pack(">H6xHIIHH",version,3,h,w,bits,3)+bytes(12 if version==1 else 16)+struct.pack(">H",codec)
    table=struct.pack(">"+("H" if version==1 else "I")*len(rows),*map(len,rows)) if codec==1 else b""
    data=b"".join(rows)
    return header+table+(zlib.compress(data) if codec>=2 else data),values


def check_native_quality(cli,common,page,footer):
    report=json.loads(run(cli,"image-quality-appcontainer",*common))
    evidence=report["native_precision"]
    if not report["complete"] or not evidence["complete"] or evidence["sample_domain"]!=footer["sample_domain"]:
        raise RuntimeError("Standard image quality did not retain native evidence")
    if report["source_sha256"]!=footer["source_sha256"] or len(evidence["pages"])!=1:
        raise RuntimeError("Standard quality source identity or page coverage")
    actual=evidence["pages"][0]
    for key in ("index","width","height","channels","bits","sample_format","orientation","photometric","pixels","native_bytes","statistics"):
        if actual[key]!=page[key]:
            raise RuntimeError(f"Standard quality changed native {key}")
    return report


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ("cli","worker","output"):
        parser.add_argument("--"+name,type=Path,required=True)
    parser.add_argument("--professional",action="store_true")
    a=parser.parse_args()
    cli,worker=a.cli.resolve(strict=True),a.worker.resolve(strict=True)
    digest=hashlib.sha256(worker.read_bytes()).hexdigest()
    cases=[]
    with tempfile.TemporaryDirectory(prefix="native-psd-jxr-") as directory:
        root=Path(directory);workspace=root/"workspace"
        run(cli,"workspace-init",workspace)
        w,h=64,48
        for version in (1,2):
            for bits in (8,16,32):
                for codec in range(4 if a.professional else 2):
                    source,values=psd(w,h,bits,codec,version)
                    path=root/("fixture.psd" if version==1 else "fixture.psb");path.write_bytes(source)
                    common=(workspace,worker,worker.stat().st_size,digest,path)
                    native=(cli,"image-native-psd-jsonl-appcontainer",*common)
                    page,footer=[json.loads(line) for line in run(*native).splitlines()]
                    if (page["bits"],page["width"],page["height"],page["channels"])!=(bits,w,h,3):
                        raise RuntimeError("PSD native geometry")
                    if not footer["complete"] or footer["sample_domain"]!="psd_merged_native" or footer["source_sha256"]!=hashlib.sha256(source).hexdigest():
                        raise RuntimeError("PSD source audit")
                    for s,value in zip(page["statistics"],values):
                        if s["finite"]!=w*h or s["min"]!=value or s["max"]!=value or s["mean"]!=value or s["variance"]!=0:
                            raise RuntimeError("PSD native sample oracle")
                    check_native_quality(cli,common,page,footer)
                    if bits!=32:
                        head,rgb=run(cli,"image-rgb-appcontainer",*common).split(b"\n",1)
                        meta=json.loads(head)
                        expected=bytes(values if bits==8 else [(v+128)//257 for v in values])*(w*h)
                        if (meta["width"],meta["height"])!=(w,h) or rgb!=expected:
                            raise RuntimeError("PSD normal scan projection")
                    path.write_bytes(source[:-1]);run(*native,good=False)
                    cases.append({"format":"PSD","bits":bits,"compression":codec,"version":version})
        # The two source images quantize to identical RGB8, but their original
        # 16-bit codes differ. The default quality command must distinguish them.
        projected=[];native_means=[]
        for index,values in enumerate(((257,16385,65533),(258,16386,65534))):
            source,_=psd(w,h,16,0,1,values)
            path=root/f"sub-rgb8-{index}.psd";path.write_bytes(source)
            common=(workspace,worker,worker.stat().st_size,digest,path)
            page,footer=[json.loads(line) for line in run(cli,"image-native-psd-jsonl-appcontainer",*common).splitlines()]
            report=check_native_quality(cli,common,page,footer)
            native_means.append(tuple(q["mean"] for q in report["native_precision"]["pages"][0]["statistics"]))
            projected.append(run(cli,"image-rgb-appcontainer",*common).split(b"\n",1)[1])
        if projected[0]!=projected[1] or native_means[0]==native_means[1]:
            raise RuntimeError("Sub-RGB8 precision acceptance failed")
        cases.append({"format":"PSD","bits":16,"sub_rgb8_precision":True})
        # WPF invokes the OS JPEG XR encoder to create a real lossless image.
        # The known original RGB bytes are the pixel oracle; this does not
        # constitute independent implementation of the WIC codec itself.
        jxr=root/"fixture.jxr"
        rgb=bytes([25,90,170])*(w*h)
        bgr=root/"fixture.bgr";bgr.write_bytes(bytes([170,90,25])*(w*h))
        script=root/"encode.ps1"
        script.write_text("""param([string]$InputPath,[string]$OutputPath,[string]$Format="Bgr24",[int]$Stride=192)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName PresentationCore
$bytes=[IO.File]::ReadAllBytes($InputPath)
$bitmap=[Windows.Media.Imaging.BitmapSource]::Create(64,48,96,96,([Windows.Media.PixelFormats].GetProperty($Format).GetValue($null,$null)),$null,$bytes,$Stride)
$encoder=New-Object Windows.Media.Imaging.WmpBitmapEncoder
$encoder.Lossless=$true
$encoder.Frames.Add([Windows.Media.Imaging.BitmapFrame]::Create($bitmap))
$stream=[IO.File]::Create($OutputPath)
try { $encoder.Save($stream) } finally { $stream.Dispose() }
""",encoding="utf-8")
        run("powershell.exe","-NoProfile","-NonInteractive","-File",script,bgr,jxr)
        cmd=(cli,"image-rgb-appcontainer",workspace,worker,worker.stat().st_size,digest,jxr)
        head,data=run(*cmd).split(b"\n",1);meta=json.loads(head)
        if (meta["width"],meta["height"])!=(w,h) or data!=rgb:
            raise RuntimeError("Lossless JPEG XR pixel oracle")
        original=jxr.read_bytes()
        jxr.write_bytes(original[:16]);run(*cmd,good=False)
        cases.append({"format":"JPEG XR","bits":8,"lossless":True})
        for fmt,values in (("Gray16",(27349,)),("Rgb48",(257,16385,65533))):
            native=root/"native.jxr"
            samples=root/"native.bin"
            samples.write_bytes(struct.pack("<"+"H"*len(values),*values)*(w*h))
            run("powershell.exe","-NoProfile","-NonInteractive","-File",script,samples,native,fmt,str(w*2*len(values)))
            page,footer=[json.loads(line) for line in run(cli,"image-native-jxr-jsonl-appcontainer",workspace,worker,
                worker.stat().st_size,digest,native).splitlines()]
            if (page["bits"],page["sample_format"],page["channels"],page["width"],page["height"])!=(16,1,len(values),w,h):
                raise RuntimeError("JPEG XR native precision changed")
            if footer["sample_domain"]!="wic_jxr_decoded_native_codes" or not footer["complete"] or footer["source_sha256"]!=hashlib.sha256(native.read_bytes()).hexdigest():
                raise RuntimeError("JPEG XR native evidence")
            for s,value in zip(page["statistics"],values):
                if s["finite"]!=w*h or s["min"]!=value or s["max"]!=value or s["mean"]!=value or s["variance"]!=0:
                    raise RuntimeError("JPEG XR native sample oracle")
            check_native_quality(cli,(workspace,worker,worker.stat().st_size,digest,native),page,footer)
            cases.append({"format":"JPEG XR","bits":16,"channels":len(values),"lossless":True})
    a.output.parent.mkdir(parents=True,exist_ok=True)
    with a.output.open("x",encoding="utf-8") as stream:
        json.dump({"passed":True,"worker_sha256":digest,"cases":cases},stream,indent=2)
    print(json.dumps(cases))


if __name__=="__main__":
    main()
