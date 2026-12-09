#!/bin/sh
set -eu

PROJECT_ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$PROJECT_ROOT"

case "$(uname -s)" in
  Darwin)
    if ! xcode-select -p >/dev/null 2>&1; then
      echo 'Can cai Xcode Command Line Tools: chay xcode-select --install va hoan tat hop thoai.'
      exit 1
    fi
    if ! command -v brew >/dev/null 2>&1; then
      echo 'Can cai Homebrew thu cong: https://brew.sh/ sau do chay lai script.'
      exit 1
    fi
    brew install cmake git pkg-config ninja autoconf automake libtool
    ;;
  Linux)
    if ! command -v apt-get >/dev/null 2>&1; then
      echo 'Script ho tro Ubuntu/Debian (apt). Ban Linux nay can cai thu cong cac goi trong docs/BUILD-ALL-PLATFORMS.md.'
      exit 1
    fi
    sudo apt-get update
    sudo apt-get install -y build-essential cmake git curl zip unzip tar pkg-config ninja-build autoconf automake libtool nasm pciutils
    ;;
  *) echo 'He dieu hanh chua duoc ho tro boi script nay.'; exit 1 ;;
esac

echo 'Dang tai thu vien C++ qua vcpkg va build...'
make build
echo 'Build thanh cong. Xem docs/BUILD-ALL-PLATFORMS.md de chay va cac buoc thu cong.'
