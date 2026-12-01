"""视频重复检测。

本模块只负责纯检测（时序包含性比对 + 疑点复核 + 取舍决策），产出文件操作清单，不做归档；
单视频与已检测列表的一对多比较由线程池并行加速。
清单的落盘、回读与多线程执行由 service.operation_executor 统一负责。
"""
import os
import traceback
from concurrent.futures import ThreadPoolExecutor
from typing import List, Tuple

import numpy as np
from tqdm import tqdm

from common import constant
from feature.video_encoding import VARIANT_COUNT, extract_video_fingerprint
from service.image_context import ProcessedVideo
from util import file_util


def _normalized_matrix(fingerprint):
    # 按行 L2 归一化，点积即余弦相似度
    norms = np.linalg.norm(fingerprint, axis=1, keepdims=True)
    norms[norms == 0] = 1.0
    return fingerprint / norms


def _archive_path(root_dir: str, result_dir: str, file_name: str) -> str:
    """视频归档目标路径：输出目录/videos/结果目录/文件名，与图片归档路径彼此隔离。"""
    return os.path.join(root_dir, constant.VIDEO_MEDIA_DIR, result_dir, file_name)


def containment(src: ProcessedVideo, tgt: ProcessedVideo):
    """
    计算 src 对 tgt 的时序包含性：src 的帧序列能否在 tgt 中按顺序全部找到
    :return: 包含性得分（0~1），单调性校验不通过或无法比较时返回 0
    """
    if src.fingerprint is None or tgt.fingerprint is None or src.frame_count == 0 or tgt.frame_count == 0:
        return 0.0
    src_mat = _normalized_matrix(src.fingerprint)
    tgt_mat = _normalized_matrix(tgt.fingerprint)
    # 全变体相似度矩阵：(src帧*变体, tgt帧*变体)
    sim = src_mat @ tgt_mat.T
    sim = sim.reshape(src.frame_count, VARIANT_COUNT, tgt.frame_count, VARIANT_COUNT)
    # 每个变体组合取最大值 -> (src帧, tgt帧)
    best = sim.max(axis=(1, 3))
    best_per_frame = best.max(axis=1)
    best_positions = best.argmax(axis=1)
    match_score = float(best_per_frame.mean())
    # 单调性校验：最佳匹配位置应单调不减；允许 1 帧以内的回退（抽样相位不同导致的抖动），
    # 超出则视为乱序，排除"恰好有几帧相似"的误判
    diffs = np.diff(best_positions)
    monotonic_ratio = float((diffs >= -1).mean()) if len(diffs) > 0 else 1.0
    if monotonic_ratio < constant.VIDEO_MONOTONIC_RATIO:
        return 0.0
    return match_score


def _recheck(video_a: ProcessedVideo, video_b: ProcessedVideo):
    """
    疑点复核：对疑似重复的一对视频重新解码，密集抽帧后再比一次。
    两个视频的解码相互独立，用两个线程并行（CNN 推理由编码层全局锁自动串行）
    :return: 双向包含性的最大得分，异常或无法比较时返回 0（默认不同）
    """
    def re_extract(video):
        return extract_video_fingerprint(os.path.join(video.dir_name, video.video_name),
                                         interval=constant.VIDEO_RECHECK_INTERVAL,
                                         min_frames=1,
                                         max_frames=constant.VIDEO_RECHECK_MAX_FRAMES)

    try:
        with ThreadPoolExecutor(max_workers=2) as executor:
            future_a = executor.submit(re_extract, video_a)
            future_b = executor.submit(re_extract, video_b)
            dur_a, fp_a, n_a = future_a.result()
            dur_b, fp_b, n_b = future_b.result()
        if fp_a is None or fp_b is None:
            return 0.0
        proxy_a = ProcessedVideo(video_a.video_name, video_a.dir_name, dur_a, video_a.file_size,
                                 video_a.md5, fp_a, n_a)
        proxy_b = ProcessedVideo(video_b.video_name, video_b.dir_name, dur_b, video_b.file_size,
                                 video_b.md5, fp_b, n_b)
        return max(containment(proxy_a, proxy_b), containment(proxy_b, proxy_a))
    except Exception:
        traceback.print_exc()
        return 0.0


def _match_video(video: ProcessedVideo, detected_list: List[ProcessedVideo], workers: int,
                 contain_threshold: float, suspect_threshold: float) -> Tuple:
    """
    将新视频与已检测列表比对：各对之间相互独立，粗筛比较扇出到线程池并行计算
    :return: (匹配到的视频, 判定方式, 得分)，无匹配时为 (None, None, 0)
    """
    if video.md5 is None:
        return None, None, 0.0
    # 1. md5 快判：文件完全一致（字符串比较，串行即可）
    for detected in detected_list:
        if detected.md5 == video.md5:
            return detected, 'md5', 1.0
    if video.fingerprint is None:
        # 解码失败无法比较，默认不同视频
        return None, None, 0.0

    # 2. 粗筛：双向时序包含性比对，一对多并行
    candidates = [d for d in detected_list if d.fingerprint is not None]

    def compare(detected):
        return max(containment(video, detected), containment(detected, video))

    if workers > 1 and len(candidates) > 1:
        with ThreadPoolExecutor(max_workers=workers) as executor:
            scores = list(executor.map(compare, candidates))
    else:
        scores = [compare(d) for d in candidates]

    best_score, best_target = 0.0, None
    for detected, score in zip(candidates, scores):
        if score > best_score:
            best_score, best_target = score, detected
    if best_target is None:
        return None, None, 0.0
    if best_score >= contain_threshold:
        return best_target, 'coarse', best_score
    if best_score >= suspect_threshold:
        # 3. 疑点区：密集抽帧复核
        recheck_score = _recheck(video, best_target)
        if recheck_score >= contain_threshold:
            return best_target, 'recheck', recheck_score
    return None, None, best_score


def _keep_new_video(new_video: ProcessedVideo, old_video: ProcessedVideo):
    # 取舍：保留时长长的；时长相同保留文件大的
    if new_video.duration != old_video.duration:
        return new_video.duration > old_video.duration
    return new_video.file_size > old_video.file_size


def _plan_repeat_video(new_video, processed_video, detected_list, root_dir, operations, created_by):
    """
    判定重复后取舍：赢家占用原归档名，败家进 remove；只规划操作，不执行
    """
    if _keep_new_video(new_video, processed_video):
        detected_list.remove(processed_video)
        detected_list.append(new_video)
        new_video.new_file_name = processed_video.new_file_name
        loser_archived_path = _archive_path(root_dir, constant.RESULT_PROCESSED,
                                            processed_video.new_file_name)
        prev_idx = created_by.get(loser_archived_path)
        if prev_idx is not None:
            # 两阶段架构下败家的归档文件尚未写入：直接把之前那条创建操作的目标改写为 remove，
            # 消除搬运依赖，清单中所有操作互相独立、可完全并行；赢家随后占用原归档名
            prev_func, prev_src, _ = operations[prev_idx]
            operations[prev_idx] = (prev_func, prev_src,
                                    _archive_path(root_dir, constant.RESULT_REMOVE,
                                                  processed_video.video_name))
            del created_by[loser_archived_path]
        else:
            # 兜底：归档文件已由其他途径写入时，才需要真正的搬运操作（两阶段架构下正常不会走到）
            operations.append((file_util.move_file, loser_archived_path,
                               _archive_path(root_dir, constant.RESULT_REMOVE,
                                             processed_video.video_name)))
        # 赢家占用的正是原归档名，重新登记到新的创建操作下标
        winner_path = _archive_path(root_dir, constant.RESULT_PROCESSED, new_video.new_file_name)
        operations.append((file_util.copy_file,
                           os.path.join(new_video.dir_name, new_video.video_name),
                           winner_path))
        created_by[winner_path] = len(operations) - 1
    else:
        new_video.new_file_name = new_video.video_name
        operations.append((file_util.copy_file,
                           os.path.join(new_video.dir_name, new_video.video_name),
                           _archive_path(root_dir, constant.RESULT_REMOVE, new_video.video_name)))


def _plan_different_video(video, index, detected_list, root_dir, operations, created_by):
    # 不同视频：顺序编号归档，如 video-0001.mp4
    index_str = str(index).zfill(4)
    video_ext = video.video_name.split('.')[-1]
    video.new_file_name = f'video-{index_str}.{video_ext}'
    archived_path = _archive_path(root_dir, constant.RESULT_PROCESSED, video.new_file_name)
    operations.append((file_util.copy_file,
                       os.path.join(video.dir_name, video.video_name),
                       archived_path))
    created_by[archived_path] = len(operations) - 1
    detected_list.append(video)


def detect_video(video_list: List[ProcessedVideo], root_dir: str, workers: int = None,
                 contain_threshold: float = None, suspect_threshold: float = None,
                 progress_callback=None, stop_event=None):
    """
    第一阶段：纯视频重复检测。逐一与已检测视频比对并做取舍决策，只产出文件操作清单。
    :param workers: 一对多粗筛比较的并行线程数，为 None 时使用 constant.WORKERS
    :param contain_threshold: 重复判定阈值（包含性得分），为 None 时使用 constant.VIDEO_CONTAIN_THRESHOLD
    :param suspect_threshold: 疑点区下限，为 None 时使用 constant.VIDEO_SUSPECT_THRESHOLD
    :param stop_event: threading.Event，置位后停止检测剩余视频，已产出的清单仍然有效
    :return: 操作清单，元素为 (操作函数, 源路径, 目标路径)，语义同图片操作清单
    """
    if workers is None or workers < 1:
        workers = constant.WORKERS
    if contain_threshold is None:
        contain_threshold = constant.VIDEO_CONTAIN_THRESHOLD
    if suspect_threshold is None:
        suspect_threshold = constant.VIDEO_SUSPECT_THRESHOLD
    print(f'video threshold -> contain: {contain_threshold}, suspect: {suspect_threshold}')

    os.makedirs(os.path.join(root_dir, 'temp'), exist_ok=True)
    similarity_file = open(os.path.join(root_dir, 'temp', 'video_similarity.txt'), 'w', encoding='utf-8')

    detected_list = []
    operations = []
    # 归档目标路径 -> 创建它的操作下标：赢家通吃替换时直接改写败家的创建操作，避免搬运依赖
    index = 1
    total = len(video_list)
    created_by = {}
    video_iterator = video_list if progress_callback else tqdm(video_list, desc='detecting video')
    try:
        for current, video in enumerate(video_iterator, start=1):
            if stop_event is not None and stop_event.is_set():
                break
            if progress_callback:
                progress_callback(current, total, video.video_name, 'video')
            if video.md5 is None:
                # 文件不可读，无法判断，归入 other
                video.new_file_name = video.video_name
                operations.append((file_util.copy_file,
                                   os.path.join(video.dir_name, video.video_name),
                                   _archive_path(root_dir, constant.RESULT_OTHER, video.video_name)))
                continue
            matched, method, score = _match_video(video, detected_list, workers,
                                                  contain_threshold, suspect_threshold)
            if matched is not None:
                # 记录相似度明细：新视频 | 匹配视频 | 得分 | 判定方式（md5/粗筛/复核）
                similarity_file.write(f"{video.video_name} | {matched.video_name} | {score:.3f} | {method}\n")
                _plan_repeat_video(video, matched, detected_list, root_dir, operations, created_by)
                continue
            _plan_different_video(video, index, detected_list, root_dir, operations, created_by)
            index += 1
    finally:
        similarity_file.close()
    return operations
