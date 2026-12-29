# Releasing Mica · 发布 Mica

[Build · 构建](BUILD.md) · [History · 历史版本](../CHANGELOG.md) · [Actions](https://github.com/TianQijia/Mica/actions) · [中文](#中文)

## English

### Prepare a release

1. Choose a new suite version in [VERSION](../VERSION). Use `MAJOR.MINOR.PATCH` for incompatible changes, compatible features and compatible fixes respectively. Optional prereleases use `-alpha.1`, `-beta.1` or `-rc.1` with a positive sequence number. Document any file format change, minimum reader and migration. Component versions are independent. Update the affected app’s Info.plist, CLI version or decoder ABI only when that component changes.
2. Add one `## vX.Y.Z` section to [CHANGELOG.md](../CHANGELOG.md) with English and Chinese notes and versioned links. Include compatibility and signing status. Keep both READMEs pointed at `releases/latest` while a release is pending. Update install examples, [notices](../THIRD-PARTY.md) and [provenance](PROVENANCE.md) as needed. Check the rights and origin of new dependencies and weights.
3. In a clean working tree run `make release`. This builds and tests locally. It refuses to replace an existing `dist/<version>`. Exercise changed GUI, GPU and memory paths on suitable hardware. For format changes, use files written by previous releases and check SHC pixels and SHPACK bytes independently. See [architecture](ARCHITECTURE.md).
4. Review the diff and generated files. Keep binaries, credentials, private material and local paths out of Git. Merge into `main` and wait for **Test Mica** on the exact commit. Contributors use a PR updated against `main`. Repository admins retain direct push access.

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

The tag must match `VERSION` and point to a commit reachable from `main`. The read-only [build job](../.github/workflows/build.yml) reruns compilation, tests and packaging, checks signatures, expands the artifacts and extracts notes. Only the publishing job gets write permission. It verifies four checksums and creates a new release with the tag’s notes. A suffix marks a prerelease.

Expect two app ZIPs named by component version, one CLI ZIP and one combined PKG named by suite version, plus `SHA256SUMS.txt`. Each app keeps `LICENSE.txt`, `THIRD-PARTY.txt` and `PROVENANCE.md` in `Contents/Resources`. The CLI ZIP carries these in `Mica-CLI`. Desktop builds use ad hoc signatures. The PKG is unsigned and Apple notarization is not part of this workflow.

Verify the published downloads in a fresh directory with GitHub CLI. Check the release notes and links, test both CLIs, and inspect both apps before announcing. Checksums cover download integrity. They do not establish publisher identity.

~~~sh
repo=TianQijia/Mica
tag="v$(cat VERSION)"
download="$(mktemp -d)"
gh release view "$tag" --repo "$repo"
gh release download "$tag" --repo "$repo" --dir "$download"
(cd "$download" && shasum -a 256 -c SHA256SUMS.txt)
ditto -x -k "$download"/Mica-CLI-*.zip "$download/unpacked"
"$download/unpacked/Mica-CLI/shc" --version
"$download/unpacked/Mica-CLI/shpack" --version
~~~

For a temporary runner or network failure, inspect the log and retry the failed job on the same tag. If publication stopped halfway, check draft and public assets first. Keep all published tags and downloads. For a code or packaging correction, publish a new patch and describe the affected version.

## 中文

### 准备版本

1. 在 [VERSION](../VERSION) 中选一个未发布的套件版本。主版本、次版本、修订号分别用于不兼容变化、兼容新功能和兼容修复。预发布可追加 `-alpha.1`、`-beta.1` 或 `-rc.1`，序号从正整数开始。格式变化要写明最低读取版本和迁移方式。子工具独立编号，按实际变化更新对应应用的 Info.plist、命令行版本或解码库 ABI。
2. 在 [CHANGELOG.md](../CHANGELOG.md) 新增唯一的 `## vX.Y.Z` 章节，写中英文发布说明、兼容性、签名状态和固定版本链接。发布前让两份 README 的下载入口始终指向 `releases/latest`，同步核对安装示例。检查新增依赖及权重的来源与授权，更新[第三方声明](../THIRD-PARTY.md)和[来源记录](PROVENANCE.md)。
3. 在干净的工作区运行 `make release`，完成本机构建、测试和打包。已有的 `dist/<版本号>` 会保留。界面、GPU 和内存相关改动应在合适的真机上补测。涉及格式改动时要读取旧版文件，独立核对 SHC 像素和 SHPACK 字节。参阅[架构](ARCHITECTURE.md)。
4. 检查变更和生成文件，避免将二进制产物、密钥、私人素材和本机路径加入 Git。协作者通过与最新 `main` 同步的 PR 合并，管理员保留直推权限。确认待发布提交在 `main` 上通过 **Test Mica**。

### 发布与验收

维护者在核实当前提交和工作区状态后，按上方第一组命令推送带说明的版本标签，触发 [Release Mica](../.github/workflows/release.yml)。标签必须等于 `v` 加 `VERSION`，且目标提交在 `main` 历史内。[只读构建任务](../.github/workflows/build.yml)重新编译、测试、打包、检查签名、展开验证并提取本版双语说明。只有发布任务拥有写权限。它核对四项摘要后创建新发行版，带后缀的版本标为预发布。

发布内容为按组件版本命名的两个应用 ZIP、按套件版本命名的 CLI ZIP 和双应用 PKG，以及 `SHA256SUMS.txt`。每个应用的 `Contents/Resources` 和 CLI 包的 `Mica-CLI` 目录内都要有 `LICENSE.txt`、`THIRD-PARTY.txt` 和 `PROVENANCE.md`。应用和工具使用本机临时签名，PKG 未签名，流程不含 Apple 公证。

用上方第二组命令将线上文件下载到新目录，校验散列并运行两个 CLI。检查发布说明、链接和两款应用后再对外介绍。摘要用于检查下载完整性，开发者身份需要可信签名来验证。

若遇临时网络或运行环境故障，先查看日志，再重试同一标签的失败任务。若上传中断，先核对草稿和已公开文件。保留所有已发布标签与下载。修正代码或安装包时递增修订号，并在新版本中说明受影响的版本。
