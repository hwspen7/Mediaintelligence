"""Explicit network provisioning of selected upstream audio checkpoints.
No inference workflow downloads weights. Operator chooses an immutable revision;
license and provenance must be reviewed before acquisition or redistribution.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
import re
from pathlib import Path
import shutil
from intelligence.audio_intelligence.audio_enhancement import digest,require
from intelligence.audio_intelligence.audio_semantics import verify_model

MODELS={
 "speech":("openai/whisper-small","asr",None,20),
 "events":("MIT/ast-finetuned-audioset-10-10-0.448","classification","multi_label",10),
 "genre":("dima806/music_genres_classification","classification","single_label",30),
}
SUFFIXES={".json",".safetensors",".txt",".model",".tiktoken"}

def provision(key,revision,root,manifest):
    from huggingface_hub import HfApi,hf_hub_download
    repo,task,mode,seconds=MODELS[key]
    require(re.fullmatch("[0-9a-f]{40}",revision) is not None,"Immutable upstream commit SHA required")
    require(not root.exists() and not manifest.exists() and not manifest.resolve().is_relative_to(root.resolve()),"New model directory and external manifest required")
    info=HfApi().model_info(repo,revision=revision,files_metadata=True)
    require(info.sha==revision,"Upstream revision mismatch")
    selected=[f for f in info.siblings if Path(f.rfilename).suffix in SUFFIXES and not f.rfilename.startswith(".")]
    require(1<=len(selected)<=128 and sum(f.size or 0 for f in selected)<=4*1024**3 and all(f.size is not None for f in selected),"Model download budget")
    root.mkdir()
    files={}
    for f in selected:
        relative=Path(f.rfilename)
        require(not relative.is_absolute() and ".." not in relative.parts,"Invalid model path")
        cache=Path(hf_hub_download(repo_id=repo,filename=f.rfilename,revision=revision))
        out=root/relative;out.parent.mkdir(parents=True,exist_ok=True)
        with cache.open("rb") as src,out.open("xb") as dst:shutil.copyfileobj(src,dst,1024*1024)
        require(out.stat().st_size==f.size,"Downloaded model size mismatch")
        sha=digest(out)
        if f.lfs is not None:require(sha==f.lfs.sha256,"Upstream LFS hash mismatch")
        files[relative.as_posix()]=sha
    data={"schema":1,"task":task,"upstream":repo,"revision":revision,"files":files,"window_seconds":seconds}
    if mode:data["classification_mode"]=mode
    with manifest.open("x",encoding="utf-8") as f:json.dump(data,f,indent=2,allow_nan=False)
    verify_model(root,manifest,digest(manifest))
    return {"model":str(root),"manifest":str(manifest),"manifest_sha256":digest(manifest),"upstream":repo,"revision":revision}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--kind",choices=MODELS,required=True);p.add_argument("--revision",required=True)
    p.add_argument("--directory",type=Path,required=True);p.add_argument("--manifest",type=Path,required=True)
    p.add_argument("--approve-network-download",action="store_true",required=True)
    a=p.parse_args();print(json.dumps(provision(a.kind,a.revision,a.directory,a.manifest)))
if __name__=="__main__":main()
