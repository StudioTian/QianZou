#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
case "$(uname -s)" in Darwin) os=macos;; Linux) os=linux;; *) echo "Use build.ps1 on Windows" >&2; exit 2;; esac
case "$(uname -m)" in arm64|aarch64) native=arm64;; x86_64) native=x64;; *) echo "Unsupported architecture" >&2; exit 2;; esac
arch=${1:-$native}
[[ "$arch" == x64 || "$arch" == arm64 ]] || { echo "Expected x64 or arm64" >&2; exit 2; }
if [[ "$os" == linux && "$arch" != "$native" ]]; then echo "Use a native Linux $arch builder" >&2; exit 2; fi
export CMAKE_BUILD_PARALLEL_LEVEL=${CMAKE_BUILD_PARALLEL_LEVEL:-2}
preset="$os-$arch"
if [[ "$os" == linux && "${QIANZOU_SESSION_KEYS:-false}" == true ]]; then
    cmake --preset "$preset" -DQIANZOU_USE_LIBSECRET=OFF
else
    cmake --preset "$preset"
fi
cmake --build "build/$preset" --target QianZou qianzou_tests qianzou_snapshot qianzou_stress qianzou_bench
