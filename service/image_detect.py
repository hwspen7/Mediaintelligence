"""图片相似度检测。

本模块只负责纯检测：计算余弦相似度并做取舍决策，产出文件操作清单，不做任何磁盘归档操作。
清单的落盘、回读与多线程执行由 service.operation_executor 统一负责。
"""
import os
from time import time
from typing import List

import numpy as np
from torchvision.datasets.folder import is_image_file
from tqdm import tqdm

from common import constant
from service.image_context import ProcessedImage
from util import file_util


def _normalized(vector):
    """向量 L2 归一化，归一化后点积即余弦相似度。"""
    vec = np.asarray(vector, dtype=np.float32)
    norm = np.linalg.norm(vec)
    return vec if norm == 0 else vec / norm


def _archive_path(root_dir: str, result_dir: str, file_name: str) -> str:
    """图片归档目标路径：输出目录/images/结果目录/文件名，与视频归档路径彼此隔离。"""
    return os.path.join(root_dir, constant.IMAGE_MEDIA_DIR, result_dir, file_name)


def detect_image(image_list: List[ProcessedImage], root_dir: str, repeat_threshold: float = None,
                 similar_threshold: float = None, progress_callback=None, stop_event=None):
    """
    第一阶段：纯相似度检测。逐一与已检测代表比较，只产出文件操作清单，不做任何磁盘操作。
    :param repeat_threshold: 重复判定阈值，为 None 时使用 constant.REPEAT_THRESHOLD
    :param similar_threshold: 相似判定阈值，为 None 时使用 constant.SIMILAR_THRESHOLD
    :param stop_event: threading.Event，置位后停止检测剩余图片，已产出的清单仍然有效
    :return: 操作清单，元素为 (操作函数, 源路径, 目标路径)。
             清单按决策顺序排列，同一归档名的删除在前、创建在后，
             执行端只需保证"复合任务内部顺序"即可安全并行
    """
    if repeat_threshold is None:
        repeat_threshold = constant.REPEAT_THRESHOLD
    if similar_threshold is None:
        similar_threshold = constant.SIMILAR_THRESHOLD
    print(f'image threshold -> repeat: {repeat_threshold}, similar: {similar_threshold}')

    detected_list = []
    # 已检测代表的归一化特征矩阵缓存，与 detected_list 逐行对应，
    # 相似度计算化为一次矩阵乘，免去逐次调用开销；
    # 每个代表的归一化向量同时存到 image._normalized_vector，便于替换时同步移除
    vector_matrix = []

    # 相似度明细在检测阶段写入（属于检测记录，不是归档操作）
    temp_dir = os.path.join(root_dir, 'temp')
    os.makedirs(temp_dir, exist_ok=True)
    similarity_file = open(os.path.join(temp_dir, 'similarity.txt'), 'w', encoding='utf-8')
    created_by = {}

    operations = []
    # 归档目标路径 -> 创建它的操作下标：赢家通吃替换时，败家的归档文件尚未写入，
    # 直接把之前那条创建操作的目标改写为 remove，避免产生有依赖的搬运操作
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
                # 非图片文件，归入 other
                image.new_file_name = image.image_name
                operations.append((file_util.copy_file,
                                   os.path.join(image.dir_name, image.image_name),
                                   _archive_path(root_dir, constant.RESULT_OTHER, image.image_name)))
                continue
            if image.vector_list is None or len(image.vector_list) == 0:
                # 特征提取失败，无法参与相似度比较，归入 other 且不加入已检测列表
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
                # 将相似度信息写入文件
                similarity_file.write(
                    f"{image.image_name} | {detected_image.image_name} | {max_similarity:.3f}\n")
                if max_similarity > repeat_threshold:
                    _plan_repeat_image(image, detected_image, detected_list, vector_matrix,
                                       root_dir, operations, created_by)
                    continue
                elif max_similarity > similar_threshold:
                    # 图片高度相似，取文件尺寸较大的图片
                    _plan_similar_image(image, detected_image, detected_list, vector_matrix,
                                        root_dir, operations, created_by)
                    continue

            if image.new_file_name is None:
                _plan_different_image(image, index, detected_list, vector_matrix, root_dir,
                                       operations, created_by)
                index += 1
    finally:
        # 关闭相似度文件，异常时也能保证写入内容不丢失
        similarity_file.close()
    return operations


def _add_detected(image, detected_list, vector_matrix):
    # 归一化向量与代表列表逐行对应，赢家通吃替换时按下标同步移除
    image._normalized_vector = _normalized(image.vector_list)
    detected_list.append(image)
    vector_matrix.append(image._normalized_vector)


def _plan_repeat_image(new_image, processed_image, detected_list, vector_matrix, root_dir,
                       operations, created_by):
    """
    图片高度相似，取文件尺寸较大的图片；只规划操作，不执行
    """
    if new_image.image_size > processed_image.image_size:
        # 按下标同步移除代表与其特征行；
        # 不能用 vector_matrix.remove(向量)，numpy 数组参与相等比较会抛 ValueError
        old_index = detected_list.index(processed_image)
        del detected_list[old_index]
        del vector_matrix[old_index]
        _add_detected(new_image, detected_list, vector_matrix)
        new_image.new_file_name = processed_image.new_file_name
        loser_archived_path = _archive_path(root_dir, constant.RESULT_PROCESSED,
                                            processed_image.new_file_name)
        prev_idx = created_by.get(loser_archived_path)
        if prev_idx is not None:
            # 两阶段架构下败家的归档文件尚未写入：直接把之前那条创建操作的目标改写为 remove，
            # 消除搬运依赖，清单中所有操作互相独立、可完全并行；赢家随后占用原归档名
            prev_func, prev_src, _ = operations[prev_idx]
            operations[prev_idx] = (prev_func, prev_src,
                                    _archive_path(root_dir, constant.RESULT_REMOVE,
                                                  processed_image.image_name))
            del created_by[loser_archived_path]
        else:
            # 兜底：归档文件已由其他途径写入时，才需要真正的搬运操作（两阶段架构下正常不会走到）
            operations.append((file_util.move_file, loser_archived_path,
                               _archive_path(root_dir, constant.RESULT_REMOVE,
                                             processed_image.image_name)))
        winner_path = _archive_path(root_dir, constant.RESULT_PROCESSED, new_image.new_file_name)
        operations.append((file_util.copy_file,
                           os.path.join(new_image.dir_name, new_image.image_name),
                           winner_path))
        created_by[winner_path] = len(operations) - 1
    else:
        # 直接归档到 remove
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
    # 获取当前时间戳的字符串，格式如下：20250613230756444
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
    # 将index格式化为字符串，确保数字长度为4位
    index_str = str(index).zfill(4)
    image_ext = image.image_name.split('.')[-1]
    image.new_file_name = f'image-{index_str}.{image_ext}'

    archived_path = _archive_path(root_dir, constant.RESULT_PROCESSED, image.new_file_name)
    operations.append((file_util.copy_file,
                       os.path.join(image.dir_name, image.image_name),
                       archived_path))
    created_by[archived_path] = len(operations) - 1

    _add_detected(image, detected_list, vector_matrix)
