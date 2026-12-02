#!/usr/bin/env bash
# Host test for KZ3_SIXTY_STEP (port/spu/kz3_sixty.c): tools/smoke/test_sixty_step.c drives transliterations of the
# GameWorld::Update physics drain (1.14 0x7C9FF0-0x7CA288) and InputMap::Update (0x4DCB80) through the real hook
# functions. Negative controls (14): each mutated copy of kz3_sixty.c below must FAIL the same test. No game data, no GPU.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_sixty_step.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
S="$ROOT/port/spu"
O="$ROOT/build/smoke-host/sixty_step"; mkdir -p "$O/mut"
CC="${CC:-cc}"
W="-std=gnu11 -Wall -Wextra -Werror -O1 -g"
$CC $W -I"$S" "$ROOT/tools/smoke/test_sixty_step.c" "$S/kz3_sixty.c" -o "$O/t"
"$O/t"
neg() {   # name, sed expression: the mutated kz3_sixty.c must FAIL the test
  sed "$2" "$S/kz3_sixty.c" > "$O/mut/kz3_sixty_$1.c"
  if cmp -s "$S/kz3_sixty.c" "$O/mut/kz3_sixty_$1.c"; then echo "[test_sixty_step] FAIL: mutation '$1' did not change the source"; exit 1; fi
  $CC $W -Wno-unused-parameter -Wno-unused-but-set-variable -Wno-unused-variable -Wno-unused-function -I"$S" \
      "$ROOT/tools/smoke/test_sixty_step.c" "$O/mut/kz3_sixty_$1.c" -o "$O/t_$1"
  if "$O/t_$1" >"$O/t_$1.log" 2>&1; then echo "[test_sixty_step] FAIL: negative control '$1' not detected"; exit 1; fi
  echo "[test_sixty_step] negative control '$1': detected ($(grep -c 'FAIL' "$O/t_$1.log") failed checks) (PASS)"
}
# SIXTY_BROKEN_HOLD_HALF: hold the drain on !r26 (not a full slot) instead of !r28 (not due)
neg hold_half    's#^\(.*int due = .*\);\(.*/\*SX:DUE\*/\)#\1 \&\& m->r8(m->u, W + KZ3_SX_W_E5) == 0;\2#'
# SIXTY_BROKEN_NO_RESTORE: the stash is never written back
neg no_restore   's#^.*/\*SX:RESTORE\*/.*$#    (void)m;#'
# SIXTY_BROKEN_COUNT_FRAMES: today's rule with the fix "on" (never a no-slot frame)
neg count_frames 's#^\(.*int noslot = \).*\(/\*SX:NOSLOT\*/\)#\1 0; \2#'
# SIXTY_BROKEN_NO_FROZEN: refinement (ii) dropped, a frozen clock holds taps
neg no_frozen    's#^\(.*int noslot = s->valid \&\& !consumed\) \&\& t78 != s->t78;\(.*/\*SX:NOSLOT\*/\)#\1;\2#'
# SIXTY_BROKEN_GLOBAL_STATE: refinement (iii) dropped, one latch state shared by every InputMap
neg global_state 's#^.*/\*SX:PERM\*/.*$#    return \&S.ms[0];#'
# SIXTY_BROKEN_NO_LINGER: only the tap window withheld (a re-press during a desc+0x1C linger clears on a no-slot frame)
neg no_linger    '/SX:LINGER/s#\&\& sx_unseen#\&\& 0 \&\& sx_unseen#'
# SIXTY_BROKEN_PLAN_RULE: every active +8 >= 3 entry withheld (a held button's release is seen one slot late)
neg plan_rule    '/SX:LINGER/s#\&\& sx_unseen(M, e, m->r32(m->u, e + KZ3_SX_E_ID)) ##'
# SIXTY_BROKEN_NO_LGBACK: the lingering entry's own +8 is not put back after the call
neg no_lgback    '/SX:LGBACK/s#{ m->w32(m->u, S.lg\[i\].e + KZ3_SX_E_CNT, S.lg\[i\].cnt); break; }#break;#'
# SIXTY_BROKEN_NO_DEFER: the hold decided before 0x14EBB4 (a listener switching to mode >= 3 strands the stash)
neg no_defer     's#^.*/\*SX:DEFER\*/.*$#    sx_hold(m, W);#'
# SIXTY_BROKEN_NO_WCHECK: a late restore written into whatever world comes next
neg no_wcheck    '/SX:WCHECK/s#S.stash_w == W#1#'
# SIXTY_BROKEN_GATE_GE30: active at limit 30
neg gate_ge30    '/SX:GATE/s#limit > 30#limit >= 30#'
# SIXTY_BROKEN_GATE_NOLIMIT: the limit is ignored
neg gate_nolimit '/SX:GATE/s#env == 1 \&\& limit > 30#env == 1#'
# SIXTY_BROKEN_ENV_UNSET_ON: an unset KZ3_SIXTY_STEP reads as on
neg env_unset_on "/SX:ENV/s#(e \&\& e\[0\] == '1' \&\& e\[1\] == 0)#(!e || (e[0] == '1' \&\& e[1] == 0))#"
# SIXTY_BROKEN_NO_SITE: a wrapper acts for every caller (0x7C5D6C has five other callers)
neg no_site      '/SX:SITE/s#lr == site \&\& ##'
echo "[test_sixty_step] PASS"
