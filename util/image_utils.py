from collections import Counter
from PIL import Image
import numpy as np
import requests
import os
import traceback
import json
from io import BytesIO
import base64
from base64 import b64encode
import time


# 计算图片中的颜色个数
def count_colors(image_path, threshold=0.75):
    # 打开并加载图像
    with Image.open(image_path).convert('RGB') as img_file:
        width, height = img_file.size
        # 长或宽大于500，则压缩图片至500像素
        if max(width, height) > 100:
            ratio = 100 / max(width, height)
            width = int(width * ratio)
            height = int(height * ratio)
        threshold_count = width * height * threshold
        img_file = img_file.resize((width, height), Image.LANCZOS)
        # 将图像数据reshape成二维数组，以获取颜色种类数量
        data = np.array(img_file)

    counts = Counter()
    for row in data:
        for item in row:
            # 为了不至于颜色统计太细，将色号泛化到十位数上
            color_key = ','.join(str(x - (x % 20)) for x in item)
            counts[color_key] += 1

    colors_count = 0
    # 对颜色进行降序排列
    sorted_counter = sorted(counts.items(), key=lambda x: x[1], reverse=True)
    # 颜色像素总数达到阈值时的颜色个数
    point_count = 0
    for (key, value) in sorted_counter:
        colors_count += 1
        point_count += value
        if point_count > threshold_count:
            break
    return colors_count


# 获取本地图片的尺寸
def get_local_image_size(image_path):
    with Image.open(image_path) as image:
        width, height = image.size
    if max(width, height) > 1000:
        ratio = 1000 / max(width, height)
        width = int(width * ratio)
        height = int(height * ratio)
    return width, height


# 获取在线图片的尺寸
def get_online_image_size(image_url):
    response = requests.get(image_url)
    with Image.open(response.content) as image:
        width, height = image.size
    return width, height


# 获取本地图片的尺寸
def get_local_image_file_size(image_path):
    """
    :param image_path: 图片文件路径
    :return: 文件大小（单位：字节）
    """
    return os.path.getsize(image_path)


def compress_image(_img, resize_ratio: float = None, zoom_size: int = None):
    """
    :param _img: PIL Image 对象读取的图片对象
    :param resize_ratio: 压缩后的宽度
    :param zoom_size: 压缩后的高度
    :return:
    """
    _width, _height = _img.size
    if resize_ratio:
        _width = int(_width * resize_ratio)
        _height = int(_height * resize_ratio)
    elif zoom_size:
        _rate = zoom_size / max(_width, _height)
        _width = int(_width * _rate)
        _height = int(_height * _rate)
    else:
        # 不压缩
        return _width, _height, _img
    # 压缩图片
    resize_image = _img.resize((_width, _height), Image.LANCZOS)
    return _width, _height, resize_image


def read_image(_image):
    """
    :param _image:
    :return: 图片名称，图片后缀，BytesIO对象，宽度，高度
    """
    _image = _image.strip()
    image = None
    try:
        if _image.startswith('http'):
            response = requests.get(_image)
            # 获取文件名
            file_name = os.path.basename(_image)
            # 获取文件后缀名
            file_extension = os.path.splitext(file_name)[1][1:]
            print('图片名称：{}'.format(file_name))
            if response.status_code == 200:
                image_io = BytesIO(response.content)
                # 使用PIL的Image模块打开图片
                image = Image.open(image_io)
                width, height = image.size
                # 重新创建一个独立的BytesIO对象，不依赖于已打开的image对象
                image_io = BytesIO()
                image.save(image_io, format=image.format or 'JPEG')
                image_io.seek(0)  # 重置指针到开始位置
            else:
                raise ValueError('get image content from url failed. url :　{}'.format(_image))
        elif os.path.isabs(_image) and os.path.exists(_image):
            # 本地图片
            with open(_image, 'rb') as f:
                image_data = f.read()
            image_io = BytesIO(image_data)
            image = Image.open(image_io)
            width, height = image.size
            # 重新创建一个独立的BytesIO对象
            image_io = BytesIO(image_data)
            
            # 获取文件名称
            file_name = os.path.basename(_image)
            # 获取文件扩展名
            file_extension = os.path.splitext(file_name)[1][1:]
        else:
            # PIL Image对象
            image = _image
            width, height = image.size
            # 创建新的BytesIO对象保存图片数据
            image_io = BytesIO()
            image.save(image_io, format=image.format or 'JPEG')
            image_io.seek(0)  # 重置指针到开始位置
            
            # 获取图片的名称和类型
            file_extension = image.format.lower() if image.format else 'jpg'
            timestamp = str(int(round(time.time() * 1000)))
            file_name = f"image_{timestamp}.{file_extension}"

        return file_name, file_extension, image_io, width, height
    except:
        print('read image info failed. ')
        traceback.print_exc()
        return None, None, None, None, None
    finally:
        # 只有当image不是原始输入参数时才关闭
        if image and image != _image:
            image.close()

