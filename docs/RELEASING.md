# Releasing Mica · 发布 Mica

[Build](BUILD.md) · [Windows](WINDOWS.md) · [Linux](LINUX.md) · [Release history](../CHANGELOG.md) · [中文](#中文)

## English

### Prepare one revision

1. Set the suite version in [VERSION](../VERSION). Use `MAJOR.MINOR.PATCH` with an optional `-alpha.N`, `-beta.N` or `-rc.N` suffix. Add one bilingual `## vX.Y.Z` entry to [CHANGELOG.md](../CHANGELOG.md) covering compatibility, installation, signing and any migration. Review both READMEs, third-party notices and [provenance](PROVENANCE.md). Keep format versions and the decoder ABI independent.
2. Test the reviewed main commit on every platform. Use `make release` on Apple silicon and the Windows and Linux build instructions above. Validate each extracted package with no development libraries on the runtime path. Check `mica --version`, `shc --version` and `shpack --version` against VERSION. Open the packaged app, compare GUI and CLI archives made with the same preset, verify originals and cross-read previous releases. A hosted CPU run cannot establish GPU execution. Record the real device and any skipped coverage.
3. For a rehearsal, manually dispatch [Release Mica](../.github/workflows/release.yml) from the tested revision. This builds, tests and checks the downloads and stores a temporary `verified-release` artifact. The publishing job is skipped. Keep binaries, private samples and local paths out of Git.

### Downloads

| Platform | Assets |
| --- | --- |
| Apple silicon, macOS 26+ | `Mica-<version>-macOS-arm64.zip`, `Mica-CLI-<version>-macOS-arm64.zip`, `Mica-<version>-macOS-arm64.pkg` |
| Windows | `Mica-<version>-Windows-x86.zip`, `Mica-<version>-Windows-x64.zip`, `Mica-<version>-Windows-x64-CUDA.zip` |
| Linux x86-64 | `Mica-<version>-Linux-x64-CPU-CLI.tar.gz`, `Mica-<version>-Linux-x64-CUDA-CLI.tar.gz` |

The Mac application includes the same `mica` executable as the standalone CLI. Windows ZIPs carry the viewer, compatibility applications, three commands and matching decoder SDK. Linux packages are CLI-only. Windows programs and the PKG are unsigned. Mac executables are ad hoc signed without notarization.

### Publish and verify

Only a maintainer publishing an approved release should push its version tag. The tag must match VERSION and resolve to the tested tip of main. Resolve any difference before tagging. The workflow builds from that single commit, validates all eight downloads and assembles a sorted `SHA256SUMS.txt`. The publish job alone receives write permission. It checks both refs again and refuses to replace an existing release. Prerelease tags leave the stable release in place.

~~~sh
git switch main
git pull --ff-only origin main
git status --short
git log -1 --oneline
tag="v$(cat VERSION)"
git tag -a "$tag" -m "Mica $tag"
git push origin "refs/tags/$tag"
~~~

Download into a fresh directory and check the release notes, hashes, tools and links before announcing. Hashes protect download integrity. Publisher identity requires a trusted signature.

~~~sh
repo=TianQijia/Mica
tag="v$(cat VERSION)"
download="$(mktemp -d)"
gh release view "$tag" --repo "$repo"
gh release download "$tag" --repo "$repo" --dir "$download"
(
    cd "$download" || exit 1
    test "$(wc -l < SHA256SUMS.txt)" -eq 8 &&
        test "$(awk '{print $2}' SHA256SUMS.txt | sort -u | wc -l)" -eq 8 &&
        shasum -a 256 -c SHA256SUMS.txt
) || exit 1
ditto -x -k "$download"/Mica-CLI-*.zip "$download/unpacked"
"$download/unpacked/Mica-CLI/mica" --version
"$download/unpacked/Mica-CLI/shc" --version
"$download/unpacked/Mica-CLI/shpack" --version
~~~

On Windows, verify the same downloads in PowerShell, then extract each Windows ZIP into a separate folder. Run `mica.exe --version` and `mica.exe devices` and open Mica Viewer from each extracted directory.

~~~powershell
$tag = "v" + (Get-Content VERSION -Raw).Trim()
$download = New-Item -ItemType Directory -Path (Join-Path $env:TEMP ([guid]::NewGuid()))
gh release download $tag --repo TianQijia/Mica --dir $download.FullName
$lines = Get-Content -LiteralPath (Join-Path $download.FullName SHA256SUMS.txt)
if ($lines.Count -ne 8) { throw "Expected eight package checksums" }
$seen = @{}
foreach ($line in $lines) {
    if ($line -notmatch '^([a-f0-9]{64})  (Mica-[A-Za-z0-9.-]+\.(zip|pkg|tar[.]gz))$') { throw "Invalid manifest" }
    if ($seen.ContainsKey($Matches[2])) { throw "Duplicate package name" }
    $seen[$Matches[2]] = $true
    $package = Join-Path $download.FullName $Matches[2]
    if ((Get-FileHash -LiteralPath $package -Algorithm SHA256 -ErrorAction Stop).Hash -ne $Matches[1]) {
        throw "Checksum mismatch for $package"
    }
}
~~~

For a temporary runner or network failure, inspect the log and retry the failed job on the same tag. If publication was interrupted, first check the draft and published files. Keep published tags and downloads intact. Issue a new patch version for corrections.

## 中文

### 准备与预演

1. 新版应用、命令行和下载包统一读取根目录的 [VERSION](../VERSION)。在 [CHANGELOG.md](../CHANGELOG.md) 中添加唯一的本版中英文说明，列出格式兼容性、安装方式、签名状态和必要的迁移步骤。检查两版 README、依赖授权和来源。文件格式与解码器 ABI 版本独立管理。
2. 各平台在同一份经审核的主线提交上构建。Apple 芯片 Mac 使用 `make release`，Windows 和 Linux 见页首链接。展开下载包，检查三个命令的 `--version` 和可用后端。直接启动包内应用，用相同设置比较界面和命令行的归档，完整校验和解包，对照原件及旧档。记录真机型号和跳过的项目。
3. 在已测试的提交上手动运行 **Release Mica** 进行预演。流程只构建、测试、汇总并保存临时 `verified-release` 产物，跳过发布。不要把二进制、私人样本或本机路径提交到 Git。

### 发布与验收

只有获准发版的维护者才推送版本标签。标签必须与 VERSION 一致，并指向通过验收的 main 最新提交。发布前再次核对两个引用。上表列出八个下载包，附一份统一的 `SHA256SUMS.txt`。Mac 应用内的 `mica` 与独立 CLI 包一致。Windows 包含新版界面、兼容应用、三个命令和对应位宽的解码 SDK。Linux 仅提供命令行。Windows 程序和 PKG 未签名，Mac 程序使用本机临时签名，未经公证。

按上方示例下载到新目录，检查散列、说明和链接，在各平台启动下载包内程序。遇到临时故障先查日志，重试相同标签的失败任务。若上传中断，先检查草稿和已公开文件。保留历史标签和下载包，修正代码或包装时发布新修订版本。
