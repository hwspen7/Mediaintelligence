import os
import threading
import traceback

import torch
from torchvision import models, transforms

import common.constant as constant

# 选择第一个可用的GPU或CPU
device = torch.device("cuda:0" if torch.cuda.is_available() else "cpu")

preprocess = transforms.Compose([
    # transforms.RandomRotation(10),
    # transforms.GaussianBlur(kernel_size=(5, 5), sigma=(0.1, 3.0)),
    # transforms.ColorJitter(brightness=0.5, contrast=0.5, saturation=0.5),
    transforms.Resize((224, 224)),
    transforms.ToTensor(),
    transforms.Normalize(mean=[0.48145466, 0.4578275, 0.40821073], std=[0.26862954, 0.26130258, 0.27577711])
])
print('load preprocess succeed.')
MODEL_PATH_DICT = {constant.CONVNEXT_BASE_MODEL: 'convnext/convnext_base.pth',
              constant.CONVNEXT_LARGE_MODEL: 'convnext/convnext_large.pth',
              constant.MOBILENET_SMALL_MODEL: 'mobilenet/mobilenet_v3_small.pth',
              constant.MOBILENET_LARGE_MODEL: 'mobilenet/mobilenet_v3_large.pth',
              constant.SQUEEZENET_MODEL: 'squeezenet/squeezenet1_1.pth'}

# 模型构造器，按需懒加载，避免启动时加载全部模型
MODEL_BUILDERS = {constant.CONVNEXT_BASE_MODEL: models.convnext_base,
                  constant.CONVNEXT_LARGE_MODEL: models.convnext_large,
                  constant.MOBILENET_SMALL_MODEL: models.mobilenet_v3_small,
                  constant.MOBILENET_LARGE_MODEL: models.mobilenet_v3_large,
                  constant.SQUEEZENET_MODEL: models.squeezenet1_1}

# 已加载模型的缓存，同一个模型只加载一次
model_cache = {}

# 推理全局锁：多线程提取时，模型加载与批量前向始终串行，避免 torch 线程争抢 CPU 核心
_inference_lock = threading.Lock()


def get_model(model_name: str):
    """
    懒加载并缓存模型，只加载实际使用的模型
    :param model_name: 模型名称，参见 constant 中的枚举
    :return: 模型对象，权重文件不存在时返回 None
    """
    if model_name in model_cache:
        return model_cache[model_name]

    weight_file_path = MODEL_PATH_DICT.get(model_name)
    if weight_file_path is None:
        print('不支持的模型名称：{}'.format(model_name))
        return None
    weight_file = os.path.join(constant.get_model_path(), weight_file_path)
    if not os.path.exists(weight_file):
        print('模型 {} 不存在，请确认是否已下载对应的模型权重文件，以及目录({})是否正确。'.format(model_name, weight_file_path))
        return None

    model = MODEL_BUILDERS[model_name]()
    model.eval()

    # 使用torch.load()加载权重文件
    state_dict = torch.load(weight_file, weights_only=True)
    # 将加载的权重赋值给模型
    model.load_state_dict(state_dict)

    print('load {} model to {}'.format(model_name, device))
    model = model.to(device)
    model_cache[model_name] = model
    return model


def cnn_encoding_batch(images, model_name: str):
    """
    批量提取图片特征向量，一次前向推理处理多张图片（线程安全，内部全局串行）
    :param images: PIL 图片对象列表
    :param model_name:
    :return: numpy 特征向量列表，与输入顺序一一对应；模型缺失或推理失败时元素为 None
    """
    if not images:
        return []
    with _inference_lock:
        model = get_model(model_name)
        if model is None:
            return [None] * len(images)

        try:
            # preprocess 会将所有图片统一到 224x224，因此可直接堆叠为一个批次
            input_batch = torch.stack([preprocess(image) for image in images]).to(device)
            with torch.no_grad():
                output = model(input_batch)
            # output 形状为 (batch, 特征维度)，拆分为单张图片的特征向量（float32，余弦相似度计算可直接使用）
            return [feature for feature in output.detach().cpu().numpy()]
        except:
            traceback.print_exc()
            print('encoding image failed. ')
            return [None] * len(images)


def cnn_encoding(image, model_name: str):
    """
    :param image: PIL 打开图片后的图片对象
    :param model_name:
    :return:
    """
    return cnn_encoding_batch([image], model_name)[0]
