# SIGLENT 固件包只读核查

范围为 SDG1000X 系列的 1.01.01.33R8 和 SDS800X HD 系列的 1.1.6.5，分别对应本项目的 SDG1032X 和 SDS824X HD。两个 ZIP 各含一份升级说明 PDF 和一个 ADS 文件。可以从说明书核对菜单、部分按键行为和版本差异。此次未从 ADS 中识别出可直接复用的屏幕资源或源代码，未执行固件、连接设备或修改包内数据。

## 可以核实的操作

[SDG1000X 官方修订历史及升级说明](https://siglentna.com/wp-content/uploads/dlm_uploads/2024/04/SDG1000X-Firmware-Revise-History-Update-Instructions.pdf)第 4 页将 ADS 定义为仪器文件浏览器选取的升级文件。前两页列出了以下变化。

| 版本 | 与前面板有关的证据 |
| --- | --- |
| 1.01.01.30R1 | 线性扫频增加先升后降，谐波上限提高至 16。长按 Amplitude 可以在保持幅度不变的情况下切换单位。屏幕增加时钟源图标、Arb 波形名称和存储空间信息，增加 Normal 配色及 User 开机选项。 |
| 1.01.01.33R1 | TrueArb 支持 2 至 16 kpts，优化内置任意波选择界面。外部时钟丢失时显示状态图标，不会自动切回内部时钟。 |
| 1.01.01.33R8，2024-01-17 | 长按 Store/Recall 保存屏幕截图。修正斜坡输出幅度、小幅度 FM、调制同步输出和外部时钟问题。修订说明未给出校正系数。 |

[SDG1000X 用户手册 EN01J](https://siglentna.com/wp-content/uploads/dlm_uploads/2025/09/SDG1000X_UserManual_EN01J.pdf)第 1、2 章可核对面板布局和菜单。修订历史没有提供长按阈值或各页面的像素坐标。模拟器实际覆盖范围见 [SDG1032X 操作说明](SDG1032X.md)。

[SDS800X HD 官方修订历史](https://siglentna.com/wp-content/uploads/dlm_uploads/2025/04/SDS800X-HD-Firmware-Revise-History-and-Update-Instructions.pdf)第 1–2 页可核对以下变化。

| 版本 | 与显示、采集有关的证据 |
| --- | --- |
| 1.1.3.3、1.1.3.8 | 修复多点触摸和重启后探头系数恢复问题，统一 On/Off 大小写。 |
| 1.1.6.2 | 新增 XY 分屏、可移动通道标签、滚动停止后解码和测量统计结果保存。FFT 增加 Blackman-Harris、Gaussian 窗。横轴长标签可上下交错，去除多余零位并使用 µ 字符。 |
| 1.1.6.5，2025-03-28 | 修复采集进度条在 1 ms/div 提前出现的问题，记录中的原行为是 100 ms/div 显示。去掉带宽限制警告，修复部分对数 FFT 轴标签。 |

[SDS800X HD 系列用户手册 EN01A](https://siglentna.com/wp-content/uploads/dlm_uploads/2024/02/SDS800X_HD_UserManual_EN01A.pdf)的初版菜单与后续修订需按版本区分。该手册中 SLA1016 探头升级小节也提到 ADS 文件，这段描述只适用于探头。上述公开资料和两份随包说明均未提供 ADS 字段表、资源索引或绘图程序。版本表只描述厂商记录的功能，不代表模拟器已逐项复现。

## 样本指纹

哈希针对本次收到的 ZIP 原始字节和解压后的各文件字节。表中 PDF 为对应 ZIP 中唯一的说明文件。表中哈希可用于比对本地副本，未进行厂商签名验证。

| 对象 | 字节数 | SHA-256 |
| --- | ---: | --- |
| `SDG1000X_P33R8_EN.zip` | 14290226 | `26eaaf06f5fa5da3c46466b4614c0cb38aecc6620e94349578eb4993029b67d9` |
| SDG 修订历史 PDF | 190451 | `04d50a4d0f51da5e89ed675396345ec52fca7e0d0162cd7d97eec07005efebc4` |
| `SDG1000X_P33R8.ADS` | 14209539 | `7d4a4327ae196f42c042c067345c38c588c96334a36e628d255133d1bc069244` |
| `SDS800X_HD_V1.1.6.5_EN.zip` | 72399292 | `37c11aff5d78af1bb74685da976c79d135d9fb704f2e5911690c9cb7a311c649` |
| SDS 修订历史 PDF | 353984 | `52f0ce190b4e2f238be07ab8687516ad3f49e4acc45ad01c89f800cb0f7ee8ef` |
| `SDS800X-HD_1.1.6.5.ADS` | 72471302 | `408c98a309436a2b93da5b1bf7f0200a24eb8503cb323c4f94a0f8d014e9c972` |

## ADS 字节与资源检查

两个文件前 16 字节不同。以零为起点，前部区间 `[16,112)` 共 96 字节完全相同，距末尾的 `[-56,-8)` 共 48 字节也完全相同，两个区间各自紧邻的前后字节不同。相同序列说明两个样本有共同的字节模式，尚不足以标记字段用途或文件边界。

| 文件 | 起始 16 字节 | 全文件熵 | 完整块数 | 块熵最小值 | 块熵最大值 |
| --- | --- | ---: | ---: | ---: | ---: |
| SDG | `b8 c0 dc 01 f5 16 af 9d 78 ee d5 6f 3f 71 29 40` | 7.997809 | 216 | 7.388790 | 7.997180 |
| SDS | `ae ed 3d 02 d1 82 10 d4 59 e1 ca 3b 17 6b ed fb` | 7.998887 | 1105 | 2.733845 | 7.997375 |

按字节频率计算香农熵，单位 bit/byte。分块从文件起点开始，每块 65536 字节，最后不足一块的部分只计入全文件熵。两者最低块熵均出现在首块。整体高熵不能确定压缩、加密或任何具体封装算法。

- REA 7.0.0 的 `inspect-artifact` 对两个 ADS 都返回 `unsupported binary format`。Binwalk 2.3.3 默认只读扫描使用 411 个签名，均未返回候选区段。
- `file` 5.45 将 SDG 标作 DOS COM，将 SDS 标作 data。缺乏其他格式证据，无法据此推断处理器、系统或可执行文件类型。
- 下方脚本搜索了 17 个区分大小写的菜单词和型号，编码包括 ASCII、UTF-16LE 和 UTF-16BE。两份 ADS 均无命中。列出的图片、字体、压缩包及其他文件标记也无命中。该方法不能识别无文件头的像素阵列、自定义字库或经过编码的文本。

## 复核方法

在只含已核对名称的两个 ZIP 的临时目录中，以 Python 3.12 运行以下代码。脚本仅在内存中读取 ZIP 成员，直接打印检查结果。修订内容另用 Poppler 24.02.0 的 `pdftotext -layout` 核对。

```python
from collections import Counter
from hashlib import sha256
from math import log2
from pathlib import Path
from zipfile import ZipFile

def entropy(data):
    return -sum((n/len(data))*log2(n/len(data)) for n in Counter(data).values())

tokens = ('Acquiring Default Utility Frequency SDS800X Trigger Coupling SDS824X '
          'Waveforms Amplitude PowerOn Harmonic Burst Sweep SDG1000X Store Recall').split()
magic = [b'\x89PNG\r\n\x1a\n',b'GIF87a',b'GIF89a',b'JFIF\0',b'Exif\0\0',
         b'II*\0',b'MM\0*',b'wOFF',b'wOF2',b'OTTO',b'\x7fELF',b'PK\x03\x04',
         b'7z\xbc\xaf\x27\x1c', b'\xfd7zXZ\x00', b'SQLite format 3\x00']
samples = []
for name in ('SDG1000X_P33R8_EN.zip','SDS800X_HD_V1.1.6.5_EN.zip'):
    z = Path(name)
    print(name,z.stat().st_size,sha256(z.read_bytes()).hexdigest())
    with ZipFile(z) as arc:
        for f in arc.infolist():
            if f.is_dir():
                continue
            data = arc.read(f)
            print(f.filename,len(data),sha256(data).hexdigest(),f'{f.CRC:08x}',f.compress_type)
            if f.filename.endswith('.ADS'):
                samples.append(data)
    raw = samples[-1]
    print('head',raw[:64].hex(' '),'end',raw[-16:].hex(' '))
    w = 65536
    ent = [entropy(raw[i:i+w]) for i in range(0,len(raw)-w+1,w)]
    print(len(ent),len(raw)%w,entropy(raw),min(ent),max(ent),hex(w*ent.index(min(ent))))
    for key in magic:
        if key in raw:
            print('candidate',key,raw.index(key),raw.count(key))
    for enc in ('ascii','utf-16le','utf-16be'):
        print(enc,[t for t in tokens if t.encode(enc) in raw])
a,b = samples
print('identical bytes, offsets in first 64 bytes', [i for i in range(64) if a[i]==b[i]])
assert a[16:112] == b[16:112] and a[15] != b[15] and a[112] != b[112]
assert a[-56:-8] == b[-56:-8] and a[-57] != b[-57] and a[-8] != b[-8]
```
