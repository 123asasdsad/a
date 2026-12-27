#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
p=board/opd2515/package
flags=(-O1 -fsanitize=address,undefined -fno-sanitize-recover=all -I"$p")
t=tools/tablet/OPDTouchControl
if [[ $# == 0 ]]; then
    set -- tests/opd_*_test.{cpp,c,swift}
fi
for f in "$@"; do
    case "$f" in
        *.cpp) clang++ -std=c++17 "${flags[@]}" "$f" -o "$out/test" ;;
        *.c) clang -std=c11 "${flags[@]}" -I"$p/qcom" "$f" "$p"/qcom/Sheng{Gpr,AudioReach}.c -o "$out/test" ;;
        *.swift) swiftc "$t/OPDL10n.swift" "$t/Keyboard/OPDKeyboardEngine.swift" "$f" -o "$out/test" ;;
        *) exit 2 ;;
    esac
    "$out/test"
done
swiftc tools/tablet/OPDExperiments/RotationFade.swift -o "$out/rotate"
clang -framework Foundation -framework CoreAudio tools/tablet/OPDExperiments/SiriMic.m -o "$out/mic"
