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


# Estimate the number of dominant colors.
def count_colors(image_path, threshold=0.75):

    with Image.open(image_path).convert('RGB') as img_file:
        width, height = img_file.size
        # Limit the longest dimension to 500 pixels.
        if max(width, height) > 100:
            ratio = 100 / max(width, height)
            width = int(width * ratio)
            height = int(height * ratio)
        threshold_count = width * height * threshold
        img_file = img_file.resize((width, height), Image.LANCZOS)
        # Flatten image pixels into color vectors.
        data = np.array(img_file)

    counts = Counter()
    for row in data:
        for item in row:
            # Quantize color components to multiples of ten.
            color_key = ','.join(str(x - (x % 20)) for x in item)
            counts[color_key] += 1

    colors_count = 0
    # Sort colors by frequency in descending order.
    sorted_counter = sorted(counts.items(), key=lambda x: x[1], reverse=True)
    # Count the colors needed to reach the requested pixel coverage.
    point_count = 0
    for (key, value) in sorted_counter:
        colors_count += 1
        point_count += value
        if point_count > threshold_count:
            break
    return colors_count


# Read local image dimensions.
def get_local_image_size(image_path):
    with Image.open(image_path) as image:
        width, height = image.size
    if max(width, height) > 1000:
        ratio = 1000 / max(width, height)
        width = int(width * ratio)
        height = int(height * ratio)
    return width, height


# Read remote image dimensions.
def get_online_image_size(image_url):
    response = requests.get(image_url)
    with Image.open(response.content) as image:
        width, height = image.size
    return width, height


# Read local file size.
def get_local_image_file_size(image_path):
    """
    :param image_path: Image file path.
    :return: File size in bytes.
    """
    return os.path.getsize(image_path)


def compress_image(_img, resize_ratio: float = None, zoom_size: int = None):
    """
    :param _img: PIL image.
    :param resize_ratio: Resize ratio.
    :param zoom_size: Target image size.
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

        return _width, _height, _img

    resize_image = _img.resize((_width, _height), Image.LANCZOS)
    return _width, _height, resize_image


def read_image(_image):
    """
    :param _image:
    :return: Image name, extension, BytesIO object, width and height.
    """
    _image = _image.strip()
    image = None
    try:
        if _image.startswith('http'):
            response = requests.get(_image)

            file_name = os.path.basename(_image)

            file_extension = os.path.splitext(file_name)[1][1:]
            print('Image name: {}'.format(file_name))
            if response.status_code == 200:
                image_io = BytesIO(response.content)

                image = Image.open(image_io)
                width, height = image.size
                # Create an independent BytesIO buffer before closing the image.
                image_io = BytesIO()
                image.save(image_io, format=image.format or 'JPEG')
                image_io.seek(0)
            else:
                raise ValueError('get image content from url failed. url :　{}'.format(_image))
        elif os.path.isabs(_image) and os.path.exists(_image):
            # Local image.
            with open(_image, 'rb') as f:
                image_data = f.read()
            image_io = BytesIO(image_data)
            image = Image.open(image_io)
            width, height = image.size
            # Create an independent BytesIO buffer.
            image_io = BytesIO(image_data)
            

            file_name = os.path.basename(_image)

            file_extension = os.path.splitext(file_name)[1][1:]
        else:

            image = _image
            width, height = image.size
            # Encode the image into an independent buffer.
            image_io = BytesIO()
            image.save(image_io, format=image.format or 'JPEG')
            image_io.seek(0)
            

            file_extension = image.format.lower() if image.format else 'jpg'
            timestamp = str(int(round(time.time() * 1000)))
            file_name = f"image_{timestamp}.{file_extension}"

        return file_name, file_extension, image_io, width, height
    except:
        print('read image info failed. ')
        traceback.print_exc()
        return None, None, None, None, None
    finally:
        # Close only images created within this function.
        if image and image != _image:
            image.close()

