# Mica 全量 QOI 测试

Core Ultra 7 265 · Windows 11 x64 · 20 逻辑处理器 · 32 GiB · 平衡电源计划 · LLVM-MinGW Clang 23.1.8 Release -O3 -DNDEBUG · 同一组静态依赖。

- main `3027b8e14ac2b30a70f5f788d0d9f8c5cb7ab754`，shpack.exe SHA-256 `79c2a97bb1c4d13cc2db2230436c58f11899c5e70912ee1e00af6e5d36b391d7`
- pr `dcb133c68894fa841f724f418db93e6a46bab8ed`，shpack.exe SHA-256 `78534f5738d95b21f0ca388ee67fbf11b520f55c5241eaf13c046465fff3ac77`

QOI tar 1,147,070,464 B，SHA-256 `00166f555ca760e23647025e46d9b046e03cd2e22869d4ecb496edc527cd0d7d`。官方 stage 选中 2,843 PNG，共 1,128,850,607 B、1,278,278,638 像素。清单 SHA-256 `019c85dbd28af8dbb8294b0c001ce4f79ea67b94c0a20f2829a213355cf1254b`。

两版分别使用真实 CLI，依次运行，CPU，jobs 5，未绑核。官方 measure 计时含启动和 I/O，验证、校验文件树、info 及熵统计另计。峰值为 Windows PeakWorkingSetSize。每行均通过 2,843 项路径、大小及文件 SHA-256 校验。单次结果用于初步比较，未清缓存。Fast 有反序复测。按要求中止 Max。

|模式|版本|打包 s|解包 s|打包峰值 B|解包峰值 B|归档 B|节省 %|开始前整机 CPU %|
|---|---|---:|---:|---:|---:|---:|---:|---:|
|默认 Balanced|main|229.189|113.504|816467968|491597824|909865702|19.39893|11.9|
|默认 Balanced|pr|142.592|87.128|1128464384|444817408|908813022|19.49218|11.5|
|独立 SPD1|pr|129.168|79.093|741937152|328323072|901881681|20.10620|14.2|
|独立 SPD1|main|176.115|108.187|794382336|470167552|901881681|20.10620|10.4|
|独立 Balanced|main|179.724|108.962|809361408|471617536|906719139|19.67767|13.0|
|独立 Balanced|pr|131.354|75.768|752836608|296759296|904550043|19.86982|9.4|
|Fast|main|4.601|3.408|20484096|14934016|1121591383|0.64306|12.8|
|Fast|pr|4.474|1.510|25165824|20992000|1121591383|0.64306|14.3|
|Fast 复测|pr|3.005|1.359|24584192|20770816|1121591383|0.64306|11.1|
|Fast 复测|main|4.532|36.715|20086784|15568896|1121591383|0.64306|13.9|

两种 Balanced 均按实测选择编码器，两版归档不同。Fast 和固定 SPD1 各自的两版哈希一致。Fast 复测 main 解包 36.715 秒仅采到 7 次线程样本，异常原因未确定。

默认 Balanced 峰值上升可能与预读窗口从 5 扩大至 10 及原图、画布、Zstd 候选同时驻留有关。参见 main/src/archive/shpack.cpp 第 1012 行和 pr/src/archive/shpack.cpp 第 1151、1161、1198、1232、1252 行。独立模式满足条件时会提前释放画布。未进行堆分配跟踪，不能确定各项贡献。

## 相同 Balanced 归档与固定 SPD1 并发测试

同包测试使用 main 默认归档，逐文件核对。平均核数等于子进程用户态和内核态 CPU 秒数之和除以实际耗时。线程数包括等待线程，约每秒采样一次。

|场景|版本|jobs|阶段|耗时 s|CPU s|平均核数|峰值 B|线程最小/中位/最大|校验文件数|
|---|---|---:|---|---:|---:|---:|---:|---|---:|
|同包|main|5|unpack|109.106|394.172|3.613|494096384|2/6/14|2843|
|同包|pr|5|unpack|89.784|414.797|4.620|441335808|6/6/12|2843|
|SPD1|pr|1|pack|506.745|628.203|1.240|193191936|2/2/11|2843|
|SPD1|pr|1|unpack|354.895|398.703|1.123|344014848|1/1/9|2843|
|SPD1|pr|2|pack|264.260|631.250|2.389|317550592|3/3/12|2843|
|SPD1|pr|2|unpack|174.235|391.891|2.249|146194432|3/3/16|2843|
|SPD1|pr|4|pack|150.691|631.422|4.190|604770304|4/5/12|2843|
|SPD1|pr|4|unpack|88.138|389.047|4.414|279265280|5/6/12|2843|
|SPD1|pr|5|pack|128.187|639.484|4.989|738222080|4/7/15|2843|
|SPD1|pr|5|unpack|75.863|414.953|5.470|285233152|6/7/12|2843|

## 归档明细

### 默认 Balanced main  `--cpu`

- SHA-256 `8f024a34a5f4ee69f56ba319417553a1edc1eefeb678ca63a91c9e238bfe5b15`
- codec `{'DIC1': 182, 'FUS1': 44, 'TUR1': 612, 'SPD1': 382}`
- kind `{'zstd': 247, 'store': 1271, 'SHC-RGBA': 475, 'layers': 49, 'tiles': 54, 'SHC-FUS1': 44, 'alias': 2, 'SHC-TUR1': 610, 'SHC-SPD1': 91}`

### 默认 Balanced pr  `--cpu`

- SHA-256 `a30b2b56a65f27163b7103d600159a98dbb4ac99a003b487a8f6ec5aa82ce859`
- codec `{'DIC1': 182, 'TUR1': 629, 'FUS1': 19, 'SPD1': 391}`
- kind `{'zstd': 246, 'store': 1271, 'SHC-RGBA': 475, 'layers': 49, 'tiles': 54, 'SHC-TUR1': 627, 'alias': 2, 'SHC-FUS1': 19, 'SHC-SPD1': 100}`

### 独立 SPD1 pr  `--cpu --independent --codec speed`

- SHA-256 `38f20113a8f01158eaf2383fc6ef3d0acdf4218b2d0dce7ee14344a3ded156d3`
- codec `{'SPD1': 1314}`
- kind `{'zstd': 255, 'store': 1272, 'SHC-RGBA': 537, 'SHC-SPD1': 777, 'alias': 2}`

### 独立 SPD1 main  `--cpu --independent --codec speed`

- SHA-256 `38f20113a8f01158eaf2383fc6ef3d0acdf4218b2d0dce7ee14344a3ded156d3`
- codec `{'SPD1': 1314}`
- kind `{'zstd': 255, 'store': 1272, 'SHC-RGBA': 537, 'SHC-SPD1': 777, 'alias': 2}`

### 独立 Balanced main  `--cpu --independent`

- SHA-256 `1187306a80e88bd02b34035824c3b15c52d9aa24522623997cc23db5a586dd13`
- codec `{'DIC1': 856, 'TUR1': 117, 'SPD1': 342, 'FUS1': 1}`
- kind `{'zstd': 253, 'store': 1272, 'SHC-RGBA': 537, 'SHC-TUR1': 117, 'alias': 2, 'SHC-DIC1': 652, 'SHC-FUS1': 1, 'SHC-SPD1': 9}`

### 独立 Balanced pr  `--cpu --independent`

- SHA-256 `b2f1e50e030f78103fe3d28ad2b5e3f5e3df30a3db422c07d888f19ee3b3b43a`
- codec `{'DIC1': 882, 'TUR1': 292, 'FUS1': 2, 'SPD1': 140}`
- kind `{'zstd': 253, 'store': 1272, 'SHC-RGBA': 537, 'SHC-DIC1': 678, 'alias': 2, 'SHC-SPD1': 101}`

### Fast main  `--cpu --fast`

- SHA-256 `8561698b9a2d901750ac897f414f2585917b3871dd9b71c98186199c4adbeb00`
- codec `{}`
- kind `{'store': 2537, 'zstd': 304, 'alias': 2}`

### Fast pr  `--cpu --fast`

- SHA-256 `8561698b9a2d901750ac897f414f2585917b3871dd9b71c98186199c4adbeb00`
- codec `{}`
- kind `{'store': 2537, 'zstd': 304, 'alias': 2}`

### Fast 复测 pr  `--cpu --fast`

- SHA-256 `8561698b9a2d901750ac897f414f2585917b3871dd9b71c98186199c4adbeb00`
- codec `{}`
- kind `{'store': 2537, 'zstd': 304, 'alias': 2}`

### Fast 复测 main  `--cpu --fast`

- SHA-256 `8561698b9a2d901750ac897f414f2585917b3871dd9b71c98186199c4adbeb00`
- codec `{}`
- kind `{'store': 2537, 'zstd': 304, 'alias': 2}`

- spd1_1 SHA-256 `38f20113a8f01158eaf2383fc6ef3d0acdf4218b2d0dce7ee14344a3ded156d3`
- spd1_2 SHA-256 `38f20113a8f01158eaf2383fc6ef3d0acdf4218b2d0dce7ee14344a3ded156d3`
- spd1_4 SHA-256 `38f20113a8f01158eaf2383fc6ef3d0acdf4218b2d0dce7ee14344a3ded156d3`
- spd1_5 SHA-256 `38f20113a8f01158eaf2383fc6ef3d0acdf4218b2d0dce7ee14344a3ded156d3`