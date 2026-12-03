"""Read-only, content-bound keeper recommendations; no perceptual MOS claim.

Only directly verified duplicate groups are considered. Higher resolution
alone is not proof of better quality (upscaling is possible). Recommendations
are withheld unless one member dominates under explicit conservative rules.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
from contextlib import closing
import json
import math
from pathlib import Path
import sqlite3
import subprocess
from intelligence.library_intelligence.scale_library_review import digest, require, FULL

from intelligence.perceptual_quality.quality_calibration import direction_allowed, preference, preference_evidence, load_model
from intelligence.perceptual_quality.quality_mos_calibration import load_model as load_mos_model, predict as predict_mos
from intelligence.perceptual_quality.quality_joint_recommendation import load_metadata, load_references, joint_choose, audio_count

def assess(report, media):
    require(report["review_only"] is True,"Invalid quality report")
    if media=="image":
        require(report.get("quality_scope","single_full_image")=="single_full_image", "Sequence quality needs a sequence-specific preference model")
        require(report.get("sample_domain","native_rgb8")=="native_rgb8", "Projected quality is not calibrated for keeper selection")
    w,h=report["width"],report["height"]
    require(type(w) is int and type(h) is int and 0<w<=32768 and 0<h<=32768 and w*h<=64*1024*1024,"Invalid geometry")
    q=report["quality"] if media=="image" else report
    values={k:q[k] for k in ("clipped_fraction","laplacian_energy","edge_energy","flat_noise_proxy","block_excess_normalized")}
    values["luma_stddev"]=q["luma_stddev"] if media=="image" else q["mean_luma_stddev"]
    require(all(math.isfinite(v) and v>=0 for v in values.values()),"Invalid quality measurements")
    require(values["clipped_fraction"]<=1 and values["block_excess_normalized"]<=1 and values["luma_stddev"]<=1,
            "Invalid normalized metric")
    nss=report["natural_statistics"]
    require(isinstance(nss,list) and len(nss)==6 and all(math.isfinite(x) and 0<=x<=1 for x in nss),"Invalid natural statistics")
    values["natural_statistics"]=nss
    p=q["perceptual"]
    keys=("blur_reblur","blur_support","haar_noise_mad","weak_grid","grid_support","ringing_proxy")
    require(all(math.isfinite(p[k]) and 0<=p[k]<=1 for k in keys) and
            type(p["noise_samples"]) is int and 0<=p["noise_samples"]<=q["sampled_pixels"],"Invalid perceptual evidence")
    values["perceptual"]={k:p[k] for k in (*keys,"noise_samples")}
    if media=="video":
        require(report["quality_scope"] in ("sampled_full_visible_frames","all_decoded_visible_frames") and report["sample_count"]>0,"Invalid video scope")
        require(type(q["color_profile"]) is int and 0<=q["color_profile"]<=3 and
                math.isfinite(q["duration_estimate_seconds"]) and q["duration_estimate_seconds"]>0,"Invalid video metadata")
        t=q["temporal_quality"]
        require(all(math.isfinite(t[k]) and 0<=t[k]<=1 for k in ("p90_blur","p90_noise","p90_weak_grid")),"Invalid temporal quality")
        values.update(color_profile=q["color_profile"],duration_estimate_seconds=q["duration_estimate_seconds"],
                      temporal_quality={k:t[k] for k in ("p90_blur","p90_noise","p90_weak_grid")})
    return dict(width=w,height=h,**values)

def dominates(a,b,model=None,media="image"):
    if not direction_allowed(a,b,media):return False
    x,y=a["perceptual"],b["perceptual"]
    if model is not None:
        return preference(a,b,model,media)==1
    # Uncalibrated fallback: resolution alone never qualifies. Require
    # independent, materially improved measurements with no major regression.
    better=(x["blur_reblur"]+.12<y["blur_reblur"],
            x["haar_noise_mad"]+.015<y["haar_noise_mad"],
            x["weak_grid"]+.12<y["weak_grid"] and y["grid_support"]>=.15,
            a["clipped_fraction"]+.02<b["clipped_fraction"])
    return sum(better)>=2

def choose(rows,model=None,media="image"):
    winners=[x for x in rows if all(x is y or dominates(x["quality"],y["quality"],model,media) for y in rows)]
    return winners[0]["id"] if len(rows)>1 and len(winners)==1 else None

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("database","workspace","cli","image-worker","video-worker","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--max-files",type=int,default=1000)
    p.add_argument("--trusted-image-version-review",action="store_true",help="Additional conservative full-field image evidence; can veto a recommendation")
    p.add_argument("--calibration",type=Path)
    p.add_argument("--calibration-sha256")
    for name in ("mos-model","joint-metadata","reference-evidence"):
        p.add_argument("--"+name,type=Path);p.add_argument("--"+name+"-sha256")
    a=p.parse_args()
    require(1<=a.max_files<=10000,"Invalid quality work budget")
    require(bool(a.calibration)==bool(a.calibration_sha256),"Supply both calibration artifact and digest")
    model=load_model(a.calibration,a.calibration_sha256) if a.calibration else None
    for key in ("mos_model","joint_metadata","reference_evidence"):
        require(bool(getattr(a,key))==bool(getattr(a,key+"_sha256")),"Evidence requires path and digest")
    require(not (a.joint_metadata or a.reference_evidence) or a.mos_model,"Joint evidence requires qualified MOS")
    mos=load_mos_model(a.mos_model,a.mos_model_sha256) if a.mos_model else None
    metadata=load_metadata(a.joint_metadata,a.joint_metadata_sha256) if a.joint_metadata else {}
    references=load_references(a.reference_evidence,a.reference_evidence_sha256) if a.reference_evidence else {}
    dbpath=a.database.resolve(strict=True)
    ws=a.workspace.resolve(strict=True)
    out=a.output.resolve()
    require(not out.exists(),"Evidence exists")
    before=digest(dbpath)
    if a.joint_metadata:
        require(json.loads(a.joint_metadata.read_text(encoding="utf-8"))["review_sha256"]==before,"Metadata belongs to another review")
    workers={m:(x.resolve(strict=True),digest(x)) for m,x in
             (("image",a.image_worker),("video",a.video_worker))}
    with closing(sqlite3.connect(dbpath.as_uri()+"?mode=ro",uri=True)) as db:
        require(db.execute("SELECT value FROM metadata WHERE key='status'").fetchone()==("complete",),"Incomplete review")
        root=Path(db.execute("SELECT value FROM metadata WHERE key='library'").fetchone()[0]).resolve(strict=True)
        require(not out.is_relative_to(root) and not ws.is_relative_to(root) and not root.is_relative_to(ws),"Unsafe output")
        groups=db.execute("SELECT representative FROM grouped WHERE category='near' GROUP BY representative ORDER BY representative").fetchall()
        total=db.execute("SELECT count(*) FROM grouped WHERE category='near'").fetchone()[0]
        require(total<=a.max_files,"Quality work budget exceeded")
        results=[]
        for (rep,) in groups:
            members=db.execute("""SELECT f.id,f.path,f.media,f.sha FROM grouped g JOIN file f ON f.id=g.member
                WHERE g.category='near' AND g.representative=? ORDER BY f.id""",(rep,)).fetchall()
            require(len(members)>=2 and len({x[2] for x in members})==1,"Invalid duplicate group")
            for i,x in enumerate(members):
                for y in members[i+1:]:
                    edge=db.execute("SELECT kind FROM edge WHERE a=? AND b=?",(x[0],y[0])).fetchone()
                    require(edge and edge[0] in FULL,"No direct full-copy evidence")
            rows=[]
            for ident,rel,media,sha in members:
                source=(root/rel).resolve(strict=True)
                require(source.is_relative_to(root) and digest(source)==sha,"Stale media evidence")
                worker,worker_sha=workers[media]
                command="video-quality-all-frames-appcontainer" if mos and media=="video" else media+"-quality-appcontainer"
                proc=subprocess.run([str(a.cli),command,str(ws),str(worker),
                    str(worker.stat().st_size),worker_sha,str(source)],capture_output=True,timeout=600)
                require(proc.returncode==0,proc.stderr.decode("utf-8",errors="replace")[-4000:])
                raw=json.loads(proc.stdout)
                q=assess(raw,media)
                row={"id":ident,"path":rel,"sha256":sha,"quality":q}
                if mos:
                    row.update(native_quality=raw,mos=predict_mos(raw,media,mos))
                    if media=="video" and audio_count(metadata.get(sha))==1:
                        try:
                            audio=subprocess.run([str(a.cli),"audio-quality-appcontainer",str(ws),str(worker),
                                str(worker.stat().st_size),worker_sha,str(source)],capture_output=True,timeout=600)
                            require(audio.returncode==0,audio.stderr.decode(errors="replace")[-4000:])
                            ar=json.loads(audio.stdout);require(ar["review_only"] is True,"Invalid audio report")
                            row["audio_quality"]=ar["audio"]
                        except (ValueError,KeyError,subprocess.SubprocessError) as exc:row["audio_evidence_error"]=str(exc)
                require(digest(source)==sha,"Media changed during quality measurement")
                rows.append(row)
            media=members[0][2]
            joint=[]
            scope="visual_only_audio_and_metadata_require_review" if media=="video" else "visual_only"
            if mos and media=="video":
                worker,worker_sha=workers["video"]
                def compare_audio(left,right):
                    x,y=(root/left["path"]).resolve(strict=True),(root/right["path"]).resolve(strict=True)
                    require(digest(x)==left["sha256"] and digest(y)==right["sha256"],"Audio source mismatch")
                    try:
                        proc=subprocess.run([str(a.cli),"audio-compare-appcontainer",str(ws),str(worker),
                            str(worker.stat().st_size),worker_sha,str(x),str(y)],capture_output=True,timeout=600)
                        require(proc.returncode==0,proc.stderr.decode(errors="replace")[-4000:])
                        result=json.loads(proc.stdout)
                    except (ValueError,subprocess.SubprocessError) as exc:result={"verified":False,"error":str(exc)}
                    require(digest(x)==left["sha256"] and digest(y)==right["sha256"],"Audio source changed")
                    return result
                winner,joint=joint_choose(rows,metadata,references,compare_audio)
                scope="calibrated_visual_audio_metadata_conservative"
            elif mos:
                eligible=[x for x in rows if x["mos"].get("score") is not None and all(x is y or
                    (y["mos"].get("score") is not None and x["mos"]["lower"]>y["mos"]["upper"]) for y in rows)]
                winner=eligible[0]["id"] if len(eligible)==1 else None
                scope="calibrated_visual_image_metadata_unverified"
            else:winner=choose(rows,model,media)
            confidence=[]
            if not mos and model is not None and winner is not None:
                best=next(x for x in rows if x["id"]==winner)
                confidence=[{"against":x["id"],**preference_evidence(best["quality"],x["quality"],model,media)}
                            for x in rows if x is not best]
            version_evidence=None
            if media=="image" and a.trusted_image_version_review:
                from intelligence.image_forensics.image_precision_review import read_image
                from intelligence.image_forensics.image_version_review import select_group
                if len(rows)<=16:
                    version_evidence=select_group([read_image(root/x["path"]) for x in rows])
                    preferred=version_evidence["preferred_index"]
                    if preferred is None or rows[preferred]["id"]!=winner:
                        winner=None
                else:
                    version_evidence={"status":"group_budget_exceeded"};winner=None
                scope+="_full_field_and_quality_veto"
            results.append({"representative":rep,"suggested_keeper":winner,"members":rows,"pair_margin_evidence":confidence,
                            "recommendation_scope":scope,"joint_pair_evidence":joint,"image_version_evidence":version_evidence})
        for group in results:
            for row in group["members"]:
                require(digest(root/row["path"])==row["sha256"],"Media changed before publication")
    require(digest(dbpath)==before and all(digest(w)==s for w,s in workers.values()),"Evidence or worker changed")
    if a.calibration:require(digest(a.calibration)==a.calibration_sha256,"Calibration changed")
    for key in ("mos_model","joint_metadata","reference_evidence"):
        path=getattr(a,key)
        if path:require(digest(path)==getattr(a,key+"_sha256"),"Joint evidence changed")
    result={"complete":True,"review_only":True,"mutation_authorized":False,
            "calibrated_perceptual_score":mos is not None,"calibrated_preference":model is not None,
            "mos_model_sha256":a.mos_model_sha256,"joint_metadata_sha256":a.joint_metadata_sha256,
            "reference_evidence_sha256":a.reference_evidence_sha256,
            "calibration_sha256":a.calibration_sha256,"review_sha256":before,"groups":results}
    with out.open("x",encoding="utf-8") as stream:
        json.dump(result,stream,indent=2,allow_nan=False)
    print(json.dumps({"complete":True,"groups":len(results),"recommended":sum(x["suggested_keeper"] is not None for x in results)}))
if __name__=="__main__":
    main()
