"""Archive operation plan persistence, loading and concurrent execution.

Detection produces a list of (operation, source, destination) tuples.
Write the plan to temp/operations.txt for review before separate archive execution.
"""
import os
from concurrent.futures import ThreadPoolExecutor

from tqdm import tqdm

from compatibility.configuration import constant
from compatibility.utilities import file_util

# Operation identifiers and field separator; Windows paths cannot contain a pipe.
OPER_COPY = 'copy'
OPER_MOVE = 'move'
PLAN_FILE_NAME = 'operations.txt'
FIELD_SEPARATOR = ' | '

_FUNC_TO_NAME = {file_util.copy_file: OPER_COPY, file_util.move_file: OPER_MOVE}
_NAME_TO_FUNC = {OPER_COPY: file_util.copy_file, OPER_MOVE: file_util.move_file}


def apply_oper_mode(operations, oper_type: str):
    """
    Replace copy operations with moves when move mode is selected.
    Existing move operations are unchanged.
    """
    if oper_type != 'move':
        return list(operations)
    return [(file_util.move_file if func is file_util.copy_file else func, src, dst)
            for func, src, dst in operations]


def write_operation_plan(operations, root_dir: str, file_name: str = PLAN_FILE_NAME):
    """
    Write a reviewable plan: operation | source | destination.
    :return: Path to the operation plan.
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
    Load a previously generated plan for separate archive execution.
    The plan already contains the final operation types.
    :return: Operation list, or an empty list if the plan is missing.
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
                print(f'Skipping invalid plan entry at line {line_no}: {line}')
                continue
            operations.append((_NAME_TO_FUNC[parts[0]], parts[1], parts[2]))
    return operations


def execute_operations(operations, workers: int = None, progress_callback=None,
                       stop_event=None, desc: str = 'operating files'):
    """
    Execute the final archive operations concurrently.
    :param workers: Archive worker count; None uses constant.ARCHIVE_WORKERS.
    :param stop_event: Event that prevents new tasks from starting while allowing active tasks to finish.
    :return: (completed, skipped, failed).
    """
    if not operations:
        return 0, 0, 0

    # Derive destination directories from the plan before starting workers.
    # Create only directories used by the plan to avoid concurrent directory creation.
    for dst_dir in {os.path.dirname(dst) for _, _, dst in operations}:
        if dst_dir:
            os.makedirs(dst_dir, exist_ok=True)

    if workers is None or workers < 1:
        workers = constant.ARCHIVE_WORKERS

    # Plans normally contain independent operations.
    # Merge adjacent operations with overlapping paths to preserve execution order.
    tasks = []
    for func, src, dst in operations:
        if tasks and {src, dst} & set(tasks[-1][-1][1:3]):
            tasks[-1].append((func, src, dst))
        else:
            tasks.append([(func, src, dst)])

    stopped_flag = {'value': False}

    def run_task(steps):
        # Do not start new work after cancellation.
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
                print(f'Archive operation failed: {e}')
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
                print(f'Archive operation failed: {e}')
            if progress_callback:
                progress_callback(current, total, os.path.basename(tasks[current - 1][0][1]), 'operate')

    if stopped_flag['value']:
        print(f'Stop requested; skipped {skipped_count} archive tasks.')
    return done_count, skipped_count, failed_count
