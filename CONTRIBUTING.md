# Contributing to Mica

[简体中文](CONTRIBUTING.zh-CN.md) · [Code of conduct](CODE_OF_CONDUCT.md) · [Security](SECURITY.md)

You can submit a pull request (PR) from a public fork without a collaborator invitation. English and Chinese are both welcome. **Report suspected vulnerabilities privately** using [SECURITY.md](SECURITY.md). Keep details out of public issues, forks and PRs.

## From fork to pull request

1. Check [existing issues](https://github.com/TianQijia/Mica/issues) and [open PRs](https://github.com/TianQijia/Mica/pulls). For a new codec or format change, start with a [codec proposal](https://github.com/TianQijia/Mica/issues/new?template=codec_proposal.yml) to discuss compatibility. Small fixes can go straight to a PR.
2. [Fork Mica](https://github.com/TianQijia/Mica/fork) on GitHub. Replace `YOUR-USERNAME` with your GitHub username. Run the first three commands once, then start each change from the latest upstream branch with a fresh branch name.

~~~sh
git clone https://github.com/YOUR-USERNAME/Mica.git
cd Mica
git remote add upstream https://github.com/TianQijia/Mica.git
git fetch upstream
git switch --no-track -c fix/alpha-preview upstream/main
~~~

3. Keep the change focused, follow nearby code style and add a regression test for a bug. Use the [architecture guide](docs/ARCHITECTURE.md) to locate the relevant components. Run the checks below.
4. Configure your real GitHub commit identity (`git config user.name` and `git config user.email`—never use generic placeholders or bare `noreply@users.noreply.github.com`), stage only the intended files, inspect `git diff --cached`, then commit with a short summary. Run `git push -u origin HEAD` to publish the branch to your fork.
5. Open a PR against `TianQijia/Mica` → `main`. Link any issue, explain what changed and list test results. Mention missing hardware or any skipped checks. Push review fixes to the same branch.
6. Before merging, keep the PR up to date with `main` and wait for the required automated tests to pass. If the base moves, run `git fetch upstream` and `git merge upstream/main` on your branch, resolve any conflicts, retest and push. Collaborators use PRs. Administrators may push directly.

## What to test

See [Build and test](docs/BUILD.md) for prerequisites. Run commands from the repository root. Rebuild after changing sources.

| Change | Checks |
| --- | --- |
| Documentation only | Check links, examples and both languages where applicable. |
| Code or build scripts | Run `make build` then `make test` on macOS, or `scripts/build-windows.py --test` / `scripts/build-linux.py --test` on Windows and Linux. Prefer small, generated fixtures. |
| Desktop UI | After building, run `make test-gui` in a graphical login session. It includes the regular tests. Try the changed workflow and attach a cropped screenshot if useful. |
| Dimensions or memory | Also run `make test-large` on a Mac with Metal and sufficient memory. Compare both CLIs’ `--limits` under the same budget. Cover 16K, low-memory fallback and optimization of an older archive. |
| Speed or size | Follow the [benchmark guide](docs/BENCHMARK.md). Compare the same inputs and settings on the same hardware. Report total bytes, encode and decode times, memory and round-trip results. Keep evaluation images separate from training. |
| Distribution | Run `make package` after the build and tests. See [Releasing](docs/RELEASING.md) for artifact checks. Leave release tags and uploads to maintainers. |

## Compatibility checks for image and archive changes

- **GSC1 and GSA1 (Mica 2):** Keep `GSC1` and `GSA1` wire formats backward-compatible across **SPD2 CPU**, **Metal**, and **CUDA**. Run `tests/cross_platform/test_backends.py` and `tests/cross_platform/mica_cli.py` when touching second-generation codecs, recipes (`GPB1`/`MPR1`, `BMP1`, `TIF1`, `IMG1`/`JER1`), or `mica_viewer` APIs. Verify that default `.gsc` and `.gsa` restore exact original bytes and SHA-256 digests, and that stage-and-commit rollback leaves no partial files on error.
- **Legacy SHC and SHPACK1:** Keep older `.shc` and `.shpack` files readable through `mica`, `shc`, `shpack`, and the C decoder. Add tests for old files and new round trips. Document changes to the format and how older readers handle new data.
- Studio and Archive share `imageExtensions()`, `canConvert()` and `imagePixels()` in [src/engine/image/input](src/engine/image/input/convert.hpp) and [image limits](src/engine/common/image_limits.hpp). Keep GUI open, drag-and-drop and previews, CLI help and tests in sync. Check identical `build/bin/shc --formats` and `build/bin/shpack --formats` output and run the same images through both tools.
- **SHC** must preserve the decoded dimensions and every RGBA value, including RGB under zero alpha. Give a clear error for unsupported inputs.
- **SHPACK** must restore every included file with its relative path, original name, permissions and bytes. Check lengths and SHA-256 after extraction, including embedded metadata and nested archives. Never re-encode JPEG lossily. Store unsupported images as ordinary files. Skip `.DS_Store` at all levels on creation only. Optimization must preserve every old entry and write a separate archive no larger than its input.

## Rights, sources and privacy

Submit only work you may share under Mica’s [MIT license](LICENSE). For third-party code, assets, weights or dependencies, record the upstream URL, version or commit, license and changes in [THIRD-PARTY.md](THIRD-PARTY.md). Retain required notices in the source and packages. Cite papers and reference implementations and distinguish ideas from reused code.

AI-assisted contributions are welcome. Briefly describe substantial AI assistance and how you checked the result. You are responsible for accuracy, licensing and tests. Use synthetic or redistributable samples. Remove private paths, personal information, credentials and unpublished artwork from code, logs and screenshots. Keep generated binaries and datasets out of the PR.
