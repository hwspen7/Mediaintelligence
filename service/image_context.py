from typing import List

class ProcessedImage:
    image_name: str = None
    dir_name: str = None
    vector_list: List[float] = []
    image_size: int = None
    new_file_name: str = None

    def __init__(self, image_name, dir_name, vector_list, image_size):
        self.image_name = image_name
        self.dir_name = dir_name
        self.vector_list = vector_list
        self.image_size = image_size

    def set_new_file_name(self, new_file_name):
        self.new_file_name = new_file_name


class ProcessedVideo:
    video_name: str = None
    dir_name: str = None
    # 视频时长（秒），读取失败时为 0，取舍时回退到文件大小比较
    duration: float = 0.0
    # 文件字节大小
    file_size: int = 0
    # 文件 MD5，用于完全一致的快速判定
    md5: str = None
    # 指纹：形状 (帧数 * 变体数, 特征维度) 的 float32 矩阵，提取失败时为 None，按“不同视频”处理
    fingerprint = None
    # 粗筛帧数（用于在指纹中切分帧边界）
    frame_count: int = 0
    # 归档后的新文件名
    new_file_name: str = None

    def __init__(self, video_name, dir_name, duration, file_size, md5, fingerprint, frame_count):
        self.video_name = video_name
        self.dir_name = dir_name
        self.duration = duration
        self.file_size = file_size
        self.md5 = md5
        self.fingerprint = fingerprint
        self.frame_count = frame_count