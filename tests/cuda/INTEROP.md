# GSC1 and GSA1 hardware interchange vectors

Run `python3 -B tests/cuda/test_interop.py path/to/shc path/to/shpack` on Apple silicon or use the CUDA CTest target on Windows x64. The normal run generates synthetic inputs and round-trips both presets on the selected backend.

To check the actual exchanged packets offline, pass either or both original ZIPs after the CLI paths. The test checks the ZIP digest before reading any member. It compares straight RGB(A) samples to generated pixels and file bytes to the originals inside that ZIP. Keep these generated binaries outside Git.

```sh
python3 -B tests/cuda/test_interop.py build/bin/shc build/bin/shpack \
  build/metal-cli/interop/Mica-Metal-M4-GSC1-GSA1-interop.zip \
  build/metal-cli/interop/Mica-CUDA-RTX5060-GSC1-GSA1-interop.zip
```

| Hardware exchange | ZIP SHA-256 |
|---|---|
| Apple M4 | `89ffedaf333c544ec24fd5599a8100868d3a67ab5b75b4e61a9befa264c0f3ac` |
| RTX 5060 | `e111455996e6dadb1c110be7136d24268a24fe16217cd6cdf80778cf679e26cf` |

The CUDA files came from an RTX 5060 running [PR 15](https://github.com/TianQijia/Mica/tree/a52260e0ef32f60b0e92205a8bcfabc9f7c15fe9) on Windows x64, using a native sm_120 module. The Metal files came from an Apple M4 on macOS 26.5.2 during development of this port. The two machines encoded the same inputs independently and exchanged files. Each machine verified and unpacked all ten images and both archives from the other writer. Eight single-image packets were byte-identical. Both fitted images and both archives differed in encoded bytes. Selected files from the two ZIPs are listed below.

| File | Bytes | SHA-256 |
|---|---:|---|
| `CUDA gsa/default.gsa` | 165,264 | `710a2daf33e51ff24d9e08fa54a9d72e412400c42b771e890fc162e9f092b832` |
| `CUDA gsc/adaptive-default.gsc` | 7,150 | `cb32103daf7d0ecdba424346bdddf3807c46f505695396eecd9f187f2d94a866` |
| `Metal gsa/default.gsa` | 148,378 | `c34cf6a5229ea3f66e9e116a5a3c908e95999b342453bf9e4e6ab52276450de5` |
| `Metal gsc/adaptive-default.gsc` | 7,151 | `9e3d8ddbc0e060cda07c60cd15ae48a2d88b63c4220e0144c6d1a6daea10ffa2` |

The 129 × 128 RGBA frames use the same input from `raster()`, including 5,547 pixels with nonzero colour at alpha zero. They exercise two valid sets of fitted coefficients. Both readers must recover the same 66,048 bytes with SHA-256 `1fcb3de4c699eae59a69c8171f60cf0ca280d76d2799d30ad08116fe91a473c6`.

The default archives contain the same eight files and three directories. They exercise an ordinary byte batch, split and empty IDAT chunks, stored and dynamic DEFLATE blocks, Unicode paths, an empty file and an empty directory. One writer keeps a small PNG intact and the other replays it. The test compares the exact paths and the digests of the extracted originals against the source files.
