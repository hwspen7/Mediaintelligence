"""Fuse independently verified audio and visual edit timelines.

Both modalities must agree on their source and target interval, direction
and time mapping. Audio-only matches (e.g. a reused soundtrack) and visual
matches with replaced audio are separate evidence, never duplicates.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
import math
from pathlib import Path
import subprocess
from intelligence.audio_intelligence.audio_edit_review import observe,review,digest,require,HOP

def overlap(a,b):
    return max(0.,min(a[1],b[1])-max(a[0],b[0]))

def fuse(video,audio):
    require(video.get("review_only") is True and video.get("mutation_authorized") is False and
            audio.get("review_only") is True and audio.get("mutation_authorized") is False,"Invalid multimodal review")
    if video.get("search_incomplete") or audio.get("search_incomplete") or video.get("source_ambiguous") or audio.get("ambiguous"):
        return {"status":"uncertain","corroborated":[],"review_only":True,"mutation_authorized":False}
    sp=video["source_period_ms"]/1000;tp=video["target_period_ms"]/1000
    require(sp in (.25,1.,5.) and tp in (.25,1.,5.),"Invalid visual timeline")
    support=[]
    for v in video["segments"]:
        if v["reverse"]:continue  # audio reverse is not yet supported
        vs=(v["source_first"]*sp,(v["source_last"]+1)*sp)
        vt=(v["target_first"]*tp,(v["target_last"]+1)*tp)
        vr=v["speed_ratio"]
        if vr<=0:continue
        for a in audio["segments"]:
            ss=(a["source_first"]*HOP,(a["source_last"]+1)*HOP)
            st=(a["target_first"]*HOP,(a["target_last"]+1)*HOP)
            common=(max(vt[0],st[0]),min(vt[1],st[1]))
            duration=common[1]-common[0]
            if duration<1 or overlap(vs,ss)<.75*min(vs[1]-vs[0],ss[1]-ss[0]):continue
            ar=a["rate"]
            if abs(ar/vr-1)>.12:continue
            # Visual localization has sample-period granularity. Agreement
            # is tested at both common interval endpoints, not just a start.
            error=max(abs(vs[0]+vr*(t-vt[0])-(ss[0]+ar*(t-st[0]))) for t in common)
            tolerance=sp+tp*vr+.16
            if error>tolerance:continue
            support.append({"source_video_interval_seconds":list(vs),"target_overlap_seconds":list(common),
                "audio_source_interval_seconds":list(ss),"rate":ar,"pitch":a["pitch"],"max_mapping_error_seconds":error,
                "visual_similarity":v["mean_similarity"],"audio_similarity":a["mean_similarity"]})
    intervals=sorted(tuple(x["target_overlap_seconds"]) for x in support)
    merged=[]
    for start,end in intervals:
        if merged and start<=merged[-1][1]:merged[-1]=(merged[-1][0],max(end,merged[-1][1]))
        else:merged.append((start,end))
    duration=sum(end-start for start,end in merged)
    status="corroborated_excerpt" if support else ("modality_conflict" if video["segments"] and audio["segments"] else
        "visual_only" if video["segments"] else "audio_only" if audio["segments"] else "no_match")
    return {"status":status,"corroborated":support,"corroborated_target_seconds":duration,
        "review_only":True,"mutation_authorized":False,"whole_track_equivalence_proven":False}

def compare(cli,worker,workspace,left,right):
    hashes=[digest(x) for x in (cli,worker,left,right)]
    args=[str(cli),"video-edit-review-appcontainer",str(workspace),str(worker),str(worker.stat().st_size),hashes[1],str(left),str(right),"1000","1000"]
    p=subprocess.run(args,capture_output=True,timeout=600)
    require(p.returncode==0,p.stderr.decode(errors="replace")[-4000:])
    v=json.loads(p.stdout);a=review(observe(cli,workspace,worker,left),observe(cli,workspace,worker,right))
    require([digest(x) for x in (cli,worker,left,right)]==hashes,"Multimodal source or tool changed")
    return {"source_sha256":hashes[2],"target_sha256":hashes[3],"audio":a,"video":v,"fusion":fuse(v,a),
        "review_only":True,"mutation_authorized":False}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("cli","worker","workspace","left","right","output"):p.add_argument("--"+k,type=Path,required=True)
    a=p.parse_args();require(not a.output.exists(),"Evidence exists")
    result=compare(a.cli,a.worker,a.workspace,a.left,a.right)
    with a.output.open("x",encoding="utf-8") as stream:json.dump(result,stream,indent=2,allow_nan=False)
    print(json.dumps({"status":result["fusion"]["status"],"report":str(a.output)}))

if __name__=="__main__":main()
