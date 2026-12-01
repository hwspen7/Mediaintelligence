import os
from typing import List, NamedTuple

collection_name = 'image_search_collection_v1'
collection_name_redis = 'image_search_collection'

video_search_capture_collection = 'video_search_capture_collection'
video_search_abstract_es_index = 'video_search_abstract_index'

# 向量数据点类型。 FLOAT32， FLOAT64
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

# CNN 特征提取的批量推理大小，CPU 上 8 是吞吐与内存的平衡值
CNN_BATCH_SIZE = 8
# 特征提取的工作线程数（默认值，可在 UI / 命令行中覆盖）：
# 图片预处理（读取/压缩/灰度化）与视频指纹提取（解码/MD5/变体）并行执行，
# CNN 推理始终全局串行（批量执行），线程只用于重叠 IO 与预处理开销
WORKERS = 5
# 文件归档的工作线程数（默认值，可在 UI / 命令行中覆盖）：
# 归档只做文件移动/复制，是纯 IO 开销且每条操作相互独立，可比特征提取线程数更高；
# 机械硬盘上过高的并行度可能因随机寻道反而降速，可按存储介质调整
ARCHIVE_WORKERS = 8

# ---------------- 输出目录布局 ----------------
# 图片与视频分别归档到输出目录下的两个独立介质目录，两类文件互不混放，便于分别打包或分盘存放；
# 每个介质目录下再按处理结果分为 processed / remove / other。
# 布局与输入内容无关：即使本次只有图片，图片也照样落在 images 下，
# 避免同一输出目录多次运行后出现两种并存的结构
IMAGE_MEDIA_DIR = 'images'
VIDEO_MEDIA_DIR = 'videos'
# 处理结果子目录：保留 / 去重剔除 / 无法判定
RESULT_PROCESSED = 'processed'
RESULT_REMOVE = 'remove'
RESULT_OTHER = 'other'

# ---------------- 图片判重阈值默认值 ----------------
# 余弦相似度大于 REPEAT_THRESHOLD 判定为重复图片（取舍后只保留一张），
# 大于 SIMILAR_THRESHOLD 判定为高度相似（两张都保留，命名上关联）。
# SIMILAR_THRESHOLD 大于 REPEAT_THRESHOLD 时相似分支永远不可达，因此 UI / 命令行会校验两者大小关系
REPEAT_THRESHOLD = 0.9
SIMILAR_THRESHOLD = 0.75

# ---------------- 视频重复检测相关常量 ----------------
# 粗筛阶段抽帧间隔（秒）
VIDEO_SAMPLE_INTERVAL = 5.0
# 粗筛阶段抽帧数量上下限
VIDEO_SAMPLE_MIN = 8
VIDEO_SAMPLE_MAX = 24
# 疑点复核阶段抽帧间隔（秒）与帧数上限
VIDEO_RECHECK_INTERVAL = 1.0
VIDEO_RECHECK_MAX_FRAMES = 60
# 时序包含性判重阈值：containment >= 该值判定为重复
VIDEO_CONTAIN_THRESHOLD = 0.85
# 疑点区下限：[该值, VIDEO_CONTAIN_THRESHOLD) 之间的结果需要密集抽帧复核
VIDEO_SUSPECT_THRESHOLD = 0.70
# 中心裁剪比例（画面裁剪变体）
VIDEO_CROP_RATIO = 0.75
# 单调性校验通过比例：帧最佳匹配位置单调不减（允许 1 帧回退抖动）的比例不低于该值才视为包含
VIDEO_MONOTONIC_RATIO = 0.9

VIDEO_SEARCH_TEMP_DIR = r'D:\temp\video_search'


class DetectThreshold(NamedTuple):
    """一次检测使用的判重阈值。

    字段为 None 表示沿用本模块中定义的默认值。
    各服务函数仍然接收平铺的 float 入参，本类只用于在编排层（main_process）聚合传递，
    避免参数列表过长。
    """
    image_repeat: float = None
    image_similar: float = None
    video_contain: float = None
    video_suspect: float = None


def get_model_path():
    # 获取当前脚本所在的目录
    current_directory = os.path.dirname(os.path.abspath(__file__))
    # 获取工程根目录
    project_root = os.path.abspath(os.path.join(current_directory, '..'))

    return os.path.join(project_root, 'model')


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
    # 文件名称
    file_name: str
    # 图片高度
    height: int
    # 图片宽度
    width: int
    # 文档中心专属字段，用于标记图片所属文档的权限
    # 文档库id
    bookId: str = None
    # 文档id
    docId: str = None
    # 文档权限：
    visibility: str = None
    # 文档开放
    open_scope: str = None

    def __init__(self, ocr_content: str, source: str, abstract: str, context: str, img_type: str, img_url: str,
                 tags: List):
        # ocr 内容
        self.ocr_content = ocr_content
        # 图片来源
        self.source = source
        # 图片上下文描述
        self.context = context
        # 图片摘要
        self.abstract = abstract
        # 图片类型
        self.img_type = img_type
        # 图片url
        self.img_url = img_url
        # 图片标签（关键字）
        self.tags = tags


class ImageInfo:
    # 图片高度
    height: int
    # 图片宽度
    width: int
    # 图片类型
    type: str
    # ocr 内容
    ocr_content: str = ''
    # 图片上下文
    desc: str = ''
    # 图片摘要
    abstract: str = ''
    # 图片标签/关键字
    tags: List = []


class VideoContext:
    def __init__(self, url: str, local_path: str, video_type: str, video_name: str, doc_id: str = None):
        # 视频url
        self.url = url
        # 视频本地地址
        self.local_path = local_path
        # 视频类型
        self.video_type = video_type
        # 视频名称
        self.video_name = video_name
        # 视频所在的文档id
        self.doc_id = doc_id


class VideoAbstractDoc:
    def __init__(self, url: str, video_type: str, video_name: str, text_content: str, time_stamp: float,
                 doc_id: str = None):
        # 视频url
        self.url = url
        # 视频类型
        self.video_type = video_type
        # 视频名称
        self.video_name = video_name
        # 视频所在的文档id
        self.doc_id = doc_id
        # 时间戳
        self.time_stamp = time_stamp
        # 文本内容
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
