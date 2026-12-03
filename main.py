import os.path
import argparse

from compatibility.configuration import constant
from compatibility.configuration.constant import DetectThreshold
from compatibility.media_services.image_detect import detect_image
from compatibility.media_services.image_process import process_image
from compatibility.media_services.operation_executor import (apply_oper_mode, execute_operations, load_operation_plan,
                                        write_operation_plan)
from compatibility.media_services.video_detect import detect_video


def _print_result_summary(output_path):
    """Report archived file counts by media type, skipping absent directories."""
    for media_dir, media_label in ((constant.IMAGE_MEDIA_DIR, 'image'),
                                   (constant.VIDEO_MEDIA_DIR, 'video')):
        for result_dir, action_label in ((constant.RESULT_PROCESSED, 'process'),
                                         (constant.RESULT_REMOVE, 'remove')):
            target_dir = os.path.join(output_path, media_dir, result_dir)
            if not os.path.isdir(target_dir):
                continue
            count = len([name for name in os.listdir(target_dir)
                         if os.path.isfile(os.path.join(target_dir, name))])
            print(f'{action_label} {media_label} successfully count: {count}')


def main_process(input_path, output_path, oper_type, resize_ratio: float = None, zoom_size: int = None,
                 save_temp_file: bool = False, detect_video_flag: bool = True, workers: int = None,
                 archive_workers: int = None, detect_only: bool = False,
                 thresholds: DetectThreshold = None, progress_callback=None, stop_event=None):
    """
    :param workers: Feature extraction and detection workers; None uses constant.WORKERS.
    :param archive_workers: Archive workers; None uses constant.ARCHIVE_WORKERS.
    :param detect_only: Write temp/operations.txt without performing archive operations.
                        Review the plan before executing it separately with archive_process.
    :param thresholds: Detection thresholds; unspecified values use module defaults.
    :param stop_event: Event that cancels remaining work and skips archiving.
    """
    if thresholds is None:
        thresholds = DetectThreshold()

    # Extract image features and video fingerprints with parallel preprocessing and decoding.
    processed_image_list, video_list = process_image(input_path, output_path, resize_ratio=resize_ratio,
                                                     zoom_size=zoom_size, save_temp_file=save_temp_file,
                                                     workers=workers, progress_callback=progress_callback,
                                                     stop_event=stop_event)
    print(f'process image successfully. image count: {len(processed_image_list)}')

    # Detect matches and build a plan without performing archive operations.
    image_operations = detect_image(processed_image_list, output_path,
                                    repeat_threshold=thresholds.image_repeat,
                                    similar_threshold=thresholds.image_similar,
                                    progress_callback=progress_callback, stop_event=stop_event)
    print(f'detect image successfully.')

    video_operations = []
    if detect_video_flag and video_list:
        print(f'start video detection. video count: {len(video_list)}')
        video_operations = detect_video(video_list, output_path, workers=workers,
                                        contain_threshold=thresholds.video_contain,
                                        suspect_threshold=thresholds.video_suspect,
                                        progress_callback=progress_callback, stop_event=stop_event)
        print(f'detect video successfully.')

    # Persist the final operation types for independent review and execution.
    operations = apply_oper_mode(image_operations + video_operations, oper_type)
    plan_path = write_operation_plan(operations, output_path)
    print(f'operation plan saved: {plan_path}, operation count: {len(operations)}')

    if stop_event is not None and stop_event.is_set():
        print('Stop requested. Archiving was skipped; review the saved plan before executing it.')
        return
    if detect_only:
        print('Detection only. Review the saved plan before executing archive operations.')
        return

    # Execute the approved operation types concurrently.
    execute_operations(operations, workers=archive_workers,
                       progress_callback=progress_callback, stop_event=stop_event)
    _print_result_summary(output_path)


def archive_process(output_path, archive_workers: int = None, progress_callback=None, stop_event=None):
    """
    Load and execute the archive plan from temp/operations.txt.
    This supports separate detection, review and archive stages.
    :param archive_workers: Archive workers; None uses constant.ARCHIVE_WORKERS.
    :return: Number of operations in the plan, or zero if no plan exists.
    """
    operations = load_operation_plan(output_path)
    if not operations:
        print(f'No executable operation plan found: {os.path.join(output_path, "temp", "operations.txt")}')
        return 0
    print(f'load operation plan successfully. operation count: {len(operations)}')
    execute_operations(operations, workers=archive_workers,
                       progress_callback=progress_callback, stop_event=stop_event)
    _print_result_summary(output_path)
    return len(operations)


if __name__ == '__main__':

    parser = argparse.ArgumentParser(description='Media duplicate detection and organization')
    parser.add_argument('--input_dir', type=str, default=None, help='Input directory')
    parser.add_argument('--output_dir', type=str, default=None, help='Output directory')
    parser.add_argument('--process_type', type=str, default='copy', choices=['copy', 'move'],
                        help='Copy or move media files to the output directory')
    parser.add_argument('--zoom_size', type=int, default=512, help='Image resize limit in pixels')
    parser.add_argument('--detect_video', type=lambda v: str(v).lower() != 'false', default=True,
                        help='Enable video duplicate detection (default: true; false disables it)')
    parser.add_argument('--workers', type=int, default=None,
                        help='Feature extraction worker count (default: 5)')
    parser.add_argument('--archive_workers', type=int, default=None,
                        help='Archive worker count (default: 8)')
    parser.add_argument('--repeat_threshold', type=float, default=None,
                        help='Image duplicate threshold (0-1; default: 0.9)')
    parser.add_argument('--similar_threshold', type=float, default=None,
                        help='Image similarity threshold (default: 0.75; cannot exceed the duplicate threshold)')
    parser.add_argument('--video_contain_threshold', type=float, default=None,
                        help='Video duplicate threshold (0-1; default: 0.85)')
    parser.add_argument('--video_suspect_threshold', type=float, default=None,
                        help='Dense video review lower bound (default: 0.70; cannot exceed the duplicate threshold)')
    parser.add_argument('--detect_only', action='store_true',
                        help='Generate temp/operations.txt without archiving files')
    parser.add_argument('--apply_plan', action='store_true',
                        help='Execute an existing operation plan in the output directory')
    args = parser.parse_args()

    if not args.output_dir or (not args.apply_plan and not args.input_dir):
        parser.error('--output_dir is required; --input_dir is required unless --apply_plan is selected.')

    input_dir = args.input_dir
    output_dir = args.output_dir
    process_type = args.process_type
    zoom_size = args.zoom_size
    detect_video_flag = args.detect_video
    workers = args.workers
    archive_workers = args.archive_workers
    detect_thresholds = DetectThreshold(args.repeat_threshold, args.similar_threshold,
                                        args.video_contain_threshold, args.video_suspect_threshold)
    detect_only_flag = args.detect_only
    apply_plan_flag = args.apply_plan
    save_temp_file_flag = True

    if apply_plan_flag:
        # Execute the reviewed plan without running detection again.
        archive_process(output_dir, archive_workers=archive_workers)
    else:
        main_process(input_dir, output_dir, process_type, resize_ratio=None, zoom_size=zoom_size,
                     save_temp_file=save_temp_file_flag, detect_video_flag=detect_video_flag,
                     workers=workers, archive_workers=archive_workers, detect_only=detect_only_flag,
                     thresholds=detect_thresholds)
