"""Video duplicate detection.

Plan archive operations using temporal containment, dense review and retention decisions.
Compare a new video with existing representatives concurrently.
Plan persistence, loading and execution are handled by service.operation_executor.
"""
import os
import traceback
from concurrent.futures import ThreadPoolExecutor
from typing import List, Tuple

import numpy as np
from tqdm import tqdm

from compatibility.configuration import constant
from compatibility.feature_extraction.video_encoding import VARIANT_COUNT, extract_video_fingerprint
from compatibility.media_services.image_context import ProcessedVideo
from compatibility.utilities import file_util


def _normalized_matrix(fingerprint):
    # L2-normalize each row so dot products yield cosine similarity.
    norms = np.linalg.norm(fingerprint, axis=1, keepdims=True)
    norms[norms == 0] = 1.0
    return fingerprint / norms


def _archive_path(root_dir: str, result_dir: str, file_name: str) -> str:
    """Return the video archive path, separate from the image archive."""
    return os.path.join(root_dir, constant.VIDEO_MEDIA_DIR, result_dir, file_name)


def containment(src: ProcessedVideo, tgt: ProcessedVideo):
    """
    Measure whether the source frame sequence appears in the target in order.
    :return: Containment score in [0, 1]; zero if monotonicity or comparison fails.
    """
    if src.fingerprint is None or tgt.fingerprint is None or src.frame_count == 0 or tgt.frame_count == 0:
        return 0.0
    src_mat = _normalized_matrix(src.fingerprint)
    tgt_mat = _normalized_matrix(tgt.fingerprint)
    # All-variant similarity matrix: (source frames * variants, target frames * variants).
    sim = src_mat @ tgt_mat.T
    sim = sim.reshape(src.frame_count, VARIANT_COUNT, tgt.frame_count, VARIANT_COUNT)
    # Maximize over variant pairs to obtain a frame-to-frame matrix.
    best = sim.max(axis=(1, 3))
    best_per_frame = best.max(axis=1)
    best_positions = best.argmax(axis=1)
    match_score = float(best_per_frame.mean())
    # Best-match positions must be nondecreasing, allowing one-frame sampling jitter.
    # Reject excessive backward matches to avoid coincidental frame similarity.
    diffs = np.diff(best_positions)
    monotonic_ratio = float((diffs >= -1).mean()) if len(diffs) > 0 else 1.0
    if monotonic_ratio < constant.VIDEO_MONOTONIC_RATIO:
        return 0.0
    return match_score


def _recheck(video_a: ProcessedVideo, video_b: ProcessedVideo):
    """
    Review a suspected duplicate pair using denser frame sampling.
    Decode the two videos concurrently; CNN inference is globally serialized.
    :return: Maximum bidirectional containment score, or zero on failure.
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
    Compare a new video with existing representatives using independent parallel comparisons.
    :return: (matched video, method, score), or (None, None, 0) if unmatched.
    """
    if video.md5 is None:
        return None, None, 0.0
    # First screen exact MD5 matches.
    for detected in detected_list:
        if detected.md5 == video.md5:
            return detected, 'md5', 1.0
    if video.fingerprint is None:
        # Treat undecodable videos as distinct.
        return None, None, 0.0

    # Compare bidirectional temporal containment in parallel.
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
        # Review ambiguous pairs with denser sampling.
        recheck_score = _recheck(video, best_target)
        if recheck_score >= contain_threshold:
            return best_target, 'recheck', recheck_score
    return None, None, best_score


def _keep_new_video(new_video: ProcessedVideo, old_video: ProcessedVideo):
    # Prefer longer duration, then larger file size.
    if new_video.duration != old_video.duration:
        return new_video.duration > old_video.duration
    return new_video.file_size > old_video.file_size


def _plan_repeat_video(new_video, processed_video, detected_list, root_dir, operations, created_by):
    """
    Plan duplicate retention: the preferred video keeps the archive name; the other goes to remove.
    """
    if _keep_new_video(new_video, processed_video):
        detected_list.remove(processed_video)
        detected_list.append(new_video)
        new_video.new_file_name = processed_video.new_file_name
        loser_archived_path = _archive_path(root_dir, constant.RESULT_PROCESSED,
                                            processed_video.new_file_name)
        prev_idx = created_by.get(loser_archived_path)
        if prev_idx is not None:
            # Redirect the earlier creation to remove before any archive write.
            # This avoids move dependencies and preserves the original archive name.
            prev_func, prev_src, _ = operations[prev_idx]
            operations[prev_idx] = (prev_func, prev_src,
                                    _archive_path(root_dir, constant.RESULT_REMOVE,
                                                  processed_video.video_name))
            del created_by[loser_archived_path]
        else:
            # Fall back to an explicit move if an archive file already exists.
            operations.append((file_util.move_file, loser_archived_path,
                               _archive_path(root_dir, constant.RESULT_REMOVE,
                                             processed_video.video_name)))
        # Register the replacement creation under the original archive name.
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
    # Assign sequential archive names to distinct videos.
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
    Compare videos with existing representatives and return an operation plan.
    :param workers: Parallel comparison workers; None uses constant.WORKERS.
    :param contain_threshold: Duplicate containment threshold; None uses constant.VIDEO_CONTAIN_THRESHOLD.
    :param suspect_threshold: Dense review lower bound; None uses constant.VIDEO_SUSPECT_THRESHOLD.
    :param stop_event: Stop detection when set; generated operations remain valid.
    :return: (operation, source, destination) tuples, as for image plans.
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
    # Map archive paths to creation operations so superseded targets can be redirected.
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
                # Route unreadable files to other.
                video.new_file_name = video.video_name
                operations.append((file_util.copy_file,
                                   os.path.join(video.dir_name, video.video_name),
                                   _archive_path(root_dir, constant.RESULT_OTHER, video.video_name)))
                continue
            matched, method, score = _match_video(video, detected_list, workers,
                                                  contain_threshold, suspect_threshold)
            if matched is not None:
                # Record the new video, matched video, score and matching method.
                similarity_file.write(f"{video.video_name} | {matched.video_name} | {score:.3f} | {method}\n")
                _plan_repeat_video(video, matched, detected_list, root_dir, operations, created_by)
                continue
            _plan_different_video(video, index, detected_list, root_dir, operations, created_by)
            index += 1
    finally:
        similarity_file.close()
    return operations
