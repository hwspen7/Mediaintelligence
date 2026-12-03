"""Reverse and individual-channel excerpt review using isolated native fingerprints.

Channel numbering is one-based. Reversed matches map back to original target
coordinates; the window-start convention has a 128 ms analysis window.
Neither channel match nor reverse match proves whole-file equivalence.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
from pathlib import Path
import subprocess
from intelligence.audio_intelligence.audio_edit_review import digest,require,review

def observe_channel(cli,workspace,worker,source,channel):
    require(1<=channel<=8,"Invalid channel")
    sha=digest(source);worker_sha=digest(worker)
    proc=subprocess.run([str(cli),"audio-channel-fingerprint-appcontainer",str(workspace),str(worker),
        str(worker.stat().st_size),worker_sha,str(source),str(channel)],capture_output=True,timeout=600)
    require(proc.returncode==0,proc.stderr.decode(errors="replace")[-5000:])
    obj=json.loads(proc.stdout)
    require(obj["source_sha256"]==sha==digest(source) and obj["selected_channel"]==channel and
        digest(worker)==worker_sha,"Channel observation changed")
    return obj

def compare_channels(left,right):
    forward=review(left,right)
    reverse=review(left,dict(right,frames=list(reversed(right["frames"]))))
    n=len(right["frames"])
    for seg in reverse["segments"]:
        first,last=seg["target_first"],seg["target_last"]
        seg["target_first"],seg["target_last"]=n-1-last,n-1-first
        seg["reverse"]=True
    reverse["segments"].sort(key=lambda x:x["target_first"])
    for seg in forward["segments"]:seg["reverse"]=False
    # Do not invent a unique orientation if both hypotheses are plausible.
    ambiguous=forward["verified"] and reverse["verified"]
    return {"review_only":True,"mutation_authorized":False,"orientation_ambiguous":ambiguous,
        "forward":forward,"reverse":reverse,"scope":"selected_channel_excerpt_evidence"}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("cli","worker","workspace","left","right","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--left-channel",type=int,required=True);p.add_argument("--right-channel",type=int,required=True)
    a=p.parse_args();require(not a.output.exists(),"Evidence exists")
    left=observe_channel(a.cli,a.workspace,a.worker,a.left,a.left_channel)
    right=observe_channel(a.cli,a.workspace,a.worker,a.right,a.right_channel)
    result=compare_channels(left,right)
    require(digest(a.left)==left["source_sha256"] and digest(a.right)==right["source_sha256"],"Audio changed")
    with a.output.open("x",encoding="utf-8") as out:json.dump(result,out,indent=2,allow_nan=False)
    print(json.dumps({"forward":result["forward"]["verified"],"reverse":result["reverse"]["verified"],"report":str(a.output)}))
if __name__=="__main__":main()
