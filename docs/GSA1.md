# GSA1 · Byte-Exact File Archives

[中文](#中文) · [CLI Reference](MICA-CLI.md) · [Architecture](ARCHITECTURE.md) · [Build](BUILD.md)

The **SPD2 CPU**, **[Apple silicon Metal](METAL.md#english)** and **[NVIDIA CUDA](CUDA.md)** backends (in `mica`, **Mica Viewer** on Windows, **Mica** on macOS, and `shpack`) all read and write the same byte-preserving `GSA1` archives. Select a backend with `--backend auto|cpu|metal|cuda` on `mica` (or `--metal` / `--cuda` / `--backend` on `shpack`). Existing `SHPACK1` archives continue to use their original reader. Mica 1.x releases cannot open `GSA1`.

```text
mica pack --jobs 5 --progress collection.gsa pictures
mica pack --backend cuda --fast --jobs 5 quick.gsa pictures
mica list --json collection.gsa
mica list collection.gsa
mica verify collection.gsa
mica unpack collection.gsa restored
mica unpack collection.gsa selected subfolder/photo.png
```

A single source directory contributes its contents. Multiple sources retain their own names. Packing skips `.DS_Store` files. Extraction preserves paths, empty directories, read-only attributes and complete file bytes, including nested archives. A selected member keeps its relative path. The destination must be new. The CLI stages writes on the target volume and publishes only after verification. It does not store timestamps, ACLs, alternate streams or extended attributes.

`--fast` changes the selection of records at pack time. It avoids speculative pixel work on small or already compact streams and requires the measured gain to cover more of the replay cost. With at least three workers, one ordered write may overlap device work and a bounded read-ahead. Metal uses fitted frames for selected dense images. The normal replay thresholds on Metal are 5% of raster bytes and 10% of IDAT bytes. Fast mode raises these to 8% and 16% for FLEVEL 3 streams. Both modes reopen the saved archive and check every member. No layer reference or tile dictionary points to a different image. A selected file can still share a batch with other files.

The host handles files, paths, batch scheduling, CPU ordinary Zstandard/store, and metadata. Original-file SHA-256 checks can run on the host or in batches on the GPU. Device kernels read legacy byte frames and handle profitable native image reconstruction. For eligible PNGs, device kernels also recover scanline bytes and record and replay the original DEFLATE decisions. The original file is stored when substitution cannot save space or a PNG feature is unsupported. A GPU failure aborts the operation. Listing reads metadata independently of the GPU.

## Working with limited device memory

CUDA budgets at most half the total GPU memory and three quarters of the free memory after driver initialization. Metal uses half the smaller of physical memory and the device’s recommended working set. Set `MICA_CUDA_MEMORY_MIB` or `MICA_METAL_MEMORY_MIB` to a positive integer to lower that limit for one process. The success line reports peak tracked device buffers and the effective limit in bytes. These counters exclude driver overhead, device initialization, other host allocations and unrelated processes.

| Effective budget | Prior GPU-byte writer batch (legacy) | New PNG batch, filtered rows |
|---:|---:|---:|
| 1,024 MiB | 16 MiB | 37 MiB |
| 1,536 MiB | 24 MiB | 58 MiB |
| 2,048 MiB | 32 MiB | 80 MiB |
| 2,432 MiB or more | 32 MiB | 96 MiB |

The writer may keep a larger image in ordinary CPU Zstd/store blocks. The reader still accepts the full on-disk limits. It can regroup complete PNG records into smaller GPU submissions and release raster scratch before replay. Each file retains its own SHA-256 check. With `--backend auto`, `SPD2 CPU` is selected only when no compatible GPU can be initialized; once a GPU device is active, if even a single record cannot fit within its budget, the operation reports an error and discards the temporary output rather than switching backends mid-stream.

## GSA1 byte layout

All integers are unsigned and little-endian. Fields are packed without padding. The archive starts with eight bytes `47 53 41 31 0D 0A 1A 0A`. Consecutive batch payloads follow, then an uncompressed index and a 48-byte trailer. The trailer holds the index length as a 64-bit integer, the 32 raw bytes of its SHA-256 digest and eight bytes `47 53 41 45 4E 44 31 0A`.

| Index field | Representation |
|---|---|
| Number of batches | uint32 |
| Each batch | Three uint32 fields for kind, original bytes and stored bytes, then the 32-byte SHA-256 of its stored payload |
| Number of entries | uint32 |
| Each entry | uint32 path length in bytes, UTF-8 path, uint32 kind, uint32 permissions, uint64 original size, 32-byte SHA-256 of the original file |

For portable names, avoid pairs such as `é.txt` (U+00E9) and `é.txt` (U+0065 U+0301). Linux and macOS normalize paths before and after case folding. Windows uses a case-insensitive ordinal comparison. An archive accepted on Windows can therefore fail the duplicate-path check on another platform.

Directory entries have kind 0, zero size and 32 zero digest bytes. File entries have kind 1. An empty file uses the SHA-256 of the empty string. Parents precede children. Names use forward slashes, are relative and have no empty, dot or parent component. Absolute paths, unsupported Windows components and duplicate names are rejected. Limits are 4,095 UTF-8 bytes per path, 255 bytes per component, 250,000 entries and a 96 MiB index.

Batch offsets in the archive and file offsets in the logical concatenation of originals are derived by independent 64-bit prefix sums. The physical payload must cover exactly the region between the signature and index. The sum of all original batch lengths must equal the sum of file sizes. Ordinary and PNG batches cover at most 32 MiB of original bytes; independent BMP1 batches cover at most 96 MiB. Kind 0 contains a legacy GSC1 GPU byte frame and may span arbitrary file boundaries. New ordinary writers use CPU kinds 5/6. Kind 1 contains a GPB1 batch of complete files. Kind 2 contains exactly one whole-file BMP1 recipe, described below. Older GSA1 readers reject the new batch kind; readers supporting kind 2 continue to read kind 0 and 1. Ordinary batches have no per-member compressed boundary, so their reported per-file stored sizes are proportional shares. The packed total includes the archive index and trailer.

## GPB1 · exact PNG reconstruction

A GPB1 batch contains at most 512 whole files. The sum of the filtered rows for transformed members is bounded by 96 MiB. The batch starts with four ASCII bytes `GPB1`, a uint32 member count, one uint32 descriptor for each member and the member records in order. A zero descriptor means exactly the original file length from the archive index. A positive descriptor gives the following record length, including both length fields.

| Field | Representation |
|---|---|
| PNG shell length | uint32 |
| Replay recipe length | uint32 |
| PNG shell | Original file with only the data portions of IDAT chunks removed |
| Replay recipe | Device-produced description of the original DEFLATE stream |
| Raster frame | Remaining bytes in the record, encoded as GSC1 |

A transformed record, including its four-byte descriptor, must be strictly smaller than the input. The complete batch must save space after accounting for the directory. Chunk boundaries can split any part of the [PNG zlib stream](https://www.w3.org/TR/png-3/#10Compression). The shell preserves each original chunk length, type, CRC, metadata and ordering. Packed low-depth rows retain their unused bits. During restoration the decoder regenerates the exact concatenated IDAT bytes, then distributes them into the original holes. The CLI validates the restored file's full SHA-256. These checks detect corruption and do not authenticate an archive's publisher.

## BMP1 · exact BMP reconstruction

Kind 2 stores a complete [GSC1BMP1 source record](GSC1-SOURCE.md#bmp1-exact-original-bmp-experimental)
as its payload. The standalone and archive formats therefore share the same
native GPU image frame and source reconstruction, including reserved file/DIB
fields, orientation, BGR/BGRX bytes, nonzero row alignment, the gap before the
raster and trailing bytes. The original BMP length and SHA-256 in the nested
header must match the archive member index; the archived batch SHA-256 and
restored original SHA-256 are both checked. A single whole BMP can form one
kind-2 batch up to 96 MiB (writer admission also bounded by the device budget).
The normal method-3 record must save space. For over-32-MiB candidates that
fail the trial or run out of device allocation budget, method 0 stores the
exact original in the same BMP1 envelope and is reported as store-BMP, not
GSC1-BMP. This avoids writing an oversized ordinary kind-0 frame. Large
packets disable host read/write overlap at their boundaries. Unsupported
BMPs, sources above the BMP admission limit, and small unprofitable recipes
use ordinary kind-0 byte frames and are labelled GSC1.
Specialized selection requires the full BMP1 payload to be smaller than the
original; it does not trial against a second ordinary encoding. Each selected
recipe is an independent whole-file batch, so the batch count can increase
relative to the old shared ordinary byte stream, including for small profitable
BMPs.

The archive keeps the .gsa extension. Existing GSA1 kind-0/1 data remains
unchanged and older readers reject kind 2 rather than silently rebuilding a
different original. File-internal metadata is preserved byte-for-byte, not
external filesystem timestamps, ACLs, extended attributes or alternate streams.

## 中文

`GSA1` 是 SPD2 CPU、Metal 与 CUDA 互通的逐字节归档格式。在统一命令行中直接使用 `mica pack out.gsa ...`（支持 `--backend auto|cpu|metal|cuda`），也可在桌面端创建，或通过兼容命令 `shpack pack --metal` / `--cuda` / `--backend` 创建。读取命令按文件签名自动识别，旧 `SHPACK1` 继续沿用原有读写路径。1.x 旧版本无法读取 `GSA1`。单一目录收录目录内容，多来源保留各自名称。新建包跳过各级 `.DS_Store` 文件。解包保留原路径、空目录、只读属性和全部文件字节。按条目解包仍保留相对路径。输出位置必须尚不存在。

`--fast` 只改变打包时选择哪些记录。CUDA 快速档要求节省量至少达到像素字节的 5% 和原 IDAT 字节的 10%。Metal 会在部分较大的 PNG 上试用现有的拟合帧。通常也要求节省量达到像素字节的 5% 和 IDAT 的 10%。对于需要更长匹配搜索的 FLEVEL 3 输入，快速档将两个门槛提升到 8% 和 16%。至少 3 个作业时，按序写出可与预读和 GPU 工作重叠。两档均重开归档逐文件复验，用同一阅读器解包。GSA1 不建立跨图层或图块字典依赖。提取单个文件仍可能需要读取共享批次。

Windows 使用 CompareStringOrdinal 忽略大小写比较路径，Linux 和 macOS 还会在大小写折叠前后执行 Unicode 规范化。仅规范化形式不同的两个名称可能在 Windows 上通过检查，在其他平台被判为重复路径。

普通批次和 PNG 批次最多容纳 32 MiB 原始数据，独立 BMP1 批次上限为 96 MiB。普通文件可跨批，实际偏移按 64 位累加。主机读取文件、调度任务并维护索引。原件 SHA-256 可由主机计算，也可交给 GPU 批量计算。设备负责 GSC1 压缩和解压。GPB1 图像批最多 512 张，重建候选的滤波行合计不超过 96 MiB。GPU 还原原始行和 DEFLATE 配方，保留低位深图像的填充位。壳数据保留原分块、长度、顺序、CRC 和元数据。仅在记录与整批严格缩小时才替换原件。无法适配的 PNG 可直接保留原文件。设备故障会使操作失败。

`info` 和 `list` 可直接读索引。普通批的逐文件存储量为比例分摊，整档大小含索引和页尾。打包后重新打开暂存归档并逐文件校验，解压也仅在所选条目全部通过校验后才发布。校验用于发现数据损坏，无法证明发布者身份。

CUDA 取总显存的一半与初始化后空闲显存的四分之三中较小者。Metal 取物理内存与设备建议工作集两者较小值的一半。环境变量 `MICA_CUDA_MEMORY_MIB` 或 `MICA_METAL_MEMORY_MIB` 可用正整数进一步调低预算。命令完成时显示本次设备缓冲分配峰值与有效预算，单位为字节，不含驱动、上下文、其他主机分配或其他进程。新建归档按上表缩小批次，单张超限图片可分成多个普通 GPU 字节帧。读取大显存机器生成的包时，解码器仍接受完整格式上限，按整张图片分组提交并按需释放中间缓冲。`--backend auto` 仅在无可用 GPU 时回退至 `SPD2 CPU`；若已启用 GPU 但单项记录仍超出显存预算，会明确报错并清理暂存输出，不在任务中途静默切换后端。


## IMG1/JER1 · exact baseline JPEG (CPU)

Kind 3 stores one complete [GSC1IMG1 method-4 record](GSC1-SOURCE.md#img1--common-image-originals-and-explicit-cpu-jpeg)
for a JPEG whose legacy CPU JER1 entropy replay is profitable after the
envelope overhead. A record covers one complete source within the ordinary
32 MiB batch cap and current writer budget. Header, batch, and restored
original checksums/digests are independently verified, including all
original source bytes. Listed as JER1-CPU, this explicitly is not GPU
image compression. The default and --fast presets deliberately skip CPU JPEG replay trials
and directly STORE recognized compressed JPEG originals, prioritizing mixed GPU throughput.
Use --cpu-jpeg for explicit CPU deep compression (cannot combine with
--fast); unsupported or unprofitable JPEG trials directly STORE the original. Older kind-3 archives remain readable without the opt-in flag. Other common images and arbitrary documents
use ordinary CPU Zstd/store GSA records unless an independent
PNG/BMP GPU recipe is selected. File names and directory structure are
preserved, even with duplicate stems and distinct extensions.

Earlier GSA readers reject the new kind 3; kind 0/1/2 records remain
unchanged. CPU JER1 native GPU migration and specialized recipes for the
remaining formats are separate future work. No GPU speedup is claimed.


### Independent CPU/GPU scheduling

In opt-in CPU JPEG archives and when unpacking/verifying existing kind-3
records, JPEG source replay runs on bounded CPU workers, never the device
owner thread. The ordered writer commits packets in index order, but the
single GPU owner may submit later ready GPU batches while a CPU JPEG is
pending. A failed JPEG trial returns ordinary bytes to the GPU owner;
workers never call a GPU kernel. For mixed jobs, a persistent host pool reads/prehashes GPU input in a distinct
preparation slot (when jobs>=4), and an independent ordered writer verifies
originals and writes results when jobs>=3. The GPU owner still executes necessary
codec-specific host/device API work, including bounded parser and kernel readback.
The queue reserves at most a quarter of
the detected host budget (maximum 256 MiB) in estimated in-flight bytes,
and at most jobs+1 packets. Individually oversized packets run alone.
This is a host packet reservation, not a process RSS or GPU-memory
measurement. Pure-GPU archives retain the prior bounded read-ahead/write
pipeline. With --jobs 1 the mixed path has no concurrent CPU/GPU work.
In opt-in mixed archives independent JPEG batches are interleaved with
natural PNG/BMP groups rather than collecting CPU work at the end.

Set MICA_MIXED_STATS=1 to report cpu/gpu task counts, gpu_while_cpu_pending
(device submission started with an unresolved CPU future), peak reservations,
prep/writer tasks and unresolved prep/writer overlap counters, and waits. This is a scheduling counter, not a measured kernel overlap or
guaranteed speedup; all-JPEG workloads have no GPU image work to overlap.

```
shpack pack --cuda --cpu-jpeg --jobs 5 deep.gsa mixed
shpack pack --metal --jobs 5 throughput.gsa mixed
```


## CPU ordinary archives (kind 5 / kind 6)

New ordinary files default to independent CPU Zstandard blocks (kind 5) or
exact CPU STORE blocks (kind 6). Kind 0 remains a reader-only legacy GPU
byte frame. Ordinary blocks cover at most 32 MiB of source bytes and may
span files or split a large file. Host memory admission is separate from the
GPU budget. Independent CPU workers read each slice at its explicit offset,
verify the source length and modification time, and compress it; the ordered
writer computes each original file SHA-256 over those exact source slices.
Zstd level 3 (fast: level 1) is chosen only for a gain of at least 1% and
64 bytes; otherwise the bytes are stored. Recognizable compressed media and
archives (JPEG/WebP/GIF/AVIF/HEIC/HEIF/JXL, ZIP/GZIP/Zstd/XZ/7Z/RAR/bzip2,
MP4/MOV and common compressed audio signatures) use STORE immediately,
without a full-file probe or a GPU submission. PNG/BMP native recipes
retain priority when admitted; unprofitable PNGs revert to CPU STORE and
small BMPs to CPU Zstd/store. File extensions alone never classify a source
as already compressed.

Kind 5 payload is one complete Zstd frame with declared content size equal
to the batch raw size, and stored size strictly smaller. The reader verifies
the exact frame boundary, original length, and bounded Zstd decode window.
Kind 6 payload is exactly the original batch bytes; stored equals raw.
Outer payload SHA and per-file original SHA remain mandatory. Older GSA
readers reject kinds 5/6, while the new reader still accepts kinds 0–4.
Listing uses CPU-ZSTD, CPU-STORE or CPU-ZSTD+STORE for files spanning
different CPU block choices.

A pure document/media archive does not construct a GPU context, and selected
CPU-only extraction from a mixed archive also requires no device allocation.
The CPU worker queue, device owner and ordered writer use the same bounded
mixed preparation architecture. CPU and GPU tasks are not charged twice;
any in-flight output remains charged through publication. Failed GPU
recipe trials return to CPU workers for fallback, not to the GPU owner.


### Kind 4 · native TIFF GPU reconstruction

Kind 4 contains one complete [GSC1TIF1 method-5 record](GSC1-SOURCE.md#tif1--exact-classic-tiff-gpu-reconstruction).
The TIFF wire bound remains 32 MiB, but its independent image admission
uses a conservative budget/12 device allowance instead of the ordinary
legacy byte-frame budget/64. The original length/SHA-256 must agree with
the archive index; the record must save bytes after the envelope. Listing
reports GSC1-TIFF. TIFF CPU producer parses bounded IFDs, reuses original
SHA from reading, and prepares the metadata shell; the native GPU owner
gathers, encodes, decodes and scatters raw raster strips, and the ordered
CPU sink assembles the frame or validates reconstructed TIFF structure/SHA.
Compressed TIFFs identified by the bounded IFD hint are stored directly.
Unsupported layouts otherwise use CPU STORE; an eligible uncompressed
TIFF with no GPU gain or insufficient device allocation uses CPU Zstd /
STORE fallback according to the ordinary savings policy. A rejected TIFF
source layout does not trigger device initialization when no other
native image needs it. This is not GPU processing of TIFF LZW/Deflate/
PackBits, BigTIFF, tiled/planar/multi-page, or 16-bit images.
