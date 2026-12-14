#!/usr/bin/env bash
# Runs every test in tools/host-tests.txt from the repo root (call inside `nix develop .#ci`, after
# tools/ps3recomp-patched.sh). Prints one line per test and a summary; exit 1 if any failed.
#   Exit codes of a test: 0 = pass, 77 = SKIP (automake convention: the test could not run here, e.g. no patched toolkit,
#   no compiler), anything else = FAIL. Skips are counted separately and named in the summary; they do not fail the run
#   unless a limit is set: HOST_TESTS_MAX_SKIP=N (or --max-skip N) fails the run when more than N tests skipped;
#   HOST_TESTS_SKIP_ALLOW=FILE (or --skip-allow FILE, one test path per line, # comments) fails the run when a test
#   skips that is not in the file. Both are for CI, where nothing but the known Linux-only/optional tests may skip.
#   --max-skip N / --skip-allow FILE   see above
#   --exclude FILE   do not run the tests listed in FILE (one path per line, # comments); the run prints which were excluded
#   HOST_TESTS_FAIL_TAIL=N: how many last output lines of a failing test are printed (default 5; the remote precheck sets more, its log
#   is the only evidence there: a failure of a 400-second test file was otherwise a bare 'FAILED (errors=5)')
#   --gh   wrap each test's output in GitHub Actions log groups (CI)
#   -q     print only failures and the summary
#   -j N   run up to N tests at the same time (default 1; CI passes the core count). Output stays per test and in
#          list order, whatever order the tests finish in. Every test writes only to its own output dir (a mktemp
#          dir or a dir named after the test) and reads the shared toolkit work/ps3recomp-patched without writing it,
#          so tests may run side by side; a new test must keep that rule.
#   Rows also listed in tools/host-tests-linux.txt need a Linux host (compiler, bwrap, /proc, symlinks): on another OS
#   (Git Bash, MSYS, macOS) they are skipped, not failed.
set -u
cd "$(dirname "${BASH_SOURCE[0]}")/.." || exit 2
EXCLUDE=""; GH=0; Q=0; J=1; MAXSKIP="${HOST_TESTS_MAX_SKIP:-}"; SKIPALLOW="${HOST_TESTS_SKIP_ALLOW:-}"
while (( $# )); do
  case "$1" in
    --gh) GH=1;;
    -q) Q=1;;
    -j) shift; J="${1:-}"; [[ "$J" =~ ^[1-9][0-9]*$ ]] || { echo "-j needs a positive number" >&2; exit 2; };;
    --max-skip) shift; MAXSKIP="${1:-}";;
    --skip-allow) shift; SKIPALLOW="${1:-}";;
    --exclude) shift; EXCLUDE="${1:-}";;
    -j[1-9]*) J="${1#-j}"; [[ "$J" =~ ^[0-9]+$ ]] || { echo "unknown option $1" >&2; exit 2; };;
    *) echo "unknown option $1" >&2; exit 2;;
  esac
  shift
done

[[ -z "$MAXSKIP" || "$MAXSKIP" =~ ^[0-9]+$ ]] || { echo "--max-skip needs a number" >&2; exit 2; }
[[ -z "$EXCLUDE" || -f "$EXCLUDE" ]] || { echo "exclude list $EXCLUDE not found" >&2; exit 2; }
[[ -z "$SKIPALLOW" || -f "$SKIPALLOW" ]] || { echo "skip allowlist $SKIPALLOW not found" >&2; exit 2; }
# An exact marker in the first ten lines identifies a manual check that uses a live service.
# Keep this in sync with the live-test rule of the merge tooling.
for list in tools/host-tests{,-extra,-private,-linux}.txt; do
  [[ -f "$list" ]] || continue
  while read -r t || [[ -n "$t" ]]; do
    t="${t%$'\r'}"
    [[ -z "$t" || "$t" == \#* || ! -f "$t" ]] && continue
    if head -n 10 -- "$t" | grep -Fxq -e '# kz3-test: live' -e $'# kz3-test: live\r'; then
      echo "FAIL $t (live check listed in $list)" >&2
      exit 1
    fi
  done < "$list"
done
# Many tests read the patched toolkit (work/ps3recomp-patched, built by tools/ps3recomp-patched.sh, untracked). In a fresh
# clone or worktree it does not exist yet. Only the stamp file is checked here (not that it matches the patch set): the
# tests that need a patch SKIP themselves (exit 77) when it is absent, the rest may fail; the SKIP count in the summary shows it.
if [[ ! -f "${KZ3_PATCHED_DIR:-work/ps3recomp-patched}/.kz3-patchset" ]]; then
  echo "run-host-tests: ${KZ3_PATCHED_DIR:-work/ps3recomp-patched} is missing (run tools/ps3recomp-patched.sh first); tests that need it will SKIP (exit 77) or fail"   # stdout: the summary stays the last line of the combined output
fi
D="$(mktemp -d)"; trap 'rm -rf "$D"' EXIT
tests=(); missing=()
LINUX_ONLY=" "
case "$(uname -s 2>/dev/null)" in Linux) ;; *)
  [[ -f tools/host-tests-linux.txt ]] && LINUX_ONLY=" $(grep -vE '^\s*(#|$)' tools/host-tests-linux.txt | tr -d '\r' | tr '\n' ' ') ";; esac
# A test listed in tools/host-tests.txt that is not in the tree is a FAILURE, in the public tree too (an export that
# drops a listed test must not pass quietly). Tests that exist only in the private tree are listed in
# tools/host-tests-private.txt instead; the export leaves that list out, and there a missing file is skipped.
add_list() {   # add_list FILE STRICT(1 = a missing test fails)
  local t
  while read -r t; do
    t="${t%$'\r'}"
    [[ -z "$t" || "$t" == \#* ]] && continue
    if [[ ! -e "$t" ]]; then
      if (( $2 )); then missing+=("$t"); echo "FAIL $t (listed in $1 but not in this tree)"
      elif (( ! Q )); then echo "skip $t (private list, file not in this tree)"; fi
      continue
    fi
    if [[ "$LINUX_ONLY" == *" $t "* ]]; then (( Q )) || echo "skip $t (needs a Linux host)"; continue; fi
    tests+=("$t")
  done < "$1"
}
add_list tools/host-tests.txt 1
[[ -f tools/host-tests-extra.txt ]] && add_list tools/host-tests-extra.txt 1
[[ -f tools/host-tests-private.txt ]] && add_list tools/host-tests-private.txt 0

# --exclude FILE: tests that need host facilities the caller must never have (the remote precheck container: bwrap); the caller runs them
# elsewhere (tools/remote/precheck_client.py). They are not run, and the line below names them.
if [[ -n "$EXCLUDE" ]]; then
  ex=" $(grep -vE '^\s*(#|$)' "$EXCLUDE" | tr -d '\r' | tr '\n' ' ') "; kept=(); gone=()
  for t in ${tests[@]+"${tests[@]}"}; do if [[ "$ex" == *" $t "* ]]; then gone+=("$t"); else kept+=("$t"); fi; done
  tests=(${kept[@]+"${kept[@]}"})
  echo "run-host-tests: excluded ${#gone[@]} test(s) named in $EXCLUDE: ${gone[*]:-none}"
fi
n=${#tests[@]}; failed=(); skipped=(); printed=0; running=0
# Prints the finished tests that come next in list order (a test's .rc file appears when it is done).
flush() {
  local t rc
  while (( printed < n )) && [[ -e "$D/$printed.rc" ]]; do
    t="${tests[printed]}"; rc="$(<"$D/$printed.rc")"
    if (( GH )); then echo "::group::$t"; cat "$D/$printed.out"; echo "::endgroup::"; fi
    if (( rc == 77 )); then
      skipped+=("$t")
      if (( ! GH && ! Q )); then echo "SKIP $t"; fi
    elif (( rc )); then
      failed+=("$t")
      if (( ! GH )); then echo "FAIL $t"; { grep -E "^(FAIL|not ok|Error|error:)" "$D/$printed.out" | head -10; tail -"${HOST_TESTS_FAIL_TAIL:-5}" "$D/$printed.out"; }; fi
    elif (( ! Q && ! GH )); then echo "ok   $t"; fi
    printed=$((printed + 1))
  done
}
for i in "${!tests[@]}"; do
  while (( running >= J )); do wait -n; running=$((running - 1)); flush; done
  t="${tests[i]}"
  case "$t" in *.py) run=(python3 "$t");; *) run=(bash "$t");; esac
  ( "${run[@]}" >"$D/$i.out" 2>&1; echo $? >"$D/$i.rc" ) &
  running=$((running + 1))
done
while (( running > 0 )); do wait -n; running=$((running - 1)); flush; done
flush
bad_skip=()
if [[ -n "$SKIPALLOW" ]]; then
  allow=" $(grep -vE '^\s*(#|$)' "$SKIPALLOW" | tr -d '\r' | tr '\n' ' ') "
  for t in ${skipped[@]+"${skipped[@]}"}; do [[ "$allow" == *" $t "* ]] || bad_skip+=("$t"); done
fi
over=0; [[ -n "$MAXSKIP" ]] && (( ${#skipped[@]} > MAXSKIP )) && over=1
npass=$((n - ${#failed[@]} - ${#skipped[@]}))
echo "host tests: $npass/$((n + ${#missing[@]})) pass, ${#skipped[@]} skipped${skipped:+ (${skipped[*]})}${failed:+; failed: ${failed[*]}}${missing:+; listed but missing: ${missing[*]}}${bad_skip:+; skipped but not in the allowlist: ${bad_skip[*]}}$( (( over )) && echo "; more than $MAXSKIP skipped")"
(( ${#failed[@]} == 0 && ${#missing[@]} == 0 && ${#bad_skip[@]} == 0 && over == 0 ))
