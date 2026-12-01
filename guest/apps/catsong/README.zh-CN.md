# 猫声图鉴

大橘猫首次打开时保持安静。点击「喵叫」试听一声，点击「呼噜」开始连续呼噜。
「播放」重播选中的声音，「停止」立即停止。键盘 ← / → 切换并试听，Enter / 空格播放或停止。
喵叫时，猫咪嘴部按实际播放位置开合；呼噜时，声波图随吸气和呼气起伏。

在仓库根目录预览 480×480 PC 版。

```sh
bash tools/pc.sh guest guest/apps/catsong
bash tools/pc.sh run --width 480 --height 480 --autostart build/pc-apps/catsong/catsong.pc.json
```

使用 Orion 的 AOT 工具链生成独立应用 Bundle。

```sh
python3 tools/micropixel package guest/apps/catsong --profile release --aot-target riscv32-ilp32d
```

## 合成与图像

Guest 按 Host 混音率生成单声道 PCM，Orion 使用原生 48 kHz。声音由独立实现的声源和声道模型产生。
喵叫使用升降音高、圆唇滑音和一次性包络。呼噜使用约 27 Hz 的脉冲，呼气段响于吸气段。
声音需要 Audio PCM 流能力，设备音量由系统控制。

喵叫的声门脉冲参考 [Fant、Liljencrants 与 Lin 的 LF 模型](https://www.speech.kth.se/qpsr/1985/1985_26_4_001-013.pdf)，
响度包络以 [CatMeows 家猫录音](https://zenodo.org/records/4008297) 为调参参考。
声道使用 [Kelly–Lochbaum 波导](https://www.phon.ox.ac.uk/jcoleman/kelly-lochbaum.htm)。
呼噜脉冲参考 [Rosenberg 的抬升余弦声门流模型](https://www.fon.hum.uva.nl/david/ma_ssp/2007/rosenberg_JASA_1971.pdf)，
基频参考 [Herbst 等人的家猫声门研究](https://doi.org/10.1016/j.cub.2023.09.014)。

大橘猫主画面和张嘴帧由内置 ImageGen 生成。主画面参考用户提供的橘白猫，生成暖光家居中的正面近照。
张嘴帧沿用相同构图，只调整嘴部。资源包使用 480×320 主图和 96×80 嘴部局部图。
