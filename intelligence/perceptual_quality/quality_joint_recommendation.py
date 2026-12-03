"""Conservative joint video keeper review; never authorizes file mutation.

MOS is an independently qualified estimate. Audio must be directly verified
and stream metadata preserved. Missing/unsupported evidence means abstention.
The metadata collector is for explicitly trusted corpora only.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
import math
from pathlib import Path
import sqlite3
from contextlib import closing
from intelligence.perceptual_quality.quality_reference_review import bounded_json,digest,require

def collect_metadata(ffprobe,path,timeout=60):
    data=bounded_json([str(ffprobe),"-v","error","-protocol_whitelist","file,pipe",
        "-show_streams","-show_format","-show_chapters","-of","json",str(path)],timeout)
    streams=data["streams"];require(1<=len(streams)<=64,"Unsupported stream inventory")
    relevant=("title","comment","description","artist","album","date","creation_time","copyright")
    def tags(source,keys):
        values=source.get("tags",{})
        return {k:values[k] for k in keys if k in values}
    result={"streams":[],"chapters":data.get("chapters",[]),"tags":tags(data["format"],relevant)}
    for s in streams:
        kind=s["codec_type"]
        result["streams"].append({"type":kind,"codec":s.get("codec_name"),"language":s.get("tags",{}).get("language"),
            "tags":tags(s,("title","handler_name")),"disposition":s.get("disposition",{}),
            "channels":s.get("channels"),"sample_rate":int(s.get("sample_rate") or 0),
            "channel_layout":s.get("channel_layout"),"width":s.get("width"),"height":s.get("height"),
            "color_primaries":s.get("color_primaries"),"color_transfer":s.get("color_transfer"),
            "color_space":s.get("color_space"),"color_range":s.get("color_range"),
            "side_data":s.get("side_data_list",[])})
    duration=float(data["format"]["duration"])
    require(math.isfinite(duration) and duration>0,"Invalid media duration")
    result["duration_seconds"]=duration
    return result

def load_metadata(path,expected):
    require(digest(path)==expected,"Metadata evidence digest mismatch")
    obj=json.loads(Path(path).read_text(encoding="utf-8"))
    require(obj["schema"]==1 and obj["scope"]=="trusted_corpus_ffprobe_stream_inventory" and
            obj["provenance"].strip() and len(obj["probe_sha256"])==64 and isinstance(obj["files"],dict),
            "Invalid metadata evidence")
    return obj["files"]

def load_references(path,expected):
    require(digest(path)==expected,"Reference evidence digest mismatch")
    rows=json.loads(Path(path).read_text(encoding="utf-8"))
    require(isinstance(rows,list) and len(rows)<=100000,"Invalid reference evidence list")
    out={}
    for row in rows:
        key=row["candidate_sha256"]
        require(key not in out and row["complete"] is True and row["review_only"] is True and
                row["mutation_authorized"] is False and row["scope"]=="registered_full_reference_decoded_frames" and
                len(key)==len(row["source_sha256"])==64,"Invalid independent reference evidence")
        out[key]=row
    return out

def metadata_guard(a,b):
    if not a or not b:return False,"missing_stream_inventory"
    try:
        sa,sb=a["streams"],b["streams"]
        # Attached pictures, subtitle data, chapters, multiple audio tracks,
        # and other payloads are not proved equivalent by a stream inventory.
        if (a["chapters"] or b["chapters"] or len(sa)!=len(sb) or
            sum(s["type"]=="video" for s in sa)!=1 or sum(s["type"]=="video" for s in sb)!=1 or
            sum(s["type"]=="audio" for s in sa)>1 or sum(s["type"]=="audio" for s in sb)>1 or
            any(s["type"] not in ("video","audio") for s in (*sa,*sb))):
            return False,"unverified_auxiliary_stream_or_chapter"
        if any(a["tags"].get(k)!=v for k,v in b["tags"].items()):return False,"metadata_loss"
        if abs(a["duration_seconds"]-b["duration_seconds"])>.15:return False,"container_duration_mismatch"
        by_type={s["type"]:s for s in sa}
        for old in sb:
            new=by_type.get(old["type"])
            if new is None:return False,"stream_missing"
            if new["language"]!=old["language"] or new["disposition"]!=old["disposition"] or new["side_data"]!=old["side_data"]:
                return False,"stream_metadata_mismatch"
            if any(new["tags"].get(k)!=v for k,v in old["tags"].items()):return False,"stream_tag_loss"
            if new["type"]=="video":
                if any(new[k]!=old[k] for k in ("color_primaries","color_transfer","color_space","color_range")):
                    return False,"color_metadata_mismatch"
            else:
                if (new["channels"]!=old["channels"] or new["sample_rate"]<old["sample_rate"] or
                    new["channel_layout"]!=old["channel_layout"]):return False,"audio_layout_or_rate_regression"
        return True,"preserved_inventory"
    except (KeyError,TypeError,ValueError):return False,"invalid_stream_inventory"

def audio_count(metadata):
    return sum(x["type"]=="audio" for x in metadata["streams"]) if metadata else None

def cadence_guard(a,b):
    try:
        if a["quality_scope"]!=b["quality_scope"] or a["quality_scope"]!="all_decoded_visible_frames":
            return False
        x,y=a["frame_cadence"],b["frame_cadence"]
        if not (x["regular_cadence_supported"] and y["regular_cadence_supported"]):
            # VFR content needs actual timeline equivalence, not a guessed FPS.
            return False
        if abs(x["nominal_fps"]-y["nominal_fps"])>max(.05,.02*y["nominal_fps"]):return False
        if x["frames"]!=y["frames"]:return False
        return all(x[k]<=y[k] for k in ("missing_nominal_slots","long_gap_candidates","bracketed_hold_transitions"))
    except (KeyError,TypeError,ValueError):return False

def reference_guard(a,b,references):
    x,y=a["native_quality"],b["native_quality"]
    if (x["width"],x["height"])==(y["width"],y["height"]):return True
    ra,rb=references.get(a["sha256"]),references.get(b["sha256"])
    if not ra or not rb:return False
    try:
        if (ra["source_sha256"]!=rb["source_sha256"] or
            ra["reference_size"]!=rb["reference_size"] or
            ra.get("display_profile_sha256")!=rb.get("display_profile_sha256") or
            ra["candidate_size"]!=[x["width"],x["height"]] or rb["candidate_size"]!=[y["width"],y["height"]]):
            return False
        for r in (ra,rb):
            if r["reference_coverage"]<1 or r["candidate_coverage"]<1:return False
        ma,mb=ra["metrics"],rb["metrics"]
        return (ma["ssim"]["mean"]>mb["ssim"]["mean"]+.005 and
                ma["highband_correlation"] is not None and mb["highband_correlation"] is not None and
                ma["highband_correlation"]["mean"]>=mb["highband_correlation"]["mean"] and
                ma["mse"]["mean"]<=mb["mse"]["mean"])
    except (KeyError,TypeError,ValueError):return False

def audio_guard(a,b,match):
    try:
        if not a or not b or not match or match.get("review_only") is not True or match.get("verified") is not True:return False
        if min(match["left_coverage"],match["right_coverage"])<.98 or match["mean_similarity"]<.97:return False
        if abs(match["left_start_ms"]-match["right_start_ms"])>100:return False
        if abs(a["decoded_seconds"]-b["decoded_seconds"])>.15:return False
        if a["channels"]!=b["channels"] or a["rate"]<b["rate"]:return False
        if a["pcm_clipped_fraction"]>b["pcm_clipped_fraction"]+.001:return False
        if a["informative_fraction"]+.02<b["informative_fraction"]:return False
        if not all(math.isfinite(float(v)) for q in (a,b) for v in q.values()):return False
        return True
    except (KeyError,TypeError,ValueError):return False

def joint_choose(rows,metadata,references,compare_audio):
    require(len(rows)>=2 and len(rows)<=100,"Joint group budget")
    decisions=[];winners=[]
    for a in rows:
        accepted=True
        for b in rows:
            if a is b:continue
            qa,qb=a["mos"],b["mos"]
            reason=None;match=None
            if (qa.get("score") is None or qb.get("score") is None or qa.get("domain")!=qb.get("domain") or
                qa["lower"]<=qb["upper"]):reason="visual_mos_intervals_overlap_or_unqualified"
            ma,mb=metadata.get(a["sha256"]),metadata.get(b["sha256"])
            if reason is None:
                okay,why=metadata_guard(ma,mb)
                if not okay:reason=why
            if reason is None and not cadence_guard(a["native_quality"],b["native_quality"]):reason="cadence_unverified_or_regression"
            if reason is None and not reference_guard(a,b,references):reason="cross_resolution_reference_required"
            if reason is None and audio_count(ma)==1:
                match=compare_audio(a,b)
                if not audio_guard(a.get("audio_quality"),b.get("audio_quality"),match):reason="audio_equivalence_or_quality_unverified"
            decisions.append({"candidate":a["id"],"against":b["id"],"passed":reason is None,
                              "reason":reason,"audio_match":match})
            if reason is not None:accepted=False
        if accepted:winners.append(a["id"])
    return (winners[0] if len(winners)==1 else None),decisions

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("database","ffprobe","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--trusted-corpus",action="store_true",required=True)
    p.add_argument("--provenance",required=True)
    p.add_argument("--max-files",type=int,default=1000)
    a=p.parse_args()
    require(a.provenance.strip() and 1<=a.max_files<=10000 and not a.output.exists(),"Invalid metadata policy")
    dbpath=a.database.resolve(strict=True);ffprobe=a.ffprobe.resolve(strict=True);before=digest(dbpath);probe_sha=digest(ffprobe)
    with closing(sqlite3.connect(dbpath.as_uri()+"?mode=ro",uri=True)) as db:
        require(db.execute("SELECT value FROM metadata WHERE key='status'").fetchone()==("complete",),"Incomplete database")
        root=Path(db.execute("SELECT value FROM metadata WHERE key='library'").fetchone()[0]).resolve(strict=True)
        require(not a.output.resolve().is_relative_to(root),"Unsafe evidence destination")
        rows=db.execute("""SELECT DISTINCT f.path,f.sha FROM grouped g JOIN file f ON f.id=g.member
            WHERE g.category='near' AND f.media='video' ORDER BY f.path""").fetchall()
        require(len(rows)<=a.max_files,"Metadata work budget")
        files={}
        for rel,sha in rows:
            path=(root/rel).resolve(strict=True)
            require(path.is_relative_to(root) and digest(path)==sha,"Metadata source mismatch")
            files[sha]=collect_metadata(ffprobe,path)
            require(digest(path)==sha,"Metadata source changed")
    require(digest(dbpath)==before and digest(ffprobe)==probe_sha,"Metadata dependency changed")
    with a.output.open("x",encoding="utf-8") as stream:json.dump({"schema":1,"scope":"trusted_corpus_ffprobe_stream_inventory",
        "provenance":a.provenance,"probe_sha256":probe_sha,"review_sha256":before,"files":files},stream,indent=2,allow_nan=False)
    print(json.dumps({"files":len(files),"output":str(a.output)}))

if __name__=="__main__":main()
