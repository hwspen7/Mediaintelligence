"""文件归档操作的清单落盘、回读与多线程执行。

检测阶段只产出操作清单（(操作函数, 源路径, 目标路径) 三元组列表），清单可写入
temp/operations.txt 供人工审查；确认无误后再执行归档，也可脱离检测单独执行。
"""
import os
from concurrent.futures import ThreadPoolExecutor

from tqdm import tqdm

from common import constant
from util import file_util

# 清单文件中的操作类型标识与字段分隔符（Windows 路径不允许出现 '|'，故可安全用作分隔符）
OPER_COPY = 'copy'
OPER_MOVE = 'move'
PLAN_FILE_NAME = 'operations.txt'
FIELD_SEPARATOR = ' | '

_FUNC_TO_NAME = {file_util.copy_file: OPER_COPY, file_util.move_file: OPER_MOVE}
_NAME_TO_FUNC = {OPER_COPY: file_util.copy_file, OPER_MOVE: file_util.move_file}


def apply_oper_mode(operations, oper_type: str):
    """
    按处理模式替换操作函数：move 模式下所有 copy 改为 move；
    替换搬运本就是 move，不受影响，与串行版行为一致
    """
    if oper_type != 'move':
        return list(operations)
    return [(file_util.move_file if func is file_util.copy_file else func, src, dst)
            for func, src, dst in operations]


def write_operation_plan(operations, root_dir: str, file_name: str = PLAN_FILE_NAME):
    """
    将操作清单写入 temp 目录，格式：操作类型 | 源路径 | 目标路径，供归档前人工审查
    :return: 清单文件路径
    """
    temp_dir = os.path.join(root_dir, 'temp')
    os.makedirs(temp_dir, exist_ok=True)
    plan_path = os.path.join(temp_dir, file_name)
    with open(plan_path, 'w', encoding='utf-8') as plan_file:
        for func, src, dst in operations:
            oper_name = _FUNC_TO_NAME.get(func, OPER_COPY)
            plan_file.write(f'{oper_name}{FIELD_SEPARATOR}{src}{FIELD_SEPARATOR}{dst}\n')
    return plan_path


def load_operation_plan(root_dir: str, file_name: str = PLAN_FILE_NAME):
    """
    从 temp 目录回读操作清单，用于"先检测、确认后再归档"的分步执行。
    清单中记录的已是最终操作类型，回读后无需再套用处理模式
    :return: 操作清单；清单文件不存在时返回空列表
    """
    plan_path = os.path.join(root_dir, 'temp', file_name)
    if not os.path.isfile(plan_path):
        return []
    operations = []
    with open(plan_path, 'r', encoding='utf-8') as plan_file:
        for line_no, line in enumerate(plan_file, start=1):
            line = line.strip()
            if not line:
                continue
            parts = line.split(FIELD_SEPARATOR)
            if len(parts) != 3 or parts[0] not in _NAME_TO_FUNC:
                print(f'跳过无法解析的清单行（第 {line_no} 行）: {line}')
                continue
            operations.append((_NAME_TO_FUNC[parts[0]], parts[1], parts[2]))
    return operations


def execute_operations(operations, workers: int = None, progress_callback=None,
                       stop_event=None, desc: str = 'operating files'):
    """
    多线程执行文件归档操作。清单中记录的已是最终操作类型，不再套用处理模式。
    :param workers: 归档工作线程数，为 None 时使用 constant.ARCHIVE_WORKERS
    :param stop_event: threading.Event，置位后不再开始新任务（已开始的任务执行完），实现优雅停止
    :return: (已执行数, 已跳过数, 失败数)
    """
    if not operations:
        return 0, 0, 0

    # 目标目录直接由清单推导（shutil 不会自动建父目录）：既适配「输出目录/介质目录/结果目录」
    # 的分层结构，也不会创建本次没有文件落入的空目录；必须在开线程前建完，避开并发创建
    for dst_dir in {os.path.dirname(dst) for _, _, dst in operations}:
        if dst_dir:
            os.makedirs(dst_dir, exist_ok=True)

    if workers is None or workers < 1:
        workers = constant.ARCHIVE_WORKERS

    # 防御性合并：规划阶段已通过改写消除依赖，正常情况下每条操作互相独立；
    # 若出现相邻操作路径交集（如兜底搬运分支），仍合并为复合任务保证顺序
    tasks = []
    for func, src, dst in operations:
        if tasks and {src, dst} & set(tasks[-1][-1][1:3]):
            tasks[-1].append((func, src, dst))
        else:
            tasks.append([(func, src, dst)])

    stopped_flag = {'value': False}

    def run_task(steps):
        # 已请求停止则不再开始新任务，实现优雅停止
        if stop_event is not None and stop_event.is_set():
            stopped_flag['value'] = True
            return False
        for func, src, dst in steps:
            func(src, dst)
        return True

    done_count = 0
    skipped_count = 0
    failed_count = 0
    total = len(tasks)

    if workers == 1 or total == 1:
        iterator = tasks if progress_callback else tqdm(tasks, desc=desc)
        for current, task in enumerate(iterator, start=1):
            try:
                if run_task(task):
                    done_count += 1
                else:
                    skipped_count += 1
            except Exception as e:
                failed_count += 1
                print(f'文件归档失败: {e}')
            if progress_callback:
                progress_callback(current, total, os.path.basename(task[0][1]), 'operate')
        return done_count, skipped_count, failed_count

    with ThreadPoolExecutor(max_workers=workers) as executor:
        futures = [executor.submit(run_task, task) for task in tasks]
        for current, fut in enumerate(futures, start=1):
            try:
                if fut.result():
                    done_count += 1
                else:
                    skipped_count += 1
            except Exception as e:
                failed_count += 1
                print(f'文件归档失败: {e}')
            if progress_callback:
                progress_callback(current, total, os.path.basename(tasks[current - 1][0][1]), 'operate')

    if stopped_flag['value']:
        print(f'已请求停止，跳过 {skipped_count} 个归档任务。')
    return done_count, skipped_count, failed_count
