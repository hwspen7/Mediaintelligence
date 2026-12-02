"""Reference color fidelity on explicitly declared RGB encodings.

No guessing of transfer, gamut, camera RAW development or display properties.
Arrays are registered RGB, not automatically decoded or tone mapped.
"""
import numpy as np
from quality_reference_review import require,pq_nits

MATRICES={
    "srgb":np.array([[.4123908,.35758434,.18048079],[.21263901,.71516868,.07219232],[.01933082,.11919478,.95053215]]),
    "display_p3":np.array([[.48657095,.26566769,.19821729],[.22897456,.69173852,.07928691],[0.,.04511338,1.04394437]]),
    "rec2020":np.array([[.63695805,.14461690,.16888098],[.26270021,.67799807,.05930172],[0.,.02807269,1.06098506]])}
WHITE=np.array([.95047,1.,1.08883])

def decode(x,space,transfer,bit_depth):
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
    else:raise ValueError("Unsupported transfer; explicit HLG display model required")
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
    pq_a=encoding_a["transfer"]=="pq";pq_b=encoding_b["transfer"]=="pq"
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
