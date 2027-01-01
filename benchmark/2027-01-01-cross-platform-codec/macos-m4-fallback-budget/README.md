# Apple M4 total worker-budget follow-up

Measured exact C 7e22e2ca81caa354c8632d9d08c307265f115f5f plus isolated backend-availability and bounded-job patch, before SIMD/remaining cross-platform changes.

Same selected 13 PNGs and SHA manifest as [pre-change report](../macos-m4/README.md). One warm-up and one measured trial per profile, compared to previous three-trial medians; no other heavy builds during measurement. All source files reconstituted byte-for-byte and matched directory paths, all sizes unchanged. CPU four active-worker cap was previously exceeded by nested outer/inner pools. One-run follow-up can fluctuate; this is not a final integrated performance claim.

| Mode | Backend | Jobs | Preset | Pack s C→F1 | Unpack s C→F1 | Pack RSS MiB C→F1 | Unpack RSS MiB C→F1 | Bytes |
|---|---|---:|---|---:|---:|---:|---:|---:|
| gsa | metal | 4 | default | 0.354 → 0.411 | 0.137 → 0.159 | 86.3 → 86.4 | 61.1 → 61.2 | 7940379 |
| gsa | cpu | 1 | fast | 3.205 → 3.235 | 1.515 → 1.505 | 205.8 → 205.6 | 140.9 → 140.9 | 7722359 |
| gsa | cpu | 4 | fast | 1.937 → 2.389 | 0.867 → 1.084 | 206.3 → 205.8 | 141.2 → 140.9 | 7722359 |
| gsa | metal | 4 | fast | 0.167 → 0.190 | 0.064 → 0.071 | 64.1 → 64.1 | 46.1 → 46.1 | 11439546 |
| gsa | cpu | 1 | default | 3.315 → 3.347 | 1.525 → 1.546 | 205.7 → 205.6 | 140.9 → 140.8 | 7701964 |
| gsa | cpu | 4 | default | 1.988 → 2.450 | 0.889 → 1.095 | 206.5 → 205.6 | 141.4 → 140.8 | 7701964 |
| batch-exact | metal | 4 | default | 0.339 → 0.392 | 0.142 → 0.160 | 111.7 → 111.5 | 70.7 → 70.8 | 7938488 |
| batch-exact | cpu | 1 | fast | 2.949 → 2.958 | 1.408 → 1.436 | 221.1 → 221.1 | 152.0 → 152.0 | 7721242 |
| batch-exact | cpu | 4 | fast | 1.704 → 2.100 | 0.779 → 0.984 | 223.0 → 221.1 | 152.5 → 152.0 | 7721242 |
| batch-exact | metal | 4 | fast | 0.161 → 0.173 | 0.070 → 0.073 | 86.0 → 86.0 | 57.6 → 57.5 | 11438345 |
| batch-exact | cpu | 1 | default | 3.011 → 3.055 | 1.439 → 1.460 | 221.9 → 221.9 | 151.9 → 151.9 | 7700847 |
| batch-exact | cpu | 4 | default | 1.722 → 2.198 | 0.778 → 1.006 | 222.6 → 222.0 | 152.5 → 152.0 | 7700847 |

Peak RSS is maximum per corresponding subprocess from Darwin wait4; excludes parent and is not the full GPU unified-memory footprint. See baseline report for build flags, hardware and input manifest.

The CPU cap removes oversubscription at the cost of measured throughput; the two-worker inner/three-worker outer jobs=4 split is conservative and a later scheduling optimization opportunity.
