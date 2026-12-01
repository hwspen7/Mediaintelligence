import os.path
import argparse

from common import constant
from common.constant import DetectThreshold
from service.image_detect import detect_image
from service.image_process import process_image
from service.operation_executor import (apply_oper_mode, execute_operations, load_operation_plan,
                                        write_operation_plan)
from service.video_detect import detect_video


def _print_result_summary(output_path):
    """按介质分别统计归档结果；目录不存在（如仅检测模式、或本次没有该类文件）时跳过。"""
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
    :param workers: 特征提取与检测阶段的工作线程数，为 None 时使用 constant.WORKERS
    :param archive_workers: 文件归档阶段的工作线程数，为 None 时使用 constant.ARCHIVE_WORKERS
    :param detect_only: 只做检测并把操作清单写入 temp/operations.txt，不执行归档；
                        人工确认清单无误后可用 archive_process 单独执行归档
    :param thresholds: 判重阈值，为 None 或其字段为 None 时沿用各模块默认值
    :param stop_event: threading.Event，置位后各阶段停止处理剩余文件并跳过归档
    """
    if thresholds is None:
        thresholds = DetectThreshold()

    # 阶段一：特征提取（图片特征 + 视频指纹，多线程预处理/解码）
    processed_image_list, video_list = process_image(input_path, output_path, resize_ratio=resize_ratio,
                                                     zoom_size=zoom_size, save_temp_file=save_temp_file,
                                                     workers=workers, progress_callback=progress_callback,
                                                     stop_event=stop_event)
    print(f'process image successfully. image count: {len(processed_image_list)}')

    # 阶段二：纯检测，只算相似度并记录操作清单，不做磁盘归档操作，便于控制节奏与中途终止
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

    # 阶段三：清单落盘。落盘的已是最终操作类型，供人工审查，也可脱离检测单独执行
    operations = apply_oper_mode(image_operations + video_operations, oper_type)
    plan_path = write_operation_plan(operations, output_path)
    print(f'operation plan saved: {plan_path}, operation count: {len(operations)}')

    if stop_event is not None and stop_event.is_set():
        print('已请求停止，跳过文件归档；操作清单已保存，确认后可单独执行归档。')
        return
    if detect_only:
        print('仅检测模式：未执行文件归档；确认清单无误后可单独执行归档。')
        return

    # 阶段四：多线程执行文件归档（移动/复制），目标目录由清单中的路径自行推导
    execute_operations(operations, workers=archive_workers,
                       progress_callback=progress_callback, stop_event=stop_event)
    _print_result_summary(output_path)


def archive_process(output_path, archive_workers: int = None, progress_callback=None, stop_event=None):
    """
    单独执行归档：回读 temp/operations.txt 中的操作清单并多线程执行。
    用于"先检测确认、再归档"的分步流程
    :param archive_workers: 归档工作线程数，为 None 时使用 constant.ARCHIVE_WORKERS
    :return: 清单中的操作条目数，清单不存在时返回 0
    """
    operations = load_operation_plan(output_path)
    if not operations:
        print(f'未找到可执行的操作清单: {os.path.join(output_path, "temp", "operations.txt")}')
        return 0
    print(f'load operation plan successfully. operation count: {len(operations)}')
    execute_operations(operations, workers=archive_workers,
                       progress_callback=progress_callback, stop_event=stop_event)
    _print_result_summary(output_path)
    return len(operations)


if __name__ == '__main__':

    parser = argparse.ArgumentParser(description='重复图片检测与整理')
    parser.add_argument('--input_dir', type=str, default=None, help='输入目录')
    parser.add_argument('--output_dir', type=str, default=None, help='输出目录')
    parser.add_argument('--process_type', type=str, default='copy', choices=['copy', 'move'],
                        help='处理模式：copy 复制图片到输出目录，move 移动图片到输出目录')
    parser.add_argument('--zoom_size', type=int, default=512, help='压缩尺寸（像素）')
    parser.add_argument('--detect_video', type=lambda v: str(v).lower() != 'false', default=True,
                        help='是否启用视频重复检测，默认 true，传 false 关闭')
    parser.add_argument('--workers', type=int, default=None,
                        help='特征提取工作线程数，默认 5')
    parser.add_argument('--archive_workers', type=int, default=None,
                        help='文件归档工作线程数，默认 8')
    parser.add_argument('--repeat_threshold', type=float, default=None,
                        help='图片重复判定阈值（0~1），默认 0.9')
    parser.add_argument('--similar_threshold', type=float, default=None,
                        help='图片相似判定阈值（0~1），默认 0.75，不得大于重复阈值')
    parser.add_argument('--video_contain_threshold', type=float, default=None,
                        help='视频重复判定阈值（0~1），默认 0.85')
    parser.add_argument('--video_suspect_threshold', type=float, default=None,
                        help='视频疑点复核下限（0~1），默认 0.70，不得大于视频重复阈值')
    parser.add_argument('--detect_only', action='store_true',
                        help='只做检测并生成操作清单 temp/operations.txt，不执行文件归档')
    parser.add_argument('--apply_plan', action='store_true',
                        help='跳过检测，直接执行 output_dir 下已生成的操作清单')
    args = parser.parse_args()

    if args.input_dir and args.output_dir:
        # 命令行模式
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
    else:
        # 开发模式：未传参时使用以下默认值，可直接修改后在 IDE 中运行
        input_dir = r'E:\Program Files\Twitter\2026-05-15\图片'
        output_dir = r'E:\Program Files\Twitter\2026-05-15\图片_out'
        process_type = 'copy'  # move or copy, move 图片移动到 output_dir 中，copy图片复制到 output_dir 中
        zoom_size = 512
        detect_video_flag = True
        workers = None
        archive_workers = None
        # 阈值留 None 则沿用默认（图片 0.9 / 0.75，视频 0.85 / 0.70）
        detect_thresholds = DetectThreshold()
        detect_only_flag = False
        apply_plan_flag = False
    save_temp_file_flag = True

    if apply_plan_flag:
        # 只执行已确认的操作清单
        archive_process(output_dir, archive_workers=archive_workers)
    else:
        main_process(input_dir, output_dir, process_type, resize_ratio=None, zoom_size=zoom_size,
                     save_temp_file=save_temp_file_flag, detect_video_flag=detect_video_flag,
                     workers=workers, archive_workers=archive_workers, detect_only=detect_only_flag,
                     thresholds=detect_thresholds)
