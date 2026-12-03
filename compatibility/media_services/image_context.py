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
    # Video duration in seconds; fall back to file size when unavailable.
    duration: float = 0.0
    # File size in bytes.
    file_size: int = 0
    # MD5 digest for fast exact-content screening.
    md5: str = None
    # Float32 fingerprint matrix (frames * variants, features); None indicates extraction failure.
    fingerprint = None
    # Initial sample count used to locate frame boundaries.
    frame_count: int = 0
    # Archive file name.
    new_file_name: str = None

    def __init__(self, video_name, dir_name, duration, file_size, md5, fingerprint, frame_count):
        self.video_name = video_name
        self.dir_name = dir_name
        self.duration = duration
        self.file_size = file_size
        self.md5 = md5
        self.fingerprint = fingerprint
        self.frame_count = frame_count