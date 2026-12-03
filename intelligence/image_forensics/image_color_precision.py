"""Reference color fidelity on explicitly declared RGB encodings.

No guessing of transfer, gamut, camera RAW development or display properties.
Arrays are registered RGB, not automatically decoded or tone mapped.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import numpy as np
from intelligence.perceptual_quality.quality_reference_review import require,pq_nits

MATRICES={
    "srgb":np.array([[.4123908,.35758434,.18048079],[.21263901,.71516868,.07219232],[.01933082,.11919478,.95053215]]),
    "display_p3":np.array([[.48657095,.26566769,.19821729],[.22897456,.69173852,.07928691],[0.,.04511338,1.04394437]]),
    "rec2020":np.array([[.63695805,.14461690,.16888098],[.26270021,.67799807,.05930172],[0.,.02807269,1.06098506]])}
WHITE=np.array([.95047,1.,1.08883])

def decode(x,space,transfer,bit_depth,peak=None,system_gamma=None):
    require(x.ndim==3 and x.shape[2]==3 and 1<=x.shape[0]*x.shape[1]<=24_000_000 and
        space in MATRICES and type(bit_depth) is int and bit_depth in (8,10,12,16) and
        x.dtype in (np.uint8,np.uint16) and np.max(x)<=2**bit_depth-1 and
        x.dtype.itemsize*8>=bit_depth,"Explicit RGB geometry/bit depth")
    z=x.astype(np.float64)/(2**bit_depth-1)
    if transfer=="srgb":z=np.where(z<=.04045,z/12.92,((z+.055)/1.055)**2.4)
    elif transfer=="linear":pass
    elif transfer=="pq":
        require(space=="rec2020","PQ requires declared Rec.2020")
        z=pq_nits(z)
    elif transfer=="hlg":
        require(space=="rec2020" and peak is not None and system_gamma is not None and
            300<=peak<=4000 and 1.0<=system_gamma<=1.6,"Explicit HLG display peak and system gamma required")
        a=.17883277;b=1-4*a;c=.5-a*np.log(4*a)
        scene=np.where(z<=.5,z*z/3,(np.exp((z-c)/a)+b)/12)
        luma=scene@MATRICES[space][1]
        z=scene*(peak*np.maximum(luma,1e-12)**(system_gamma-1))[...,None]
    else:raise ValueError("Unsupported transfer")
    return z@MATRICES[space].T

def lab(xyz):
    z=xyz/WHITE
    f=np.where(z>(6/29)**3,np.cbrt(z),z/(3*(6/29)**2)+4/29)
    return np.stack([116*f[...,1]-16,500*(f[...,0]-f[...,1]),200*(f[...,1]-f[...,2])],axis=-1)

def delta_e00(a,b):
    require(a.shape==b.shape and a.shape[-1]==3 and np.isfinite(a).all() and np.isfinite(b).all(),"Lab pair")
    L1,a1,b1=np.moveaxis(a,-1,0);L2,a2,b2=np.moveaxis(b,-1,0)
    c1,c2=np.hypot(a1,b1),np.hypot(a2,b2);cbar=(c1+c2)/2
    G=.5*(1-np.sqrt(cbar**7/(cbar**7+25**7)))
    a1p,a2p=(1+G)*a1,(1+G)*a2
    c1p,c2p=np.hypot(a1p,b1),np.hypot(a2p,b2)
    h1=np.mod(np.degrees(np.arctan2(b1,a1p)),360);h2=np.mod(np.degrees(np.arctan2(b2,a2p)),360)
    zero=(c1p*c2p)==0
    dh=h2-h1;dh=np.where(zero,0,np.where(dh>180,dh-360,np.where(dh<-180,dh+360,dh)))
    dH=2*np.sqrt(c1p*c2p)*np.sin(np.radians(dh/2))
    L=(L1+L2)/2;C=(c1p+c2p)/2
    hs=h1+h2;h=np.where(zero,hs,np.where(np.abs(h1-h2)<=180,hs/2,np.where(hs<360,(hs+360)/2,(hs-360)/2)))
    cos=lambda v:np.cos(np.radians(v))
    T=1-.17*cos(h-30)+.24*cos(2*h)+.32*cos(3*h+6)-.20*cos(4*h-63)
    Sl=1+.015*(L-50)**2/np.sqrt(20+(L-50)**2);Sc=1+.045*C;Sh=1+.015*C*T
    Rc=2*np.sqrt(C**7/(C**7+25**7))
    Rt=-Rc*np.sin(np.radians(60*np.exp(-((h-275)/25)**2)))
    l=(L2-L1)/Sl;c=(c2p-c1p)/Sc;hh=dH/Sh
    return np.sqrt(np.maximum(0,l*l+c*c+hh*hh+Rt*c*hh))

def compare_color(a,b,encoding_a,encoding_b):
    require(a.shape==b.shape,"Registered reference geometry")
    # Limit working memory; accumulate metrics without materializing full XYZ
    # and Lab images. P95 uses a bounded deterministic spatial sample.
    pq_a=encoding_a["transfer"] in ("pq","hlg");pq_b=encoding_b["transfer"] in ("pq","hlg")
    require(pq_a==pq_b,"SDR/HDR comparison requires explicit viewing transform")
    total=0;sum_err=0.;sum_luma=0.;samples=[]
    for lo in range(0,a.shape[0],max(1,65536//a.shape[1])):
        step=max(1,65536//a.shape[1])
        x=decode(a[lo:lo+step],**encoding_a);y=decode(b[lo:lo+step],**encoding_b)
        count=x.shape[0]*x.shape[1];total+=count
        sum_luma+=float(np.sum((x[...,1]-y[...,1])**2))
        if not pq_a:
            d=delta_e00(lab(x),lab(y));sum_err+=float(d.sum());samples.extend(d.ravel()[::max(1,(a.shape[0]*a.shape[1])//100000)].tolist())
    return {"pixels":total,"luminance_rmse":float(np.sqrt(sum_luma/total)),"luminance_unit":"cd/m2" if pq_a else "relative",
        "delta_e00_mean":None if pq_a else sum_err/total,"delta_e00_p95_sampled":None if pq_a else float(np.quantile(samples,.95)),
        "physical_display_calibrated":False,"metadata_encoding_assumed_correct":True}


def read_png16(path,encoding):
    """Read actual RGB16 PNG samples without an 8-bit conversion.

    Caller explicitly declares code encoding. Embedded profiles/transfer
    metadata are not silently overridden; ambiguous tags are refused.
    Coordinates remain file-order (not EXIF-oriented).
    """
    import cv2
    import struct
    from PIL import Image
    from intelligence.perceptual_quality.quality_reference_review import digest
    require(path.stat().st_size<=192*1024**2,"Encoded file budget")
    identity=digest(path)
    with path.open("rb") as f:header=f.read(33)
    require(len(header)==33 and header[:8]==b"\x89PNG\r\n\x1a\n" and header[12:16]==b"IHDR","PNG header")
    w,h,depth,color,comp,filtering,interlace=struct.unpack(">IIBBBBB",header[16:29])
    require(0<w*h<=24_000_000 and depth==16 and color==2 and encoding["bit_depth"]==16,"RGB16 PNG required")
    with Image.open(path) as im:
        require(im.size==(w,h) and getattr(im,"n_frames",1)==1 and im.getexif().get(274,1)==1,"PNG geometry/orientation")
        require(not im.info.get("icc_profile") and "chromaticity" not in im.info and
            "gamma" not in im.info and "srgb" not in im.info,
            "Color-tagged RGB16 requires a separately verified encoding path")
    # Reject conflicting color metadata, including cICP even if Pillow
    # does not expose it. Parse bounded PNG chunk headers without payload copies.
    with path.open("rb") as f:
        f.seek(8);end=path.stat().st_size;count=0;ended=False;cicp=None;seen_idat=False
        while f.tell()+12<=end:
            raw=f.read(8);n,kind=struct.unpack(">I4s",raw);count+=1
            require(count<=100000 and f.tell()+n+4<=end,"Malformed PNG chunks")
            require(kind not in (b"iCCP",b"gAMA",b"cHRM",b"sRGB",b"acTL",b"tRNS"),
                "Conflicting color/animation/transparency metadata")
            if kind==b"IDAT":seen_idat=True
            if kind==b"cICP":
                import zlib
                require(not seen_idat and cicp is None and n==4,"Invalid cICP chunk")
                raw=f.read(n);crc=struct.unpack(">I",f.read(4))[0]
                require(zlib.crc32(kind+raw)==crc,"cICP CRC")
                cicp=tuple(raw)
                primaries={"srgb":1,"display_p3":12,"rec2020":9}
                transfers={"srgb":13,"linear":8,"pq":16,"hlg":18}
                require(cicp==(primaries[encoding["space"]],transfers[encoding["transfer"]],0,1),
                    "Declared encoding conflicts with PNG cICP")
            else:
                # Mastering/CLL tags are not display calibration. Accept only
                # expected chunk size; no change to the declared code transfer.
                if kind in (b"mDCv",b"cLLi"):
                    require(not seen_idat and n==(24 if kind==b"mDCv" else 8),"Invalid HDR metadata size")
                f.seek(n+4,1)
            if kind==b"IEND":ended=True;break
        require(ended and f.tell()==end,"Incomplete PNG")
    x=cv2.imdecode(np.fromfile(path,dtype=np.uint8),cv2.IMREAD_UNCHANGED)
    require(x is not None and x.dtype==np.uint16 and x.shape==(h,w,3),"Decoder did not preserve RGB16")
    require(digest(path)==identity,"PNG changed")
    return np.ascontiguousarray(x[:,:,::-1])

def main():
    import argparse,json
    from pathlib import Path
    from intelligence.perceptual_quality.quality_reference_review import digest
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("source","reference","output"):p.add_argument("--"+k,type=Path,required=True)
    for name in ("source","reference"):
        p.add_argument("--"+name+"-sha256",required=True)
        p.add_argument("--"+name+"-space",choices=MATRICES,required=True)
        p.add_argument("--"+name+"-transfer",choices=("srgb","linear","pq","hlg"),required=True)
        p.add_argument("--"+name+"-peak",type=float);p.add_argument("--"+name+"-system-gamma",type=float)
    p.add_argument("--trusted-registered-rgb16",action="store_true",required=True)
    a=p.parse_args();ids=[digest(v) for v in (a.source,a.reference)]
    require(ids==[a.source_sha256,a.reference_sha256] and not a.output.exists(),"Source identity")
    ea={"space":a.source_space,"transfer":a.source_transfer,"bit_depth":16}
    eb={"space":a.reference_space,"transfer":a.reference_transfer,"bit_depth":16}
    for enc,peak,gamma in ((ea,a.source_peak,a.source_system_gamma),(eb,a.reference_peak,a.reference_system_gamma)):
        if enc["transfer"]=="hlg":enc.update(peak=peak,system_gamma=gamma)
        else:require(peak is None and gamma is None,"HLG parameters only for HLG")
    x=read_png16(a.source,ea);y=read_png16(a.reference,eb)
    e=compare_color(x,y,ea,eb);require(ids==[digest(v) for v in (a.source,a.reference)],"Source changed")
    e.update(complete=True,input_sha256=ids,source_encoding=ea,reference_encoding=eb,review_only=True,mutation_authorized=False)
    with a.output.open("x",encoding="utf-8") as f:json.dump(e,f,indent=2,allow_nan=False)
    print(json.dumps(e))
if __name__=="__main__":main()
