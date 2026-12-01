import os
import queue
import threading
from concurrent.futures import ThreadPoolExecutor

from PIL import Image
from torchvision.datasets.folder import is_image_file, has_file_allowed_extension
from tqdm import tqdm

from common import constant
from feature.img_encoding import cnn_encoding_batch
from feature.video_encoding import calc_md5, extract_video_fingerprint
from service.image_context import ProcessedImage, ProcessedVideo
from util.image_utils import get_local_image_file_size, read_image, compress_image


def is_video_file(file_name):
    video_extensions = ('.mp4', '.avi', '.mov', '.wmv', '.flv', '.mkv')
    return has_file_allowed_extension(file_name, video_extensions)


def _load_image_worker(image_file, output_path, resize_ratio, zoom_size, save_temp_file, stop_event=None):
    """
    工作线程：单张图片预处理（读取 -> 压缩 -> 灰度化，按需保存中间文件）
    :return: (图片路径, 灰度图 或 None)，灰度图为 None 表示处理失败或已请求停止
    """
    # 已请求停止时不再开始新的预处理，让线程池中排队的任务快速返回
    if stop_event is not None and stop_event.is_set():
        return image_file, None
    image_file_name = os.path.basename(image_file)
    resized_image = None
    gray_img = None
    try:
        file_name, file_extension, image_io, width, height = read_image(image_file)
        with Image.open(image_io) as pil_image:
            # 压缩图片
            width, height, resized_image = compress_image(pil_image, resize_ratio, zoom_size)
            # 将彩色图像转换为灰度图像，然后再转换为RGB格式以保持一致性
            gray_img = resized_image.convert('L').convert('RGB')
        if save_temp_file:
            temp_path = os.path.join(output_path, 'temp')
            os.makedirs(temp_path, exist_ok=True)
            gray_img.save(os.path.join(temp_path, image_file_name), format=resized_image.format or 'JPEG')
        return image_file, gray_img
    except Exception as e:
        print(f"处理图片 {image_file} 时出错: {e}")
        # 关闭未进入缓冲的图像
        if resized_image is not None:
            resized_image.close()
        if gray_img is not None:
            gray_img.close()
        return image_file, None


def _video_fingerprint_worker(image_path, video_file, stop_event=None):
    """
    工作线程：提取单个视频指纹（md5 + 时长 + 多变体特征），CNN 推理在编码层由全局锁串行
    :return: ProcessedVideo；已请求停止时返回 None
    """
    if stop_event is not None and stop_event.is_set():
        return None
    video_file_name = os.path.basename(video_file)
    size = get_local_image_file_size(video_file)
    md5 = calc_md5(video_file)
    duration, fingerprint, frame_count = extract_video_fingerprint(video_file)
    if fingerprint is None:
        print(f'无法提取视频指纹，将按不同视频处理: {video_file}')
    return ProcessedVideo(video_file_name, image_path, duration, size, md5, fingerprint, frame_count)


def _extract_image_features(image_files, image_path, output_path, resize_ratio, zoom_size, save_temp_file,
                            workers, processed_image_list, progress_callback, stop_event=None):
    """
    图片特征提取：多线程并行预处理，结果经有界队列交给主线程统一批量推理，
    使磁盘读取/解码/压缩与 CNN 推理相互重叠
    """
    if not image_files:
        return

    result_queue = queue.Queue(maxsize=max(workers * 2, 4))
    sentinel = object()

    def producer():
        try:
            with ThreadPoolExecutor(max_workers=workers) as executor:
                futures = [executor.submit(_load_image_worker, f, output_path, resize_ratio, zoom_size,
                                           save_temp_file, stop_event) for f in image_files]
                for fut in futures:
                    # 队列满时阻塞，限制内存占用；保持提交顺序以维持创建时间排序
                    result_queue.put(fut.result())
        finally:
            result_queue.put(sentinel)

    # 待提取特征的图片缓冲：(ProcessedImage, 灰度图)，攒够一批后统一批量推理，提升 CPU 利用率
    pending_items = []

    def flush_pending():
        # 批量提取特征向量，完成后统一释放缓冲的灰度图
        if not pending_items:
            return
        gray_images = [gray_img for _, gray_img in pending_items]
        try:
            vectors_list = cnn_encoding_batch(gray_images, constant.MOBILENET_LARGE_MODEL)
            for (image, _), vectors in zip(pending_items, vectors_list):
                # 提取失败时置为空向量，检测阶段会将此类图片归入 other
                image.vector_list = vectors if vectors is not None else []
        finally:
            for gray_img in gray_images:
                gray_img.close()
        pending_items.clear()

    producer_thread = threading.Thread(target=producer, daemon=True)
    producer_thread.start()

    consume_iterator = iter(lambda: result_queue.get(), sentinel)
    if not progress_callback:
        consume_iterator = tqdm(consume_iterator, total=len(image_files), desc=f'processing images: {image_path}')
    for image_file, gray_img in consume_iterator:
        if stop_event is not None and stop_event.is_set():
            # 已请求停止：继续排空队列让生产者线程正常收尾，但不再登记新图片
            if gray_img is not None:
                gray_img.close()
            continue
        if gray_img is None:
            # 处理失败的文件也要上报进度，避免进度条无法走满
            if progress_callback:
                progress_callback(None, None, os.path.basename(image_file), 'feature')
            continue
        image_file_name = os.path.basename(image_file)
        size = get_local_image_file_size(image_file)
        image = ProcessedImage(image_file_name, image_path, [], size)
        processed_image_list.append(image)
        pending_items.append((image, gray_img))
        # 灰度图已入缓冲，由 flush_pending 统一关闭，避免推理前被关闭
        if len(pending_items) >= constant.CNN_BATCH_SIZE:
            flush_pending()
        if progress_callback:
            # 递归扫描时无法预知文件总数，current 与 total 传 None，由调用方自行计数
            progress_callback(None, None, image_file_name, 'feature')

    # 刷新剩余的待提取图片
    flush_pending()
    producer_thread.join()


def _extract_video_features(image_path, video_files, workers, video_list, progress_callback, stop_event=None):
    """
    视频指纹提取：多线程并行解码/计算 md5，CNN 推理在编码层由全局锁串行，
    一个视频解码时另一个视频可以同时在推理
    """
    if not video_files:
        return
    with ThreadPoolExecutor(max_workers=workers) as executor:
        futures = [executor.submit(_video_fingerprint_worker, image_path, f, stop_event) for f in video_files]
        video_iterator = futures if progress_callback else tqdm(futures, desc=f'video fingerprint: {image_path}')
        for fut in video_iterator:
            video = fut.result()
            if video is None:
                # 已请求停止时工作线程直接返回，跳过登记
                continue
            video_list.append(video)
            if progress_callback:
                progress_callback(None, None, video.video_name, 'feature')


def process_image(image_path, output_path: str, resize_ratio: float = None, zoom_size: int = None,
                  save_temp_file: bool = False, workers: int = None, progress_callback=None,
                  stop_event=None):
    """
    处理图片，将所有图片的特征向量提取出来
    :param image_path: 图片目录
    :param output_path: 输出目录
    :param resize_ratio: 压缩比例
    :param zoom_size: 压缩大小
    :param save_temp_file: 是否保存中间文件
    :param workers: 特征提取工作线程数，为 None 时使用 constant.WORKERS
    :param progress_callback: 进度回调，签名 callback(current, total, message, stage)，为 None 时使用 tqdm 进度条
    :param stop_event: threading.Event，置位后停止提取剩余文件的特征
    :return: (图片列表, 视频列表)
    """
    if workers is None or workers < 1:
        workers = constant.WORKERS

    processed_image_list = []
    video_list = []

    if not os.path.exists(image_path):
        return [], []

    # 按时间顺序处理图片
    # 获取文件列表并按创建时间排序
    image_files = [os.path.join(image_path, f) for f in os.listdir(image_path)]
    image_files.sort(key=lambda x: os.path.getctime(x))

    image_task_files = []
    video_task_files = []
    for image_file in image_files:
        if stop_event is not None and stop_event.is_set():
            break
        image_file_name = os.path.basename(image_file)
        if os.path.isfile(image_file):
            if is_image_file(image_file_name):
                image_task_files.append(image_file)
            elif is_video_file(image_file_name):
                video_task_files.append(image_file)
            else:
                # 其他文件，不计算特征向量
                size = get_local_image_file_size(image_file)
                processed_image_list.append(ProcessedImage(image_file_name, image_path, [], size))
                if progress_callback:
                    progress_callback(None, None, image_file_name, 'feature')
        elif os.path.isdir(image_file):
            sub_images, sub_videos = process_image(image_file, output_path, resize_ratio=resize_ratio,
                                                   zoom_size=zoom_size, save_temp_file=save_temp_file,
                                                   workers=workers, progress_callback=progress_callback,
                                                   stop_event=stop_event)
            processed_image_list.extend(sub_images)
            video_list.extend(sub_videos)

    # 图片特征提取：多线程预处理 + 主线程批量推理
    _extract_image_features(image_task_files, image_path, output_path, resize_ratio, zoom_size,
                            save_temp_file, workers, processed_image_list, progress_callback, stop_event)
    # 视频指纹提取：多线程解码 + 推理全局串行
    _extract_video_features(image_path, video_task_files, workers, video_list, progress_callback, stop_event)

    return processed_image_list, video_list
