# 鸟鸣图鉴

浏览欧洲知更鸟和大山雀。首次打开时保持安静。点击「播放鸣叫」可试听当前鸟种，
点击底部鸟名会切换并试听。键盘 ← / → 切换，Enter / 空格播放或停止。
在 480×480 屏幕上，上半部分是照片，下方保留鸟名、播放控制、音节进度和鸟种选择。
播放期间，鸟喙和头部在六个姿态间按音节时序渐变，停顿时也有轻微的呼吸动作。

在仓库根目录运行以下命令，即可预览 480×480 的 PC 版。

```sh
bash tools/pc.sh guest guest/apps/birdsong
bash tools/pc.sh run --width 480 --height 480 --autostart build/pc-apps/birdsong/birdsong.pc.json
```

Orion 出厂应用卷预装 `riscv32-ilp32d` AOT 版本。也可以用
`python3 tools/micropixel package guest/apps/birdsong --profile release --aot-target riscv32-ilp32d`
单独生成 Bundle。PC RV32 模拟使用 `riscv32-ilp32f`，Xtensa 设备使用 `xtensa`。
鸣叫播放需要 Host 的 Audio 1.2 PCM 流能力，音量由系统控制。缺少 PCM 能力时仍可切换照片。

## 鸣叫合成

每次播放约 60 秒后自动停止。各鸟种从自己的音节曲线编排不同长短的鸣句，随鸣句变化音高、节奏、音量和停顿。
再次播放同一鸟种会重新编排。气压包络驱动受非线性阻尼约束的鸣管振荡，跟随音高的声道滤波器和轻微气声塑造音色。
Guest 实时合成单声道 PCM，按播放位置在相邻照片姿态间插值。Orion 的 48 kHz 输出使用 24 kHz 合成和 Host 的 2 倍重采样。
合成方法参考 esp32-perch 的音节与声道设计，以及 Laje 等人 2002 年的鸣管振荡器模型。
[esp32-perch](https://github.com/emwstudio/esp32-perch) · [Neuromuscular control of vocalizations in birdsong](https://doi.org/10.1103/PhysRevE.65.051921)

## 照片素材

`assets/` 中的照片由内置 ImageGen 生成。欧洲知更鸟位于清晨的蓝色云杉林，大山雀站在带嫩芽的橡木枝上。
每种鸟的六张 384×256 姿态照片分装在三张 JPEG 中，每张竖排两帧，另有一张应用封面。
进入应用或切换鸟种时，Orion Host 通过 MJDEC 将兼容的 JPEG 图集解码到 PSRAM。播放期间复用纹理，局部重绘头部区域。
