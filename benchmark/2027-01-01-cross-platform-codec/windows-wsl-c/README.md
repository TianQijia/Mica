# Mica · 7e22e2c · 验证证据

精确提交为 7e22e2ca81caa354c8632d9d08c307265f115f5f，父提交为 81e9dbf23bd279950ad8452a4f3d7edd6e23966a。所有计时和统一互读都使用前者未改动的生产代码。修补后的测试只在独立验证树执行。没有将修补后的通过结果算给原始提交。

## 阅读顺序

1. PERFORMANCE.md 记录测试口径、时间、内存、体积和散列。bench.csv 与 bench.json 是 50 条汇总，hot-by-image.csv 将像素结果细分到每张图片。
2. environment.json 说明系统、工具链、ABI、编译参数、各可执行文件 SHA-256、直接依赖及设备。Windows CPU 构建仍含第一代使用的 D3D11 及 DXGI 系统导入，没有 CUDA Toolkit、NVRTC 或 NVIDIA 驱动链接要求。没有卸载 Windows 驱动。Linux 用 WSL2 和同一块真实 RTX 5060 测试；另用 ld-linux --inhibit-cache 排除 WSL 驱动路径，未把它算作独立裸机或云端机器。
3. tests/ctest-summary.json 逐项列出原始与独立修补版本。原始 Windows CPU 28 通过、CUDA 44 通过，两组各 3 失败及 1 跳过。spd2_vectors 和 spd2_frames 缺少 windowsBudgetBytes 的链接依赖，另一个 windows_studio 测试发现两个旧 --devices 命令行为不一致。已单独构建未修改的 shc、shpack、mica-bench 做功能和性能验证。隔离的两项修补使 Windows CPU 31 通过、CUDA 47 通过，各只有缺少 AMD 硬件的 1 跳过。Linux WSL2 CPU 8/8，CUDA 27/27。
4. tests/*-backend-cases.json 列出显式参数、自动选择、nvidia 环境别名、不可用后端、错误参数和设备隐藏的实际请求与结果。实际选择取 devices JSON、像素帧模式、拟合计数及设备缓冲计数共同验证。无设备时测试自动转 CPU。模块参数错误应报错，不应静默重试其他后端。本次没有覆盖后续提交新增的 typed fallback。
5. interop-28.csv 和 canonical/read-*.json 为 7 个来源与 4 个本机读端组成的 28 组实读。共 392 个像素帧、616 个原件帧、56 次归档，覆盖像素模式 1 至 5，另有坏包、元数据和旧帧校验。每个输入包与读取时的 SHA-256 见 fixture-digests.json。包名只是标识，未包含样本包。
6. 跨系统互读包中的 5 份 ZIP、Office 或 gzip 合成文件因生成端写入的操作系统标记不同，原始容器散列跨平台不同，解开后的内部内容相同。比较时以各写入方原件为准。匹配性能组使用另一份完全相同的清单，见 matched13.tsv 和 mixed.manifest.tsv。

## 构建与计时约定

- Windows 使用 python -B scripts/build-windows.py --arch x64 --benchmark --test --jobs 8，CUDA 配置加 --cuda，编译并行数为 7。遇到测试目标链接阻塞后单独构建 cmake --build BUILD --target shc shpack mica-bench，并让其余可编译目标继续构建，保留原 CTest 的失败信息。
- Ubuntu 24.04.4 WSL2 使用 python3 -B scripts/build-linux.py --build-dir BUILD --test --benchmark --install-prefix STAGE -j 8。CUDA 配置加 --cuda --gpu-tests，复用相同版本的第三方源码，编译并行数为 7。
- 统一脚本采用 write 或 read，--bin BIN --backend cpu 或 cuda --jobs 4 --label READER --bundle FILE。Windows 和 WSL2 各有独立 CPU-only 与 CUDA 构建。写入方带 --legacy，并检查缺失的后端。未运行额外大样本。
- 热态在树外编译计时入口，直接链接原生产目标的相同静态库和设备资源。使用 shstudio::encodeStream 和 decodeStream 的 speed 路径，或显式 Codec(backend,jobs) 的 encodeImage 和 decodeImage。检查每个帧的 RGB/A、时间、散列和模式。热态 CSV 的 speed 行中 jobs=1 是探针占位参数，实际走独立的旧版线程策略，最多 8 个。CUDA 的 jobs 参数也不代表设备线程数。CPU 以线程上限 1 和 4 运行。
- 原件使用 shc pack gsc1 --backend NAME --jobs N [--fast] --batch INPUT OUT 与 shc unpack --backend NAME --jobs N --batch OUT NEW。归档使用 shpack pack --backend NAME --jobs N [--fast] FILE INPUT、shpack unpack --backend NAME --jobs N FILE NEW、shpack verify --backend NAME --jobs N FILE。分别运行 Windows 和 WSL2，所有计时串行，使用 1024 MiB 设备缓冲上限。没有运行全量 QOI。
- 设备峰值使用引擎分配计数，进程内存为工作集或 RSS 高水位。主机负载与 GPU 活跃度快照仅描述采样瞬间，包括上一次调用的可能影响。未清空系统缓存，未把这些小样本外推至所有图片或机器。

纯文本归档。SHA256SUMS.txt 覆盖除清单本身外的全部条目。

Repository import provenance: the exact native evidence ZIP SHA-256 was `e7ff911a0c01f677d43e15017b1eadf2a52a6c276589cc803ceb53660c7cadec`. Checked-in text is normalized to LF; `SHA256SUMS.txt` covers this repository representation. The source archive was independently verified before normalization. No image datasets, native executables, private Drive links or credentials are included.
The two referenced portable external benchmark probe sources (`hot.cpp`, `source_probe.cpp`) were separately received and verified from the same native evidence owner, exact ZIP SHA-256 `87ec00117e9837f28859da957fe07871f186163164238039d588fff53e3b7030`. They are included alongside the original measurements so the links remain reproducible.
