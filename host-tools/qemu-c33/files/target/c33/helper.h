/*
 * Epson C33 helper definitions
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

DEF_HELPER_FLAGS_2(raise, TCG_CALL_NO_WG, noreturn, env, i32)
DEF_HELPER_FLAGS_2(raise_unit, TCG_CALL_NO_WG, noreturn, env, i32)
DEF_HELPER_FLAGS_1(get_psr, TCG_CALL_NO_WG_SE, i32, env)
DEF_HELPER_FLAGS_2(set_psr, 0, void, env, i32)

DEF_HELPER_FLAGS_3(fadd_s, TCG_CALL_NO_RWG, i32, env, i32, i32)
DEF_HELPER_FLAGS_3(fsub_s, TCG_CALL_NO_RWG, i32, env, i32, i32)
DEF_HELPER_FLAGS_3(fmul_s, TCG_CALL_NO_RWG, i32, env, i32, i32)
DEF_HELPER_FLAGS_3(fdiv_s, TCG_CALL_NO_RWG, i32, env, i32, i32)
DEF_HELPER_FLAGS_3(fadd_d, TCG_CALL_NO_RWG, i64, env, i64, i64)
DEF_HELPER_FLAGS_3(fsub_d, TCG_CALL_NO_RWG, i64, env, i64, i64)
DEF_HELPER_FLAGS_3(fmul_d, TCG_CALL_NO_RWG, i64, env, i64, i64)
DEF_HELPER_FLAGS_3(fdiv_d, TCG_CALL_NO_RWG, i64, env, i64, i64)
DEF_HELPER_FLAGS_2(itof_s, TCG_CALL_NO_RWG, i32, env, i32)
DEF_HELPER_FLAGS_2(ftoi_s, TCG_CALL_NO_RWG, i32, env, i32)
DEF_HELPER_FLAGS_2(itof_d, TCG_CALL_NO_RWG, i64, env, i32)
DEF_HELPER_FLAGS_2(utof_d, TCG_CALL_NO_RWG, i64, env, i32)
DEF_HELPER_FLAGS_2(ftoi_d, TCG_CALL_NO_RWG, i32, env, i64)
DEF_HELPER_FLAGS_2(ftou_d, TCG_CALL_NO_RWG, i32, env, i64)
DEF_HELPER_FLAGS_2(fcvt_d_s, TCG_CALL_NO_RWG, i64, env, i32)
DEF_HELPER_FLAGS_2(fcvt_s_d, TCG_CALL_NO_RWG, i32, env, i64)
DEF_HELPER_FLAGS_3(fcmp_s, 0, void, env, i32, i32)
DEF_HELPER_FLAGS_3(fcmp_d, 0, void, env, i64, i64)
DEF_HELPER_FLAGS_2(crc32, TCG_CALL_NO_RWG_SE, i32, i32, i32)
DEF_HELPER_FLAGS_2(mul8x4, TCG_CALL_NO_RWG_SE, i32, i32, i32)
DEF_HELPER_FLAGS_2(vector, TCG_CALL_NO_RWG, void, env, i32)
DEF_HELPER_FLAGS_2(vmsk, TCG_CALL_NO_RWG, i32, env, i32)
DEF_HELPER_FLAGS_2(addsat, TCG_CALL_NO_RWG_SE, i32, i32, i32)
