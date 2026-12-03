import os
from typing import List, NamedTuple

collection_name = 'image_search_collection_v1'
collection_name_redis = 'image_search_collection'

video_search_capture_collection = 'video_search_capture_collection'
video_search_abstract_es_index = 'video_search_abstract_index'

# Vector element type: FLOAT32 or FLOAT64.
redis_vector_data_type = 'FLOAT32'

CONVNEXT_BASE_MODEL = 'convnext_base'
CONVNEXT_LARGE_MODEL = 'convnext_large'
MOBILENET_SMALL_MODEL = 'mobilenet_small'
MOBILENET_LARGE_MODEL = 'mobilenet_large'
SQUEEZENET_MODEL = 'squeezenet'

CNN_BASE_INDEX = 'image_search_cnn_base'
CNN_LARGE_INDEX = 'image_search_cnn_large'
MOBILE_SMALL_INDEX = 'image_search_mobile_small'
MOBILE_LARGE_INDEX = 'image_search_mobile_large'
SQUEEZENET_INDEX = 'image_search_squeezenet'

# CNN batch size; eight balances CPU throughput and memory usage.
CNN_BATCH_SIZE = 8
# Default feature extraction worker count (overridable by UI or CLI).
# Image preprocessing and video fingerprint decoding run in parallel.
# CNN inference is globally serialized in batches; workers overlap I/O and preprocessing.
WORKERS = 5
# Default archive worker count (overridable by UI or CLI).
# Independent file copies and moves are I/O-bound and can use more workers.
# Reduce concurrency on spinning disks to avoid excessive random seeks.
ARCHIVE_WORKERS = 8

# Output directory layout
# Images and videos are archived into separate media directories.
# Each media directory contains processed, remove and other subdirectories.
# Keep the layout consistent even when only one media type is present.

IMAGE_MEDIA_DIR = 'images'
VIDEO_MEDIA_DIR = 'videos'
# Result directories: retained, duplicate and undetermined.
RESULT_PROCESSED = 'processed'
RESULT_REMOVE = 'remove'
RESULT_OTHER = 'other'

# Default image matching thresholds
# Cosine similarity above REPEAT_THRESHOLD indicates a duplicate.
# Similarity above SIMILAR_THRESHOLD retains both images with related names.
# UI and CLI must enforce the ordering of the two thresholds.
REPEAT_THRESHOLD = 0.9
SIMILAR_THRESHOLD = 0.75

# Video duplicate detection constants
# Initial frame sampling interval in seconds.
VIDEO_SAMPLE_INTERVAL = 5.0
# Initial frame count bounds.
VIDEO_SAMPLE_MIN = 8
VIDEO_SAMPLE_MAX = 24
# Dense review sampling interval and frame limit.
VIDEO_RECHECK_INTERVAL = 1.0
VIDEO_RECHECK_MAX_FRAMES = 60
# Minimum temporal containment score for a duplicate.
VIDEO_CONTAIN_THRESHOLD = 0.85
# Scores between this limit and the containment threshold require dense review.
VIDEO_SUSPECT_THRESHOLD = 0.70
# Center crop ratio for frame variants.
VIDEO_CROP_RATIO = 0.75
# Minimum fraction of nondecreasing best-match frame positions; allow one-frame jitter.
VIDEO_MONOTONIC_RATIO = 0.9

VIDEO_SEARCH_TEMP_DIR = r'D:\temp\video_search'


class DetectThreshold(NamedTuple):
    """Threshold overrides for a single detection run.

    None selects the corresponding module default.
    Services accept individual float arguments; main_process uses this object
    to pass related settings together.
    """
    image_repeat: float = None
    image_similar: float = None
    video_contain: float = None
    video_suspect: float = None


def get_model_path():

    current_directory = os.path.dirname(os.path.abspath(__file__))

    project_root = os.path.abspath(os.path.join(current_directory, '..', '..'))

    return os.path.join(project_root, 'models')


emb_model_name = 'stella-large'
cn_clip_model_name = 'ViT-H-14'
cn_clip_model_lib = os.path.join(get_model_path(), 'cn_clip')


class VectorNameEnums:
    ocr_vector_name = 'ocr'
    abstract_vector_name = 'abstract'
    tags_vector_name = 'tags'
    type_vector_name = 'type'
    source_vector_name = 'source'
    image_vector_name = 'image'


class ImageSearchInfo:
    # File name
    file_name: str
    # Image height
    height: int
    # Image width
    width: int
    # Document repository permission fields
    # Repository ID
    bookId: str = None
    # Document ID
    docId: str = None
    # Document permissions
    visibility: str = None
    # Public document
    open_scope: str = None

    def __init__(self, ocr_content: str, source: str, abstract: str, context: str, img_type: str, img_url: str,
                 tags: List):
        # OCR content
        self.ocr_content = ocr_content
        # Image source
        self.source = source
        # Image context
        self.context = context
        # Image summary
        self.abstract = abstract
        # Image type
        self.img_type = img_type
        # Image URL
        self.img_url = img_url
        # Image tags
        self.tags = tags


class ImageInfo:
    # Image height
    height: int
    # Image width
    width: int
    # Image type
    type: str
    # OCR content
    ocr_content: str = ''
    # Image context
    desc: str = ''
    # Image summary
    abstract: str = ''
    # Image tags
    tags: List = []


class VideoContext:
    def __init__(self, url: str, local_path: str, video_type: str, video_name: str, doc_id: str = None):
        # Video URL
        self.url = url
        # Local video path
        self.local_path = local_path
        # Video type
        self.video_type = video_type
        # Video name
        self.video_name = video_name
        # Associated document ID
        self.doc_id = doc_id


class VideoAbstractDoc:
    def __init__(self, url: str, video_type: str, video_name: str, text_content: str, time_stamp: float,
                 doc_id: str = None):
        # Video URL
        self.url = url
        # Video type
        self.video_type = video_type
        # Video name
        self.video_name = video_name
        # Associated document ID
        self.doc_id = doc_id
        # Timestamp
        self.time_stamp = time_stamp
        # Text content
        self.text_content = text_content


PROPERTIES_MAPPING = {
    video_search_abstract_es_index: {
        "url": {"type": "text"},
        "video_type": {"type": "text"},
        "video_name": {"type": "text"},
        "doc_id": {"type": "text"},
        "time_stamp": {"type": "float"},
        "text_content": {"type": "text"}
    }
}
