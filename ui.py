"""重复图片检测图形界面。

在项目根目录执行：
    python ui.py

任务在后台线程中运行，界面实时展示四个阶段的进度：
1. 特征提取：遍历输入目录，用 CNN 模型提取每张图片的特征向量（含视频指纹）；
2. 相似度检测：计算余弦相似度，按阈值判定重复/相似/不同并记录操作清单；
3. 视频检测：时序包含性比对，判定重复视频并记录操作清单；
4. 文件归档：多线程执行移动/复制到 processed / remove / other 目录。

检测阶段产出的操作清单会写入输出目录的 temp/operations.txt。勾选"仅检测"可在此处停下，
人工审查清单后再用"执行归档清单"单独完成归档；任务运行中可用"停止"按钮随时优雅中断。
"""
import os
import queue
import sys
import threading
import traceback
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

# 只依赖常量模块（不含模型与重型依赖），用于取阈值默认值；service 相关导入仍延迟到工作线程
from common import constant
from common.constant import DetectThreshold

try:
    # Windows 高分屏适配，避免界面模糊
    from ctypes import windll
    windll.shcore.SetProcessDpiAwareness(1)
except Exception:
    pass


class StreamToQueue:
    """将 stdout/stderr 输出重定向到日志队列。"""

    def __init__(self, msg_queue):
        self.msg_queue = msg_queue

    def write(self, message):
        message = message.rstrip()
        if message:
            self.msg_queue.put(('log', message))

    def flush(self):
        pass


class DuplicateImageDetectionApp:
    POLL_INTERVAL_MS = 100

    def __init__(self, root: tk.Tk):
        self.root = root
        self.msg_queue = queue.Queue()
        self.worker_thread = None
        # 停止标志：置位后各阶段停止处理剩余文件并跳过归档
        self.stop_event = None
        # 特征提取阶段进度状态（服务层不感知文件总数，由界面预先统计并自行计数）
        self.feature_total = 0
        self.feature_done = 0

        root.title('重复图片检测工具')
        root.geometry('800x660')
        root.minsize(680, 580)

        self._build_widgets()
        self.root.after(self.POLL_INTERVAL_MS, self._poll_queue)

    # ------------------------------------------------------------------ UI 构建

    def _build_widgets(self):
        pad = {'padx': 8, 'pady': 4}

        # 参数区
        param_frame = ttk.LabelFrame(self.root, text='任务参数')
        param_frame.pack(fill='x', **pad)
        param_frame.columnconfigure(1, weight=1)

        ttk.Label(param_frame, text='输入目录').grid(row=0, column=0, sticky='e', padx=4, pady=3)
        self.input_var = tk.StringVar()
        ttk.Entry(param_frame, textvariable=self.input_var).grid(row=0, column=1, sticky='ew', padx=4, pady=3)
        ttk.Button(param_frame, text='浏览...', command=lambda: self._choose_dir(self.input_var)) \
            .grid(row=0, column=2, padx=4, pady=3)

        ttk.Label(param_frame, text='输出目录').grid(row=1, column=0, sticky='e', padx=4, pady=3)
        self.output_var = tk.StringVar()
        ttk.Entry(param_frame, textvariable=self.output_var).grid(row=1, column=1, sticky='ew', padx=4, pady=3)
        ttk.Button(param_frame, text='浏览...', command=lambda: self._choose_dir(self.output_var)) \
            .grid(row=1, column=2, padx=4, pady=3)

        ttk.Label(param_frame, text='处理模式').grid(row=2, column=0, sticky='e', padx=4, pady=3)
        mode_frame = ttk.Frame(param_frame)
        mode_frame.grid(row=2, column=1, columnspan=2, sticky='w')
        self.mode_var = tk.StringVar(value='copy')
        ttk.Radiobutton(mode_frame, text='复制（保留原文件）', variable=self.mode_var, value='copy') \
            .pack(side='left', padx=4)
        ttk.Radiobutton(mode_frame, text='移动', variable=self.mode_var, value='move').pack(side='left', padx=4)

        ttk.Label(param_frame, text='压缩尺寸').grid(row=3, column=0, sticky='e', padx=4, pady=3)
        opt_frame = ttk.Frame(param_frame)
        opt_frame.grid(row=3, column=1, columnspan=2, sticky='w')
        self.zoom_var = tk.StringVar(value='512')
        ttk.Entry(opt_frame, textvariable=self.zoom_var, width=8).pack(side='left')
        ttk.Label(opt_frame, text='像素（留空则不压缩）').pack(side='left', padx=6)
        self.temp_var = tk.BooleanVar(value=False)
        ttk.Checkbutton(opt_frame, text='保存中间文件（灰度图）', variable=self.temp_var) \
            .pack(side='left', padx=16)
        self.video_var = tk.BooleanVar(value=True)
        ttk.Checkbutton(opt_frame, text='启用视频重复检测', variable=self.video_var).pack(side='left', padx=16)

        ttk.Label(param_frame, text='提取线程数').grid(row=4, column=0, sticky='e', padx=4, pady=3)
        worker_frame = ttk.Frame(param_frame)
        worker_frame.grid(row=4, column=1, columnspan=2, sticky='w')
        self.workers_var = tk.StringVar(value='5')
        ttk.Entry(worker_frame, textvariable=self.workers_var, width=8).pack(side='left')
        ttk.Label(worker_frame, text='特征提取工作线程数（图片预处理/视频解码并行，推理仍批量串行）') \
            .pack(side='left', padx=6)

        ttk.Label(param_frame, text='图片阈值').grid(row=5, column=0, sticky='e', padx=4, pady=3)
        img_th_frame = ttk.Frame(param_frame)
        img_th_frame.grid(row=5, column=1, columnspan=2, sticky='w')
        ttk.Label(img_th_frame, text='重复').pack(side='left')
        self.repeat_th_var = tk.StringVar(value=str(constant.REPEAT_THRESHOLD))
        ttk.Entry(img_th_frame, textvariable=self.repeat_th_var, width=6).pack(side='left', padx=(2, 8))
        ttk.Label(img_th_frame, text='相似').pack(side='left')
        self.similar_th_var = tk.StringVar(value=str(constant.SIMILAR_THRESHOLD))
        ttk.Entry(img_th_frame, textvariable=self.similar_th_var, width=6).pack(side='left', padx=(2, 8))
        ttk.Label(img_th_frame, text='余弦相似度大于“重复”只保留一张，大于“相似”两张都保留') \
            .pack(side='left')

        ttk.Label(param_frame, text='视频阈值').grid(row=6, column=0, sticky='e', padx=4, pady=3)
        video_th_frame = ttk.Frame(param_frame)
        video_th_frame.grid(row=6, column=1, columnspan=2, sticky='w')
        ttk.Label(video_th_frame, text='重复').pack(side='left')
        self.video_contain_th_var = tk.StringVar(value=str(constant.VIDEO_CONTAIN_THRESHOLD))
        ttk.Entry(video_th_frame, textvariable=self.video_contain_th_var, width=6).pack(side='left', padx=(2, 8))
        ttk.Label(video_th_frame, text='复核下限').pack(side='left')
        self.video_suspect_th_var = tk.StringVar(value=str(constant.VIDEO_SUSPECT_THRESHOLD))
        ttk.Entry(video_th_frame, textvariable=self.video_suspect_th_var, width=6).pack(side='left', padx=(2, 8))
        ttk.Label(video_th_frame, text='包含性得分落入[复核下限, 重复)的视频对会密集抽帧复核') \
            .pack(side='left')

        ttk.Label(param_frame, text='归档线程数').grid(row=7, column=0, sticky='e', padx=4, pady=3)
        archive_frame = ttk.Frame(param_frame)
        archive_frame.grid(row=7, column=1, columnspan=2, sticky='w')
        self.archive_workers_var = tk.StringVar(value='8')
        ttk.Entry(archive_frame, textvariable=self.archive_workers_var, width=8).pack(side='left')
        ttk.Label(archive_frame, text='文件归档（移动/复制）的并行线程数，纯 IO 开销，机械硬盘建议调低') \
            .pack(side='left', padx=6)

        ttk.Label(param_frame, text='执行方式').grid(row=8, column=0, sticky='e', padx=4, pady=3)
        exec_frame = ttk.Frame(param_frame)
        exec_frame.grid(row=8, column=1, columnspan=2, sticky='w')
        self.detect_only_var = tk.BooleanVar(value=False)
        ttk.Checkbutton(exec_frame, text='仅检测（只生成操作清单 temp/operations.txt，不归档文件）',
                        variable=self.detect_only_var).pack(side='left', padx=4)

        # 控制区
        btn_frame = ttk.Frame(self.root)
        btn_frame.pack(fill='x', **pad)
        self.start_btn = ttk.Button(btn_frame, text='开始检测', command=self.start)
        self.start_btn.pack(side='left')
        self.stop_btn = ttk.Button(btn_frame, text='停止', command=self.request_stop, state='disabled')
        self.stop_btn.pack(side='left', padx=6)
        self.archive_btn = ttk.Button(btn_frame, text='执行归档清单', command=self.start_archive)
        self.archive_btn.pack(side='left', padx=6)
        self.status_var = tk.StringVar(value='就绪')
        ttk.Label(btn_frame, textvariable=self.status_var, foreground='#555').pack(side='left', padx=12)

        # 进度区
        prog_frame = ttk.LabelFrame(self.root, text='检测进度')
        prog_frame.pack(fill='x', **pad)
        self.phase_var = tk.StringVar(value='')
        ttk.Label(prog_frame, textvariable=self.phase_var).pack(anchor='w', padx=6, pady=(4, 0))
        self.progress = ttk.Progressbar(prog_frame, mode='determinate')
        self.progress.pack(fill='x', padx=6, pady=(2, 6))

        # 结果区
        res_frame = ttk.LabelFrame(self.root, text='检测结果')
        res_frame.pack(fill='x', **pad)
        self.result_var = tk.StringVar(value='尚未运行')
        ttk.Label(res_frame, textvariable=self.result_var, justify='left').pack(anchor='w', padx=6, pady=4)

        # 日志区
        log_frame = ttk.LabelFrame(self.root, text='运行日志')
        log_frame.pack(fill='both', expand=True, **pad)
        self.log_text = tk.Text(log_frame, height=12, state='disabled', font=('Consolas', 9))
        scroll = ttk.Scrollbar(log_frame, command=self.log_text.yview)
        self.log_text.configure(yscrollcommand=scroll.set)
        scroll.pack(side='right', fill='y')
        self.log_text.pack(fill='both', expand=True, padx=4, pady=4)

    # ------------------------------------------------------------------ 交互事件

    def _choose_dir(self, var: tk.StringVar):
        path = filedialog.askdirectory(initialdir=var.get() or os.getcwd(), title='选择目录')
        if path:
            var.set(path)

    def start(self):
        if self._task_running():
            return

        input_dir = self.input_var.get().strip()
        output_dir = self.output_var.get().strip()
        if not input_dir or not os.path.isdir(input_dir):
            messagebox.showerror('参数错误', '输入目录不存在，请重新选择。')
            return
        if not output_dir:
            messagebox.showerror('参数错误', '请选择输出目录。')
            return

        zoom_size = None
        zoom_text = self.zoom_var.get().strip()
        if zoom_text:
            try:
                zoom_size = int(zoom_text)
            except ValueError:
                messagebox.showerror('参数错误', '压缩尺寸必须是整数。')
                return

        workers = self._read_workers(self.workers_var, '提取线程数')
        if workers is False:
            return
        archive_workers = self._read_workers(self.archive_workers_var, '归档线程数')
        if archive_workers is False:
            return

        thresholds = self._read_thresholds()
        if thresholds is False:
            return

        # 预先统计文件总数，用于特征提取阶段的进度展示
        self.feature_total = sum(len(files) for _, _, files in os.walk(input_dir))
        if self.feature_total == 0:
            messagebox.showwarning('提示', '输入目录下没有任何文件。')
            return
        self.feature_done = 0

        self._begin_task()
        self.result_var.set('处理中...')
        self.progress.configure(maximum=self.feature_total, value=0)
        self.phase_var.set(f'阶段一：特征提取 (0/{self.feature_total})')
        detect_only = self.detect_only_var.get()
        self._log(f'开始处理，输入目录：{input_dir}，输出目录：{output_dir}，'
                  f'模式：{self.mode_var.get()}，共 {self.feature_total} 个文件'
                  f'{"（仅检测，不归档）" if detect_only else ""}')

        self.worker_thread = threading.Thread(
            target=self._worker,
            args=(input_dir, output_dir, self.mode_var.get(), zoom_size, self.temp_var.get(),
                  self.video_var.get(), workers, archive_workers, detect_only, thresholds),
            daemon=True)
        self.worker_thread.start()

    def start_archive(self):
        """只执行已生成的操作清单，用于"先检测确认、再归档"的分步流程。"""
        if self._task_running():
            return

        output_dir = self.output_var.get().strip()
        if not output_dir or not os.path.isdir(output_dir):
            messagebox.showerror('参数错误', '输出目录不存在，请先选择已生成清单的输出目录。')
            return
        plan_path = os.path.join(output_dir, 'temp', 'operations.txt')
        if not os.path.isfile(plan_path):
            messagebox.showerror('参数错误', f'未找到操作清单：{plan_path}\n请先执行一次检测。')
            return

        archive_workers = self._read_workers(self.archive_workers_var, '归档线程数')
        if archive_workers is False:
            return

        if not messagebox.askokcancel('确认归档', f'将按清单执行文件归档：\n{plan_path}\n\n确认继续？'):
            return

        self._begin_task()
        self.result_var.set('归档中...')
        self.progress.configure(value=0)
        self.phase_var.set('阶段四：文件归档')
        self._log(f'执行归档清单：{plan_path}')

        self.worker_thread = threading.Thread(target=self._archive_worker,
                                              args=(output_dir, archive_workers), daemon=True)
        self.worker_thread.start()

    @staticmethod
    def _read_workers(var: tk.StringVar, label: str):
        """读取线程数输入：留空返回 None（用服务层默认值），非法时提示并返回 False。"""
        text = var.get().strip()
        if not text:
            return None
        try:
            value = int(text)
            if value < 1:
                raise ValueError
            return value
        except ValueError:
            messagebox.showerror('参数错误', f'{label}必须是大于 0 的整数。')
            return False

    @staticmethod
    def _read_threshold(var: tk.StringVar, label: str, default: float):
        """读取阈值输入：留空返回默认值，必须是 0~1 之间的数，非法时提示并返回 False。"""
        text = var.get().strip()
        if not text:
            return default
        try:
            value = float(text)
        except ValueError:
            messagebox.showerror('参数错误', f'{label}必须是数字。')
            return False
        if not 0 < value <= 1:
            messagebox.showerror('参数错误', f'{label}必须在 0~1 之间（不含 0）。')
            return False
        return value

    def _read_thresholds(self):
        """读取并校验四个判重阈值，返回 DetectThreshold；任一项非法时返回 False。"""
        repeat = self._read_threshold(self.repeat_th_var, '图片重复阈值', constant.REPEAT_THRESHOLD)
        if repeat is False:
            return False
        similar = self._read_threshold(self.similar_th_var, '图片相似阈值', constant.SIMILAR_THRESHOLD)
        if similar is False:
            return False
        # 判定链是"先比重复再比相似"，相似阈值高于重复阈值时相似分支永远不可达
        if similar > repeat:
            messagebox.showerror('参数错误',
                                 f'图片相似阈值({similar})不能大于重复阈值({repeat})，'
                                 f'否则相似判定永远不会生效。')
            return False

        contain = self._read_threshold(self.video_contain_th_var, '视频重复阈值',
                                       constant.VIDEO_CONTAIN_THRESHOLD)
        if contain is False:
            return False
        suspect = self._read_threshold(self.video_suspect_th_var, '视频复核下限',
                                       constant.VIDEO_SUSPECT_THRESHOLD)
        if suspect is False:
            return False
        if suspect > contain:
            messagebox.showerror('参数错误',
                                 f'视频复核下限({suspect})不能大于视频重复阈值({contain})，'
                                 f'否则疑点复核永远不会触发。')
            return False
        return DetectThreshold(repeat, similar, contain, suspect)

    def request_stop(self):
        """请求优雅停止：已开始的文件操作执行完，不再开始新的任务。"""
        if self.stop_event is None or not self._task_running(warn=False):
            return
        self.stop_event.set()
        self.stop_btn.config(state='disabled')
        self.status_var.set('正在停止...')
        self._log('已请求停止，等待当前正在执行的操作收尾...')

    def _task_running(self, warn=True):
        if self.worker_thread and self.worker_thread.is_alive():
            if warn:
                messagebox.showwarning('提示', '已有任务正在运行，请等待完成。')
            return True
        return False

    def _begin_task(self):
        self.stop_event = threading.Event()
        self.start_btn.config(state='disabled')
        self.archive_btn.config(state='disabled')
        self.stop_btn.config(state='normal')
        self.status_var.set('任务运行中...')

    def _reset_buttons(self):
        self.start_btn.config(state='normal')
        self.archive_btn.config(state='normal')
        self.stop_btn.config(state='disabled')

    # ------------------------------------------------------------------ 后台任务

    def _worker(self, input_dir, output_dir, process_type, zoom_size, save_temp_file, detect_video, workers,
                archive_workers, detect_only, thresholds):
        # service 模块在导入时会加载模型权重（耗时较长），放在工作线程内延迟导入，避免阻塞界面启动
        from main import main_process

        old_stdout, old_stderr = sys.stdout, sys.stderr
        sys.stdout = StreamToQueue(self.msg_queue)
        sys.stderr = StreamToQueue(self.msg_queue)
        try:
            main_process(input_dir, output_dir, process_type, resize_ratio=None, zoom_size=zoom_size,
                         save_temp_file=save_temp_file, detect_video_flag=detect_video, workers=workers,
                         archive_workers=archive_workers, detect_only=detect_only,
                         thresholds=thresholds, progress_callback=self._on_progress,
                         stop_event=self.stop_event)
            self.msg_queue.put(('result', self._collect_result(output_dir)))
            self.msg_queue.put(('done', self._finish_state()))
        except Exception:
            self.msg_queue.put(('error', traceback.format_exc()))
        finally:
            sys.stdout, sys.stderr = old_stdout, old_stderr

    def _archive_worker(self, output_dir, archive_workers):
        from main import archive_process

        old_stdout, old_stderr = sys.stdout, sys.stderr
        sys.stdout = StreamToQueue(self.msg_queue)
        sys.stderr = StreamToQueue(self.msg_queue)
        try:
            archive_process(output_dir, archive_workers=archive_workers,
                            progress_callback=self._on_progress, stop_event=self.stop_event)
            self.msg_queue.put(('result', self._collect_result(output_dir)))
            self.msg_queue.put(('done', self._finish_state()))
        except Exception:
            self.msg_queue.put(('error', traceback.format_exc()))
        finally:
            sys.stdout, sys.stderr = old_stdout, old_stderr

    def _finish_state(self):
        return 'stopped' if self.stop_event is not None and self.stop_event.is_set() else 'done'

    def _on_progress(self, current, total, message, stage):
        # 由工作线程调用，转发到主线程处理；
        # stage：feature-特征提取 / image-图片检测 / video-视频检测 / operate-文件归档
        self.msg_queue.put(('progress', (current, total, message, stage)))

    @staticmethod
    def _count_dir_files(directory):
        if not os.path.isdir(directory):
            return 0
        return len([name for name in os.listdir(directory) if os.path.isfile(os.path.join(directory, name))])

    def _count_result_dirs(self, output_dir, media_dir):
        """统计某个介质目录下的 (保留, 剔除, 未判定) 文件数。"""
        media_root = os.path.join(output_dir, media_dir)
        return tuple(self._count_dir_files(os.path.join(media_root, result_dir))
                     for result_dir in (constant.RESULT_PROCESSED, constant.RESULT_REMOVE,
                                        constant.RESULT_OTHER))

    def _collect_result(self, output_dir):
        img_processed, img_removed, img_other = self._count_result_dirs(
            output_dir, constant.IMAGE_MEDIA_DIR)
        vid_processed, vid_removed, vid_other = self._count_result_dirs(
            output_dir, constant.VIDEO_MEDIA_DIR)
        similarity_path = os.path.join(output_dir, 'temp', 'similarity.txt')
        similarity_info = similarity_path if os.path.isfile(similarity_path) else '无'
        video_similarity_path = os.path.join(output_dir, 'temp', 'video_similarity.txt')
        video_similarity_info = video_similarity_path if os.path.isfile(video_similarity_path) else '无'
        plan_path = os.path.join(output_dir, 'temp', 'operations.txt')
        plan_info = plan_path if os.path.isfile(plan_path) else '无'
        return (f'图片（{constant.IMAGE_MEDIA_DIR}/）　保留 {img_processed}　|　去重剔除 {img_removed}'
                f'　|　未判定 {img_other}\n'
                f'视频（{constant.VIDEO_MEDIA_DIR}/）　保留 {vid_processed}　|　去重剔除 {vid_removed}'
                f'　|　未判定 {vid_other}\n'
                f'相似度记录：{similarity_info}\n'
                f'视频相似度记录：{video_similarity_info}\n操作清单：{plan_info}')

    # ------------------------------------------------------------------ 消息轮询

    def _poll_queue(self):
        try:
            while True:
                kind, payload = self.msg_queue.get_nowait()
                if kind == 'log':
                    self._log(payload)
                elif kind == 'progress':
                    self._handle_progress(payload)
                elif kind == 'result':
                    self.result_var.set(payload)
                elif kind == 'done':
                    if payload == 'stopped':
                        self.status_var.set('已停止')
                        self.phase_var.set('已按请求停止，未完成的操作保留在清单中')
                    else:
                        self.status_var.set('已完成')
                        self.phase_var.set('全部完成')
                        self.progress.configure(value=self.progress['maximum'])
                    self._reset_buttons()
                elif kind == 'error':
                    self._log(payload)
                    self.status_var.set('任务失败')
                    self.phase_var.set('执行出错，详见日志')
                    self.result_var.set('执行失败')
                    self._reset_buttons()
        except queue.Empty:
            pass
        self.root.after(self.POLL_INTERVAL_MS, self._poll_queue)

    def _handle_progress(self, payload):
        current, total, message, stage = payload
        if stage == 'feature':
            # 特征提取阶段：服务层不感知总数，由界面自行累计（含视频指纹提取）
            self.feature_done += 1
            maximum = max(self.feature_total, self.feature_done)
            self.progress.configure(maximum=maximum, value=self.feature_done)
            self.phase_var.set(f'阶段一：特征提取 ({self.feature_done}/{self.feature_total}) {message}')
        elif stage == 'video':
            # 视频重复检测阶段（第三阶段）
            self.progress.configure(maximum=total, value=current)
            self.phase_var.set(f'阶段三：视频重复检测 ({current}/{total}) {message}')
        elif stage == 'operate':
            # 文件归档阶段（第四阶段，多线程执行移动/复制）
            self.progress.configure(maximum=total, value=current)
            self.phase_var.set(f'阶段四：文件归档 ({current}/{total}) {message}')
        else:
            # 图片相似度检测阶段（第二阶段）
            self.progress.configure(maximum=total, value=current)
            self.phase_var.set(f'阶段二：相似度检测 ({current}/{total}) {message}')

    def _log(self, message):
        self.log_text.configure(state='normal')
        self.log_text.insert('end', message + '\n')
        self.log_text.see('end')
        self.log_text.configure(state='disabled')


if __name__ == '__main__':
    root = tk.Tk()
    app = DuplicateImageDetectionApp(root)
    root.mainloop()
