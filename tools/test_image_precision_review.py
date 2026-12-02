import unittest
import cv2
import numpy as np
from image_precision_review import compare,features

def texture(seed):
    rng=np.random.default_rng(seed)
    a=np.full((768,1024,3),100,np.uint8)
    for i in range(420):
        x,y=map(int,rng.integers([0,0],[1024,768]));c=tuple(map(int,rng.integers(0,256,3)))
        cv2.circle(a,(x,y),int(rng.integers(3,20)),c,-1)
        if i%9==0:cv2.putText(a,str(i),(x,y),cv2.FONT_HERSHEY_SIMPLEX,.6,c,2)
    return a

class PrecisionTests(unittest.TestCase):
    def test_crop_and_negative(self):
        a=texture(9);b=a[190:490,290:650].copy()
        r=compare(a,b);self.assertTrue(r["verified_containment"],r)
        self.assertFalse(r["whole_image_equivalence_proven"])
        self.assertFalse(compare(a,texture(42))["verified_containment"])
    def test_projective(self):
        a=texture(12);H=cv2.getPerspectiveTransform(np.float32([[0,0],[1023,0],[1023,767],[0,767]]),np.float32([[50,28],[970,0],[1010,740],[14,700]]))
        b=cv2.warpPerspective(a,H,(1024,768))
        r=compare(a,b);self.assertTrue(r["verified_containment"],r)
    def test_blank_and_repeat(self):
        a=np.zeros((128,128,3),np.uint8);self.assertEqual(len(features(a)[0]),0)
        self.assertFalse(compare(a,a)["verified_containment"])
if __name__=="__main__":unittest.main()
