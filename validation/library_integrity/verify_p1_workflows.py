"""Native Windows P1 validation. All mutations use disposable fixtures.

Missing Qt or a second NTFS volume is explicitly not_run. A passing
fixture does not certify arbitrary rate changes, production HDR fidelity,
or large-library audio search.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
from array import array
import hashlib
import json
import math
import os
import random
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import traceback
import wave

def require(ok,msg):
    if not ok:
        raise ValueError(msg)
def digest(p):
    with p.open("rb") as f:
        return hashlib.file_digest(f,"sha256").hexdigest()
def invoke(exe,args,expected=True,timeout=600,env=None):
    p=subprocess.run([str(exe),*map(str,args)],capture_output=True,timeout=timeout,env=env)
    require((p.returncode==0)==expected,p.stderr.decode("utf-8",errors="replace")[-5000:])
    return json.loads(p.stdout) if expected and p.stdout.strip().startswith(b"{") else None
def wav(path,gain,delta=0):
    rate=48000
    pcm=array("h",(round(32767*gain*math.sin(2*math.pi*(200+(i//12288*137)%2200+delta)*i/rate))
                   for i in range(rate*8)))
    with wave.open(str(path),"wb") as stream:
        stream.setnchannels(1)
        stream.setsampwidth(2)
        stream.setframerate(rate)
        stream.writeframes(pcm.tobytes())
def cross_gate(cli,archive,base,target_parent):
    ws=base/"cross-workspace"
    src_dir=base/"cross-source"
    quarantine=base/"cross-quarantine"
    invoke(cli,["workspace-init",ws])
    for path in (src_dir,quarantine):
        invoke(archive,["init",path])
    target=target_parent/("media-copy-"+base.name)
    invoke(archive,["init",target])
    source=src_dir/"source.dat";source.write_bytes(b"cross-volume fixture"*65536)
    dest=target/"copy.dat"
    sha=digest(source)
    args=[ws,source,dest,"d"*32]
    try:
        pre=invoke(archive,["copy-preview",*args])
        invoke(archive,["copy-apply",*args,"f"*64,0,"0"*64],False)
        require(source.is_file() and not dest.exists(),"Invalid copy approval mutated source")
        copy=invoke(archive,["copy-apply",*args,pre["approval_sha256"],0,"0"*64])
        require(copy["enrolled"] and copy["anchor_count"]==1 and digest(dest)==sha and digest(source)==sha,"Verified copy failed")
        require(invoke(archive,["copy-status",ws,"d"*32])["matching_copy"],"Copy receipt mismatch")
        status=invoke(archive,["operation-status",ws,"d"*32,copy["anchor_count"],copy["anchor_tip"]])
        require(status["receipt"]=="completed" and status["transfer"]=="matching_copy" and not status["requires_review"],"Copy recovery evidence")
        invoke(archive,["copy-apply",*args,pre["approval_sha256"],0,"0"*64],False)
        different=source.stat().st_dev!=dest.stat().st_dev
        move=[ws,source,dest,quarantine,"e"*32,"exact"]
        approval=invoke(archive,["preview",*move])
        # A conflicting destination after approval must leave the source untouched.
        original=dest.read_bytes()
        dest.write_bytes(b"conflicting keeper")
        invoke(archive,["apply",*move,approval["approval_sha256"],copy["anchor_count"],copy["anchor_tip"]],False)
        require(source.is_file() and digest(source)==sha,"Stale keeper mutated source")
        dest.write_bytes(original)
        approval=invoke(archive,["preview",*move])
        moved=invoke(archive,["apply",*move,approval["approval_sha256"],copy["anchor_count"],copy["anchor_tip"]])
        require(moved["enrolled"] and not source.exists() and digest(dest)==sha,"Source quarantine failed")
        undo=invoke(archive,["undo-preview",ws,"e"*32,"f"*32])
        restored=invoke(archive,["undo",ws,"e"*32,"f"*32,undo["journal_sha256"],moved["anchor_count"],moved["anchor_tip"]])
        require(restored["enrolled"] and digest(source)==sha and digest(dest)==sha,"Cross-volume restoration failed")
        restored_status=invoke(archive,["operation-status",ws,"e"*32,restored["anchor_count"],restored["anchor_tip"]])
        require(restored_status["receipt"]=="completed" and restored_status["transfer"]=="original" and not restored_status["requires_review"],"Restored state evidence")
        return {"passed":True,"different_volumes":different,"original_restored":True,"destination_retained":True}
    finally:
        # Only this newly created disposable target directory is eligible.
        # Preserve failure evidence in the outer fixture directory on error.
        if sys.exc_info()[0] is None:
            shutil.rmtree(target)
def rename_gate(cli,archive,base):
    ws=base/"rename-workspace"
    invoke(cli,["workspace-init",ws])
    folder=base/"rename-fixture";folder.mkdir()
    a,b=folder/"a.png",folder/"b.png"
    a.write_bytes(b"rename A");b.write_bytes(b"rename B")
    original=(digest(a),digest(b))
    rid="1"*32
    pairs=[a,"b.png",b,"a.png"]
    preview=invoke(archive,["rename-preview",ws,rid,*pairs])
    require(preview["files"]==2 and not preview["mutation_authorized"],"Invalid rename preview")
    invoke(archive,["rename-apply",ws,rid,"f"*64,0,"0"*64,*pairs],False)
    require((digest(a),digest(b))==original,"Invalid rename approval mutated data")
    result=invoke(archive,["rename-apply",ws,rid,preview["approval_sha256"],0,"0"*64,*pairs])
    require(result["enrolled"] and (digest(b),digest(a))==original,"Rename cycle publication")
    uid="2"*32
    undo=invoke(archive,["rename-undo-preview",ws,rid,uid])
    invoke(archive,["rename-undo",ws,rid,uid,"f"*64,result["anchor_count"],result["anchor_tip"]],False)
    restored=invoke(archive,["rename-undo",ws,rid,uid,undo["journal_sha256"],result["anchor_count"],result["anchor_tip"]])
    require(restored["enrolled"] and (digest(a),digest(b))==original,"Rename undo failed")
    return {"passed":True,"cycle":True,"original_restored":True}
def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("build","repo","scratch","ffmpeg","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--second-volume",type=Path)
    p.add_argument("--with-p0",action="store_true")
    p.add_argument("--hdr-hd",action="store_true",help="Run additional 1080p P010 PQ/HLG path checks")
    a=p.parse_args()
    if os.name!="nt":p.error("Windows native qualification required")
    for name in ("build","repo","scratch","ffmpeg"):
        setattr(a,name,getattr(a,name).resolve(strict=True))
    a.output=a.output.resolve()
    require(not a.output.exists(),"Evidence already exists")
    second=a.second_volume.resolve(strict=True) if a.second_volume else None
    if second:
        require(second.is_dir() and second.stat().st_dev!=a.scratch.stat().st_dev,"Provide an actual different fixed NTFS volume")
    exe=a.build/"Release"
    cli,worker,iw,archive=(exe/x for x in ("media_cli.exe","media_video_worker.exe","media_bmp_worker.exe","media_archive_review.exe"))
    base=Path(tempfile.mkdtemp(prefix="p1-native-",dir=a.scratch))
    report={"fixture_passed":False,"p1_release_passed":False,"fixture_directory":str(base),
            "qt":{"status":"not_run"},"cross_volume":{"status":"not_run"},"p0":{"status":"not_run"}}
    print("P1 fixture directory:",base,flush=True)
    def save():
        tmp=a.output.with_suffix(".tmp")
        tmp.write_text(json.dumps(report,indent=2,allow_nan=False),encoding="utf-8")
        os.replace(tmp,a.output)
    try:
        print("Running portable P1 regression",flush=True)
        invoke(exe/"media_p1_algorithms_tests.exe",[])
        report["algorithms"]={"passed":True};save()
        invoke(sys.executable,[a.repo/"tests/perceptual_quality/test_quality_calibration.py"])
        report["quality_calibration_mechanism"]={"passed":True,"scope":"synthetic_mechanism_not_real_accuracy"};save()
        invoke(sys.executable,[a.repo/"tests/similarity_search/test_edit_corpus.py"])
        report["edit_oracle_mechanism"]={"passed":True};save()
        ws=base/"workspace"
        invoke(cli,["workspace-init",ws])
        common=[ws,worker,worker.stat().st_size,digest(worker)]
        def encode(*args):
            invoke(a.ffmpeg,["-hide_banner","-loglevel","error","-nostdin","-n",*args])
        def media(command,*sources):
            return invoke(cli,[command,*common,*sources])
        print("Running continuous native video paging",flush=True)
        long=base/"long.mp4"
        encode("-f","lavfi","-i","testsrc2=size=64x48:rate=1:duration=2052","-an","-c:v","libx264","-preset","ultrafast",
               "-g","30","-pix_fmt","yuv420p",long)
        for mode in ("","-appcontainer"):
            result=media("video-paged-summary"+mode,long)
            require(result=={"samples":2052,"first_ms":0,"last_ms":2051000,"pages":[0,2048000]},"Continuous paging oracle failed")
            report.setdefault("continuous_video",{})[mode or "restricted"]=result
        save()
        print("Running encoded variable-rate fixture",flush=True)
        rng=random.Random(20261201)
        frames=[]
        for t in range(100):
            cells=[tuple(rng.randrange(32,224) for _ in range(3)) for _ in range(64)]
            frames.append(bytes(cells[(y//8)*8+x//8][c] for y in range(64) for x in range(64) for c in range(3)))
        selected=[]
        i=0
        while i<len(frames):
            selected.append(frames[i])
            i+=1+(i//15)%4
        videos=[]
        for name,sequence in (("variable-original",frames),("variable-edited",selected)):
            raw=base/(name+".rgb");raw.write_bytes(b"".join(sequence))
            source=base/(name+".mp4")
            encode("-f","rawvideo","-pixel_format","rgb24","-video_size","64x64","-framerate","1","-i",raw,
                   "-an","-c:v","libx264","-crf","12","-g","1","-pix_fmt","yuv420p",source)
            videos.append(source)
        warped=media("video-variable-review-appcontainer",*videos)
        require(len(warped["segments"])==1 and warped["segments"][0]["matched"]==len(selected) and
                warped["right_coverage"]==1,"Encoded variable-speed oracle")
        report["variable_speed"]=warped;save()
        print("Running multi-edit and cross-rate fixtures",flush=True)
        sequence=[frames[j] for start in (84,72,60,48,36,24,12,0) for j in range(start,start+6)]
        edited_raw=base/"multi-edit.rgb";edited_raw.write_bytes(b"".join(sequence))
        edited=base/"multi-edit.mp4"
        encode("-f","rawvideo","-pixel_format","rgb24","-video_size","64x64","-framerate","1","-i",edited_raw,
               "-an","-c:v","libx264","-crf","12","-g","1","-pix_fmt","yuv420p",edited)
        multi=media("video-variable-review-appcontainer",videos[0],edited)
        report["multi_edit"]=multi;save()
        require(not multi["variable_budget_exhausted"] and len(multi["segments"])==8 and
                sum(x["matched"] for x in multi["segments"])==48 and multi["right_verified_coverage"]==1,
                "Eight encoded reordered excerpts")
        extreme_raw=base/"extreme-rate.rgb";extreme_raw.write_bytes(b"".join(frames[j] for j in (5,30,55,80)))
        extreme=base/"extreme-rate.mp4"
        encode("-f","rawvideo","-pixel_format","rgb24","-video_size","64x64","-framerate","4","-i",extreme_raw,
               "-an","-c:v","libx264","-crf","12","-g","1","-pix_fmt","yuv420p",extreme)
        rate=media("video-cross-rate-review-appcontainer",videos[0],extreme,1000,250)
        report["cross_rate"]=rate;save()
        require(not rate["variable_budget_exhausted"] and rate["left_period_ms"]==1000 and rate["right_period_ms"]==250 and
                len(rate["segments"])==1 and rate["segments"][0]["matched"]==4 and
                rate["segments"][0]["speed_ratio"]==100 and rate["right_verified_coverage"]==1,
                "Encoded cross-clock 100x rate oracle")
        print("Running encoded reverse and reuse edit fixture",flush=True)
        reuse_raw=base/"reverse-reuse.rgb"
        reuse_raw.write_bytes(b"".join(frames[j] for j in (5,6,7,8,8,7,6,5,5,6,7,8)))
        reuse=base/"reverse-reuse.mp4"
        encode("-f","rawvideo","-pixel_format","rgb24","-video_size","64x64","-framerate","1","-i",reuse_raw,
               "-an","-c:v","libx264","-crf","12","-g","1","-pix_fmt","yuv420p",reuse)
        edit=media("video-edit-review-appcontainer",videos[0],reuse,1000,1000)
        report["reverse_reuse"]=edit;save()
        require(edit["source_native_geometry_samples"]==100 and edit["target_native_geometry_samples"]==12,
                "Isolated high-resolution geometry evidence")
        require(not edit["search_incomplete"] and edit["target_verified_coverage"]==1 and
                abs(edit["source_verified_coverage"]-.04)<1e-9 and len(edit["segments"])==3 and
                edit["segments"][1]["reverse"],"Encoded reverse/reuse oracle")
        print("Running native 10-bit/HDR fixtures",flush=True)
        report["p010"]={}
        for name,trc,matrix,primaries,profile in (("sdr10","bt709","bt709","bt709",1),
                ("pq","smpte2084","bt2020nc","bt2020",2),("hlg","arib-std-b67","bt2020nc","bt2020",3)):
            source=base/(name+".mp4")
            encode("-f","lavfi","-i","smptebars=size=64x64:rate=1:duration=6","-an","-pix_fmt","yuv420p10le",
                   "-c:v","libx265","-profile:v","main10","-x265-params",
                   f"pools=none:frame-threads=1:colorprim={primaries}:transfer={trc}:colormatrix={matrix}:range=limited",
                   "-color_range","tv","-color_trc",trc,"-colorspace",matrix,"-color_primaries",primaries,
                   "-movflags","+write_colr",source)
            # Verify the fixture itself independently before judging the worker.
            # Some FFmpeg/x265 versions do not propagate output color options to SPS.
            ffprobe=a.ffmpeg.with_name("ffprobe.exe")
            require(ffprobe.is_file(),"Matching ffprobe.exe is required for HDR fixture provenance")
            probe=invoke(ffprobe,["-v","error","-select_streams","v:0","-show_entries",
                "stream=pix_fmt,color_range,color_space,color_transfer,color_primaries","-of","json",source])
            streams=probe["streams"]
            require(len(streams)==1,"Unexpected HDR fixture stream count")
            expected_metadata={"pix_fmt":"yuv420p10le","color_range":"tv","color_space":matrix,
                               "color_transfer":trc,"color_primaries":primaries}
            report["p010"][name]={"passed":False,"fixture_metadata":streams[0],"expected_metadata":expected_metadata,
                                  "sha256":digest(source)}
            save()
            require(all(streams[0].get(k)==v for k,v in expected_metadata.items()),
                    f"{name}: invalid encoded HDR fixture metadata: {streams[0]}")
            result=media("video-inspect-appcontainer",source)
            samples=result["samples"]
            observed_profiles=[s.get("color_profile") for s in samples]
            observed_luma_lengths=[len(s.get("luma32",[])) for s in samples]
            report["p010"][name].update(frames=len(samples),expected_color_profile=profile,
                                       observed_color_profiles=observed_profiles,luma_lengths=observed_luma_lengths)
            save()
            require(len(samples)==6 and all(s["color_profile"]==profile and len(s["luma32"])==1024 for s in samples),
                    f"{name}: intended profile {profile}; observed {observed_profiles}, frames={len(samples)}, luma_lengths={observed_luma_lengths}")
            require(all(max(s["luma32"])-min(s["luma32"])>20 for s in samples),f"{name}: implausible contrast")
            report["p010"][name].update(passed=True,color_profile=profile)
            save()
        if a.hdr_hd:
            report["hdr_hd"]={}
            for name,trc,profile in (("pq","smpte2084",2),("hlg","arib-std-b67",3)):
                source=base/("hd-"+name+".mp4")
                encode("-f","lavfi","-i","smptebars=size=1920x1080:rate=1:duration=3",
                       "-an","-pix_fmt","yuv420p10le","-c:v","libx265","-preset","ultrafast","-profile:v","main10",
                       "-x265-params",f"pools=none:frame-threads=1:colorprim=bt2020:transfer={trc}:colormatrix=bt2020nc:range=limited",
                       "-color_range","tv","-color_trc",trc,"-colorspace","bt2020nc","-color_primaries","bt2020",
                       "-movflags","+write_colr",source)
                decoded=media("video-inspect-appcontainer",source)
                require(len(decoded["samples"])==3 and all(x["color_profile"]==profile for x in decoded["samples"]),
                        "HD HDR pipeline mismatch")
                quality=media("video-quality-appcontainer",source)
                require(quality["width"]==1920 and quality["height"]==1080 and quality["sampled_pixels"]==3*1920*1080,
                        "HD HDR visible geometry mismatch")
                from validation.quality_calibration.verify_hdr_reference import compare
                reference=compare(a.ffmpeg,source,decoded["samples"],name)
                report["hdr_hd"][name]={"passed":reference["passed"],"quality":quality,"reference":reference,"sha256":digest(source)}
                save()
                require(reference["passed"],f"{name}: HD HDR analytic reference mismatch: {reference}")
                save()
        print("Running audio and quality fixtures",flush=True)
        original=base/"audio.wav";gain=base/"gain.wav";negative=base/"negative.wav"
        wav(original,.6);wav(gain,.25);wav(negative,.6,67)
        positive=media("audio-compare-appcontainer",original,gain)
        require(positive["verified"] and positive["left_coverage"]>=.95 and positive["mean_similarity"]>=.99,"Audio gain oracle")
        unrelated=media("audio-compare-appcontainer",original,negative)
        require(not unrelated["verified"],"Unrelated audio accepted")
        movie=base/"audio-video.mp4"
        encode("-f","lavfi","-i","testsrc2=size=64x64:rate=10:duration=8","-i",original,"-c:v","libx264","-pix_fmt","yuv420p",
               "-c:a","aac","-b:a","128k","-shortest",movie)
        same_track=media("audio-compare-appcontainer",original,movie)
        report["audio"]={"gain":positive,"negative":unrelated,"video_track":same_track};save()
        require(same_track["verified"] and same_track["left_coverage"]>=.75,f"AAC video-track correspondence: {same_track}")
        mp3=base/"audio.mp3"
        encode("-i",original,"-c:a","libmp3lame","-b:a","128k",mp3)
        compressed=media("audio-compare-appcontainer",original,mp3)
        report["audio"]["mp3"]=compressed;save()
        require(compressed["verified"] and compressed["left_coverage"]>=.75,f"MP3 correspondence: {compressed}")
        quality=media("video-quality-with-audio-appcontainer",movie)
        require(quality["sample_count"]==8 and quality["sampled_pixels"]==8*64*64 and quality["quality_scope"]=="sampled_full_visible_frames" and
                quality["audio"]["decoded_seconds"]>=7.8 and quality["audio"]["informative_fraction"]>.95 and
                quality["audio"]["pcm_rms"]>0 and quality["audio"]["pcm_clipped_fraction"]<.01,
                "Audio quality and video coverage")
        from PIL import Image
        image=base/"quality.png"
        Image.frombytes("RGB",(64,64),bytes((220 if (x//8)%2 else 30) for y in range(64) for x in range(64) for c in range(3))).save(image)
        iq=invoke(cli,["image-quality-appcontainer",ws,iw,iw.stat().st_size,digest(iw),image])
        require(iq["quality"]["block_ratio_proxy"]>10 and iq["quality"]["laplacian_energy"]>0,"Pixel quality oracle")
        audio_library=base/"audio-library";audio_library.mkdir()
        for source in (original,gain,negative,mp3,movie):
            shutil.copyfile(source,audio_library/source.name)
        batch=media("audio-library-with-video-appcontainer",audio_library)
        names=[Path(path).name for path in batch["files"]]
        edges={frozenset((names[e["left"]],names[e["right"]])) for e in batch["pairs"]}
        require(batch["complete"] and frozenset(("audio.wav","gain.wav")) in edges and
                frozenset(("audio.wav","audio-video.mp4")) in edges and
                not any("negative.wav" in pair for pair in edges),"Audio library candidate gate")
        assisted=media("video-review-with-audio-appcontainer",movie,movie)
        require(assisted["audio_status"]=="observed" and assisted["audio_support"]["verified"],"Audio assisted visual review")
        disk=base/"audio-disk.sqlite"
        disk_result=invoke(sys.executable,[a.repo/"intelligence/audio_intelligence/scale_audio_review.py","--cli",cli,"--worker",worker,
            "--worker-sha256",digest(worker),"--workspace",ws,"--library",audio_library,"--output",disk])
        require(disk_result["complete"] and disk_result["files"]==4 and disk_result["verified_pairs"]>=2,
                "Disk audio library verification gate")
        from contextlib import closing
        import sqlite3
        with closing(sqlite3.connect(disk.as_uri()+"?mode=ro",uri=True)) as db:
            names={frozenset((x,y)) for x,y in db.execute("SELECT l.path,r.path FROM edge e JOIN file l ON l.id=e.a JOIN file r ON r.id=e.b")}
            require(frozenset(("audio.wav","gain.wav")) in names and not any("negative.wav" in pair for pair in names),
                    "Disk audio false-negative or false-positive gate")
        report["audio"]={"gain":positive,"negative":unrelated,"video_track":same_track,"mp3":compressed,
                         "library":batch,"disk_library":disk_result,"assisted":assisted}
        require(0<=iq["quality"]["block_excess_normalized"]<=1 and 0<=quality["block_excess_normalized"]<=1,
                "Normalized block diagnostic bounds")
        require(iq["quality"]["perceptual"]["weak_grid"]==0,"Strong stripe must not be weak block evidence")
        require(quality["color_profile"]==0 and "p90_blur" in quality["temporal_quality"],"Video temporal quality evidence")
        dense=media("video-quality-dense-appcontainer",movie)
        report["dense_quality"]=dense;save()
        require(dense["sample_count"]==32 and dense["sampled_pixels"]==32*64*64 and
                dense["temporal_quality"]["sample_period_ms"]==250 and
                dense["temporal_quality"]["sample_transitions"]==31,"Dense temporal clock oracle")
        for q in (iq,quality,dense):
            require(len(q["natural_statistics"])==6 and all(0<=v<=1 for v in q["natural_statistics"]),"Natural statistic bounds")
        print("Running independent reference-quality oracle",flush=True)
        import numpy as np
        from skimage import data
        from skimage.metrics import structural_similarity
        from PIL import ImageFilter
        reference=Image.fromarray(data.camera()).convert("RGB")
        clean=base/"quality-original.png";reference.save(clean)
        jpeg=base/"quality-compressed.jpg";reference.save(jpeg,quality=8)
        original_luma=np.asarray(reference.convert("L"),dtype=np.float64)/255
        known={"identity":reference,"blur":reference.filter(ImageFilter.GaussianBlur(radius=3))}
        rng=np.random.default_rng(1024)
        noise=np.clip(np.asarray(reference.convert("L"),dtype=np.float64)+rng.normal(0,10,original_luma.shape),0,255)
        known["noise"]=Image.fromarray(np.rint(noise).astype(np.uint8)).convert("RGB")
        # Decode the JPEG independently into lossless PNG for an exact
        # pixel comparison across WIC/Pillow rather than codec-rounding variance.
        with Image.open(jpeg) as compressed_image:known["jpeg8"]=compressed_image.convert("RGB")
        quality_reference={}
        for kind,variant in known.items():
            target=base/("quality-"+kind+".png");variant.save(target)
            common_image=[ws,iw,iw.stat().st_size,digest(iw)]
            metrics=invoke(cli,["image-reference-quality-appcontainer",*common_image,clean,target])
            oracle=structural_similarity(original_luma,np.asarray(variant.convert("L"),dtype=np.float64)/255,
                                         gaussian_weights=True,sigma=1.5,use_sample_covariance=False,data_range=1)
            measured=invoke(cli,["image-quality-appcontainer",*common_image,target])["quality"]["perceptual"]
            quality_reference[kind]={"native":metrics,"ssim_oracle":float(oracle),"absolute_error":abs(metrics["ssim"]-oracle),
                                     "diagnostics":measured}
            report["quality_reference"]=quality_reference;save()
            require(abs(metrics["ssim"]-oracle)<=2e-6 and metrics["ms_ssim"] is not None,"SSIM independent Gaussian oracle")
            if kind=="identity":require(metrics["identical_luma"] and metrics["psnr_db"] is None and metrics["ssim"]>=.999999,"Reference identity")
            else:require(not metrics["identical_luma"] and metrics["ssim"]<.99,"Perceptual degradation oracle")
        require(quality_reference["blur"]["diagnostics"]["blur_reblur"]>quality_reference["identity"]["diagnostics"]["blur_reblur"]+.15 and
                quality_reference["noise"]["diagnostics"]["haar_noise_mad"]>quality_reference["identity"]["diagnostics"]["haar_noise_mad"]+.01 and
                quality_reference["jpeg8"]["diagnostics"]["weak_grid"]>quality_reference["identity"]["diagnostics"]["weak_grid"]+.05,
                "Actual photo degradation discrimination")
        report["quality"]={"image":iq,"video":quality};save()
        report["rename"]=rename_gate(cli,archive,base);save()
        print("Running verified copy and rollback",flush=True)
        report["copy_and_restore"]=cross_gate(cli,archive,base,second or base)
        if second:
            require(report["copy_and_restore"]["different_volumes"],"Not a true cross-volume test")
            report["cross_volume"]=report["copy_and_restore"]
            cross_faults=invoke(exe/"media_transfer_tests.exe",["cross-volume",base/"cross-fault-source",second/("cross-fault-target-"+base.name)])
            require(cross_faults["passed"] and cross_faults["different_volumes"] and cross_faults["process_death_checkpoints"]==4,
                    "Real cross-volume interruption gate")
            report["cross_volume_faults"]=cross_faults;save()
        desktop=exe/"media_desktop.exe"
        if desktop.is_file():
            env=os.environ.copy();env["QT_QPA_PLATFORM"]="offscreen"
            invoke(desktop,["--smoke"],timeout=60,env=env)
            invoke(desktop,["--self-test"],timeout=60,env=env)
            report["qt"]={"passed":True,"scope":"startup, SQL pagination, root binding and invalidation"}
        report["fixture_passed"]=True;save()
        if a.with_p0:
            baseline=a.output.with_suffix(".p0.json")
            subprocess.run([sys.executable,str(a.repo/"validation/library_integrity/verify_p0_workflows.py"),"--build",str(a.build),"--repo",str(a.repo),
                "--scratch",str(a.scratch),"--ffmpeg",str(a.ffmpeg),"--output",str(baseline)],check=True,timeout=21600)
            report["p0"]=json.loads(baseline.read_text(encoding="utf-8"))
        # This test does not certify production-level arbitrary rate matching,
        # HDR color fidelity, audio library recall, or full desktop UX.
        report["p1_release_passed"]=False
    except BaseException as exc:
        report["failure"]={"type":type(exc).__name__,"message":str(exc),"traceback":traceback.format_exc()}
        raise
    finally:
        save()
        print(json.dumps({"fixture_passed":report["fixture_passed"],"p1_release_passed":report["p1_release_passed"],
                          "qt":report["qt"],"cross_volume":report["cross_volume"],"report":str(a.output)}),flush=True)
if __name__=="__main__":
    main()
