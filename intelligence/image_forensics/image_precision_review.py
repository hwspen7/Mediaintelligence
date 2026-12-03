"""High-resolution trusted-image matching. Independent review evidence only."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
from pathlib import Path
import cv2
import numpy as np
from intelligence.perceptual_quality.quality_reference_review import digest,require

MAX_PIXELS=24_000_000

def read_image(path):
    from PIL import Image,ImageOps,ImageCms
    from io import BytesIO
    with Image.open(path) as im:
        require(im.width*im.height<=MAX_PIXELS and min(im.size)>=32 and getattr(im,"n_frames",1)==1,
            "Image extent or animation policy")
        require(im.mode in ("RGB","L"),"Explicit color conversion required for non-RGB/L source")
        profile=im.info.get("icc_profile")
        oriented=ImageOps.exif_transpose(im)
        if profile:
            require(len(profile)<=4*1024*1024,"ICC budget")
            oriented=ImageCms.profileToProfile(oriented,ImageCms.ImageCmsProfile(BytesIO(profile)),
                ImageCms.createProfile("sRGB"),renderingIntent=1,outputMode="RGB")
        else:
            # Only untagged conventional RGB/L is assumed sRGB; conflicting
            # explicit transfer/primaries are not silently treated as sRGB.
            gamma=im.info.get("gamma")
            require(gamma is None or abs(float(gamma)-.45455)<.025,"Explicit non-sRGB transfer unsupported")
            require("chromaticity" not in im.info or "srgb" in im.info,"Untagged chromaticities require ICC")
            oriented=oriented.convert("RGB")
        return np.asarray(oriented).copy()

def gray(x):
    require(x.ndim==3 and x.shape[2]==3 and x.dtype==np.uint8 and x.shape[0]*x.shape[1]<=MAX_PIXELS
        and min(x.shape[:2])>=32,"Image geometry")
    return cv2.cvtColor(x,cv2.COLOR_RGB2GRAY)

def features(x):
    """Global pyramid plus overlapping native-resolution tiles; spatial quotas."""
    g=gray(x);h,w=g.shape;detector=cv2.SIFT_create(nfeatures=400,contrastThreshold=.012)
    points=[];vectors=[]
    def add(v,ox,oy,scale):
        k,d=detector.detectAndCompute(v,None)
        if d is None:return
        for kp,z in zip(k,d):
            px=ox+kp.pt[0]/scale;py=oy+kp.pt[1]/scale
            points.append((px,py,kp.size/scale,kp.response));vectors.append(z)
    for limit in (640,1280):
        s=min(1.,limit/max(h,w))
        add(cv2.resize(g,None,fx=s,fy=s,interpolation=cv2.INTER_AREA) if s<1 else g,0,0,s)
    tile_count=0
    for tile in (384,768):
        step=tile*3//4
        ys=sorted(set(list(range(0,max(1,h-tile+1),step))+[max(0,h-tile)]))
        xs=sorted(set(list(range(0,max(1,w-tile+1),step))+[max(0,w-tile)]))
        tile_count+=len(xs)*len(ys)
        require(tile_count<=512,"Tile budget")
        for y in ys:
            for x0 in xs:add(g[y:y+tile,x0:x0+tile],x0,y,1.)
    if not points:return np.empty((0,2)),np.empty((0,128),np.float32)
    # Balanced quotas, suppress duplicate locations/scales across overlapping tiles.
    bins={};chosen=[];seen=set()
    for i in sorted(range(len(points)),key=lambda i:-points[i][3]):
        x0,y,scale,_=points[i];cell=(min(7,int(x0*8/w)),min(7,int(y*8/h)))
        key=(round(x0/3),round(y/3),round(np.log2(max(scale,1))*2))
        if key in seen or bins.get(cell,0)>=96:continue
        seen.add(key);bins[cell]=bins.get(cell,0)+1;chosen.append(i)
    a=np.asarray(vectors,np.float32)[chosen]
    # RootSIFT reduces burstiness.
    a=np.sqrt(a/np.maximum(a.sum(1,keepdims=True),1e-12))
    return np.asarray(points)[chosen,:2],a

def mutual(a,b):
    if min(len(a),len(b))<2:return np.empty((0,2),int)
    m=cv2.BFMatcher(cv2.NORM_L2)
    def good(x,y):
        return {v[0].queryIdx:v[0].trainIdx for v in m.knnMatch(x,y,k=2) if len(v)==2 and v[0].distance<.75*v[1].distance}
    ab=good(a,b);ba=good(b,a)
    return np.asarray([(i,j) for i,j in ab.items() if ba.get(j)==i],int).reshape(-1,2)

def project(p,H):
    v=np.column_stack([p,np.ones(len(p))])@H.T
    require(np.min(np.abs(v[:,2]))>1e-8,"Degenerate projective map")
    return v[:,:2]/v[:,2:]

def geometry(p,q,shape_a,shape_b):
    if len(p)<12:return None
    H,mask=cv2.findHomography(p,q,cv2.USAC_MAGSAC,3.,maxIters=6000,confidence=.999)
    if H is None or not np.isfinite(H).all() or abs(np.linalg.det(H))<1e-10:return None
    try:
        inverse=np.linalg.inv(H);a=project(q,inverse);b=project(p,H)
    except (ValueError,np.linalg.LinAlgError):return None
    error=np.maximum(np.linalg.norm(a-p,axis=1),np.linalg.norm(b-q,axis=1))
    inliers=error<=4
    if inliers.sum()<12:return None
    def coverage(v,shape):
        hull=cv2.convexHull(v.astype(np.float32))
        return float(cv2.contourArea(hull)/(shape[0]*shape[1]))
    ca,cb=coverage(p[inliers],shape_a),coverage(q[inliers],shape_b)
    if min(ca,cb)<.0008 or max(ca,cb)<.025:return None
    return H,inliers,{"matches":int(len(p)),"inliers":int(inliers.sum()),"source_area":ca,"target_area":cb,
        "symmetric_rms_px":float(np.sqrt(np.mean(error[inliers]**2)))}

def pixel_support(a,b,H,region=None):
    """Independent photometric evidence on warped overlap, excluding flat areas."""
    ga,gb=gray(a),gray(b);h,w=gb.shape
    scale=min(1.,1024/max(h,w));size=(max(1,round(w*scale)),max(1,round(h*scale)))
    S=np.diag([size[0]/w,size[1]/h,1.]);M=S@H
    left=cv2.warpPerspective(ga,M,size).astype(np.float32)
    right=cv2.resize(gb,size,interpolation=cv2.INTER_AREA).astype(np.float32)
    valid=cv2.warpPerspective(np.ones(ga.shape,np.uint8),M,size,flags=cv2.INTER_NEAREST)>0
    if region is not None:
        support=np.zeros((size[1],size[0]),np.uint8)
        hull=cv2.convexHull(np.rint(region*np.array([size[0]/w,size[1]/h])).astype(np.int32))
        cv2.fillConvexPoly(support,hull,1);valid &= support>0
    valid=cv2.erode(valid.astype(np.uint8),np.ones((9,9),np.uint8))>0
    if valid.sum()<500:return {"supported":False,"tiles":0}
    def grad(v):
        return cv2.Laplacian(cv2.GaussianBlur(v,(5,5),1),cv2.CV_32F)
    l,r=grad(left),grad(right);scores=[]
    for y in range(0,size[1]-23,24):
        for x in range(0,size[0]-23,24):
            m=valid[y:y+24,x:x+24]
            if m.mean()<.9:continue
            u=l[y:y+24,x:x+24][m];v=r[y:y+24,x:x+24][m]
            if min(u.std(),v.std())<.6:continue
            scores.append(float(np.corrcoef(u,v)[0,1]))
    good=sum(z>=.55 for z in scores)
    return {"supported":len(scores)>=6 and good>=6 and good/len(scores)>=.55,
        "tiles":len(scores),"good_tiles":good,"median_gradient_correlation":float(np.median(scores)) if scores else None,
        "overlap_fraction":float(valid.mean())}

def dense_registration(a,b,H):
    """Bounded bidirectional optical-flow evidence after global registration."""
    ga,gb=gray(a),gray(b);h,w=gb.shape
    scale=min(1.,768/max(h,w));size=(max(1,round(w*scale)),max(1,round(h*scale)))
    S=np.diag([size[0]/w,size[1]/h,1.]);M=S@H
    left=cv2.warpPerspective(ga,M,size);right=cv2.resize(gb,size,interpolation=cv2.INTER_AREA)
    mask=cv2.warpPerspective(np.ones(ga.shape,np.uint8),M,size,flags=cv2.INTER_NEAREST)
    mask=cv2.erode(mask,np.ones((17,17),np.uint8))>0
    def flow(x,y):return cv2.calcOpticalFlowFarneback(x,y,None,.5,4,21,4,7,1.5,0)
    f,g=flow(left,right),flow(right,left)
    xx,yy=np.meshgrid(np.arange(size[0],dtype=np.float32),np.arange(size[1],dtype=np.float32))
    rx,ry=xx+f[:,:,0],yy+f[:,:,1]
    rev=cv2.remap(g,rx,ry,cv2.INTER_LINEAR,borderMode=cv2.BORDER_CONSTANT)
    displaced=cv2.remap(right,rx,ry,cv2.INTER_LINEAR)
    mag=np.linalg.norm(f,axis=2);fb=np.linalg.norm(f+rev,axis=2)
    texture=cv2.cornerMinEigenVal(left,5)>1e-5
    valid=mask&texture&(rx>=1)&(ry>=1)&(rx<size[0]-2)&(ry<size[1]-2)
    dx=np.gradient(f[:,:,0],axis=1);dy=np.gradient(f[:,:,1],axis=0)
    det=(1+dx)*(1+dy)-np.gradient(f[:,:,0],axis=0)*np.gradient(f[:,:,1],axis=1)
    reliable=valid&(fb<=1.5)&(mag<=24)&(det>.4)&(det<2.5)
    n=int(valid.sum());k=int(reliable.sum())
    if not n or not k:return {"supported":False,"valid_pixels":n,"reliable_pixels":k}
    before=np.abs(left.astype(float)-right)[reliable]
    after=np.abs(left.astype(float)-displaced)[reliable]
    return {"supported":k>=500 and k/n>=.65 and float(after.mean())<=float(before.mean())+.2,
        "valid_pixels":n,"reliable_pixels":k,"reliable_fraction":k/n,
        "before_mae":float(before.mean()),"after_mae":float(after.mean()),
        "median_displacement_px":float(np.median(mag[reliable])),
        "analysis_scale":scale,"independent_duplicate_proof":False}

def compare_features(a,b,p,d,q,e):
    pairs=mutual(d,e)
    remaining=pairs.copy();regions=[]
    for _ in range(4):
        if len(remaining)<12:break
        model=geometry(p[remaining[:,0]],q[remaining[:,1]],a.shape,b.shape)
        if model is None:break
        H,inliers,ev=model;support=pixel_support(a,b,H,q[remaining[inliers,1]])
        ev.update(matrix=H.tolist(),pixel_support=support,verified=bool(support["supported"] and ev["inliers"]>=12),
            source_polygon=cv2.convexHull(p[remaining[inliers,0]].astype(np.float32)).reshape(-1,2).tolist(),
            target_polygon=cv2.convexHull(q[remaining[inliers,1]].astype(np.float32)).reshape(-1,2).tolist())
        if ev["verified"]:ev["dense_registration"]=dense_registration(a,b,H)
        regions.append(ev);remaining=remaining[~inliers]
    verified=[v for v in regions if v["verified"]]
    return {"source_features":len(p),"target_features":len(q),"mutual_matches":len(pairs),"regions":regions,
        "verified_containment":bool(verified),"whole_image_equivalence_proven":False,
        "review_only":True,"mutation_authorized":False}

def compare(a,b):
    p,d=features(a);q,e=features(b)
    result=compare_features(a,b,p,d,q,e)
    if result["verified_containment"]:
        result["reflection_checked"]=False
        return result
    flipped=np.ascontiguousarray(b[:,::-1]);q,e=features(flipped)
    other=compare_features(a,flipped,p,d,q,e)
    transform=np.array([[-1.,0.,b.shape[1]-1],[0.,1.,0.],[0.,0.,1.]])
    for region in other["regions"]:
        region["matrix"]=(transform@np.asarray(region["matrix"])).tolist()
        region["target_polygon"]=project(np.asarray(region["target_polygon"]),transform).tolist()
        region["reflection"]=True
    if other["verified_containment"]:
        other["reflection_checked"]=True
        return other
    result["reflection_checked"]=True
    return result

def feature_keys(d):
    # Deterministic independent descriptor projections. Only candidate
    # generation; quantization collisions never create a verified edge.
    rng=np.random.default_rng(6401)
    projection=rng.normal(size=(128,48)).astype(np.float32)
    bits=(d@projection)>0
    result=set()
    for band in range(4):
        values=bits[:,band*12:(band+1)*12]@(1<<np.arange(12))
        result.update((band*4096+int(v)) for v in values)
    return result

def sparse_feature_keys(d,limit=512):
    """Higher-entropy regional keys; candidate generation remains approximate."""
    require(d.ndim==2 and d.shape[1]==128 and 32<=limit<=1024,"Sparse descriptor geometry")
    if len(d)>limit:d=d[np.linspace(0,len(d)-1,limit,dtype=int)]
    rng=np.random.default_rng(6402)
    projection=rng.normal(size=(128,240)).astype(np.float32)
    projection-=projection.mean(axis=0,keepdims=True)
    bits=(d@projection)>0
    keys=set()
    for band in range(8):
        values=bits[:,band*30:(band+1)*30]@(1<<np.arange(30,dtype=np.int64))
        keys.update(band*(1<<30)+int(v) for v in values)
    return keys

def precision_signature():
    import hashlib
    # Reuse only identical code and OpenCV/NumPy decoder semantics.
    import PIL
    return hashlib.sha256((digest(Path(__file__))+cv2.__version__+np.__version__+PIL.__version__).encode()).hexdigest()

def feature_payload(p,d):
    import hashlib
    a=np.asarray(p,dtype="<f4").tobytes();b=np.asarray(d,dtype="<f4").tobytes()
    return a,b,hashlib.sha256(a+b).hexdigest()

def decode_payload(a,b,sha):
    import hashlib
    require(len(a)%8==0 and len(b)==len(a)//8*128*4 and len(a)//8<=6144 and
        hashlib.sha256(a+b).hexdigest()==sha,"Precision feature payload identity")
    p=np.frombuffer(a,dtype="<f4").reshape(-1,2);d=np.frombuffer(b,dtype="<f4").reshape(-1,128)
    require(np.isfinite(p).all() and np.isfinite(d).all() and np.min(p,initial=0)>=0 and
        np.min(d,initial=0)>=0 and np.max(d,initial=0)<=1.0001,"Invalid cached features")
    return p,d

def build_precision_index(db,root,max_postings=2_000_000,max_pairs=10000,prior=None,prior_sha=None,sparse=False):
    import sqlite3
    require(1<=max_postings<=8_000_000_000 and 1<=max_pairs<=10_000_000 and type(sparse) is bool,"Precision index policy")
    root=root.resolve(strict=True);signature=precision_signature()
    old=None
    if prior:
        prior=prior.resolve(strict=True)
        require(prior_sha and not prior.is_relative_to(root) and digest(prior)==prior_sha,"Prior snapshot identity")
        old=sqlite3.connect(prior.as_uri()+"?mode=ro&immutable=1",uri=True)
    try:
        if old:
            meta=dict(old.execute("SELECT key,value FROM metadata"))
            require(meta.get("status")=="complete" and Path(meta["library"]).resolve()==root and
                meta.get("image_precision_signature")==signature,"Incompatible precision snapshot")
        return _build_precision_index(db,root,max_postings,max_pairs,old,prior,prior_sha,signature,sparse)
    finally:
        if old:old.close()

def _build_precision_index(db,root,max_postings,max_pairs,old,prior,prior_sha,signature,sparse):
    db.executescript("""
    CREATE TABLE image_precision_feature(sha TEXT PRIMARY KEY,points BLOB NOT NULL,descriptor BLOB NOT NULL,payload_sha TEXT NOT NULL);
    CREATE TABLE image_precision_posting(key INTEGER,id INTEGER,PRIMARY KEY(key,id));
    CREATE TABLE image_precision_candidate(a INTEGER,b INTEGER,PRIMARY KEY(a,b),CHECK(a<b));
    CREATE TABLE image_precision_edge(a INTEGER,b INTEGER,evidence TEXT NOT NULL,PRIMARY KEY(a,b),CHECK(a<b));
    """)
    db.execute("INSERT INTO metadata VALUES('image_precision_signature',?)",(signature,))
    count=0;postings=0;skipped=0;reused=0;decoded=0;duplicate_reuse=0
    for i,path,sha in db.execute("SELECT id,path,sha FROM file WHERE media='image' ORDER BY id"):
        source=(root/path).resolve(strict=True)
        require(source.is_relative_to(root) and digest(source)==sha,"Precision image identity")
        if source.suffix.lower() not in (".png",".jpg",".jpeg",".bmp",".tif",".tiff",".webp"):
            skipped+=1;continue
        cached=db.execute("SELECT points,descriptor,payload_sha FROM image_precision_feature WHERE sha=?",(sha,)).fetchone()
        if cached:
            _,d=decode_payload(*cached);duplicate_reuse+=1
        else:
            cached=old.execute("SELECT points,descriptor,payload_sha FROM image_precision_feature WHERE sha=?",(sha,)).fetchone() if old else None
            if cached:
                _,d=decode_payload(*cached);reused+=1
            else:
                p,d=features(read_image(source));cached=feature_payload(p,d);decoded+=1
            db.execute("INSERT INTO image_precision_feature VALUES(?,?,?,?)",(sha,*cached))
        keys=sparse_feature_keys(d) if sparse else feature_keys(d)
        require(digest(source)==sha,"Precision image changed")
        postings+=len(keys);require(postings<=max_postings,"Regional posting budget")
        db.executemany("INSERT INTO image_precision_posting VALUES(?,?)",((k,i) for k in sorted(keys)))
        count+=1
    db.execute("CREATE TEMP TABLE ip_key AS SELECT key,count(*) n FROM image_precision_posting GROUP BY key HAVING count(*) BETWEEN 2 AND 32")
    saturated=db.execute("SELECT count(*) FROM (SELECT key FROM image_precision_posting GROUP BY key HAVING count(*)>32)").fetchone()[0]
    usable=db.execute("SELECT coalesce(sum(n),0) FROM ip_key").fetchone()[0]
    work=db.execute("SELECT coalesce(sum(n*(n-1)/2),0) FROM ip_key").fetchone()[0]
    require(work<=max_postings*16,"Regional join budget")
    db.execute("""INSERT INTO image_precision_candidate
        SELECT a.id,b.id FROM ip_key k JOIN image_precision_posting a ON a.key=k.key
        JOIN image_precision_posting b ON b.key=k.key AND a.id<b.id
        GROUP BY a.id,b.id HAVING count(*)>=? ORDER BY a.id,b.id LIMIT ?""",(3 if sparse else 12,max_pairs+1,))
    candidates=db.execute("SELECT count(*) FROM image_precision_candidate").fetchone()[0]
    require(candidates<=max_pairs,"Regional candidate budget")
    verified=0
    for a,b,lp,ls,rp,rs in db.execute("""SELECT c.a,c.b,l.path,l.sha,r.path,r.sha
        FROM image_precision_candidate c JOIN file l ON l.id=c.a JOIN file r ON r.id=c.b ORDER BY c.a,c.b"""):
        left=(root/lp).resolve(strict=True);right=(root/rp).resolve(strict=True)
        require(left.is_relative_to(root) and right.is_relative_to(root) and digest(left)==ls and digest(right)==rs,"Precision pair identity")
        x,y=read_image(left),read_image(right)
        def get(sha):return decode_payload(*db.execute("SELECT points,descriptor,payload_sha FROM image_precision_feature WHERE sha=?",(sha,)).fetchone())
        p,d=get(ls);q,e=get(rs)
        require(np.max(p[:,0],initial=0)<x.shape[1] and np.max(p[:,1],initial=0)<x.shape[0] and
            np.max(q[:,0],initial=0)<y.shape[1] and np.max(q[:,1],initial=0)<y.shape[0],"Cached coordinate geometry")
        ev=compare_features(x,y,p,d,q,e)
        if not ev["verified_containment"]:ev=compare(x,y)
        require(digest(left)==ls and digest(right)==rs,"Precision pair changed")
        if ev["verified_containment"]:
            db.execute("INSERT INTO image_precision_edge VALUES(?,?,?)",(a,b,json.dumps(ev,allow_nan=False)));verified+=1
    if prior:require(digest(prior)==prior_sha,"Prior snapshot changed")
    db.commit()
    return {"files":count,"skipped_formats":skipped,"postings":postings,"join_work":work,
        "candidates":candidates,"verified_containment_pairs":verified,"approximate_retrieval":True,"group_authority":False,
        "feature_reused_prior":reused,"feature_decoded":decoded,"feature_reused_same_content":duplicate_reuse,
        "candidate_graph_rebuilt":True,"key_policy":"sparse_8x30" if sparse else "dense_4x12",
        "saturated_keys":saturated,"usable_shared_postings":usable,"retrieval_recall_qualified":False}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("source","target","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--trusted-images",action="store_true",required=True)
    a=p.parse_args();require(not a.output.exists(),"Existing evidence")
    ids=[digest(x) for x in (a.source,a.target)];ev=compare(read_image(a.source),read_image(a.target))
    require(ids==[digest(x) for x in (a.source,a.target)],"Source changed")
    ev.update(source_sha256=ids[0],target_sha256=ids[1])
    with a.output.open("x",encoding="utf-8") as f:json.dump(ev,f,indent=2,allow_nan=False)
    print(json.dumps(ev))
if __name__=="__main__":main()
