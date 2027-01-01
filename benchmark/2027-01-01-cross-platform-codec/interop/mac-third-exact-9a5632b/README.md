# Mica third exact native Mac validation

Commit 9a5632bc182faef3f3e8b80c3197300a6cc70223 / tree 3eafda682acffe0234f8c4f2f3ada6181a05c1f8, Apple M4 native ARM64, macOS 26.5.2, Apple Clang 17.0.0. Detached verification worktree only, no source modifications.

- Native CPU-only AUTO, forced SCALAR, forced NATIVE CPU NEON, both shc/shpack; native Metal AUTO binaries, no GPU dependency in CPU variants. All builds passed.
- Official Mac test-spd2 and test-metal scripts passed. Initial additional Metal script failed in Pillow import using Homebrew Python, re-run with already installed Pillow succeeded; original environment failure preserved in test-metal.log.
- Repo tests/spd2/tests.cmake used in isolated Mac wrapper; AUTO, SCALAR, NATIVE CTest 9/9 each. Actual NEON/scalar generated frames SHA identical.
- MPR1 actual Apple M4 GPU↔CPU 54 each direction, all 54 recipes identical. POSIX malformed/case canonical paths/trailing separators and rollback passed, APFS canonical-sibling fixture skipped (same name alias), equivalent separate-root fixture passed.
- 14 C→third reader groups 196 pixel + 308 original + 28 GSA, 4 historical→third groups 40 pixel + 8 GSA. 4 third↔third CPU/Metal groups 56 pixel+88 original+8 GSA. All exact reconstruction and expected path checks passed.
- Actual device and budget policy 79 invocations passed. jobs1 outer=1 inner=1; CPU jobs4 outer=3 inner=2 => active cap4; Metal jobs4 outer=4 inner=1 => cap4 and actual native GPU/CPU overlap.
- No full QOI. Scope exact third commit, not later F2. All files in this evidence are logs and JSON/hash results only, not source or sample data.

This checked-in subset contains the native summary and all raw device/policy/interop JSON/CSV. The independently transferred source evidence archive SHA-256 was `1ca7f32bf6ae98cd26856850a6602b6113087063c498c491e9834878eac36719`; machine-specific build/test logs are intentionally omitted. The checksums here cover only the checked-in subset, normalized to LF.
