"""Validate actual playback telemetry independently of encoded PTS diagnostics.

One uninterrupted normal-rate playback session; no seeks or speed changes.
The caller supplies the player event trace. Encoded repeats are not stalls.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
import math
from pathlib import Path
from intelligence.perceptual_quality.quality_reference_review import digest,require

def analyze(records):
    require(isinstance(records,list) and 3<=len(records)<=2000000,"Invalid playback trace extent")
    head,foot=records[0],records[-1]
    require(head["kind"]=="header" and head["schema"]==1 and head["playback_rate"]==1 and
            isinstance(head["session_id"],str) and head["session_id"] and
            isinstance(head["source_sha256"],str) and len(head["source_sha256"])==64 and
            not set(head["source_sha256"])-set("0123456789abcdef") and head["expected_frames"]>0,
            "Invalid playback header")
    require(foot["kind"]=="footer" and foot["complete"] is True and foot["session_id"]==head["session_id"],
            "Incomplete playback session")
    start=head["start_ns"];end=foot["end_ns"]
    require(type(start) is int and type(end) is int and 0<=start<end,"Invalid playback clock")
    last=start;stall=None;stalled=0;stalls=0;presented=0;dropped=0;last_index=-1;last_pts=None
    jitter=[];prior_presented=None
    for row in records[1:-1]:
        wall=row["wall_ns"];kind=row["kind"]
        require(type(wall) is int and last<=wall<=end,"Nonmonotonic playback event")
        last=wall
        if kind=="stall_begin":
            require(stall is None,"Overlapping stall");stall=wall
        elif kind=="stall_end":
            require(stall is not None and wall>stall,"Invalid stall completion")
            stalled+=wall-stall;stalls+=1;stall=None
        elif kind in ("presented","dropped"):
            index=row["frame_index"];pts=row["pts_ns"]
            require(type(index) is int and index==last_index+1 and type(pts) is int and
                    pts>=0 and (last_pts is None or pts>last_pts),"Incomplete frame disposition or invalid PTS")
            last_index=index;last_pts=pts
            if kind=="presented":
                require(stall is None,"Presentation during reported stall")
                if prior_presented:
                    old_wall,old_pts,old_stall=prior_presented
                    jitter.append(abs((wall-old_wall)-(pts-old_pts)-(stalled-old_stall))/1e6)
                prior_presented=(wall,pts,stalled);presented+=1
            else:dropped+=1
        else:raise ValueError("Unsupported playback event")
    require(stall is None and presented>0 and presented+dropped==head["expected_frames"] and
            foot["presented_frames"]==presented and foot["dropped_frames"]==dropped and stalled<=end-start,
            "Playback disposition totals mismatch")
    jitter.sort()
    return {"complete":True,"scope":"supplied_player_telemetry","session_id":head["session_id"],
        "source_sha256":head["source_sha256"],"presented_frames":presented,"dropped_frames":dropped,
        "drop_fraction":dropped/(presented+dropped),"stall_count":stalls,"stall_seconds":stalled/1e9,
        "stall_fraction":stalled/(end-start),"wall_seconds":(end-start)/1e9,
        "presentation_jitter_p95_ms":jitter[math.ceil(.95*len(jitter))-1] if jitter else None,
        "review_only":True,"mutation_authorized":False}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("trace","source","output"):p.add_argument("--"+name,type=Path,required=True)
    a=p.parse_args()
    require(a.trace.stat().st_size<=256*1024*1024 and not a.output.exists(),"Trace or evidence budget")
    before=digest(a.trace);source=digest(a.source)
    with a.trace.open(encoding="utf-8") as stream:
        rows=[json.loads(line) for line in stream if line.strip()]
    report=analyze(rows)
    require(report["source_sha256"]==source and digest(a.source)==source and digest(a.trace)==before,
            "Trace source identity mismatch")
    report["trace_sha256"]=before
    with a.output.open("x",encoding="utf-8") as stream:json.dump(report,stream,indent=2,allow_nan=False)

if __name__=="__main__":main()
