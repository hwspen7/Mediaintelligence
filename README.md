# duplicate_image_detection

## 介绍
检测重复图片，识别相似图片，并进行图片分类。

最近在整理照片，由于照片的量太多了，并且有很多类似的照片，我希望能够将这一堆照片中的重复图片清理掉，同时将类似的，或者比较相近的照片放到一起。
比如，在同一个场景，或者穿着同一套衣服的照片，希望能够集中整理。

然而，我的台式机上并没有一张很好的显卡，显然跑不了VL模型，我想大多数人的电脑上，应该都没有能够跑动VL模型的显卡。

好在，我只要简单的做一些图片的相似度检测。

在本项目中，我用到了一些CNN模型，这些模型比较小，可以在常规的CPU上进行推理，效率也很快，我使用的模型是`mobilenet_v3_large`，处理700张10m以上的照片，大概10分钟内完成。

## 使用

本项目提供了一个基于 tkinter 的图形界面（`ui.py`，无需额外依赖），也支持纯命令行方式运行。没有封装的执行文件，只有一些脚本，配合python环境运行。如果你对执行文件编译比较在行，也欢迎将我的代码编译成可执行文件。

本项目是一个业余项目，如果存在bug，或者有一些好的点子，可以给我提issue，有时间的话，会更新。也欢迎共创。

## 快速开始
配置好环境后，有两种运行方式。
1. 安装python环境
自行下载python，我用的是python-3.12。或者使用conda安装虚拟环境。
2. 安装依赖
```shell
git clone https://github.com/jeffRao/duplicate_image_detection
cd duplicate_image_detection
pip install -r requirements.txt
```
3. 执行脚本
- 图形界面方式（推荐）
```shell
python ui.py
```
在界面中选择输入/输出目录、处理模式（复制/移动）等参数，点击「开始检测」即可。判重阈值（图片重复/相似、视频重复/复核下限）也在界面上直接填写。界面会实时显示四个阶段的进度（特征提取、图片相似度检测、视频检测、文件归档）、运行日志，并在完成后展示保留/去重数量与相似度记录文件路径。界面还提供三项节奏控制：「仅检测」只生成操作清单不动文件，「执行归档清单」在人工审查清单后单独完成归档，「停止」可随时优雅中断（详见下方「细节说明」）。
- 命令行方式执行
直接执行根目录下的`main.py`即可。
有两种方式执行，在开发环境，直接执行。执行时修改输入输出目录即可。
```shell
python main.py --input_dir=/path/to/input/dir --output_dir=/path/to/output/dir  // 默认复制图片到新目录
python main.py --input_dir=/path/to/input/dir --output_dir=/path/to/output/dir --process_type=move  // 移动图片到新目录，另支持 --zoom_size 参数指定压缩尺寸
python main.py --input_dir=/path/to/input/dir --output_dir=/path/to/output/dir --detect_only  // 只检测并生成操作清单 temp/operations.txt，不归档文件
python main.py --input_dir=/path/to/input/dir --output_dir=/path/to/output/dir --workers=5 --archive_workers=8  // 分别指定特征提取与文件归档的线程数
python main.py --input_dir=/path/to/input/dir --output_dir=/path/to/output/dir --repeat_threshold=0.85 --similar_threshold=0.7  // 指定图片判重/判相似阈值，视频则用 --video_contain_threshold / --video_suspect_threshold
python main.py --input_dir=/path/to/input/dir --output_dir=/path/to/output/dir --apply_plan  // 确认清单后，跳过检测直接执行归档
```

- 开发模式执行
如果你是在ide中运行项目，你可以修改`main.py`中的`if __name__ == '__main__':`下的代码，然后直接在ide中运行`main.py`文件。
例如：
```python
if __name__ == '__main__':
    main_process(input_path='/path/to/input/dir', output_path='/path/to/output/dir', oper_type='move')
```

## 细节说明
- `process_type`支持移动和复制两种格式，默认是复制。如果想保留原始文件，可以使用复制模式，否则可以使用移动模式。
- 项目执行后，会在`output_dir`目录下按介质分别生成`images`与`videos`两个目录（无论本次输入是否同时包含两类，布局固定）：每个介质目录下再按处理结果分为`processed`、`remove`、`other`三个子目录：`processed`里面是保留的文件，`remove`里面是重复剔除的文件，`other`里面是非对应介质的文件及特征提取失败的文件；相似度明细记录在`temp/similarity.txt`（图片）与`temp/video_similarity.txt`（视频）中。
- 文件读取时，按照图片的创建时间排序的。
- 图片名称是按照一定的规则设置的，相似的图片会放在相近的位置。
- 图片特征提取支持 `convnext`，`mobilenet`，`squeezenet` 共5种模型，工程中提供了`mobilenet_v3_large`和`mobilenet_v3_small`两个权重文件，模型按需懒加载。
  如果需要使用其他模型，请自行下载。
  [ConvNeXt](https://github.com/facebookresearch/ConvNeXt)
  [squeezenet](https://github.com/forresti/SqueezeNet)
- 如果需要修改使用的模型，则调整`image_process`下面的如下代码参数。
  ```python
  # 将第二个参数调整为其他值，具体的，可以参照constant中的变量枚举
  vectors_list = cnn_encoding_batch(gray_images, constant.MOBILENET_LARGE_MODEL)
  ```
- 特征提取采用批量推理（`torch.stack` 一次前向处理多张图），批量大小由`constant.CNN_BATCH_SIZE`控制，默认8。
- 特征提取支持多线程：图片预处理（读取/压缩/灰度化）与视频指纹提取（解码/MD5）由工作线程并行执行，CNN 推理保持批量且全局串行。线程数可在界面「提取线程数」中设置，或命令行传 `--workers`，默认 5。
- 检测与归档拆分为两个阶段：检测阶段只计算相似度并记录文件操作清单，不做磁盘操作，便于控制节奏与中途终止；归档阶段再用多线程并行执行移动/复制。视频粗筛阶段的一对多包含性比对、疑点复核的双路重新解码也均为多线程并行。
- 归档线程数与提取线程数独立配置：归档只做文件移动/复制，是纯 IO 开销且每条操作互不依赖，默认比提取线程数高（8）。可在界面「归档线程数」中设置，或命令行传 `--archive_workers`；机械硬盘上过高的并行度可能因随机寻道反而降速，建议调低，设为 1 则退化为串行执行。
- 操作清单会落盘到`temp/operations.txt`，每行格式为`操作类型 | 源路径 | 目标路径`（操作类型为`copy`或`move`，已是最终类型）。清单可人工审查、按需删行，再用界面的「执行归档清单」或命令行`--apply_plan`执行。归档阶段的每条操作相互独立（“赢家通吃”替换在规划期就直接改写为把败家归档到`remove`，不产生有依赖的搬运），因此可安全全速并行。
- 任务可随时优雅停止：界面「停止」按钮会置位中断标志，特征提取与检测阶段不再处理剩余文件，归档阶段不再开始新的文件操作（已开始的会执行完）；检测阶段被停止时仍会写出已产出的清单，但不执行归档。
- 图片相似度计算使用的是余弦相似度，默认重复阈值 0.9、相似阈值 0.75；视频默认重复阈值（包含性得分）0.85、疑点复核下限 0.70。四个阈值都可在界面的「图片阈值」「视频阈值」中逐次指定，或命令行传 `--repeat_threshold` / `--similar_threshold` / `--video_contain_threshold` / `--video_suspect_threshold`；留空则沿用`constant.py`中的默认值。
- 阈值存在次序约束：判定链是“先比重复阈值、再比相似阈值”，因此相似阈值大于重复阈值时相似分支永远不可达，视频复核下限大于视频重复阈值时疑点复核永远不会触发；界面会在启动前校验并拦下这两种配置。

## 视频重复检测
除图片外，项目还支持视频重复检测（默认开启，可用 `--detect_video=false` 或界面勾选框关闭），判定流程为三级：
1. **MD5 快判**：文件字节完全一致直接判重，无需解码；
2. **粗筛**：按每 5 秒 1 帧（8~24 帧）抽帧，每帧生成 8 个变体（4 种翻转 x 全幅/中心裁剪），用 mobilenet 提取特征后做时序包含性比对（帧序列全局最佳匹配均值 + 单调性校验）；
3. **疑点复核**：得分落在疑点区（默认 0.70~0.85，上下界均可在界面「视频阈值」中修改）的视频对，重新解码按每 1 秒 1 帧密集抽帧再比一次，避免抽样相位错开导致的漏检。
支持的场景（可叠加）：完全一致、时间裁剪、画面裁剪（中心区域）、画面翻转、色彩变换。取舍规则：保留时长长的，时长相同保留文件大的。无法判断时默认视为不同视频。视频判重阈值与复核下限可在界面或命令行逐次指定，其余抽样参数（抽帧间隔、帧数上下限、裁剪比例、单调性比例）见`constant.py`中`VIDEO_`前缀的常量，相似度明细记录在`temp/video_similarity.txt`。视频检测需要额外依赖`opencv-python`。
