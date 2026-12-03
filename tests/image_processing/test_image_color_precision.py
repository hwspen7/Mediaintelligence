
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
import numpy as np
from intelligence.image_forensics.image_color_precision import delta_e00,compare_color,decode,read_png16
class ColorTests(unittest.TestCase):
    def test_reference_delta_e(self):
        # Published CIEDE2000 numerical reference pair.
        a=np.array([50.,2.6772,-79.7751]);b=np.array([50.,0.,-82.7485])
        self.assertAlmostEqual(float(delta_e00(a,b)),2.0425,places=4)
        self.assertAlmostEqual(float(delta_e00(a,b)),float(delta_e00(b,a)),places=10)
    def test_high_depth_and_hdr(self):
        x=np.full((64,64,3),32768,np.uint16);e={"space":"display_p3","transfer":"srgb","bit_depth":16}
        r=compare_color(x,x,e,e);self.assertEqual(r["delta_e00_mean"],0.)
        y=np.full((64,64,3),512,np.uint16);p={"space":"rec2020","transfer":"pq","bit_depth":10}
        r=compare_color(y,y,p,p);self.assertEqual(r["luminance_rmse"],0.)
        self.assertIsNone(r["delta_e00_mean"])
        self.assertAlmostEqual(float(decode(y,**p)[0,0,1]),92.7,delta=1.)
        with self.assertRaises(ValueError):compare_color(x,y,e,p)
        with self.assertRaises(ValueError):decode(x,"srgb","srgb",10)
    def test_hlg_display_transform(self):
        x=np.full((64,64,3),32768,np.uint16)
        e={"space":"rec2020","transfer":"hlg","bit_depth":16,"peak":1000.,"system_gamma":1.2}
        self.assertAlmostEqual(float(decode(x,**e)[0,0,1]),1000*(1/12)**1.2,delta=.02)
        self.assertEqual(compare_color(x,x,e,e)["luminance_rmse"],0.)
        with self.assertRaises(ValueError):decode(x,"rec2020","hlg",16)
    def test_tagged_png_encoding(self):
        import tempfile,cv2,struct,zlib
        from pathlib import Path
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/"tagged.png"
            x=np.full((64,64,3),32768,np.uint16)
            self.assertTrue(cv2.imwrite(str(p),x))
            raw=p.read_bytes();payload=bytes([9,16,0,1]);kind=b"cICP"
            chunk=struct.pack(">I",4)+kind+payload+struct.pack(">I",zlib.crc32(kind+payload))
            p.write_bytes(raw[:33]+chunk+raw[33:])
            enc={"space":"rec2020","transfer":"pq","bit_depth":16}
            self.assertTrue(np.array_equal(read_png16(p,enc),x))
            with self.assertRaises(ValueError):read_png16(p,enc|{"transfer":"srgb"})
    def test_encoded_16bit_precision(self):
        import tempfile,cv2
        from pathlib import Path
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/"rgb16.png"
            x=np.full((64,64,3),32768,np.uint16);x[0,0]=[32769,32770,32771]
            self.assertTrue(cv2.imwrite(str(p),x[:,:,::-1]))
            enc={"space":"rec2020","transfer":"pq","bit_depth":16}
            y=read_png16(p,enc)
            self.assertTrue(np.array_equal(x,y))
            self.assertEqual(compare_color(x,y,enc,enc)["luminance_rmse"],0)
            changed=x.copy();changed[0,0,1]+=1
            self.assertGreater(compare_color(x,changed,enc,enc)["luminance_rmse"],0)
if __name__=="__main__":unittest.main()
