import os
import threading
import traceback

import torch
from torchvision import models, transforms

import compatibility.configuration.constant as constant

# Select the first available GPU, or fall back to the CPU.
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

# Load model constructors on demand to reduce startup cost.
MODEL_BUILDERS = {constant.CONVNEXT_BASE_MODEL: models.convnext_base,
                  constant.CONVNEXT_LARGE_MODEL: models.convnext_large,
                  constant.MOBILENET_SMALL_MODEL: models.mobilenet_v3_small,
                  constant.MOBILENET_LARGE_MODEL: models.mobilenet_v3_large,
                  constant.SQUEEZENET_MODEL: models.squeezenet1_1}

# Cache loaded models.
model_cache = {}

# Serialize model loading and batched inference to avoid CPU thread contention.
_inference_lock = threading.Lock()


def get_model(model_name: str):
    """
    Load and cache only the requested model.
    :param model_name: Model identifier defined in constant.
    :return: Loaded model, or None if the weights are unavailable.
    """
    if model_name in model_cache:
        return model_cache[model_name]

    weight_file_path = MODEL_PATH_DICT.get(model_name)
    if weight_file_path is None:
        print('Unsupported model: {}'.format(model_name))
        return None
    weight_file = os.path.join(constant.get_model_path(), weight_file_path)
    if not os.path.exists(weight_file):
        print('Weights for {} were not found. Verify the download and model path ({}).'.format(model_name, weight_file_path))
        return None

    model = MODEL_BUILDERS[model_name]()
    model.eval()


    state_dict = torch.load(weight_file, weights_only=True)

    model.load_state_dict(state_dict)

    print('load {} model to {}'.format(model_name, device))
    model = model.to(device)
    model_cache[model_name] = model
    return model


def cnn_encoding_batch(images, model_name: str):
    """
    Extract image feature vectors in a single thread-safe, serialized batch.
    :param images: List of PIL images.
    :param model_name:
    :return: NumPy feature vectors in input order; None entries indicate failure.
    """
    if not images:
        return []
    with _inference_lock:
        model = get_model(model_name)
        if model is None:
            return [None] * len(images)

        try:
            # Preprocessing produces uniform 224 x 224 inputs.
            input_batch = torch.stack([preprocess(image) for image in images]).to(device)
            with torch.no_grad():
                output = model(input_batch)
            # Split the batch output into individual float32 feature vectors.
            return [feature for feature in output.detach().cpu().numpy()]
        except:
            traceback.print_exc()
            print('encoding image failed. ')
            return [None] * len(images)


def cnn_encoding(image, model_name: str):
    """
    :param image: PIL image.
    :param model_name:
    :return:
    """
    return cnn_encoding_batch([image], model_name)[0]
