#!/bin/bash
# Install launchers without modifying either app or the shell profile.
# 仅安装命令入口，保留应用和终端配置原样。
set -euo pipefail

usage() {
    cat <<'HELP'
Usage / 用法
  ./install-cli.sh [--apps-dir DIR] [--bin-dir DIR] [mica | shc | shpack]

Keep the apps in their final location. Re-run this script if they move.
先把应用放到固定位置。移动应用后重新运行本脚本。

  --apps-dir DIR    Search only this folder for .app bundles / 只搜索该目录
  --bin-dir DIR     Install launchers here / 安装位置，默认 ~/.local/bin
  mica              Unified CLI only / 只装统一命令
  shc               Image tool only / 只装单图命令
  shpack            Archive tool only / 只装归档命令

Default / 默认
  Install all available tools from /Applications, ~/Applications, the script
  directory, its parent, then local builds under build/macos/.
  No sudo required. Your shell profile is unchanged.
  依次查找以上两个应用目录、脚本所在目录及其上一级，最后查找
  build/macos/ 下的本地构建。找到哪个就装哪个。
  无需管理员权限，不会修改终端配置。
HELP
}

fail() {
    printf '%s\n' "$*" >&2
    exit 1
}

apps=
bin="$HOME/.local/bin"
only=
while [ "$#" -gt 0 ]; do
    case "$1" in
        --apps-dir|--bin-dir)
            [ "$#" -ge 2 ] && [ -n "$2" ] || fail "Missing directory / 缺少目录 $1"
            if [ "$1" = --apps-dir ]; then apps=$2; else bin=$2; fi
            shift 2 ;;
        mica|shc|shpack)
            [ -z "$only" ] || fail "Choose one tool or omit names / 只选一个命令，或省略名称安装全部"
            only=$1
            shift ;;
        -h|--help) usage; exit 0 ;;
        *) usage >&2; fail "Unknown argument / 未知参数 $1" ;;
    esac
done

unset CDPATH
here=$(cd -P -- "$(dirname "$0")" && pwd -P)
dirs=(/Applications "$HOME/Applications" "$here" "$here/.." "$here/../build/macos/mica" "$here/../build/macos/studio" "$here/../build/macos/archive")
if [ -n "$apps" ]; then dirs=("$apps"); fi

find_binary() {
    local d
    for d in "${dirs[@]}"; do
        if [ -f "$d/$1" ] && [ -x "$d/$1" ]; then
            (cd -P -- "$d" && printf '%s/%s\n' "$PWD" "$1")
            return
        fi
    done
    return 1
}

shc=$(find_binary 'Mica Studio.app/Contents/MacOS/Mica Studio') || shc=
shpack=$(find_binary 'Mica Archive.app/Contents/MacOS/shpack') || shpack=
mica=$(find_binary 'Mica.app/Contents/Helpers/mica') ||
    mica=$(find_binary 'Mica Archive.app/Contents/MacOS/mica') || mica=
case "$only" in
    shc) shpack=; mica= ;;
    shpack) shc=; mica= ;;
    mica) shc=; shpack= ;;
esac
[ -n "$shc$shpack$mica" ] || fail 'App not found. Use --apps-dir DIR / 未找到对应应用，请用 --apps-dir 指定应用所在目录。'

mkdir -p -- "$bin"
bin=$(cd -P -- "$bin" && pwd -P)
marker='# Mica CLI launcher'
# Check every requested name before installing anything.
for name in mica shc shpack; do
    [ -n "${!name}" ] || continue
    dest="$bin/$name"
    if [ -L "$dest" ] || { [ -e "$dest" ] && {
        [ ! -f "$dest" ] || [ "$(head -n 2 "$dest")" != "$(printf '#!/bin/bash\n%s %s' "$marker" "$name")" ]
    }; }; then
        fail "Refusing to overwrite / 已有同名文件，未覆盖 $dest"
    fi
done

tmp=
trap 'if [ -n "$tmp" ]; then rm -f -- "$tmp"; fi' EXIT
for name in mica shc shpack; do
    [ -n "${!name}" ] || continue
    dest="$bin/$name"
    tmp=$(mktemp "$bin/.mica.XXXXXXXX")
    {
        printf '#!/bin/bash\n%s %s\n' "$marker" "$name"
        printf 'exec %q' "${!name}"
        if [ "$name" = shc ]; then printf ' --cli'; fi
        printf ' "$@"\n'
    } >"$tmp"
    chmod 755 "$tmp"
    if [ -e "$dest" ]; then
        mv -f -- "$tmp" "$dest"
    else
        mv -n -- "$tmp" "$dest"
        [ ! -e "$tmp" ] || fail "Destination changed / 目标已变更 $dest"
    fi
    tmp=
    printf 'Installed / 已安装 %s\n' "$dest"
done
printf 'For this terminal / 在当前终端运行\n  export PATH=%q:"$PATH"\n' "$bin"
