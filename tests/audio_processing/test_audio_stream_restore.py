
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import tempfile
from pathlib import Path
import unittest
import numpy as np
from intelligence.audio_intelligence.audio_stream_restore import restore_spool,encode_wav,measure
from intelligence.audio_intelligence.audio_enhancement import read_pcm

class StreamRestoreTests(unittest.TestCase):
    def test_streaming_noise_hum_and_boundaries(self):
        rate=8000;t=np.arange(rate*12)/rate
        clean=np.where(t>.6,.2*np.sin(2*np.pi*431*t)+.12*np.sin(2*np.pi*913*t),0)
        clean=np.column_stack([clean,.7*clean])
        rng=np.random.default_rng(123)
        x=(clean+.025*rng.normal(size=clean.shape)+.06*np.sin(2*np.pi*60*t)[:,None]+.02).astype(np.float32)
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);y=np.memmap(root/"out.raw",dtype="<f4",mode="w+",shape=x.shape)
            try:
                restore_spool(x,y,rate,dc=True,hum=60,noise_interval=(0,.5))
                self.assertLess(np.mean((y[rate:]-clean[rate:])**2),np.mean((x[rate:]-clean[rate:])**2)/3)
                self.assertEqual(y.shape,x.shape)
                self.assertLess(np.max(np.abs(np.diff(y,axis=0))),.35)
                p=root/"out.wav";encode_wav(p,y,rate,1.)
                v,r=read_pcm(p);self.assertEqual(r,rate)
                self.assertLessEqual(np.max(np.abs(v-y)),1/8388608)
            finally:y._mmap.close()
    def test_long_global_dc(self):
        rate=8000;n=rate*135
        x=np.full((n,1),.125,dtype=np.float32)
        with tempfile.TemporaryDirectory() as tmp:
            y=np.memmap(Path(tmp)/"y",dtype="<f4",mode="w+",shape=x.shape)
            try:
                restore_spool(x,y,rate,dc=True)
                self.assertLess(measure(y)["peak"],1e-7)
            finally:y._mmap.close()
if __name__=="__main__":unittest.main()
