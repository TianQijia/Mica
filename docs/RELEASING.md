# Releasing Mica · 发布 Mica

[Build · 构建](BUILD.md) · [Windows](WINDOWS.md) · [History · 历史版本](../CHANGELOG.md) · [Actions](https://github.com/TianQijia/Mica/actions) · [中文](#中文)

## English

### Prepare a release

1. Choose a new suite version in [VERSION](../VERSION). Use `MAJOR.MINOR.PATCH` for incompatible changes, compatible features and compatible fixes respectively. Optional prereleases use `-alpha.1`, `-beta.1` or `-rc.1` with a positive sequence number. Document any file format change, minimum reader and migration. Component versions are independent. Update the affected app’s Info.plist, CLI version or decoder ABI only when that component changes.
2. Add one `## vX.Y.Z` section to [CHANGELOG.md](../CHANGELOG.md) with English and Chinese notes and versioned links. Include compatibility and signing status. Keep both READMEs pointed at `releases/latest` while a release is pending. Update install examples, [notices](../THIRD-PARTY.md) and [provenance](PROVENANCE.md) as needed. Check the rights and origin of new dependencies and weights.
3. Build the same clean revision on both platforms. On macOS run `make release`, which refuses to replace an existing `dist/<version>`. On a 64-bit Windows host follow [Windows setup](WINDOWS.md) and run `python scripts/build-windows.py --arch both --test --package` from the build environment. Check preview, extraction, GPU modes and memory limits on suitable hardware. For format changes, read files written by previous releases and compare SHC pixels and SHPACK bytes independently. See [architecture](ARCHITECTURE.md).
4. Review the diff and generated files. Keep binaries, credentials, private material and local paths out of Git. Merge into `main` and wait for both macOS and Windows jobs in **Test Mica** on the exact commit. Hosted runners may lack a GPU or an interactive desktop. Read the skip reports and cover those cases on real hardware.

### Publish and verify

Run the commands below from the tested commit with a clean working tree. The tag push starts [Release Mica](../.github/workflows/release.yml). Only a maintainer publishing a new version should run the push command.

~~~sh
git switch main
git pull --ff-only origin main
git status --short
git log -1 --oneline
tag="v$(cat VERSION)"
git tag -a "$tag" -m "Mica $tag"
git push origin "refs/tags/$tag"
~~~

The tag must match `VERSION` and point to a commit reachable from `main`. The read-only [build jobs](../.github/workflows/build.yml) rerun compilation, tests, packaging and extraction checks for macOS arm64 and Windows x86/x64. They stage separate artifacts named `mica-macos` and `mica-windows`. Only the publishing job gets write permission. It requires both jobs to succeed, combines their manifests, matches every filename once and verifies each SHA-256 before creating a new release with the tag’s notes. A version suffix marks a prerelease and preserves the current stable release.

Expect six packages and a single `SHA256SUMS.txt`. Only the two macOS app ZIPs use component versions. All other packages use the suite version.

| Target · 目标 | Files · 资产 |
|---|---|
| macOS arm64 | `Mica-Studio-<studio>-macOS-arm64.zip`, `Mica-Archive-<archive>-macOS-arm64.zip`, `Mica-CLI-<version>-macOS-arm64.zip`, `Mica-<version>-macOS-arm64.pkg` |
| Windows x86 | `Mica-<version>-Windows-x86.zip` |
| Windows x64 | `Mica-<version>-Windows-x64.zip` |

Each package includes `LICENSE.txt`, `THIRD-PARTY.txt` and `PROVENANCE.md` in the app’s `Contents/Resources`, the CLI folder or the Windows portable folder. Each Windows ZIP includes both GUIs, both CLIs and the matching decoder SDK. Windows binaries and the macOS PKG are unsigned. Mac apps and tools have ad hoc signatures without Apple notarization.

Verify the published downloads in a fresh directory with GitHub CLI. Check the release notes and links, test both CLIs, and inspect both apps before announcing. Checksums cover download integrity. They do not establish publisher identity.

~~~sh
repo=TianQijia/Mica
tag="v$(cat VERSION)"
download="$(mktemp -d)"
gh release view "$tag" --repo "$repo"
gh release download "$tag" --repo "$repo" --dir "$download"
(
    cd "$download" || exit 1
    test "$(wc -l < SHA256SUMS.txt)" -eq 6 &&
        test "$(awk '{print $2}' SHA256SUMS.txt | sort -u | wc -l)" -eq 6 &&
        shasum -a 256 -c SHA256SUMS.txt
) || exit 1
ditto -x -k "$download"/Mica-CLI-*.zip "$download/unpacked"
"$download/unpacked/Mica-CLI/shc" --version
"$download/unpacked/Mica-CLI/shpack" --version
~~~

On Windows, verify the same downloads in PowerShell, then extract each Windows ZIP into a separate folder. Confirm that `shc.exe --devices` and `shpack.exe --devices` agree.

~~~powershell
$tag = "v" + (Get-Content VERSION -Raw).Trim()
$download = New-Item -ItemType Directory -Path (Join-Path $env:TEMP ([guid]::NewGuid()))
gh release download $tag --repo TianQijia/Mica --dir $download.FullName
$lines = Get-Content -LiteralPath (Join-Path $download.FullName SHA256SUMS.txt)
if ($lines.Count -ne 6) { throw "Expected six package checksums" }
$seen = @{}
foreach ($line in $lines) {
    if ($line -notmatch '^([a-f0-9]{64})  (Mica-[A-Za-z0-9.-]+\.(zip|pkg))$') { throw "Invalid manifest" }
    if ($seen.ContainsKey($Matches[2])) { throw "Duplicate package name" }
    $seen[$Matches[2]] = $true
    $package = Join-Path $download.FullName $Matches[2]
    if ((Get-FileHash -LiteralPath $package -Algorithm SHA256 -ErrorAction Stop).Hash -ne $Matches[1]) {
        throw "Checksum mismatch for $package"
    }
}
~~~

For a temporary runner or network failure, inspect the log and retry the failed job on the same tag. If publication stopped halfway, check draft and public assets first. Keep all published tags and downloads. For a code or packaging correction, publish a new patch and describe the affected version.

## 中文

### 准备版本

1. 在 [VERSION](../VERSION) 中选一个未发布的套件版本。主版本、次版本、修订号分别用于不兼容变化、兼容新功能和兼容修复。预发布可追加 `-alpha.1`、`-beta.1` 或 `-rc.1`，序号从正整数开始。格式变化要写明最低读取版本和迁移方式。子工具独立编号，按实际变化更新对应应用的 Info.plist、命令行版本或解码库 ABI。
2. 在 [CHANGELOG.md](../CHANGELOG.md) 新增唯一的 `## vX.Y.Z` 章节，写中英文发布说明、兼容性、签名状态和固定版本链接。发布前让两份 README 的下载入口始终指向 `releases/latest`，同步核对安装示例。检查新增依赖及权重的来源与授权，更新[第三方声明](../THIRD-PARTY.md)和[来源记录](PROVENANCE.md)。
3. 在两端使用同一份干净的源码。macOS 运行 `make release`，已有的 `dist/<版本号>` 会保留。64 位 Windows 按[构建说明](WINDOWS.md)配置环境，运行 `python scripts/build-windows.py --arch both --test --package`。界面、GPU 和内存相关改动应在合适的真机上补测。涉及格式改动时要读取旧版文件，独立核对 SHC 像素和 SHPACK 字节。参阅[架构](ARCHITECTURE.md)。
4. 检查变更和生成文件，避免将二进制产物、密钥、私人素材和本机路径加入 Git。确认待发布提交在 `main` 上通过 **Test Mica** 的 macOS 和 Windows 两项构建。托管运行环境可能没有可用的 GPU 或桌面会话，检查跳过项并在真机补测。

### 发布与验收

维护者在核实当前提交和工作区状态后，按上方第一组命令推送带说明的版本标签，触发 [Release Mica](../.github/workflows/release.yml)。标签必须等于 `v` 加 `VERSION`，且目标提交在 `main` 历史内。[只读构建任务](../.github/workflows/build.yml)重新编译、测试、打包、展开验证，分别生成 `mica-macos` 和 `mica-windows` 两份构建产物。两端都成功后，拥有写权限的发布任务才会合并清单，逐一核对文件名和 SHA-256，并使用本版双语说明创建新发行版。带后缀的版本标为预发布，保留现有稳定版入口。

发布内容共六个包，另附一份 `SHA256SUMS.txt`。macOS 包括按组件版本命名的 Studio 和 Archive 两个应用 ZIP、按套件版本命名的 CLI ZIP 和双应用 PKG。Windows x86 和 x64 各有一个按套件版本命名的便携 ZIP，均含双应用、双命令行和同位宽解码 SDK。每个发布包内都要有 `LICENSE.txt`、`THIRD-PARTY.txt` 和 `PROVENANCE.md`。macOS 应用和工具使用本机临时签名，流程不含 Apple 公证。PKG 与 Windows 可执行文件未签名。

使用上方的 macOS 或 PowerShell 示例将线上文件下载到新目录，校验散列。分别解压两个 Windows ZIP，运行两款应用并核对 `shc.exe --devices` 和 `shpack.exe --devices` 的结果。检查发布说明、链接和两端程序后再对外介绍。摘要用于检查下载完整性，开发者身份需要可信签名来验证。

若遇临时网络或运行环境故障，先查看日志，再重试同一标签的失败任务。若上传中断，先核对草稿和已公开文件。保留所有已发布标签与下载。修正代码或安装包时递增修订号，并在新版本中说明受影响的版本。
