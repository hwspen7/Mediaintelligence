
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import tempfile
from pathlib import Path
import unittest
import numpy as np
from intelligence.audio_intelligence.audio_enhancement import write_pcm24,digest
from intelligence.audio_intelligence.audio_preview import preview

class PreviewTests(unittest.TestCase):
    def test_waveform_spectrum_and_pcm(self):
        rate=8000;t=np.arange(2*rate)/rate
        x=(.25*np.sin(2*np.pi*440*t))[:,None]
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);source=root/"source.wav";write_pcm24(source,x,rate)
            sha=digest(source);out=root/"preview"
            report=preview(source,sha,out)
            self.assertEqual(len(report["waveform"]),512)
            self.assertEqual(np.asarray(report["spectrogram"]).shape,(128,64))
            raw=np.fromfile(out/"audition.pcm",dtype="<i2")/32768
            self.assertLess(np.max(np.abs(raw-x[:,0])),1/32768)
            self.assertEqual(digest(source),sha)
            with self.assertRaises(ValueError):preview(source,sha,out)
if __name__=="__main__":unittest.main()
