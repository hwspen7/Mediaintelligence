"""Generate real AV files and qualify ordinary AppContainer decoding against numeric oracles."""
import argparse
import array
import hashlib
import json
import math
import subprocess
import sys
import tempfile
import wave
from pathlib import Path


def require(condition, reason):
    if not condition:
        raise RuntimeError(reason)


def run(*args, good=True):
    p = subprocess.run(list(map(str, args)), capture_output=True, timeout=600)
    if good:
        require(p.returncode == 0, f"{args[0]} {args[1]} failed: {p.stderr[-4000:]!r}")
    else:
        require(p.returncode != 0 and not p.stdout, "Malformed AV emitted success evidence")
    return p.stdout


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


AUDIO = [
    ("tone.aiff","pcm_s24be",True,()),
    ("tone.aifc","pcm_f32be",True,("-f","aiff")),
    ("tone.au","pcm_s16be",True,()),
    ("tone.caf","pcm_f32le",True,()),
    ("tone.m4a","alac",True,()),
    ("tone.wv","wavpack",True,()),
    ("tone.tta","tta",True,()),
    ("tone.ogg","libvorbis",False,("-q:a","6")),
    ("tone.opus","libopus",False,("-b:a","160k")),
    ("tone.aac","aac",False,("-b:a","192k","-f","adts")),
    ("tone.wma","wmav2",False,("-b:a","192k")),
    ("tone.ac3","ac3",False,("-b:a","384k")),
    ("tone.eac3","eac3",False,("-b:a","384k")),
]
VIDEO = [
    ("clip.avi","mpeg4","yuv420p",("-q:v","2")),
    ("clip.wmv","wmv2","yuv420p",("-q:v","2")),
    ("clip.mpg","mpeg2video","yuv420p",("-q:v","2")),
    ("clip.ts","mpeg2video","yuv420p",("-q:v","2")),
    ("clip.flv","flv","yuv420p",("-q:v","2")),
    ("clip.mov","prores","yuv422p10le",("-profile:v","3")),
    ("clip.mkv","ffv1","bgr0",()),
    ("clip.ogv","libtheora","yuv420p",("-q:v","8")),
    ("clip-mjpeg.avi","mjpeg","yuvj420p",("-q:v","2")),
]
RATE=48000
W,H,FPS,FRAMES=160,96,25,100


def source_audio(path):
    values=array.array("h")
    tones=(180,330,610,1000,1700,2600,420,760)
    for i in range(RATE*len(tones)):
        second=i//RATE
        t=i/RATE
        f=tones[second]
        left=.17*math.sin(2*math.pi*f*t)+.055*math.sin(2*math.pi*f*2*t)
        right=.15*math.sin(2*math.pi*(f+20)*t)+.04*math.sin(2*math.pi*f*3*t)
        values.extend((round(left*32767),round(right*32767)))
    if sys.byteorder!="little":
        values.byteswap()
    with wave.open(str(path),"wb") as out:
        out.setnchannels(2);out.setsampwidth(2);out.setframerate(RATE);out.writeframes(values.tobytes())


def pixel(frame,x,y):
    v=28+(frame//FPS)*28+2*(frame%FPS)+(x//(W//2))*16+(y//(H//2))*22
    return v,v,v


def source_video(path):
    with path.open("wb") as out:
        for i in range(FRAMES):
            out.write(b"".join(bytes(pixel(i,x,y)) for y in range(H) for x in range(W)))


def oracle_audio(encoder,path):
    raw=run(encoder,"-v","error","-nostdin","-i",path,"-map","0:a:0","-f","f64le","-acodec","pcm_f64le","-")
    values=array.array("d");values.frombytes(raw)
    if sys.byteorder!="little":
        values.byteswap()
    require(len(values)%2==0 and len(values)>RATE*2,"Audio oracle extent")
    sums=[0.,0.];peaks=[0.,0.]
    for i,v in enumerate(values):
        require(math.isfinite(v),"Nonfinite encoded audio oracle")
        v=max(-1.,min(1.,v))
        sums[i%2]+=v*v;peaks[i%2]=max(peaks[i%2],abs(v))
    n=len(values)//2
    return n,[math.sqrt(s/n) for s in sums],peaks


def oracle_video(encoder,path,lossless):
    raw=run(encoder,"-v","error","-nostdin","-i",path,"-map","0:v:0","-fps_mode","passthrough","-f","rawvideo","-pix_fmt","rgb24","-")
    require(len(raw)==W*H*3*FRAMES,"Encoded video frame count")
    maximum=0
    for i in range(FRAMES):
        at=i*W*H*3
        for y in (H//4,H*3//4):
            for x in (W//4,W*3//4):
                expected=pixel(i,x,y)[0]
                offset=at+(y*W+x)*3
                maximum=max(maximum,*[abs(v-expected) for v in raw[offset:offset+3]])
    require(maximum<=(0 if lossless else 10),"Encoded video source pixel oracle")
    return maximum


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--encoder",required=True,type=Path)
    for k in ("cli","worker","output"):
        parser.add_argument("--"+k,type=Path)
    parser.add_argument("--fixture-only",action="store_true")
    a=parser.parse_args()
    require(a.fixture_only or (a.cli and a.worker and a.output),"Actual worker parameters required")
    encoder=a.encoder.resolve(strict=True)
    cli=worker=None
    if not a.fixture_only:
        cli=a.cli.resolve(strict=True);worker=a.worker.resolve(strict=True)
        require(not a.output.exists(),"Existing professional AV report")
    results=[]
    with tempfile.TemporaryDirectory(prefix="professional-av-") as d:
        root=Path(d);workspace=root/"workspace";library=root/"library";library.mkdir()
        wav=root/"source.wav";video=root/"source.rgb"
        source_audio(wav);source_video(video)
        common=()
        if not a.fixture_only:
            run(cli,"workspace-init",workspace)
            common=(workspace,worker,worker.stat().st_size,sha(worker))
        for name,codec,lossless,options in AUDIO:
            path=library/name
            run(encoder,"-v","error","-nostdin","-y","-i",wav,"-map","0:a:0","-c:a",codec,*options,path)
            n,rms,peak=oracle_audio(encoder,path)
            if lossless:
                require(n==RATE*8,"Lossless audio source duration")
            else:
                require(abs(n-RATE*8)<=4096,"Lossy audio padding budget")
            evidence={"media":"audio","file":name,"codec":codec,"sha256":sha(path),"frames":n}
            if not a.fixture_only:
                report=json.loads(run(cli,"audio-quality-appcontainer",*common,path))
                q=report["audio"];ch=report["channel_quality"]
                require(q["rate"]==RATE and q["channels"]==2 and ch["frames"]==n and
                        abs(q["decoded_seconds"]-n/RATE)<1e-4,"Professional audio complete timeline")
                for i,metric in enumerate(ch["channels"]):
                    require(abs(metric["rms"]-rms[i])<1e-5 and abs(metric["peak"]-peak[i])<1e-5,
                            "Professional audio normalized sample oracle")
                if lossless:
                    match=json.loads(run(cli,"audio-compare-appcontainer",*common,wav,path))
                    require(match["verified"] and match["left_coverage"]>.98 and match["right_coverage"]>.98 and
                            match["mean_similarity"]>.999,"Lossless cross-format audio matching")
                require(sha(path)==evidence["sha256"],"Audio source changed")
            results.append(evidence);print(name,"PASS",flush=True)
        for name,codec,fmt,options in VIDEO:
            path=library/name
            run(encoder,"-v","error","-nostdin","-y","-f","rawvideo","-pixel_format","rgb24",
                "-video_size",f"{W}x{H}","-framerate",str(FPS),"-i",video,"-an","-c:v",codec,
                "-pix_fmt",fmt,*options,path)
            lossless=codec=="ffv1"
            maximum=oracle_video(encoder,path,lossless)
            evidence={"media":"video","file":name,"codec":codec,"sha256":sha(path),"frames":FRAMES,
                      "encoder_oracle_max_error":maximum}
            if not a.fixture_only:
                report=json.loads(run(cli,"video-inspect-appcontainer",*common,path))
                require(len(report["samples"])==FRAMES//FPS,"Professional video sample coverage")
                for i,row in enumerate(report["samples"]):
                    require(row["nominal_ms"]==i*1000 and row["actual_ms"]==i*1000 and
                            (row["width"],row["height"])==(W,H) and len(row["rgb"])==192,
                            "Professional video timeline or geometry")
                    for gy in range(8):
                        for gx in range(8):
                            expected=pixel(i*FPS,gx*W//8,gy*H//8)[0]
                            require(max(abs(v-expected) for v in row["rgb"][(gy*8+gx)*3:(gy*8+gx+1)*3])<=(0 if lossless else 10),
                                    "Professional video grid numeric oracle")
                q=json.loads(run(cli,"video-quality-all-frames-appcontainer",*common,path))
                require(q["sample_count"]==FRAMES and q["sampled_pixels"]==W*H*FRAMES and
                        q["quality_scope"]=="all_decoded_visible_frames","Professional video full-frame quality")
                require(sha(path)==evidence["sha256"],"Video source changed")
            results.append(evidence);print(name,"PASS",flush=True)
        if not a.fixture_only:
            audio=[json.loads(line) for line in run(cli,"audio-inventory-jsonl",library).splitlines()]
            require(audio[-1]["complete"] and len([x for x in audio if x["kind"]=="file"])==len(AUDIO),"Expanded audio discovery")
            invalid=root/"invalid.ogg";invalid.write_bytes(b"OggS"+bytes(124))
            run(cli,"audio-quality-appcontainer",*common,invalid,good=False)
            invalid=root/"invalid.avi";invalid.write_bytes(b"RIFF"+bytes(4)+b"AVI "+bytes(116))
            run(cli,"video-inspect-appcontainer",*common,invalid,good=False)
            report={"passed":True,"worker_sha256":sha(worker),"encoder_sha256":sha(encoder),
                    "oracle_scope":"known_source_and_cross_build_or_same_sdk_encoder_decoder_oracle",
                    "audio_cases":len(AUDIO),"video_cases":len(VIDEO),"cases":results}
            a.output.parent.mkdir(parents=True,exist_ok=True)
            with a.output.open("x",encoding="utf-8") as f:
                json.dump(report,f,indent=2)
    print(json.dumps({"fixtures_only":a.fixture_only,"audio_cases":len(AUDIO),"video_cases":len(VIDEO),
                      "encoded_cases":len(results)}))


if __name__=="__main__":
    main()
