"""Digest-bound preview of explicitly trusted PCM WAV audio.

Only a bounded PCM16 audition is exported. Plot bins are measurements, not
a replacement for the native quality engine. No original file is modified.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
from pathlib import Path
import numpy as np
from intelligence.audio_intelligence.audio_enhancement import digest,require,read_pcm

def preview(source,expected,output,*,spectrum_only=False):
    require(digest(source)==expected and not output.exists(),"Preview identity/output")
    x,rate=read_pcm(source,max_seconds=120)
    require(x.shape[1]<=2 and rate<=96000,"Audition requires mono/stereo")
    n=len(x);width=min(512,n);bounds=np.linspace(0,n,width+1,dtype=int)
    waveform=[[float(np.min(x[a:b])),float(np.max(x[a:b]))] for a,b in zip(bounds[:-1],bounds[1:])]
    fft=1024;freqs=64;columns=128;win=np.hanning(fft)
    spec=[]
    for start in np.linspace(0,n-fft,columns,dtype=int):
        frame=x[start:start+fft]*win[:,None]
        power=np.mean(np.abs(np.fft.rfft(frame,axis=0))**2,axis=1)/(win.sum()**2)
        bands=np.array([np.mean(z) for z in np.array_split(power,freqs)])
        db=10*np.log10(np.maximum(bands,1e-12))
        spec.append(np.clip((db+90)/90,0,1).tolist())
    require(digest(source)==expected,"Preview input changed")
    output.mkdir()
    # No per-channel normalization. Conversion to PCM16 is explicit and
    # applies only to the temporary audition, not the lossless derivative.
    data={"complete":True,"source_sha256":expected,"rate":rate,
        "channels":x.shape[1],"frames":n,"waveform":waveform,"spectrogram":spec,
        "spectrum_db_range":[-90,0],"frequency_max_hz":rate/2,"review_only":True,
        "mutation_authorized":False}
    if not spectrum_only:
        raw=output/"audition.pcm"
        with raw.open("xb") as f:f.write(np.rint(np.clip(x,-1,32767/32768)*32768).astype("<i2").tobytes())
        data["raw_sha256"]=digest(raw)
    with (output/"preview.json").open("x",encoding="utf-8") as f:json.dump(data,f,allow_nan=False)
    return data

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--source",type=Path,required=True);p.add_argument("--source-sha256",required=True)
    p.add_argument("--output",type=Path,required=True);p.add_argument("--trusted-pcm",action="store_true",required=True)
    p.add_argument("--spectrum-only",action="store_true")
    a=p.parse_args();data=preview(a.source,a.source_sha256,a.output,spectrum_only=a.spectrum_only)
    print(json.dumps({"complete":True,"frames":data["frames"]}))
if __name__=="__main__":main()
