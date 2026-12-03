"""MediaIntelligence desktop interface for duplicate detection.

Run from the repository root:
    python ui.py

A background worker reports progress for four stages:
1. Feature extraction: discover input media and compute image features and video fingerprints.
2. Image matching: compare cosine similarity and generate an operation plan.
3. Video matching: compare temporal containment and generate an operation plan.
4. Archive execution: copy or move files into processed, remove and other directories.

Detection writes temp/operations.txt to the output directory. Select Detect only to stop before archiving.
Review the plan before executing it separately. Stop requests allow active tasks to finish.
"""
import os
import queue
import sys
import threading
import traceback
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

# Import lightweight defaults here; defer heavy service imports to the worker.
from compatibility.configuration import constant
from compatibility.configuration.constant import DetectThreshold

try:
    # Enable Windows high-DPI rendering.
    from ctypes import windll
    windll.shcore.SetProcessDpiAwareness(1)
except Exception:
    pass


class StreamToQueue:
    """Redirect stdout and stderr to the log queue."""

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
        # Stop remaining work and skip archiving when cancellation is requested.
        self.stop_event = None
        # The UI tracks file counts for feature extraction progress.
        self.feature_total = 0
        self.feature_done = 0

        root.title('MediaIntelligence | Media Review')
        root.geometry('800x660')
        root.minsize(680, 580)

        self._build_widgets()
        self.root.after(self.POLL_INTERVAL_MS, self._poll_queue)

    # Interface layout

    def _build_widgets(self):
        pad = {'padx': 8, 'pady': 4}


        param_frame = ttk.LabelFrame(self.root, text='Run settings')
        param_frame.pack(fill='x', **pad)
        param_frame.columnconfigure(1, weight=1)

        ttk.Label(param_frame, text='Input directory').grid(row=0, column=0, sticky='e', padx=4, pady=3)
        self.input_var = tk.StringVar()
        ttk.Entry(param_frame, textvariable=self.input_var).grid(row=0, column=1, sticky='ew', padx=4, pady=3)
        ttk.Button(param_frame, text='Browse...', command=lambda: self._choose_dir(self.input_var)) \
            .grid(row=0, column=2, padx=4, pady=3)

        ttk.Label(param_frame, text='Output directory').grid(row=1, column=0, sticky='e', padx=4, pady=3)
        self.output_var = tk.StringVar()
        ttk.Entry(param_frame, textvariable=self.output_var).grid(row=1, column=1, sticky='ew', padx=4, pady=3)
        ttk.Button(param_frame, text='Browse...', command=lambda: self._choose_dir(self.output_var)) \
            .grid(row=1, column=2, padx=4, pady=3)

        ttk.Label(param_frame, text='Operation mode').grid(row=2, column=0, sticky='e', padx=4, pady=3)
        mode_frame = ttk.Frame(param_frame)
        mode_frame.grid(row=2, column=1, columnspan=2, sticky='w')
        self.mode_var = tk.StringVar(value='copy')
        ttk.Radiobutton(mode_frame, text='Copy (keep originals)', variable=self.mode_var, value='copy') \
            .pack(side='left', padx=4)
        ttk.Radiobutton(mode_frame, text='Move', variable=self.mode_var, value='move').pack(side='left', padx=4)

        ttk.Label(param_frame, text='Resize limit').grid(row=3, column=0, sticky='e', padx=4, pady=3)
        opt_frame = ttk.Frame(param_frame)
        opt_frame.grid(row=3, column=1, columnspan=2, sticky='w')
        self.zoom_var = tk.StringVar(value='512')
        ttk.Entry(opt_frame, textvariable=self.zoom_var, width=8).pack(side='left')
        ttk.Label(opt_frame, text='pixels (blank disables resizing)').pack(side='left', padx=6)
        self.temp_var = tk.BooleanVar(value=False)
        ttk.Checkbutton(opt_frame, text='Save intermediate grayscale images', variable=self.temp_var) \
            .pack(side='left', padx=16)
        self.video_var = tk.BooleanVar(value=True)
        ttk.Checkbutton(opt_frame, text='Detect duplicate videos', variable=self.video_var).pack(side='left', padx=16)

        ttk.Label(param_frame, text='Extraction workers').grid(row=4, column=0, sticky='e', padx=4, pady=3)
        worker_frame = ttk.Frame(param_frame)
        worker_frame.grid(row=4, column=1, columnspan=2, sticky='w')
        self.workers_var = tk.StringVar(value='5')
        ttk.Entry(worker_frame, textvariable=self.workers_var, width=8).pack(side='left')
        ttk.Label(worker_frame, text='Parallel image preprocessing and video decoding; batched inference remains serialized.') \
            .pack(side='left', padx=6)

        ttk.Label(param_frame, text='Image thresholds').grid(row=5, column=0, sticky='e', padx=4, pady=3)
        img_th_frame = ttk.Frame(param_frame)
        img_th_frame.grid(row=5, column=1, columnspan=2, sticky='w')
        ttk.Label(img_th_frame, text='Duplicate').pack(side='left')
        self.repeat_th_var = tk.StringVar(value=str(constant.REPEAT_THRESHOLD))
        ttk.Entry(img_th_frame, textvariable=self.repeat_th_var, width=6).pack(side='left', padx=(2, 8))
        ttk.Label(img_th_frame, text='Similar').pack(side='left')
        self.similar_th_var = tk.StringVar(value=str(constant.SIMILAR_THRESHOLD))
        ttk.Entry(img_th_frame, textvariable=self.similar_th_var, width=6).pack(side='left', padx=(2, 8))
        ttk.Label(img_th_frame, text='Above the duplicate threshold, retain one image; above the similarity threshold, retain both.') \
            .pack(side='left')

        ttk.Label(param_frame, text='Video thresholds').grid(row=6, column=0, sticky='e', padx=4, pady=3)
        video_th_frame = ttk.Frame(param_frame)
        video_th_frame.grid(row=6, column=1, columnspan=2, sticky='w')
        ttk.Label(video_th_frame, text='Duplicate').pack(side='left')
        self.video_contain_th_var = tk.StringVar(value=str(constant.VIDEO_CONTAIN_THRESHOLD))
        ttk.Entry(video_th_frame, textvariable=self.video_contain_th_var, width=6).pack(side='left', padx=(2, 8))
        ttk.Label(video_th_frame, text='Review threshold').pack(side='left')
        self.video_suspect_th_var = tk.StringVar(value=str(constant.VIDEO_SUSPECT_THRESHOLD))
        ttk.Entry(video_th_frame, textvariable=self.video_suspect_th_var, width=6).pack(side='left', padx=(2, 8))
        ttk.Label(video_th_frame, text='Pairs between the review and duplicate thresholds undergo denser frame sampling.') \
            .pack(side='left')

        ttk.Label(param_frame, text='Archive workers').grid(row=7, column=0, sticky='e', padx=4, pady=3)
        archive_frame = ttk.Frame(param_frame)
        archive_frame.grid(row=7, column=1, columnspan=2, sticky='w')
        self.archive_workers_var = tk.StringVar(value='8')
        ttk.Entry(archive_frame, textvariable=self.archive_workers_var, width=8).pack(side='left')
        ttk.Label(archive_frame, text='Parallel archive workers; use fewer workers for spinning disks.') \
            .pack(side='left', padx=6)

        ttk.Label(param_frame, text='Execution mode').grid(row=8, column=0, sticky='e', padx=4, pady=3)
        exec_frame = ttk.Frame(param_frame)
        exec_frame.grid(row=8, column=1, columnspan=2, sticky='w')
        self.detect_only_var = tk.BooleanVar(value=False)
        ttk.Checkbutton(exec_frame, text='Detect only (write temp/operations.txt without archiving)',
                        variable=self.detect_only_var).pack(side='left', padx=4)


        btn_frame = ttk.Frame(self.root)
        btn_frame.pack(fill='x', **pad)
        self.start_btn = ttk.Button(btn_frame, text='Start detection', command=self.start)
        self.start_btn.pack(side='left')
        self.stop_btn = ttk.Button(btn_frame, text='Stop', command=self.request_stop, state='disabled')
        self.stop_btn.pack(side='left', padx=6)
        self.archive_btn = ttk.Button(btn_frame, text='Execute archive plan', command=self.start_archive)
        self.archive_btn.pack(side='left', padx=6)
        self.status_var = tk.StringVar(value='Ready')
        ttk.Label(btn_frame, textvariable=self.status_var, foreground='#555').pack(side='left', padx=12)


        prog_frame = ttk.LabelFrame(self.root, text='Progress')
        prog_frame.pack(fill='x', **pad)
        self.phase_var = tk.StringVar(value='')
        ttk.Label(prog_frame, textvariable=self.phase_var).pack(anchor='w', padx=6, pady=(4, 0))
        self.progress = ttk.Progressbar(prog_frame, mode='determinate')
        self.progress.pack(fill='x', padx=6, pady=(2, 6))


        res_frame = ttk.LabelFrame(self.root, text='Results')
        res_frame.pack(fill='x', **pad)
        self.result_var = tk.StringVar(value='Not started')
        ttk.Label(res_frame, textvariable=self.result_var, justify='left').pack(anchor='w', padx=6, pady=4)


        log_frame = ttk.LabelFrame(self.root, text='Activity log')
        log_frame.pack(fill='both', expand=True, **pad)
        self.log_text = tk.Text(log_frame, height=12, state='disabled', font=('Consolas', 9))
        scroll = ttk.Scrollbar(log_frame, command=self.log_text.yview)
        self.log_text.configure(yscrollcommand=scroll.set)
        scroll.pack(side='right', fill='y')
        self.log_text.pack(fill='both', expand=True, padx=4, pady=4)

    # User actions

    def _choose_dir(self, var: tk.StringVar):
        path = filedialog.askdirectory(initialdir=var.get() or os.getcwd(), title='Select directory')
        if path:
            var.set(path)

    def start(self):
        if self._task_running():
            return

        input_dir = self.input_var.get().strip()
        output_dir = self.output_var.get().strip()
        if not input_dir or not os.path.isdir(input_dir):
            messagebox.showerror('Invalid settings', 'The input directory does not exist. Select another directory.')
            return
        if not output_dir:
            messagebox.showerror('Invalid settings', 'Select an output directory.')
            return

        zoom_size = None
        zoom_text = self.zoom_var.get().strip()
        if zoom_text:
            try:
                zoom_size = int(zoom_text)
            except ValueError:
                messagebox.showerror('Invalid settings', 'The resize limit must be an integer.')
                return

        workers = self._read_workers(self.workers_var, 'Extraction workers')
        if workers is False:
            return
        archive_workers = self._read_workers(self.archive_workers_var, 'Archive workers')
        if archive_workers is False:
            return

        thresholds = self._read_thresholds()
        if thresholds is False:
            return

        # Count input files before starting feature extraction.
        self.feature_total = sum(len(files) for _, _, files in os.walk(input_dir))
        if self.feature_total == 0:
            messagebox.showwarning('Notice', 'The input directory contains no files.')
            return
        self.feature_done = 0

        self._begin_task()
        self.result_var.set('Processing...')
        self.progress.configure(maximum=self.feature_total, value=0)
        self.phase_var.set(f'Stage 1: Feature extraction (0/{self.feature_total})')
        detect_only = self.detect_only_var.get()
        self._log(f'Starting run. Input: {input_dir}; output: {output_dir}; '
                  f'mode: {self.mode_var.get()}; {self.feature_total} files'
                  f'{" (detection only)" if detect_only else ""}')

        self.worker_thread = threading.Thread(
            target=self._worker,
            args=(input_dir, output_dir, self.mode_var.get(), zoom_size, self.temp_var.get(),
                  self.video_var.get(), workers, archive_workers, detect_only, thresholds),
            daemon=True)
        self.worker_thread.start()

    def start_archive(self):
        """Execute a previously generated and reviewed operation plan."""
        if self._task_running():
            return

        output_dir = self.output_var.get().strip()
        if not output_dir or not os.path.isdir(output_dir):
            messagebox.showerror('Invalid settings', 'Select the existing output directory containing the operation plan.')
            return
        plan_path = os.path.join(output_dir, 'temp', 'operations.txt')
        if not os.path.isfile(plan_path):
            messagebox.showerror('Invalid settings', f'Operation plan not found: {plan_path}\nRun detection first.')
            return

        archive_workers = self._read_workers(self.archive_workers_var, 'Archive workers')
        if archive_workers is False:
            return

        if not messagebox.askokcancel('Confirm archive', f'Execute archive operations from this plan?\n{plan_path}\n\nContinue?'):
            return

        self._begin_task()
        self.result_var.set('Archiving...')
        self.progress.configure(value=0)
        self.phase_var.set('Stage 4: Archive execution')
        self._log(f'Executing archive plan: {plan_path}')

        self.worker_thread = threading.Thread(target=self._archive_worker,
                                              args=(output_dir, archive_workers), daemon=True)
        self.worker_thread.start()

    @staticmethod
    def _read_workers(var: tk.StringVar, label: str):
        """Read an optional positive worker count, or return False on invalid input."""
        text = var.get().strip()
        if not text:
            return None
        try:
            value = int(text)
            if value < 1:
                raise ValueError
            return value
        except ValueError:
            messagebox.showerror('Invalid settings', f'{label} must be a positive integer.')
            return False

    @staticmethod
    def _read_threshold(var: tk.StringVar, label: str, default: float):
        """Read a threshold in (0, 1], using the default for empty input."""
        text = var.get().strip()
        if not text:
            return default
        try:
            value = float(text)
        except ValueError:
            messagebox.showerror('Invalid settings', f'{label} must be numeric.')
            return False
        if not 0 < value <= 1:
            messagebox.showerror('Invalid settings', f'{label} must be greater than zero and at most one.')
            return False
        return value

    def _read_thresholds(self):
        """Validate the four matching thresholds and return DetectThreshold or False."""
        repeat = self._read_threshold(self.repeat_th_var, 'Image duplicate threshold', constant.REPEAT_THRESHOLD)
        if repeat is False:
            return False
        similar = self._read_threshold(self.similar_th_var, 'Image similarity threshold', constant.SIMILAR_THRESHOLD)
        if similar is False:
            return False
        # The similarity threshold cannot exceed the duplicate threshold.
        if similar > repeat:
            messagebox.showerror('Invalid settings',
                                 f'The image similarity threshold ({similar}) cannot exceed the duplicate threshold ({repeat}). '
                                 f'Otherwise, the similarity rule is unreachable.')
            return False

        contain = self._read_threshold(self.video_contain_th_var, 'Video duplicate threshold',
                                       constant.VIDEO_CONTAIN_THRESHOLD)
        if contain is False:
            return False
        suspect = self._read_threshold(self.video_suspect_th_var, 'Video review threshold',
                                       constant.VIDEO_SUSPECT_THRESHOLD)
        if suspect is False:
            return False
        if suspect > contain:
            messagebox.showerror('Invalid settings',
                                 f'The video review threshold ({suspect}) cannot exceed the duplicate threshold ({contain}). '
                                 f'Otherwise, dense review will never run.')
            return False
        return DetectThreshold(repeat, similar, contain, suspect)

    def request_stop(self):
        """Request cancellation without interrupting active file operations."""
        if self.stop_event is None or not self._task_running(warn=False):
            return
        self.stop_event.set()
        self.stop_btn.config(state='disabled')
        self.status_var.set('Stopping...')
        self._log('Stop requested. Waiting for active operations to finish...')

    def _task_running(self, warn=True):
        if self.worker_thread and self.worker_thread.is_alive():
            if warn:
                messagebox.showwarning('Notice', 'A task is already running.')
            return True
        return False

    def _begin_task(self):
        self.stop_event = threading.Event()
        self.start_btn.config(state='disabled')
        self.archive_btn.config(state='disabled')
        self.stop_btn.config(state='normal')
        self.status_var.set('Running...')

    def _reset_buttons(self):
        self.start_btn.config(state='normal')
        self.archive_btn.config(state='normal')
        self.stop_btn.config(state='disabled')

    # Background tasks

    def _worker(self, input_dir, output_dir, process_type, zoom_size, save_temp_file, detect_video, workers,
                archive_workers, detect_only, thresholds):
        # Defer heavyweight service imports to the worker to keep startup responsive.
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
        # Forward worker progress to the UI thread.
        # Stages: feature, image, video and operate.
        self.msg_queue.put(('progress', (current, total, message, stage)))

    @staticmethod
    def _count_dir_files(directory):
        if not os.path.isdir(directory):
            return 0
        return len([name for name in os.listdir(directory) if os.path.isfile(os.path.join(directory, name))])

    def _count_result_dirs(self, output_dir, media_dir):
        """Count retained, duplicate and undetermined files for a media directory."""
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
        similarity_info = similarity_path if os.path.isfile(similarity_path) else 'None'
        video_similarity_path = os.path.join(output_dir, 'temp', 'video_similarity.txt')
        video_similarity_info = video_similarity_path if os.path.isfile(video_similarity_path) else 'None'
        plan_path = os.path.join(output_dir, 'temp', 'operations.txt')
        plan_info = plan_path if os.path.isfile(plan_path) else 'None'
        return (f'Images ({constant.IMAGE_MEDIA_DIR}/): retained {img_processed} | duplicates {img_removed}'
                f' | undetermined {img_other}\n'
                f'Videos ({constant.VIDEO_MEDIA_DIR}/): retained {vid_processed} | duplicates {vid_removed}'
                f' | undetermined {vid_other}\n'
                f'Image similarity report: {similarity_info}\n'
                f'Video similarity report: {video_similarity_info}\nOperation plan: {plan_info}')

    # Message polling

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
                        self.status_var.set('Stopped')
                        self.phase_var.set('Stopped as requested; unfinished operations remain in the plan.')
                    else:
                        self.status_var.set('Completed')
                        self.phase_var.set('All stages completed')
                        self.progress.configure(value=self.progress['maximum'])
                    self._reset_buttons()
                elif kind == 'error':
                    self._log(payload)
                    self.status_var.set('Task failed')
                    self.phase_var.set('An error occurred. See the activity log.')
                    self.result_var.set('Execution failed')
                    self._reset_buttons()
        except queue.Empty:
            pass
        self.root.after(self.POLL_INTERVAL_MS, self._poll_queue)

    def _handle_progress(self, payload):
        current, total, message, stage = payload
        if stage == 'feature':
            # Track feature extraction progress locally.
            self.feature_done += 1
            maximum = max(self.feature_total, self.feature_done)
            self.progress.configure(maximum=maximum, value=self.feature_done)
            self.phase_var.set(f'Stage 1: Feature extraction ({self.feature_done}/{self.feature_total}) {message}')
        elif stage == 'video':
            # Video detection progress.
            self.progress.configure(maximum=total, value=current)
            self.phase_var.set(f'Stage 3: Video detection ({current}/{total}) {message}')
        elif stage == 'operate':
            # Archive execution progress.
            self.progress.configure(maximum=total, value=current)
            self.phase_var.set(f'Stage 4: Archive execution ({current}/{total}) {message}')
        else:
            # Image detection progress.
            self.progress.configure(maximum=total, value=current)
            self.phase_var.set(f'Stage 2: Image matching ({current}/{total}) {message}')

    def _log(self, message):
        self.log_text.configure(state='normal')
        self.log_text.insert('end', message + '\n')
        self.log_text.see('end')
        self.log_text.configure(state='disabled')


if __name__ == '__main__':
    root = tk.Tk()
    app = DuplicateImageDetectionApp(root)
    root.mainloop()
