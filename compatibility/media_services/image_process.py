import os
import queue
import threading
from concurrent.futures import ThreadPoolExecutor

from PIL import Image
from torchvision.datasets.folder import is_image_file, has_file_allowed_extension
from tqdm import tqdm

from compatibility.configuration import constant
from compatibility.feature_extraction.img_encoding import cnn_encoding_batch
from compatibility.feature_extraction.video_encoding import calc_md5, extract_video_fingerprint
from compatibility.media_services.image_context import ProcessedImage, ProcessedVideo
from compatibility.utilities.image_utils import get_local_image_file_size, read_image, compress_image


def is_video_file(file_name):
    video_extensions = ('.mp4', '.avi', '.mov', '.wmv', '.flv', '.mkv')
    return has_file_allowed_extension(file_name, video_extensions)


def _load_image_worker(image_file, output_path, resize_ratio, zoom_size, save_temp_file, stop_event=None):
    """
    Worker: read, resize and convert a single image to grayscale, optionally saving an intermediate.
    :return: (path, grayscale image); None image indicates failure or cancellation.
    """
    # Do not start queued preprocessing after cancellation.
    if stop_event is not None and stop_event.is_set():
        return image_file, None
    image_file_name = os.path.basename(image_file)
    resized_image = None
    gray_img = None
    try:
        file_name, file_extension, image_io, width, height = read_image(image_file)
        with Image.open(image_io) as pil_image:

            width, height, resized_image = compress_image(pil_image, resize_ratio, zoom_size)
            # Convert grayscale to RGB for consistent model input.
            gray_img = resized_image.convert('L').convert('RGB')
        if save_temp_file:
            temp_path = os.path.join(output_path, 'temp')
            os.makedirs(temp_path, exist_ok=True)
            gray_img.save(os.path.join(temp_path, image_file_name), format=resized_image.format or 'JPEG')
        return image_file, gray_img
    except Exception as e:
        print(f"Failed to process image {image_file}: {e}")
        # Close images that were not transferred to the buffer.
        if resized_image is not None:
            resized_image.close()
        if gray_img is not None:
            gray_img.close()
        return image_file, None


def _video_fingerprint_worker(image_path, video_file, stop_event=None):
    """
    Worker: extract video MD5, duration and variant features; CNN inference is serialized.
    :return: ProcessedVideo, or None if cancellation was requested.
    """
    if stop_event is not None and stop_event.is_set():
        return None
    video_file_name = os.path.basename(video_file)
    size = get_local_image_file_size(video_file)
    md5 = calc_md5(video_file)
    duration, fingerprint, frame_count = extract_video_fingerprint(video_file)
    if fingerprint is None:
        print(f'Could not extract a video fingerprint; treating as distinct: {video_file}')
    return ProcessedVideo(video_file_name, image_path, duration, size, md5, fingerprint, frame_count)


def _extract_image_features(image_files, image_path, output_path, resize_ratio, zoom_size, save_temp_file,
                            workers, processed_image_list, progress_callback, stop_event=None):
    """
    Preprocess images concurrently and feed a bounded queue for batched inference.
    This overlaps disk reads, decoding and resizing with CNN computation.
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
                    # Bound memory by blocking on a full queue; retain submission order.
                    result_queue.put(fut.result())
        finally:
            result_queue.put(sentinel)

    # Accumulate (ProcessedImage, grayscale image) pairs for batched inference.
    pending_items = []

    def flush_pending():
        # Extract a batch of features, then release the buffered images.
        if not pending_items:
            return
        gray_images = [gray_img for _, gray_img in pending_items]
        try:
            vectors_list = cnn_encoding_batch(gray_images, constant.MOBILENET_LARGE_MODEL)
            for (image, _), vectors in zip(pending_items, vectors_list):
                # An empty feature vector routes the image to other during detection.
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
            # Drain the queue on cancellation so the producer can exit cleanly.
            if gray_img is not None:
                gray_img.close()
            continue
        if gray_img is None:
            # Report progress for failed files as well.
            if progress_callback:
                progress_callback(None, None, os.path.basename(image_file), 'feature')
            continue
        image_file_name = os.path.basename(image_file)
        size = get_local_image_file_size(image_file)
        image = ProcessedImage(image_file_name, image_path, [], size)
        processed_image_list.append(image)
        pending_items.append((image, gray_img))
        # flush_pending owns the buffered image and closes it after inference.
        if len(pending_items) >= constant.CNN_BATCH_SIZE:
            flush_pending()
        if progress_callback:
            # Recursive discovery has no known total; the caller tracks progress.
            progress_callback(None, None, image_file_name, 'feature')

    # Process the final partial batch.
    flush_pending()
    producer_thread.join()


def _extract_video_features(image_path, video_files, workers, video_list, progress_callback, stop_event=None):
    """
    Decode videos and calculate MD5 concurrently; serialize CNN inference.
    Decoding one video can overlap inference on another.
    """
    if not video_files:
        return
    with ThreadPoolExecutor(max_workers=workers) as executor:
        futures = [executor.submit(_video_fingerprint_worker, image_path, f, stop_event) for f in video_files]
        video_iterator = futures if progress_callback else tqdm(futures, desc=f'video fingerprint: {image_path}')
        for fut in video_iterator:
            video = fut.result()
            if video is None:
                # Skip registering results after cancellation.
                continue
            video_list.append(video)
            if progress_callback:
                progress_callback(None, None, video.video_name, 'feature')


def process_image(image_path, output_path: str, resize_ratio: float = None, zoom_size: int = None,
                  save_temp_file: bool = False, workers: int = None, progress_callback=None,
                  stop_event=None):
    """
    Extract image features and video fingerprints from the input directory.
    :param image_path: Input directory.
    :param output_path: Output directory.
    :param resize_ratio: Image resize ratio.
    :param zoom_size: Target image size.
    :param save_temp_file: Whether to save intermediates.
    :param workers: Feature extraction workers; None uses constant.WORKERS.
    :param progress_callback: callback(current, total, message, stage); None uses tqdm.
    :param stop_event: Event that cancels extraction of remaining files.
    :return: (image list, video list).
    """
    if workers is None or workers < 1:
        workers = constant.WORKERS

    processed_image_list = []
    video_list = []

    if not os.path.exists(image_path):
        return [], []

    # Process files in creation-time order.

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
                # Other files have no feature vector.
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

    # Parallel image preprocessing with batched inference on the main thread.
    _extract_image_features(image_task_files, image_path, output_path, resize_ratio, zoom_size,
                            save_temp_file, workers, processed_image_list, progress_callback, stop_event)
    # Parallel video decoding with serialized inference.
    _extract_video_features(image_path, video_task_files, workers, video_list, progress_callback, stop_event)

    return processed_image_list, video_list
