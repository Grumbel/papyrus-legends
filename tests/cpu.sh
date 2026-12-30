#!/usr/bin/env bash
# SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# cpu.sh [ROUNDS]: compares the interpreter with Unicorn on random
# instructions. Run it in `nix develop`.
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
flags=(-O2 -std=gnu17 -Wall -Wextra -Isrc -lm)
cc -o "$out/interpreter" tests/cpu_test.c src/interpreter.c src/platform.c "${flags[@]}" &
# shellcheck disable=SC2046
cc -DPAPYRUS_COMPARE_UNICORN $(pkg-config --cflags unicorn) -o "$out/unicorn" tests/cpu_test.c src/platform.c "${flags[@]}" $(pkg-config --libs unicorn) &
wait
# Several seeds at the same time.
for seed in 1 2 3 4; do
  for cpu in unicorn interpreter; do
    "$out/$cpu" "${1:-100}" "$seed" > "$out/$cpu.$seed" &
  done
done
wait
failed=0
for seed in 1 2 3 4; do
  if ! diff "$out/unicorn.$seed" "$out/interpreter.$seed" > "$out/diff"; then
    failed=1
    echo "seed $seed: $(grep -c '^<' "$out/diff") differences"
    # One example of each form.
    awk '/^[<>]/ && n[$1 $2]++ < 1' "$out/diff" | sort -k2,2 -k1,1 | head -"${LINES_SHOWN:-60}"
  fi
done
[ $failed = 0 ] && echo "$(cat "$out"/unicorn.* | wc -l) instructions agree"
exit $failed
