"""Spatial image evidence in oriented image coordinates; never alters inputs.

Every layer has fixed physical/proxy units, an explicit valid mask, and
a numeric grid. Display colors are not probabilities or authenticity proof.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
from pathlib import Path
import cv2
import numpy as np
from PIL import Image
from intelligence.image_forensics.image_precision_review import gray,read_image,compare
from intelligence.image_forensics.image_quality_precision import diagnose
from intelligence.image_forensics.image_forensics import model_scores,CLASSES
from intelligence.image_forensics.image_model_precision import session_for
from intelligence.perceptual_quality.quality_reference_review import require,digest

def grid(x):
    h,w=gray(x).shape
    # Native-pixel tiles, bounded to 64x64 spatial cells.
    step=max(64,(max(h,w)+63)//64)
    ys=list(range(0,h,step))+[h];xs=list(range(0,w,step))+[w]
    return ys,xs

def layer(ys,xs,unit,limits,meaning):
    return {"values":np.zeros((len(ys)-1,len(xs)-1),np.float32),
        "valid":np.zeros((len(ys)-1,len(xs)-1),bool),"unit":unit,
        "limits":limits,"meaning":meaning}

def set_value(l,i,j,value):
    if value is not None and np.isfinite(value):
        l["values"][i,j]=value;l["valid"][i,j]=True

def quality_maps(x):
    ys,xs=grid(x)
    specs={"noise":("normalized_luma",[0,.08],"Flat-region high-pass MAD proxy"),
        "edge_width":("native_pixels",[0,10],"Edge transition width proxy; larger can indicate blur"),
        "halo":("relative_edge_amplitude",[0,.3],"Edge overshoot proxy"),
        "block":("relative_grid_excess",[0,4],"Periodic 8-pixel grid excess; not compression history"),
        "clipping":("fraction",[0,1],"Near-black or near-white luma fraction; may be intentional"),
        "detail":("normalized_luma_mse",[0,.02],"2x resampling residual; not native detail proof")}
    layers={k:layer(ys,xs,*v) for k,v in specs.items()}
    for i,(a,b) in enumerate(zip(ys,ys[1:])):
        for j,(c,d) in enumerate(zip(xs,xs[1:])):
            patch=x[a:b,c:d]
            if min(patch.shape[:2])<64:continue
            e=diagnose(patch)
            vals={"noise":e["flat_region_noise_proxy"],
                "edge_width":e["edge_width_px_proxy"] if e["edge_profiles"]>=8 else None,
                "halo":e["edge_overshoot_p90"] if e["edge_profiles"]>=8 else None,
                "block":max(v["excess"] for v in e["block_grid"]),
                "clipping":e["dark_clipping_fraction"]+e["bright_clipping_fraction"],
                "detail":e["resampling_residuals"][0]["roundtrip_mse"]}
            for k,v in vals.items():set_value(layers[k],i,j,v)
    return ys,xs,layers

def registered_maps(source,target,H,polygon=None):
    gray(source);gray(target);ys,xs=grid(target)
    require(np.asarray(H).shape==(3,3) and np.isfinite(H).all() and abs(np.linalg.det(H))>1e-10,"Invalid registration")
    # Warp on a capped analysis plane, retaining native-coordinate cell bounds.
    h,w=target.shape[:2];scale=min(1.,2048/max(h,w));size=(max(1,round(w*scale)),max(1,round(h*scale)))
    S=np.diag([size[0]/w,size[1]/h,1.]);M=S@H
    a=cv2.warpPerspective(source,M,size).astype(np.float32)/255
    b=cv2.resize(target,size,interpolation=cv2.INTER_AREA).astype(np.float32)/255
    mask=cv2.warpPerspective(np.ones(source.shape[:2],np.uint8),M,size,flags=cv2.INTER_NEAREST)
    mask=cv2.erode(mask,np.ones((9,9),np.uint8))>0
    if polygon is not None:
        poly=np.asarray(polygon,float)
        require(poly.ndim==2 and poly.shape[1]==2 and 3<=len(poly)<=6144 and np.isfinite(poly).all() and
            np.min(poly)>=-1 and np.max(poly[:,0])<=w and np.max(poly[:,1])<=h,"Registered polygon")
        support=np.zeros((size[1],size[0]),np.uint8)
        scaled=np.rint(poly*np.array([size[0]/w,size[1]/h])).astype(np.int32)
        cv2.fillConvexPoly(support,cv2.convexHull(scaled),1)
        mask &= cv2.erode(support,np.ones((9,9),np.uint8))>0
    ga=cv2.cvtColor(a,cv2.COLOR_RGB2GRAY);gb=cv2.cvtColor(b,cv2.COLOR_RGB2GRAY)
    la=cv2.Laplacian(cv2.GaussianBlur(ga,(5,5),1),cv2.CV_32F)
    lb=cv2.Laplacian(cv2.GaussianBlur(gb,(5,5),1),cv2.CV_32F)
    layers={k:layer(ys,xs,*v) for k,v in {
        "overlap":("fraction",[0,1],"Geometric coverage within supported hypothesis; not verified content"),
        "match":("correlation",[-1,1],"Independent local gradient correlation on registered overlap"),
        "difference":("normalized_rgb_mae",[0,.25],"Aligned RGB error including color/photometric changes"),
        "detail_difference":("normalized_laplacian_mae",[0,.08],"Aligned high-frequency residual error")}.items()}
    for i,(y0,y1) in enumerate(zip(ys,ys[1:])):
        for j,(x0,x1) in enumerate(zip(xs,xs[1:])):
            v=np.s_[round(y0*size[1]/h):round(y1*size[1]/h),round(x0*size[0]/w):round(x1*size[0]/w)]
            m=mask[v]
            if not m.size:continue
            set_value(layers["overlap"],i,j,float(m.mean()))
            if m.sum()<64 or m.mean()<.8:continue
            set_value(layers["difference"],i,j,float(np.mean(np.abs(a[v][m]-b[v][m]))))
            set_value(layers["detail_difference"],i,j,float(np.mean(np.abs(la[v][m]-lb[v][m]))))
            interior=m.copy()
            interior[:4,:]=False;interior[-4:,:]=False;interior[:,:4]=False;interior[:,-4:]=False
            if interior.sum()<64:continue
            u,z=la[v][interior],lb[v][interior]
            if min(u.std(),z.std())>=.003:
                set_value(layers["match"],i,j,float(np.corrcoef(u,z)[0,1]))
    return ys,xs,layers

def forensic_maps(x,session,manifest):
    gray(x);tile=manifest["tile"];h,w=x.shape[:2]
    # Native non-overlapping windows. Edge partial windows are explicitly
    # unsupported, not resized into fabricated localization evidence.
    require(64<=tile<=512,"Forensic tile")
    ys=list(range(0,h,tile))+[h];xs=list(range(0,w,tile))+[w]
    require((len(ys)-1)*(len(xs)-1)<=256,"Forensic localization work budget")
    layers={k:layer(ys,xs,"uncalibrated_model_score",[0,1],
        "Patch classification score; not a pixel-level mask or probability") for k in CLASSES}
    for i,(a,b) in enumerate(zip(ys,ys[1:])):
        for j,(c,d) in enumerate(zip(xs,xs[1:])):
            if b-a!=tile or d-c!=tile:continue
            e=model_scores(x[a:b,c:d],session,manifest)
            for k,v in zip(CLASSES,e["mean_scores"]):set_value(layers[k],i,j,v)
    return ys,xs,layers

def render(x,ys,xs,l):
    h,w=x.shape[:2];scale=min(1.,1280/max(h,w));size=(max(1,round(w*scale)),max(1,round(h*scale)))
    base=cv2.resize(x,size,interpolation=cv2.INTER_AREA).astype(np.float32)
    overlay=base.copy();lo,hi=l["limits"]
    values=np.rint(255*np.clip((l["values"]-lo)/(hi-lo),0,1)).astype(np.uint8)
    rgb=cv2.applyColorMap(values,cv2.COLORMAP_TURBO)[:,:,::-1]
    for i,(a,b) in enumerate(zip(ys,ys[1:])):
        for j,(c,d) in enumerate(zip(xs,xs[1:])):
            sl=np.s_[round(a*size[1]/h):round(b*size[1]/h),round(c*size[0]/w):round(d*size[0]/w)]
            if l["valid"][i,j]:overlay[sl]=.45*base[sl]+.55*rgb[i,j]
            else:overlay[sl]=.45*base[sl]+.55*128
    return np.rint(overlay).astype(np.uint8)

def export_group(root,prefix,x,ys,xs,layers):
    report={}
    for name,l in layers.items():
        stem=prefix+"-"+name;raw=root/(stem+".npz");png=root/(stem+".png")
        with raw.open("xb") as f:np.savez_compressed(f,values=l["values"],valid=l["valid"],y_edges=ys,x_edges=xs)
        with png.open("xb") as f:Image.fromarray(render(x,ys,xs,l)).save(f,format="PNG")
        report[name]={"numeric":raw.name,"numeric_sha256":digest(raw),"overlay":png.name,"overlay_sha256":digest(png),
            "units":l["unit"],"display_limits":l["limits"],"meaning":l["meaning"],
            "valid_cells":int(l["valid"].sum()),"total_cells":int(l["valid"].size)}
    return report

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("source","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--reference",type=Path);p.add_argument("--source-sha256");p.add_argument("--reference-sha256")
    for k in ("model","manifest"):p.add_argument("--"+k,type=Path)
    for k in ("model-sha256","manifest-sha256"):p.add_argument("--"+k)
    p.add_argument("--binary-model",type=Path,help="Explicit Detectra upstream model, separately digest-verified")
    for k in ("localization-model","localization-manifest"):p.add_argument("--"+k,type=Path)
    for k in ("localization-model-sha256","localization-manifest-sha256"):p.add_argument("--"+k)
    for k in ("native-cli","native-worker","native-workspace"):p.add_argument("--"+k,type=Path)
    for k in ("native-cli-sha256","native-worker-sha256"):p.add_argument("--"+k)
    p.add_argument("--trusted-images",action="store_true")
    p.add_argument("--desktop-native",action="store_true",help="Compute source and native artifact digests inside the read-only desktop task")
    a=p.parse_args()
    if a.desktop_native:
        require(all((a.native_cli,a.native_worker,a.native_workspace)) and not a.trusted_images and
                not any((a.source_sha256,a.native_cli_sha256,a.native_worker_sha256,a.reference,a.model,a.binary_model,a.localization_model)),
                "Desktop quality maps require isolated model-free native inputs")
        a.source_sha256=digest(a.source)
        a.native_cli_sha256=digest(a.native_cli)
        a.native_worker_sha256=digest(a.native_worker)
    require(a.source_sha256 and not a.output.exists() and digest(a.source)==a.source_sha256,"Source/output identity")
    require(bool(a.reference)==bool(a.reference_sha256) and (not a.reference or digest(a.reference)==a.reference_sha256),"Reference identity")
    assets=(a.model,a.model_sha256,a.manifest,a.manifest_sha256)
    require(all(assets) or not any(assets),"Complete model identity")
    native=(a.native_cli,a.native_cli_sha256,a.native_worker,a.native_worker_sha256,a.native_workspace)
    require(all(native) or not any(native),"Complete native decoder identity required")
    require(bool(all(native)) != bool(a.trusted_images),"Select native isolation or explicitly trusted image decoding")
    def load(path,sha):
        if all(native):
            from intelligence.image_forensics.image_native_pixels import decode
            return decode(path,sha,a.native_cli,a.native_cli_sha256,a.native_worker,a.native_worker_sha256,a.native_workspace)
        return read_image(path)
    x=load(a.source,a.source_sha256);a.output.mkdir();ys,xs,layers=quality_maps(x)
    e={"schema":1,"source_sha256":a.source_sha256,"source_shape":list(x.shape),"coordinates":"native decoder pixel coordinates" if all(native) else "EXIF-oriented native pixels",
        "decode_policy":"native_appcontainer_rgb8" if all(native) else "trusted_python",
        "color_management_certified":False if all(native) else None,
        "palette":"TURBO low-to-high; gray means unsupported; no per-image rescaling",
        "quality":export_group(a.output,"quality",x,ys,xs,layers),"review_only":True,"mutation_authorized":False}
    if a.reference:
        ref=load(a.reference,a.reference_sha256)
        if ref.shape==x.shape and np.array_equal(ref,x):
            match={"verified_containment":True,"identical_decoded_pixels":True,"regions":[{"verified":True,"matrix":np.eye(3).tolist()}]}
        else:match=compare(ref,x)
        regions=[v for v in match["regions"] if v["verified"]]
        e["registration"]=match
        e["reference_sha256"]=a.reference_sha256
        # Export each verified map separately; no merging conflicting hypotheses.
        e["registered"]=[]
        for i,region in enumerate(regions):
            yy,xx,m=registered_maps(ref,x,np.asarray(region["matrix"]),region.get("target_polygon"))
            e["registered"].append(export_group(a.output,f"region-{i+1}",x,yy,xx,m))
    if a.model:
        require(a.manifest.stat().st_size<=65536 and digest(a.manifest)==a.manifest_sha256,"Model manifest identity")
        session=session_for(a.model,a.model_sha256);manifest=json.loads(a.manifest.read_text(encoding="utf-8"))
        yy,xx,m=forensic_maps(x,session,manifest)
        e["forensics"]=export_group(a.output,"forensic",x,yy,xx,m)
        e.update(model_sha256=a.model_sha256,manifest_sha256=a.manifest_sha256,localization_qualified=False)
        require(digest(a.model)==a.model_sha256 and digest(a.manifest)==a.manifest_sha256,"Model changed")
    if a.binary_model:
        from intelligence.image_forensics.image_binary_forensics import open_model,score,DETECTRA_SHA
        session=open_model(a.binary_model);h,w=x.shape[:2];tile=384
        yy=list(range(0,h,tile))+[h];xx=list(range(0,w,tile))+[w]
        require((len(yy)-1)*(len(xx)-1)<=256,"Binary patch budget")
        z=layer(yy,xx,"uncalibrated_binary_score",[0,1],"AI-generated patch classifier score, not AI edit localization")
        for i,(a0,b0) in enumerate(zip(yy,yy[1:])):
            for j,(c0,d0) in enumerate(zip(xx,xx[1:])):
                if b0-a0==tile and d0-c0==tile:set_value(z,i,j,score(x[a0:b0,c0:d0],session))
        e["binary_forensics"]={"whole_image_score":score(x,session),"model_sha256":DETECTRA_SHA,
            "localization_qualified":False,"maps":export_group(a.output,"binary",x,yy,xx,{"ai_generated":z})}
        require(digest(a.binary_model)==DETECTRA_SHA,"Binary model changed")
    loc=(a.localization_model,a.localization_manifest,a.localization_model_sha256,a.localization_manifest_sha256)
    require(all(loc) or not any(loc),"Complete localization assets required")
    if all(loc):
        from intelligence.image_forensics.image_localization import infer,export
        require(a.localization_manifest.stat().st_size<=65536 and digest(a.localization_manifest)==a.localization_manifest_sha256,"Localization manifest identity")
        model=session_for(a.localization_model,a.localization_model_sha256)
        manifest=json.loads(a.localization_manifest.read_text(encoding="utf-8"))
        e["localization"]={"manipulation":export(x,infer(x,model,manifest),a.output,existing_group=True)}
        require(digest(a.localization_model)==a.localization_model_sha256 and digest(a.localization_manifest)==a.localization_manifest_sha256,"Localization assets changed")
        e["localization_model_sha256"]=a.localization_model_sha256
        e["localization_manifest_sha256"]=a.localization_manifest_sha256
    require(digest(a.source)==a.source_sha256 and (not a.reference or digest(a.reference)==a.reference_sha256),"Source changed")
    e["complete"]=True
    with (a.output/"evidence.json").open("x",encoding="utf-8") as f:json.dump(e,f,indent=2,allow_nan=False)
    print(json.dumps({"complete":True,"output":str(a.output),"source_sha256":a.source_sha256}))
if __name__=="__main__":main()
