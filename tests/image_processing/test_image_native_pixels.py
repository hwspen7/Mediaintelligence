
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import io
import json
import unittest
import numpy as np
from intelligence.image_forensics.image_native_pixels import parse
class NativePixelTests(unittest.TestCase):
    def test_binary_framing(self):
        x=np.random.default_rng(9).integers(0,256,(32,64,3),dtype=np.uint8);sha="a"*64
        header=json.dumps({"schema":1,"width":64,"height":32,"bytes":x.nbytes,"source_sha256":sha,
            "encoding":"native_rgb8","review_only":True}).encode()+b"\n"
        blob=header+x.tobytes()
        self.assertTrue(np.array_equal(parse(io.BytesIO(blob),sha),x))
        for broken in (blob[:-1],blob+b"x",b" "*4097+blob):
            with self.assertRaises(ValueError):parse(io.BytesIO(broken),sha)
        with self.assertRaises(ValueError):parse(io.BytesIO(blob),"b"*64)
if __name__=="__main__":unittest.main()
