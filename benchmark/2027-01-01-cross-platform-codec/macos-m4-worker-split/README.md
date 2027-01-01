# Bounded CPU worker scheduling: Apple M4 comparison

Actual isolated F1 vs F2 built from C 7e22e2ca81caa354c8632d9d08c307265f115f5f; F1 typed setup and total worker cap; F2 only changes the even count bias in the outer/inner partition. Not an integrated final-release result. Apple M4 native arm64, 32 GiB, macOS 26.5.2, same Clang17 flags as [baseline](../macos-m4/README.md).

Same selected 13 PNGs, 13,280,833 input bytes, default preset, four total active workers (not all OS/library threads). One warmup and three measured rounds per plan and kind, alternated position. SHA-256 and path checks outside timing, built-in verification within pack; independent verify measured. All archive/frame SHA-256 identical between plans across three trials. Peak RSS from Darwin wait4 (max subprocess of three rounds). No full QOI run.

| Mode | Outer/inner | Pack median (s) | Unpack median (s) | Verify median (s) | Pack RSS (MiB) | Unpack RSS (MiB) | Output bytes |
|---|---|---:|---:|---:|---:|---:|---:|
| gsa | outer3-inner2 | 2.4598 | 1.1065 | 1.0991 | 205.64 | 140.83 | 7701964 |
| gsa | outer2-inner3 | 2.1979 | 0.9570 | 0.9510 | 205.48 | 140.84 | 7701964 |
| batch-exact | outer3-inner2 | 2.1800 | 1.0064 | 0.8210 | 222.02 | 151.95 | 7700847 |
| batch-exact | outer2-inner3 | 1.9066 | 0.8504 | 0.8314 | 222.19 | 151.95 | 7700847 |

F2 improves every measured corresponding pack/unpack trial: median GSA −10.6%/−13.5%; GSC exact batch −12.5%/−15.5%. RSS essentially unchanged. At jobs=4 the larger image-region share helps this PNG-heavy corpus; not a general claim for all jobs or workloads. Job 1/2 and odd job counts unchanged; even >=4 shifts one active worker from outer pipeline to image region tasks. Ordinary-only and GPU paths unchanged. Test-only scheduler policy invariants remain valid.
