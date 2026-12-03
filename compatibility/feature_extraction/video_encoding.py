"""Video fingerprints: MD5, uniform sampling, spatial variants and batched CNN features."""
import hashlib
import traceback

import cv2
import numpy as np
from PIL import Image

import compatibility.configuration.constant as constant
from compatibility.feature_extraction.img_encoding import cnn_encoding_batch

# Eight variants per frame: four orientations, each with a full-frame and center crop.
VARIANT_COUNT = 8


def calc_md5(file_path, chunk_size=1024 * 1024):
    """
    Compute MD5 in chunks for fast exact-content screening.
    :param file_path: Input file path.
    :param chunk_size: Read size in bytes.
    :return: Hexadecimal MD5 digest, or None on read failure.
    """
    md5 = hashlib.md5()
    try:
        with open(file_path, 'rb') as f:
            for chunk in iter(lambda: f.read(chunk_size), b''):
                md5.update(chunk)
        return md5.hexdigest()
    except Exception:
        traceback.print_exc()
        return None


def get_video_duration(video_path):
    """
    Read the video duration in seconds.
    :return: Duration, or 0.0 on failure.
    """
    cap = cv2.VideoCapture(video_path)
    if not cap.isOpened():
        return 0.0
    try:
        fps = cap.get(cv2.CAP_PROP_FPS)
        frame_count = cap.get(cv2.CAP_PROP_FRAME_COUNT)
        if fps and fps > 0 and frame_count > 0:
            return frame_count / fps
        return 0.0
    finally:
        cap.release()


def _calc_sample_count(duration, interval, min_frames, max_frames):
    # Estimate frame count from duration and sampling interval, then clamp it.
    if duration <= 0:
        return min_frames
    count = int(duration // interval) + 1
    return max(min_frames, min(count, max_frames))


def sample_frames(video_path, sample_count):
    """
    Sample evenly spaced video frames and convert them to grayscale.
    :return: Grayscale NumPy frames (H x W), or an empty list on failure.
    """
    cap = cv2.VideoCapture(video_path)
    if not cap.isOpened():
        return []
    try:
        total = int(cap.get(cv2.CAP_PROP_FRAME_COUNT))
        if total <= 0:
            return []
        # Clamp the sample count to the actual frame count.
        sample_count = min(sample_count, total)
        positions = np.linspace(0, total - 1, sample_count).astype(int)
        frames = []
        for pos in positions:
            cap.set(cv2.CAP_PROP_POS_FRAMES, int(pos))
            ok, frame = cap.read()
            if not ok or frame is None:
                continue
            frames.append(cv2.cvtColor(frame, cv2.COLOR_BGR2GRAY))
        return frames
    except Exception:
        traceback.print_exc()
        return []
    finally:
        cap.release()


def build_variants(gray_frame):
    """
    Generate eight frame variants in a fixed order: four orientations with two crops.
    Full frame and center crop for original, horizontal flip, vertical flip and 180-degree rotation.
    :param gray_frame: Grayscale NumPy frame (H x W).
    :return: PIL RGB images suitable for cnn_encoding_batch.
    """
    h, w = gray_frame.shape[:2]
    ch, cw = int(h * constant.VIDEO_CROP_RATIO), int(w * constant.VIDEO_CROP_RATIO)
    top, left = (h - ch) // 2, (w - cw) // 2

    flips = [gray_frame,
             cv2.flip(gray_frame, 1),
             cv2.flip(gray_frame, 0),
             cv2.flip(gray_frame, -1)]
    variants = []
    for flipped in flips:
        variants.append(Image.fromarray(flipped).convert('RGB'))
        cropped = flipped[top:top + ch, left:left + cw]
        variants.append(Image.fromarray(cropped).convert('RGB'))
    return variants


def extract_video_fingerprint(video_path, interval=constant.VIDEO_SAMPLE_INTERVAL,
                              min_frames=constant.VIDEO_SAMPLE_MIN,
                              max_frames=constant.VIDEO_SAMPLE_MAX):
    """
    Extract video fingerprints using uniform sampling, spatial variants and batched CNN inference.
    :param video_path: Video file path.
    :param interval: Sampling interval in seconds.
    :param min_frames: Minimum sampled frame count.
    :param max_frames: Maximum sampled frame count.
    :return: Duration, fingerprint matrix (frames * variants, features) or None, and sampled frame count.
    """
    duration = get_video_duration(video_path)
    sample_count = _calc_sample_count(duration, interval, min_frames, max_frames)
    frames = sample_frames(video_path, sample_count)
    if not frames:
        return duration, None, 0

    variants = []
    for frame in frames:
        variants.extend(build_variants(frame))
    vectors = cnn_encoding_batch(variants, constant.MOBILENET_LARGE_MODEL)
    if not vectors or any(v is None for v in vectors):
        return duration, None, 0
    fingerprint = np.stack(vectors).astype(np.float32)
    return duration, fingerprint, len(frames)
