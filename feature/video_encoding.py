"""视频指纹提取：MD5、均匀抽帧、翻转/裁剪变体生成、批量 CNN 特征。"""
import hashlib
import traceback

import cv2
import numpy as np
from PIL import Image

import common.constant as constant
from feature.img_encoding import cnn_encoding_batch

# 每帧生成的变体数量：4 翻转（原图/水平翻/垂直翻/180°）x 2 裁剪（全幅/中心裁剪）
VARIANT_COUNT = 8


def calc_md5(file_path, chunk_size=1024 * 1024):
    """
    分块计算文件 MD5，用于完全一致的快速判定
    :param file_path: 文件路径
    :param chunk_size: 分块大小
    :return: md5 十六进制字符串，读取失败时返回 None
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
    读取视频时长（秒）
    :return: 时长，读取失败时返回 0.0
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
    # 按时长与抽帧间隔估算帧数，并限制在上下限之内
    if duration <= 0:
        return min_frames
    count = int(duration // interval) + 1
    return max(min_frames, min(count, max_frames))


def sample_frames(video_path, sample_count):
    """
    从视频中均匀抽取 sample_count 帧并转为灰度图
    :return: 灰度帧列表（numpy, H x W），打开失败或无有效帧时返回空列表
    """
    cap = cv2.VideoCapture(video_path)
    if not cap.isOpened():
        return []
    try:
        total = int(cap.get(cv2.CAP_PROP_FRAME_COUNT))
        if total <= 0:
            return []
        # 帧数不足时按实际帧数抽样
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
    生成单帧的 8 个变体：4 翻转 x 2 裁剪，顺序固定为
    [原图全幅, 原图中心裁剪, 水平翻全幅, 水平翻中心裁剪, 垂直翻全幅, 垂直翻中心裁剪, 180°全幅, 180°中心裁剪]
    :param gray_frame: 灰度帧（numpy, H x W）
    :return: PIL RGB 图片列表，可直接送入 cnn_encoding_batch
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
    提取视频指纹：均匀抽帧 -> 生成变体 -> 批量 CNN 特征
    :param video_path: 视频文件路径
    :param interval: 抽帧间隔（秒）
    :param min_frames: 抽帧数量下限
    :param max_frames: 抽帧数量上限
    :return: (时长, 指纹矩阵(帧数*变体数, 特征维度) 或 None, 抽帧帧数)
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
