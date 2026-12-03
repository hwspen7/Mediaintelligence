"""Bounded, explicit, non-destructive restoration of trusted RGB images."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
from pathlib import Path
import cv2
import numpy as np
from intelligence.image_forensics.image_precision_review import read_image,gray,MAX_PIXELS
from intelligence.perceptual_quality.quality_reference_review import digest,require

def linear(x):
    x=x.astype(np.float32)/255
    return np.where(x<=.04045,x/12.92,((x+.055)/1.055)**2.4)
def srgb(x):
    x=np.clip(x,0,1)
    return np.rint(255*np.where(x<=.0031308,12.92*x,1.055*x**(1/2.4)-.055)).astype(np.uint8)

def deblur(x,sigma=1.4,angle=None,length=9,regularization=.015):
    require(.4<=sigma<=4 and .002<=regularization<=.2 and 3<=length<=31 and length%2==1,"PSF policy")
    if angle is None:
        g=cv2.getGaussianKernel(length,sigma);kernel=g@g.T
    else:
        require(np.isfinite(angle) and -180<=angle<=180,"Motion angle")
        kernel=np.zeros((length,length),np.float32);c=(length-1)/2
        a=np.deg2rad(angle);v=np.array([np.cos(a),np.sin(a)])*c
        cv2.line(kernel,tuple(np.rint(c-v).astype(int)),tuple(np.rint(c+v).astype(int)),1.,1)
        kernel/=kernel.sum()
    h,w=x.shape[:2];pad=length*2
    require((h+2*pad)*(w+2*pad)<=MAX_PIXELS+2_000_000,"FFT budget")
    out=[]
    for channel in range(3):
        a=np.pad(x[:,:,channel],pad,mode="reflect")
        psf=np.zeros(a.shape);psf[:length,:length]=kernel
        psf=np.roll(psf,(-(length//2),-(length//2)),axis=(0,1))
        H=np.fft.rfft2(psf);gain=H.conj()/(np.abs(H)**2+regularization)
        # Preserve DC and limit noise amplification.
        gain/=gain[0,0].real
        gain*=np.minimum(1,3/np.maximum(np.abs(gain),1e-12))
        y=np.fft.irfft2(np.fft.rfft2(a)*gain,s=a.shape)
        out.append(y[pad:pad+h,pad:pad+w])
    return np.stack(out,axis=2)

def deblock(x,strength=1.):
    require(0<strength<=1,"Deblock strength")
    # Conditional smoothing only across the original 8-pixel JPEG grid.
    out=x.copy()
    for axis in (0,1):
        a=np.swapaxes(out,0,axis)
        for j in range(8,len(a)-1,8):
            p,q=a[j-1].copy(),a[j].copy();diff=q-p
            nearby=np.maximum(np.abs(p-a[j-2]),np.abs(a[j+1]-q))
            mask=(np.abs(diff)<.09)&(np.abs(diff)>nearby*1.5+.005)
            correction=np.where(mask,diff*.35*strength,0)
            a[j-1]=p+correction;a[j]=q-correction
    return out

def destripe(x,strength=.8):
    require(0<strength<=1,"Stripe strength")
    # Only stationary narrow row bias. Robust across columns; bound correction.
    residual=x-cv2.GaussianBlur(x,(0,0),2)
    bias=np.median(residual,axis=1,keepdims=True)
    return x-strength*np.clip(bias,-.035,.035)

def restore(x,*,noise=0.,blur_sigma=None,motion_angle=None,exposure=0.,white=None,
    jpeg=False,stripe=False,sharpen=0.,scale=1,mask=None):
    gray(x);require(0<=noise<=20 and -2<=exposure<=2 and 0<=sharpen<=1 and scale in (1,2,3,4),"Enhancement policy")
    require(x.shape[0]*x.shape[1]*scale*scale<=MAX_PIXELS,"Output pixel budget")
    y=x.copy();ops=[]
    if noise:
        y=cv2.fastNlMeansDenoisingColored(y,None,noise,noise,7,21);ops.append("nonlocal_means")
    z=linear(y)
    if jpeg:z=deblock(z);ops.append("conditional_jpeg_grid_deblock")
    if stripe:z=destripe(z);ops.append("bounded_row_bias")
    if blur_sigma is not None or motion_angle is not None:
        z=deblur(z,blur_sigma or 1.4,motion_angle);ops.append("regularized_psf_deconvolution")
    if white is not None:
        require(len(white)==3 and all(.5<=v<=2 for v in white),"Explicit white balance gains")
        z*=np.asarray(white);ops.append("linear_white_balance")
    if exposure:
        z*=2**exposure;ops.append("linear_exposure")
    if sharpen:
        residual=z-cv2.GaussianBlur(z,(0,0),1.1)
        z+=sharpen*np.clip(residual,-.035,.035);ops.append("bounded_unsharp_mask")
    y=srgb(z)
    if mask is not None:
        require(mask.shape==x.shape[:2] and mask.dtype==np.uint8 and 0<np.count_nonzero(mask)<=mask.size*.05,"Small explicit repair mask")
        y=cv2.inpaint(y,mask,3,cv2.INPAINT_TELEA);ops.append("explicit_local_inpainting")
    if scale!=1:
        y=cv2.resize(y,None,fx=scale,fy=scale,interpolation=cv2.INTER_CUBIC);ops.append("bicubic_resampling_not_recovered_detail")
    require(bool(ops),"Select restoration operations")
    return y,{"operations":ops,"source_shape":list(x.shape),"output_shape":list(y.shape),
        "original_detail_recovered":False,"subjective_improvement_proven":False,"metadata_preservation_certified":False}

def fuse(images):
    """Registered same-source stack, robust median in linear light."""
    require(3<=len(images)<=9 and all(x.shape==images[0].shape for x in images),"Registered stack geometry")
    require(images[0].size*len(images)<=30_000_000,"Fusion memory budget")
    reference=gray(images[0]).astype(np.float32)
    for x in images[1:]:
        g=gray(x).astype(np.float32)
        require(float(np.corrcoef(reference.ravel(),g.ravel())[0,1])>=.85,"Stack not independently registered")
        shift,response=cv2.phaseCorrelate(reference,g)
        require(np.linalg.norm(shift)<=.5 and response>=.25,"Stack registration uncertain")
    return srgb(np.median(np.stack([linear(x) for x in images]),axis=0))

def main():
    from PIL import Image,ImageCms
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("source","output","report"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--trusted-images",action="store_true",required=True);p.add_argument("--source-sha256",required=True)
    p.add_argument("--noise",type=float,default=0.);p.add_argument("--blur-sigma",type=float);p.add_argument("--motion-angle",type=float)
    p.add_argument("--exposure",type=float,default=0.);p.add_argument("--white",type=float,nargs=3)
    p.add_argument("--jpeg",action="store_true");p.add_argument("--stripe",action="store_true")
    p.add_argument("--sharpen",type=float,default=0.);p.add_argument("--scale",type=int,default=1)
    p.add_argument("--mask",type=Path);p.add_argument("--mask-sha256")
    a=p.parse_args();require(a.output.suffix.lower()==".png" and not a.output.exists() and not a.report.exists() and
        len({a.source.resolve(),a.output.resolve(),a.report.resolve()})==3,"Distinct new PNG/report")
    require(digest(a.source)==a.source_sha256,"Source identity")
    mask=None
    if a.mask:
        require(a.mask_sha256 and digest(a.mask)==a.mask_sha256,"Mask identity")
        mask=gray(read_image(a.mask))
    x=read_image(a.source)
    y,e=restore(x,noise=a.noise,blur_sigma=a.blur_sigma,motion_angle=a.motion_angle,
        exposure=a.exposure,white=a.white,jpeg=a.jpeg,stripe=a.stripe,sharpen=a.sharpen,scale=a.scale,mask=mask)
    require(digest(a.source)==a.source_sha256 and (not a.mask or digest(a.mask)==a.mask_sha256),"Input changed")
    profile=ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
    with a.output.open("xb") as f:Image.fromarray(y).save(f,format="PNG",icc_profile=profile)
    e["output_color_space"]="sRGB IEC 61966-2-1 (embedded ICC)"
    require(np.array_equal(read_image(a.output),y) and digest(a.source)==a.source_sha256,"Output parity")
    e.update(complete=True,source_sha256=a.source_sha256,output_sha256=digest(a.output),review_only=True,mutation_authorized=False)
    with a.report.open("x",encoding="utf-8") as f:json.dump(e,f,indent=2,allow_nan=False)
    print(json.dumps(e))
if __name__=="__main__":main()
