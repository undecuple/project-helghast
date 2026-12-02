#!/usr/bin/env bash
# Host test for KZ3_PSARC_PAR (port/vfs/kz3_psarc_par.{h,cpp}, RE-08): parallel vs serial byte-identical on synthetic PSARC
# data, error paths, plain and ThreadSanitizer builds, plus -Werror builds of the two callers' headers. No game data.
#   nix develop .#re --command tools/sandbox.sh -- bash port/vfs/test_psarc_par.sh [--bench MB]
set -eu
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
O="${KZ3_TEST_OUT:-$(mktemp -d)}"; mkdir -p "$O"
CXX="${CXX:-c++}"
MB=0; [[ "${1:-}" == "--bench" ]] && MB="${2:-256}"
gen_args=("$O/data")
[[ $MB == 0 ]] || gen_args+=(--bench "$MB")
python3 -I "$ROOT/port/vfs/test_psarc_par_gen.py" "${gen_args[@]}" >/dev/null 2>&1 ||
  python3 "$ROOT/port/vfs/test_psarc_par_gen.py" "${gen_args[@]}"
SRC=("$ROOT/port/vfs/test_psarc_par.cpp" "$ROOT/port/vfs/kz3_psarc_par.cpp")
INC=(-I"$ROOT/port/vfs")
$CXX -std=c++17 -O2 -Wall -Wextra "${INC[@]}" "${SRC[@]}" -o "$O/t" -lpthread
if [[ $MB != 0 ]]; then "$O/t" "$O/data" --bench; exit 0; fi
"$O/t" "$O/data"
$CXX -std=c++17 -O1 -g -fsanitize=thread "${INC[@]}" "${SRC[@]}" -o "$O/t_tsan" -lpthread
TSAN_OPTIONS="halt_on_error=1" "$O/t_tsan" "$O/data" | tail -1
$CXX -std=c++17 -O1 -g -fsanitize=address,undefined "${INC[@]}" "${SRC[@]}" -o "$O/t_asan" -lpthread
"$O/t_asan" "$O/data" | tail -1
gcc -std=gnu17 -O2 -Wall -Wextra -Werror "${INC[@]}" -c "$ROOT/port/vfs/kz3_overlay.c" -o "$O/ovl.o"
echo "test_psarc_par.sh: ok"
