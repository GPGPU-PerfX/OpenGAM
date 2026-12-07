#!/bin/bash
# Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
# SPDX-License-Identifier: Apache-2.0
#
# Check that first-party C/C++ matches the repository .clang-format.
# Files under third_party/ are not checked. This script does not rewrite files.
#
# Usage:
#   ./scripts/check-clang-format.sh
#   CLANG_FORMAT=/path/to/clang-format ./scripts/check-clang-format.sh

set -e
set -o pipefail

root="$(git rev-parse --show-toplevel)"
cd "$root"

if [[ ! -f .clang-format ]]; then
    echo "check-clang-format: error: .clang-format not found at the repository root" >&2
    exit 1
fi

clang_format="${CLANG_FORMAT:-clang-format}"
if ! command -v "$clang_format" >/dev/null 2>&1; then
    echo "check-clang-format: error: ${clang_format} not found on PATH" >&2
    exit 1
fi

is_cxx_source() {
    case "$1" in
        *.c|*.cc|*.cxx|*.cpp|*.c++|*.h|*.hh|*.hpp|*.hxx|*.h++)
            return 0
            ;;
        *)
            return 1
            ;;
    esac
}

mapfile -d '' -t paths < <(git ls-files -z -- '*.c' '*.cc' '*.cxx' '*.cpp' '*.c++' '*.h' '*.hh' '*.hpp' '*.hxx' '*.h++')

files=()
for path in "${paths[@]}"; do
    case "$path" in
        third_party/*)
            continue
            ;;
    esac

    if ! is_cxx_source "$path"; then
        continue
    fi

    if [[ ! -f "$path" ]]; then
        continue
    fi

    files+=("$path")
done

if [[ "${#files[@]}" -eq 0 ]]; then
    echo "check-clang-format: no first-party C/C++ files to check"
    exit 0
fi

echo "check-clang-format: checking ${#files[@]} file(s) with $($clang_format --version)"
"$clang_format" --style=file --dry-run --Werror -- "${files[@]}"
echo "check-clang-format: ok"
