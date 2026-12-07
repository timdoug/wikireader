/*
 * Epson C33 helper definitions
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

DEF_HELPER_FLAGS_2(raise, TCG_CALL_NO_WG, noreturn, env, i32)
DEF_HELPER_FLAGS_2(raise_unit, TCG_CALL_NO_WG, noreturn, env, i32)
DEF_HELPER_FLAGS_1(get_psr, TCG_CALL_NO_WG_SE, i32, env)
DEF_HELPER_FLAGS_2(set_psr, 0, void, env, i32)
