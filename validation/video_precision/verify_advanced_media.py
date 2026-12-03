"""Independent FFmpeg fixtures for advanced CPU native video review.

Run both policies. Codec availability is reported explicitly; --require-codecs
makes every requested encoder/decoder failure a qualification failure.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
import math
import os
import subprocess
from pathlib import Path
import tempfile
import time
from validation.video_precision.verify_native_media import digest, run, require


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
            data=None
            try:
                data=fn()
                require(predicate(data),name+" oracle failed: "+json.dumps(data))
                cases[name]={"status":"passed","result":data,"required":required}
            except Exception as error:
                cases[name]={"status":"failed","error":str(error),"required":required}
                if data is not None:
                    cases[name]["result"]=data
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
        def pixel_oracle(path):
            # Independent top-down RGB reference, not a matching-time
            # transform or fallback. These fixtures are 320x240, 20 fps.
            w,h=320,240
            frame_bytes=w*h*3
            reference=subprocess.run([str(ffmpeg),"-hide_banner","-loglevel","error","-nostdin",
                "-i",str(path),"-map","0:v:0","-vf",r"select=not(mod(n\,20))",
                "-fps_mode","passthrough","-frames:v","13","-pix_fmt","rgb24",
                "-f","rawvideo","pipe:1"],capture_output=True,timeout=120,check=False)
            require(reference.returncode==0,"Independent RGB decode failed: "+
                reference.stderr.decode("utf-8",errors="replace")[-2000:])
            require(len(reference.stdout)==12*frame_bytes,"Unexpected reference sample extent")
            native=json.loads(run([cli,"video-inspect"+suffix,workspace,worker,
                worker.stat().st_size,artifacts[worker.name],path],timeout=600))
            require(native["period_ms"]==1000 and len(native["samples"])==12,
                    "Unexpected native pixel oracle extent")
            scores={"direct":[],"vertical_flip_diagnostic":[],"red_blue_swap_diagnostic":[]}
            channel_bias=[0.,0.,0.]
            detail_scores=[]
            timestamps=[]
            for i,sample in enumerate(native["samples"]):
                require(sample["nominal_ms"]==i*1000 and sample["width"]==w and
                    sample["height"]==h,"Native pixel oracle geometry/timeline mismatch")
                timestamps.append(sample["actual_ms"])
                observed=sample["rgb"]
                require(len(observed)==192 and all(type(v) is int and 0<=v<=255 for v in observed),
                    "Invalid native RGB evidence")
                frame=reference.stdout[i*frame_bytes:(i+1)*frame_bytes]
                grid=[]
                for gy in range(8):
                    for gx in range(8):
                        x0,x1=gx*w//8,(gx+1)*w//8
                        y0,y1=gy*h//8,(gy+1)*h//8
                        n=(x1-x0)*(y1-y0)
                        for c in range(3):
                            total=sum(sum(frame[(y*w+x0)*3+c:(y*w+x1)*3:3]) for y in range(y0,y1))
                            grid.append((total+n//2)//n)
                # Independent finer-scale reference uses original decoded
                # RGB samples, not interpolation of the coarse signature.
                detail=sample["luma32"]
                require(len(detail)==1024 and all(type(v) is int and 0<=v<=255 for v in detail),
                    "Invalid native detail evidence")
                expected=[]
                for gy in range(32):
                    for gx in range(32):
                        x0,x1=gx*w//32,(gx+1)*w//32
                        y0,y1=gy*h//32,(gy+1)*h//32
                        n=(x1-x0)*(y1-y0)
                        means=[]
                        for c in range(3):
                            total=sum(sum(frame[(y*w+x0)*3+c:(y*w+x1)*3:3]) for y in range(y0,y1))
                            means.append((total+n//2)//n)
                        expected.append((77*means[0]+150*means[1]+29*means[2]+128)//256)
                detail_scores.append(1-math.sqrt(sum((a-b)**2 for a,b in zip(expected,detail))/1024)/255)
                def similarity(values):
                    return 1-math.sqrt(sum((a-b)**2 for a,b in zip(grid,values))/192)/255
                scores["direct"].append(similarity(observed))
                for c in range(3):
                    channel_bias[c]+=sum(observed[k]-grid[k] for k in range(c,192,3))/64
                flipped=[v for y in reversed(range(8)) for v in observed[y*24:(y+1)*24]]
                swapped=[observed[k+c] for k in range(0,192,3) for c in (2,1,0)]
                scores["vertical_flip_diagnostic"].append(similarity(flipped))
                scores["red_blue_swap_diagnostic"].append(similarity(swapped))
            direct=scores["direct"]
            return {"mean_similarity":sum(direct)/len(direct),"min_similarity":min(direct),
                "frames_at_097":sum(v>=.97 for v in direct),"actual_ms":timestamps,
                "diagnostics":{k:sum(v)/len(v) for k,v in scores.items()},
                "per_frame_similarity":direct,
                "detail_mean_similarity":sum(detail_scores)/len(detail_scores),
                "detail_min_similarity":min(detail_scores),
                "detail_frames_at_097":sum(v>=.97 for v in detail_scores),
                "rgb_mean_signed_error_8bit":[v/len(direct) for v in channel_bias],
                "passed":sum(direct)/len(direct)>=.97 and sum(v>=.97 for v in direct)>=10
                    and sum(detail_scores)/len(detail_scores)>=.97 and sum(v>=.97 for v in detail_scores)>=10}
        original_pixels=pixel_oracle(original)
        print("h264_reference_pixels: "+json.dumps(original_pixels,allow_nan=False),flush=True)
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
                pixels=pixel_oracle(target)
                return {"self":same,"cross":cross,"reference_pixels":pixels,
                        "source_reference_pixels":original_pixels}
            check_case(label,codec_check,lambda d:d["self"]["dense_frames"]==12 and
                       d["self"]["mean_similarity"]==1 and d["cross"]["dense_frames"]>=10 and
                       d["cross"]["mean_similarity"]>=.97 and d["reference_pixels"]["passed"] and
                       d["source_reference_pixels"]["passed"],required=args.require_codecs)
        # Explicitly labeled color transforms exercise both nominal ranges
        # and a second transfer matrix, not only the unspecified SD fixture.
        for label,range_tag in (("vp9_bt709_limited","tv"),("vp9_bt709_full","pc")):
            target=root/(label+".webm")
            def color_check():
                encode("-i",original,"-vf",
                       "scale=in_color_matrix=bt601:out_color_matrix=bt709:in_range=tv:out_range="+range_tag,
                       target,codec="libvpx-vp9",extra=("-deadline","good","-cpu-used","4",
                       "-crf","18","-b:v","0","-colorspace","bt709","-color_range",range_tag,
                       "-color_primaries","bt709","-color_trc","bt709"))
                before[target]=digest(target)
                # Independently verify that the encoder actually wrote the
                # requested color declaration into the first VP9 key frame.
                packet=subprocess.run([str(ffmpeg),"-hide_banner","-loglevel","error","-nostdin",
                    "-i",str(target),"-map","0:v:0","-c:v","copy","-frames:v","1",
                    "-f","ivf","pipe:1"],capture_output=True,timeout=120,check=False)
                raw=packet.stdout
                require(packet.returncode==0 and len(raw)>=49 and raw[:4]==b"DKIF" and
                    raw[8:12]==b"VP90" and int.from_bytes(raw[32:36],"little")==len(raw)-44,
                    "Independent VP9 packet extraction failed")
                require(raw[44]&0xfc==0x80 and raw[45:48]==bytes((0x49,0x83,0x42)),
                    "Unexpected VP9 fixture profile or key frame")
                expected=0x50 if range_tag=="pc" else 0x40
                require(raw[48]&0xf0==expected,"VP9 encoder did not signal expected BT.709/range")
                pixels=pixel_oracle(target)
                return {"reference_pixels":pixels,"keyframe_color_header":raw[44:49].hex()}
            check_case(label,color_check,lambda d:d["reference_pixels"]["passed"],required=args.require_codecs)
        require(all(digest(p)==h for p,h in before.items()),"Source fixture changed")
        require(artifacts=={p.name:digest(p) for p in (cli,worker,ffmpeg)},"Artifact changed")
    passed=all(c["status"]=="passed" for c in cases.values() if c["required"])
    report={"isolation":args.isolation,"cases":cases,"passed":passed,
            "all_codecs_passed":all(cases[k]["status"]=="passed" for k in
                ("hevc","vp9","av1","h264_mkv","vp9_webm","av1_webm",
                 "vp9_bt709_limited","vp9_bt709_full")),
            "artifacts":artifacts,"elapsed_seconds":time.monotonic()-started}
    with output.open("x",encoding="utf-8") as stream:
        json.dump(report,stream,indent=2,allow_nan=False)
    print(json.dumps(report,allow_nan=False))
    if not passed:
        raise SystemExit("Advanced qualification failed; inspect per-case evidence")


if __name__=="__main__":
    main()
