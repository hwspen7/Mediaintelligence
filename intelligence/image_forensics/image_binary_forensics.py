"""Specific binary AI-generated image model adapter; not an AI-edit detector.

Detectra model card specifies 440 shortest edge, 384 center crop, ImageNet
normalization and single logit. Model file is separately acquired, not bundled.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
from pathlib import Path
import math
import numpy as np
from PIL import Image
from intelligence.image_forensics.image_precision_review import gray,read_image
from intelligence.image_forensics.image_model_precision import session_for
from intelligence.perceptual_quality.quality_reference_review import digest,require

DETECTRA_SHA="1414b9aafaa01a644ed706224973f09b53a1388282104409862df9893b1b962b"
UPSTREAM="https://huggingface.co/TensorFold/detectra-v1"

def preprocess(x):
    gray(x);h,w=x.shape[:2];ratio=440/min(h,w)
    require(max(h,w)*ratio<=8192,"Extreme aspect ratio")
    im=Image.fromarray(x).resize((int(w*ratio),int(h*ratio)),Image.Resampling.BILINEAR)
    a=(im.width-384)//2;b=(im.height-384)//2
    v=np.asarray(im.crop((a,b,a+384,b+384)),np.float32)/255
    v=(v-np.array([.485,.456,.406],np.float32))/np.array([.229,.224,.225],np.float32)
    return v.transpose(2,0,1)[None].copy()

def score(x,session):
    ins,outs=session.get_inputs(),session.get_outputs()
    require(len(ins)==len(outs)==1 and ins[0].shape==[1,3,384,384] and
        ins[0].type=="tensor(float)" and outs[0].shape==[1,1] and outs[0].type in ("tensor(float)","tensor(float16)"),"Binary model contract")
    z=session.run([outs[0].name],{ins[0].name:preprocess(x)})[0]
    require(z.shape==(1,1) and np.isfinite(z).all(),"Nonfinite binary output")
    v=float(z[0,0])
    return 1/(1+math.exp(-v)) if v>=0 else math.exp(v)/(1+math.exp(v))

def open_model(path):
    return session_for(path,DETECTRA_SHA)

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("source","model","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--source-sha256",required=True);p.add_argument("--trusted-images-and-model",action="store_true",required=True)
    a=p.parse_args();require(not a.output.exists() and digest(a.source)==a.source_sha256,"Source identity")
    s=score(read_image(a.source),open_model(a.model))
    require(digest(a.source)==a.source_sha256 and digest(a.model)==DETECTRA_SHA,"Asset changed")
    result={"complete":True,"upstream":UPSTREAM,"source_sha256":a.source_sha256,"model_sha256":DETECTRA_SHA,
        "ai_generated_model_score":s,"score_calibrated":False,"conclusion":"undetermined","ai_edit_detection_supported":False,
        "ai_origin_proven":False,"human_origin_proven":False,"mutation_authorized":False}
    with a.output.open("x",encoding="utf-8") as f:json.dump(result,f,indent=2,allow_nan=False)
    print(json.dumps(result))
if __name__=="__main__":main()
