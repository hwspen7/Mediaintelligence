"""Image similarity detection.

Compute cosine similarity and retention decisions without performing archive operations.
Plan persistence, loading and execution are handled by service.operation_executor.
"""
import os
from time import time
from typing import List

import numpy as np
from torchvision.datasets.folder import is_image_file
from tqdm import tqdm

from compatibility.configuration import constant
from compatibility.media_services.image_context import ProcessedImage
from compatibility.utilities import file_util


def _normalized(vector):
    """L2-normalize a vector so that dot products yield cosine similarity."""
    vec = np.asarray(vector, dtype=np.float32)
    norm = np.linalg.norm(vec)
    return vec if norm == 0 else vec / norm


def _archive_path(root_dir: str, result_dir: str, file_name: str) -> str:
    """Return the image archive path, separate from the video archive."""
    return os.path.join(root_dir, constant.IMAGE_MEDIA_DIR, result_dir, file_name)


def detect_image(image_list: List[ProcessedImage], root_dir: str, repeat_threshold: float = None,
                 similar_threshold: float = None, progress_callback=None, stop_event=None):
    """
    Compare each image with existing representatives and produce an operation plan.
    :param repeat_threshold: Duplicate threshold; None uses constant.REPEAT_THRESHOLD.
    :param similar_threshold: Similarity threshold; None uses constant.SIMILAR_THRESHOLD.
    :param stop_event: Stop detection when set; previously generated operations remain valid.
    :return: Ordered (operation, source, destination) tuples.
             Operations affecting the same archive name must retain their order.
             Independent tasks can execute concurrently.
    """
    if repeat_threshold is None:
        repeat_threshold = constant.REPEAT_THRESHOLD
    if similar_threshold is None:
        similar_threshold = constant.SIMILAR_THRESHOLD
    print(f'image threshold -> repeat: {repeat_threshold}, similar: {similar_threshold}')

    detected_list = []
    # Normalized representative vectors correspond row by row to detected_list.
    # Matrix multiplication computes similarities in a single operation.
    # Keep each normalized vector on its representative for synchronized replacement.
    vector_matrix = []

    # Record similarity evidence during detection, independently of archive execution.
    temp_dir = os.path.join(root_dir, 'temp')
    os.makedirs(temp_dir, exist_ok=True)
    similarity_file = open(os.path.join(temp_dir, 'similarity.txt'), 'w', encoding='utf-8')
    created_by = {}

    operations = []
    # Map archive destinations to the operations that create them.
    # Redirect a superseded creation to remove before either file has been archived.
    index = 1
    total = len(image_list)
    image_iterator = image_list if progress_callback else tqdm(image_list, desc='detecting image')
    try:
        for current, image in enumerate(image_iterator, start=1):
            if stop_event is not None and stop_event.is_set():
                break
            if progress_callback:
                progress_callback(current, total, image.image_name, 'image')
            if not is_image_file(image.image_name):
                # Route non-image files to other.
                image.new_file_name = image.image_name
                operations.append((file_util.copy_file,
                                   os.path.join(image.dir_name, image.image_name),
                                   _archive_path(root_dir, constant.RESULT_OTHER, image.image_name)))
                continue
            if image.vector_list is None or len(image.vector_list) == 0:
                # Route failed feature extraction to other without adding a representative.
                image.new_file_name = image.image_name
                operations.append((file_util.copy_file,
                                   os.path.join(image.dir_name, image.image_name),
                                   _archive_path(root_dir, constant.RESULT_OTHER, image.image_name)))
                continue

            if vector_matrix:
                similarity_list = np.stack(vector_matrix) @ _normalized(image.vector_list)
                max_index = int(similarity_list.argmax())
                max_similarity = float(similarity_list[max_index])
                detected_image = detected_list[max_index]

                similarity_file.write(
                    f"{image.image_name} | {detected_image.image_name} | {max_similarity:.3f}\n")
                if max_similarity > repeat_threshold:
                    _plan_repeat_image(image, detected_image, detected_list, vector_matrix,
                                       root_dir, operations, created_by)
                    continue
                elif max_similarity > similar_threshold:
                    # Prefer the larger file when the images meet the duplicate threshold.
                    _plan_similar_image(image, detected_image, detected_list, vector_matrix,
                                        root_dir, operations, created_by)
                    continue

            if image.new_file_name is None:
                _plan_different_image(image, index, detected_list, vector_matrix, root_dir,
                                       operations, created_by)
                index += 1
    finally:
        # Close the evidence file even if detection fails.
        similarity_file.close()
    return operations


def _add_detected(image, detected_list, vector_matrix):
    # Remove the representative and its normalized feature row together.
    image._normalized_vector = _normalized(image.vector_list)
    detected_list.append(image)
    vector_matrix.append(image._normalized_vector)


def _plan_repeat_image(new_image, processed_image, detected_list, vector_matrix, root_dir,
                       operations, created_by):
    """
    Plan retention of the larger matching image without executing file operations.
    """
    if new_image.image_size > processed_image.image_size:
        # Remove the representative and its feature row by index.
        # NumPy array equality makes list.remove unsuitable for vector removal.
        old_index = detected_list.index(processed_image)
        del detected_list[old_index]
        del vector_matrix[old_index]
        _add_detected(new_image, detected_list, vector_matrix)
        new_image.new_file_name = processed_image.new_file_name
        loser_archived_path = _archive_path(root_dir, constant.RESULT_PROCESSED,
                                            processed_image.new_file_name)
        prev_idx = created_by.get(loser_archived_path)
        if prev_idx is not None:
            # Redirect the earlier creation to remove before any archive write.
            # The preferred image can then occupy the original archive name without a move dependency.
            prev_func, prev_src, _ = operations[prev_idx]
            operations[prev_idx] = (prev_func, prev_src,
                                    _archive_path(root_dir, constant.RESULT_REMOVE,
                                                  processed_image.image_name))
            del created_by[loser_archived_path]
        else:
            # Fall back to an explicit move if an archive file already exists.
            operations.append((file_util.move_file, loser_archived_path,
                               _archive_path(root_dir, constant.RESULT_REMOVE,
                                             processed_image.image_name)))
        winner_path = _archive_path(root_dir, constant.RESULT_PROCESSED, new_image.new_file_name)
        operations.append((file_util.copy_file,
                           os.path.join(new_image.dir_name, new_image.image_name),
                           winner_path))
        created_by[winner_path] = len(operations) - 1
    else:
        # Archive the duplicate under remove.
        new_image.new_file_name = new_image.image_name
        operations.append((file_util.copy_file,
                           os.path.join(new_image.dir_name, new_image.image_name),
                           _archive_path(root_dir, constant.RESULT_REMOVE, new_image.image_name)))


def _plan_similar_image(image, detected_image, detected_list, vector_matrix, root_dir,
                        operations, created_by):
    # image-0001-20250613230756444.jpg
    detect_new_file_name = detected_image.new_file_name
    detect_name, _ = detect_new_file_name.split('.')
    file_parts = detect_name.split('-')

    similar_ext = image.image_name.split('.')[-1]
    # Format the timestamp to millisecond precision (YYYYMMDDHHMMSSmmm).
    timestamp = str(int(round(time() * 1000)))
    similar_file_new = f'image-{file_parts[1]}-{timestamp}.{similar_ext}'
    image.new_file_name = similar_file_new
    archived_path = _archive_path(root_dir, constant.RESULT_PROCESSED, image.new_file_name)
    operations.append((file_util.copy_file,
                       os.path.join(image.dir_name, image.image_name),
                       archived_path))
    created_by[archived_path] = len(operations) - 1

    _add_detected(image, detected_list, vector_matrix)


def _plan_different_image(image, index, detected_list, vector_matrix, root_dir,
                          operations, created_by):
    # Format the index with four digits.
    index_str = str(index).zfill(4)
    image_ext = image.image_name.split('.')[-1]
    image.new_file_name = f'image-{index_str}.{image_ext}'

    archived_path = _archive_path(root_dir, constant.RESULT_PROCESSED, image.new_file_name)
    operations.append((file_util.copy_file,
                       os.path.join(image.dir_name, image.image_name),
                       archived_path))
    created_by[archived_path] = len(operations) - 1

    _add_detected(image, detected_list, vector_matrix)
