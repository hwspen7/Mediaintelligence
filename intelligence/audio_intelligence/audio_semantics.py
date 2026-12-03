"""Offline, explicitly trusted audio model inference and searchable evidence.

Supports local safetensors Whisper and audio-classification checkpoints.
No model download, remote code, arbitrary pickle or untrusted media decode.
Time ranges are input windows, not word-level alignment.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
import math
import os
from pathlib import Path
import sqlite3
import stat
import re
import numpy as np
from intelligence.audio_intelligence.audio_enhancement import read_pcm,digest,require

def verify_model(root,manifest,expected):
    root=root.resolve(strict=True)
    require(manifest.is_file() and manifest.stat().st_size<=2*1024**2 and digest(manifest)==expected,"Untrusted model manifest")
    data=json.loads(manifest.read_text(encoding="utf-8"))
    require(data["schema"]==1 and data["task"] in ("asr","classification") and
        isinstance(data["files"],dict) and 1<=len(data["files"])<=128,"Invalid model contract")
    actual={};total=0
    for path in root.rglob("*"):
        st=path.lstat()
        require(not path.is_symlink() and not getattr(st,"st_file_attributes",0)&0x400,"Model links prohibited")
        if path.is_dir():continue
        require(stat.S_ISREG(st.st_mode) and path.suffix in (".json",".safetensors",".txt",".model",".tiktoken"),
            "Unapproved model artifact type")
        total+=st.st_size;require(total<=4*1024**3,"Model byte budget")
        actual[path.relative_to(root).as_posix()]=digest(path)
    require(actual==data["files"] and any(k.endswith(".safetensors") for k in actual) and "config.json" in actual,
        "Model artifact inventory mismatch")
    return data

def windowed(x,rate,seconds):
    require(1<=seconds<=30,"Audio semantic window bound")
    for start in range(0,len(x),rate*seconds):
        y=x[start:start+rate*seconds]
        yield start/rate,(start+len(y))/rate,y

def infer(root,manifest,expected,source):
    os.environ["HF_HUB_OFFLINE"]="1";os.environ["TRANSFORMERS_OFFLINE"]="1"
    data=verify_model(root,manifest,expected)
    source_sha=digest(source);x,rate=read_pcm(source)
    import torch
    from scipy.signal import resample_poly
    from transformers import AutoFeatureExtractor,AutoModelForAudioClassification,WhisperProcessor,WhisperForConditionalGeneration
    torch.set_num_threads(2)
    opts={"local_files_only":True,"trust_remote_code":False}
    if data["task"]=="asr":
        processor=WhisperProcessor.from_pretrained(root,**opts)
        model=WhisperForConditionalGeneration.from_pretrained(root,use_safetensors=True,**opts).eval()
        sampling=processor.feature_extractor.sampling_rate;seconds=20
    else:
        processor=AutoFeatureExtractor.from_pretrained(root,**opts)
        model=AutoModelForAudioClassification.from_pretrained(root,use_safetensors=True,**opts).eval()
        sampling=processor.sampling_rate;seconds=int(data.get("window_seconds",10))
        require(data.get("classification_mode") in ("single_label","multi_label"),"Declare model probability semantics")
        threshold=float(data.get("classification_threshold",.5));require(.05<=threshold<=.95,"Classification threshold")
    require(8000<=sampling<=48000,"Unsupported model sample rate")
    # Do not silently collapse an antiphase stereo signal into silence.
    mono=x.mean(1);require(np.mean(mono**2)>=.05*np.mean(x*x) or np.max(np.abs(x))<1e-6,
        "Channel cancellation: supply explicit mono derivative")
    g=math.gcd(rate,sampling);mono=resample_poly(mono,sampling//g,rate//g).astype(np.float32)
    rows=[]
    with torch.inference_mode():
        for start,end,y in windowed(mono,sampling,seconds):
            row={"start":start,"end":end}
            if len(y)<sampling//2:row["status"]="short_window_abstention"
            elif float(np.sqrt(np.mean(y*y)))<1e-5:row["status"]="silent_abstention"
            elif data["task"]=="asr":
                inp=processor(y,sampling_rate=sampling,return_tensors="pt",return_attention_mask=True)
                ids=model.generate(input_features=inp.input_features,attention_mask=inp.attention_mask,max_new_tokens=128,
                    task="transcribe",do_sample=False)
                row.update(status="candidate",text=processor.batch_decode(ids,skip_special_tokens=True)[0].strip(),
                    token_budget_reached=bool(ids.shape[-1]>=128))
            else:
                inp=processor(y,sampling_rate=sampling,return_tensors="pt")
                logits=model(**inp).logits[0]
                prob=(logits.softmax(0) if data["classification_mode"]=="single_label" else logits.sigmoid()).cpu().numpy()
                require(np.isfinite(prob).all() and len(prob)<=10000,"Invalid model probability")
                order=np.argsort(-prob)[:min(10,len(prob))]
                positive=[int(np.argmax(prob))] if data["classification_mode"]=="single_label" else np.flatnonzero(prob>=threshold).tolist()
                row.update(status="candidate",labels=[{"label":str(model.config.id2label[int(i)]),"score":float(prob[i])} for i in order],
                    positive_labels=[str(model.config.id2label[i]) for i in positive])
            rows.append(row)
    require(digest(source)==source_sha and verify_model(root,manifest,expected)==data,"Inference dependencies changed")
    return {"complete":True,"task":data["task"],"source_sha256":source_sha,"model_manifest_sha256":expected,
        "windows":rows,"input_seconds":len(x)/rate,"qualified_accuracy":False,"review_only":True,"mutation_authorized":False}

def build_index(root,rows,output):
    root=root.resolve(strict=True);output=output.resolve()
    require(not output.exists() and not output.is_relative_to(root),"Index must be outside source library")
    require(isinstance(rows,list) and 0<len(rows)<=100000,"Semantic catalog budget")
    # Exclusive file creation prevents replacing an existing index.
    with output.open("xb"):pass
    db=sqlite3.connect(output)
    try:
        db.executescript("CREATE TABLE metadata(key TEXT PRIMARY KEY,value TEXT); CREATE TABLE asset(path TEXT PRIMARY KEY,sha TEXT);"
            "CREATE VIRTUAL TABLE search USING fts5(path UNINDEXED,start UNINDEXED,end UNINDEXED,task UNINDEXED,content);")
        db.execute("INSERT INTO metadata VALUES('status','building')")
        db.commit()
        for row in rows:
            path=(root/row["path"]).resolve(strict=True);report=Path(row["report"]).resolve(strict=True)
            require(path.is_relative_to(root) and not report.is_relative_to(root) and report.stat().st_size<=8*1024**2 and
                digest(report)==row["report_sha256"],"Semantic report identity")
            data=json.loads(report.read_text(encoding="utf-8"))
            sha=digest(path)
            require(data["complete"] is True and data["review_only"] is True and not data["mutation_authorized"] and
                sha==data["source_sha256"] and data["task"] in ("asr","classification"),"Semantic source identity")
            rel=path.relative_to(root).as_posix()
            db.execute("INSERT OR IGNORE INTO asset VALUES(?,?)",(rel,sha))
            require(db.execute("SELECT sha FROM asset WHERE path=?",(rel,)).fetchone()==(sha,),"Source changed")
            require(len(data["windows"])<=240,"Window budget")
            for win in data["windows"]:
                lo,hi=win["start"],win["end"]
                require(math.isfinite(lo) and math.isfinite(hi) and 0<=lo<hi<=120.1,"Invalid semantic window")
                if win["status"]!="candidate":continue
                content=win["text"] if data["task"]=="asr" else " ".join(q["label"] for q in win["labels"])
                require(isinstance(content,str) and len(content)<=16000,"Semantic text budget")
                db.execute("INSERT INTO search VALUES(?,?,?,?,?)",(rel,lo,hi,data["task"],content))
            require(digest(path)==sha and digest(report)==row["report_sha256"],"Semantic input changed")
        db.execute("UPDATE metadata SET value='complete' WHERE key='status'")
        db.execute("INSERT INTO metadata VALUES('library',?)",(str(root),));db.commit()
    finally:db.close()

def search(db_path,query,limit=30):
    require(1<=limit<=100 and isinstance(query,str) and 0<len(query)<=300,"Search budget")
    tokens=re.findall(r"\w+",query,flags=re.UNICODE)
    require(0<len(tokens)<=20,"Empty or excessive search tokens")
    phrase=" AND ".join('"'+t+'"' for t in tokens)
    db=sqlite3.connect(db_path.resolve(strict=True).as_uri()+"?mode=ro",uri=True)
    try:
        require(db.execute("SELECT value FROM metadata WHERE key='status'").fetchone()==("complete",),"Incomplete semantic catalog")
        return [{"path":p,"start":float(a),"end":float(b),"task":k,"content":c} for p,a,b,k,c in db.execute(
            "SELECT path,start,end,task,content FROM search WHERE search MATCH ? ORDER BY rank LIMIT ?",(phrase,limit))]
    finally:db.close()

def main():
    p=argparse.ArgumentParser(description=__doc__);sub=p.add_subparsers(dest="command",required=True)
    m=sub.add_parser("infer")
    for k in ("model","manifest","source","output"):m.add_argument("--"+k,type=Path,required=True)
    m.add_argument("--manifest-sha256",required=True);m.add_argument("--trusted-pcm",action="store_true",required=True)
    b=sub.add_parser("index")
    for k in ("library","manifest","output"):b.add_argument("--"+k,type=Path,required=True)
    q=sub.add_parser("search");q.add_argument("--database",type=Path,required=True);q.add_argument("--query",required=True)
    a=p.parse_args()
    if a.command=="search":print(json.dumps(search(a.database,a.query),ensure_ascii=False));return
    require(not a.output.exists(),"Output exists")
    if a.command=="index":
        require(a.manifest.stat().st_size<=64*1024**2,"Catalog manifest budget")
        build_index(a.library,json.loads(a.manifest.read_text(encoding="utf-8")),a.output);return
    result=infer(a.model,a.manifest,a.manifest_sha256,a.source)
    with a.output.open("x",encoding="utf-8") as f:json.dump(result,f,indent=2,ensure_ascii=False,allow_nan=False)
if __name__=="__main__":main()
