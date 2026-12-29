#!/usr/bin/env bash
# SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# jit.sh [ROUNDS]: compares the translator with the interpreter on random
# instructions and sequences of them. On other computers than 64-bit ARM,
# CC has to be a compiler for that and RUN an emulator, such as qemu-aarch64.
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
${CC:-cc} -DPAPYRUS_INTERPRETER -DPAPYRUS_JIT -o "$out/test" tests/cpu_test.c src/interpreter.c src/jit.c \
  src/platform.c -O2 -std=gnu17 -Wall -Wextra -Isrc -static -lm
failed=0
for length in 1 2 3 5 8 16; do
  for seed in 1 2; do
    # The interpreter is the same program without the translator.
    PAPYRUS_NO_JIT=1 ${RUN:-} "$out/test" "${1:-20}" "$seed" "$length" > "$out/interpreter.$length.$seed" &
    ${RUN:-} "$out/test" "${1:-20}" "$seed" "$length" > "$out/jit.$length.$seed" || echo "failed: $?" >> "$out/jit.$length.$seed" &
  done
done
wait
for length in 1 2 3 5 8 16; do
  for seed in 1 2; do
    if ! diff "$out/interpreter.$length.$seed" "$out/jit.$length.$seed" > "$out/diff"; then
      failed=1
      echo "length $length, seed $seed: $(grep -c '^<' "$out/diff") differences"
      awk '/^[<>]/ && n[$1 $2]++ < 2' "$out/diff" | sort -k2,2 -k3,3 -k1,1 | head -"${LINES_SHOWN:-30}"
    fi
  done
done
[ $failed = 0 ] && echo "$(cat "$out"/jit.* | wc -l) cases agree"
exit $failed
