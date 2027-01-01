# Linux Debian 13 CPU worker split comparison / CPU 线程预算对比

Actual 13 selected original PNGs, 13,280,833 bytes, identical input manifest and restored byte hashes. F1 is exact third commit `9a5632bc182faef3f3e8b80c3197300a6cc70223`; F2 is that commit plus the one-line worker split candidate. GCC 14.2 Release and x86-64 SSE2 AUTO. Two sequential trials per version (not interleaved; shared VM load noisy), jobs4 total cap; GNU time records child peak RSS. No full QOI run, no GPU acceleration claimed.

| Work budget | Pack median (s) | Verify median (s) | Unpack median (s) | Pack max RSS (MB) | Unpack max RSS (MB) | Output bytes |
|---|---:|---:|---:|---:|---:|---:|
| F1 outer3 + inner2 | 9.778 | 4.400 | 5.127 | 152.08 | 129.27 | 7,701,964 |
| F2 outer2 + inner3 | 9.207 | 4.172 | 4.158 | 152.28 | 129.22 | 7,701,964 |

F2 observed lower median wall time and essentially unchanged memory. These two non-interleaved VM samples have large variance: the F1 pack trials were 8.178 and 11.377 s, F2 8.801 and 9.614 s. Do not interpret this as a statistically robust Linux speedup. Correctness and bounded total workers passed 12/12 actual Linux CTests. Compare with the stronger alternating three-round [Mac M4 F1/F2 comparison](../macos-m4-worker-split/README.md).

两种调度方案均保留四线程总预算，实际打包体积与还原原件哈希相同；Linux 两轮非交叉测试受云电脑负载波动影响较大，只能说明未观察到明确退化，不能断言统计显著加速。Mac 的交叉实验更可靠。

Both Linux CPU-only and Linux CUDA-linked/no-driver F2 candidates were rebuilt. Actual CTest passed 12/12 and 13/13 respectively. Both ELF distribution creation and extracted-package native `devices --backend cpu` capability checks passed (tarball checksums in this directory). The deliberately mislabeled attempt to package the CUDA build as CPU-only was rejected before any archive publication. Both binaries were independently checked with positive and negative expected capability flags. No physical CUDA execution is claimed for Debian. The exact F1 Ubuntu24.04 hosted workflow separately passed all seven writer/reader and CUDA-linked/no-driver jobs.

A subsequent focused correction affects reporting only: an initialized image codec retained from pack can be idle during readback of all CPU-STORE/ZSTD batches. The effective verification schedule has no nested worker reservation; the trace now reports pipeline_jobs=4, codec_jobs=1, job_budget=4. Legacy GSC byte-stream batches still use the codec reservation. The new tiny PNG (stored raw) + text regression proves the codec was initialized while packing, that readback remains ordinary-only, the four-worker cap is reported accurately, and the restored tree is exact. Both actual CPU-only and CUDA-linked/no-driver focused CLI regressions passed after the correction. Existing package hashes and the small timing comparison above were measured before this telemetry-only reporting change.
