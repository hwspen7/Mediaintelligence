"""Independent FFmpeg fixtures for advanced CPU native video review.

Run both policies. Codec availability is reported explicitly; --require-codecs
makes every requested encoder/decoder failure a qualification failure.
"""
import argparse
import json
import math
import os
from pathlib import Path
import tempfile
import time
from verify_native_media import digest, run, require


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for key in ("cli","worker","ffmpeg","scratch","output"):
        parser.add_argument("--"+key,type=Path,required=True)
    parser.add_argument("--isolation",choices=("restricted","appcontainer"),required=True)
    parser.add_argument("--require-codecs",action="store_true")
    args=parser.parse_args()
    if os.name!="nt":
        parser.error("Native Windows required")
    cli,worker,ffmpeg,scratch=(p.resolve(strict=True) for p in
        (args.cli,args.worker,args.ffmpeg,args.scratch))
    output=args.output.resolve()
    require(not output.exists(),"Evidence already exists")
    started=time.monotonic()
    suffix="-appcontainer" if args.isolation=="appcontainer" else ""
    artifacts={p.name:digest(p) for p in (cli,worker,ffmpeg)}
    cases={}
    with tempfile.TemporaryDirectory(prefix="advanced-media-",dir=scratch) as tmp:
        root=Path(tmp)
        workspace=root/"workspace"
        run([cli,"workspace-init",workspace])
        original=root/"original.mp4"
        speed=root/"speed.mp4"
        crop=root/"crop.mp4"
        watermark=root/"watermark.mp4"
        short=root/"short.mp4"
        flat=root/"flat.mp4"
        edited=root/"edited.mp4"
        def encode(*options,codec="libx264",extra=()):
            run([ffmpeg,"-hide_banner","-loglevel","error","-nostdin","-n",
                 *options[:-1],"-an","-c:v",codec,"-pix_fmt","yuv420p",
                 "-threads","1",*extra,options[-1]])
        # Dynamic source with rich spatial variation. Ground-truth edits are
        # defined by the independent encoder, never by native matcher scores.
        encode("-f","lavfi","-i","testsrc2=size=320x240:rate=20:duration=12",original)
        encode("-i",original,"-vf","select=not(mod(n\\,2)),setpts=N/(20*TB)","-r","20",speed)
        encode("-i",original,"-vf","crop=160:120:80:60",crop)
        encode("-i",original,"-vf","drawbox=x=0:y=0:w=28:h=20:color=white:t=fill",watermark)
        encode("-i",original,"-t","2",short)
        encode("-f","lavfi","-i","color=black:size=320x240:rate=20:duration=2",flat)
        encode("-i",original,"-f","lavfi","-i","color=black:size=320x240:rate=20:duration=4",
               "-filter_complex","[0:v]trim=0:4,setpts=PTS-STARTPTS[a];[0:v]trim=8:12,setpts=PTS-STARTPTS[b];[a][1:v][b]concat=n=3:v=1:a=0[v]",
               "-map","[v]",edited)
        before={p:digest(p) for p in root.glob("*.mp4")}
        def compare(kind,a,b):
            data=json.loads(run([cli,kind+suffix,workspace,worker,worker.stat().st_size,
                                 artifacts[worker.name],a,b],timeout=600))
            return data
        def review(a,b):
            data=compare("video-review",a,b)
            require(all(math.isfinite(data[k]) and 0<=data[k]<=1.00000001
                        for k in ("left_coverage","right_coverage")),"Invalid coverage")
            require(all(math.isfinite(s["mean_similarity"]) and .97-1e-7<=s["mean_similarity"]<=1
                        for s in data["segments"]),"Invalid segment score")
            return data
        def check_case(name,fn,predicate,required=True):
            try:
                data=fn()
                require(predicate(data),name+" oracle failed: "+json.dumps(data))
                cases[name]={"status":"passed","result":data,"required":required}
            except Exception as error:
                cases[name]={"status":"failed","error":str(error),"required":required}
            print(name+": "+json.dumps(cases[name],allow_nan=False),flush=True)
        check_case("speed_2x",lambda:review(original,speed),
                   lambda d:any(s["matched"]>=5 and 1.5<=s["speed_ratio"]<=2.1 for s in d["segments"]))
        check_case("center_crop",lambda:review(original,crop),
                   lambda d:any(s["matched"]>=10 for s in d["segments"]))
        check_case("corner_overlay",lambda:review(original,watermark),
                   lambda d:any(s["matched"]>=10 for s in d["segments"]))
        check_case("edited_segments",lambda:review(original,edited),
                   lambda d:len(d["segments"])>=2 and sum(s["matched"] for s in d["segments"])>=6)
        check_case("short_clip",lambda:review(original,short),
                   lambda d:d["period_ms"]==250 and d["right_samples"]==8 and
                   any(s["matched"]>=6 for s in d["segments"]))
        check_case("flat_short_negative",lambda:review(flat,flat),
                   lambda d:d["period_ms"]==250 and not d["segments"])
        for label,codec,extension,extra in (
            ("hevc","libx265",".mp4",("-x265-params","pools=1:frame-threads=1","-tag:v","hvc1","-crf","18")),
            ("vp9","libvpx-vp9",".mp4",("-deadline","good","-cpu-used","4","-crf","18","-b:v","0")),
            ("av1","libaom-av1",".mp4",("-cpu-used","6","-crf","18","-b:v","0")),
            ("h264_mkv","libx264",".mkv",("-crf","18")),
            ("vp9_webm","libvpx-vp9",".webm",("-deadline","good","-cpu-used","4","-crf","18","-b:v","0")),
            ("av1_webm","libaom-av1",".webm",("-cpu-used","6","-crf","18","-b:v","0"))):
            target=root/(label+extension)
            def codec_check():
                encode("-i",original,target,codec=codec,extra=extra)
                before[target]=digest(target)
                same=compare("video-compare",target,target)
                cross=compare("video-compare",original,target)
                return {"self":same,"cross":cross}
            check_case(label,codec_check,lambda d:d["self"]["dense_frames"]==12 and
                       d["self"]["mean_similarity"]==1 and d["cross"]["dense_frames"]>=10 and
                       d["cross"]["mean_similarity"]>=.97,required=args.require_codecs)
        require(all(digest(p)==h for p,h in before.items()),"Source fixture changed")
        require(artifacts=={p.name:digest(p) for p in (cli,worker,ffmpeg)},"Artifact changed")
    passed=all(c["status"]=="passed" for c in cases.values() if c["required"])
    report={"isolation":args.isolation,"cases":cases,"passed":passed,
            "all_codecs_passed":all(cases[k]["status"]=="passed" for k in
                ("hevc","vp9","av1","h264_mkv","vp9_webm","av1_webm")),
            "artifacts":artifacts,"elapsed_seconds":time.monotonic()-started}
    with output.open("x",encoding="utf-8") as stream:
        json.dump(report,stream,indent=2,allow_nan=False)
    print(json.dumps(report,allow_nan=False))
    if not passed:
        raise SystemExit("Advanced qualification failed; inspect per-case evidence")


if __name__=="__main__":
    main()
