import unittest
import numpy as np
from image_color_precision import delta_e00,compare_color,decode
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
if __name__=="__main__":unittest.main()
