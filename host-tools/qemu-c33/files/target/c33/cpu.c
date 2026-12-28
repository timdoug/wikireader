/*
 * QEMU Epson C33 CPU
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/qemu-print.h"
#include "cpu.h"
#include "exec/translation-block.h"
#include "accel/tcg/cpu-ops.h"
#include "tcg/tcg.h"
#include "fpu/softfloat-helpers.h"

static void c33_cpu_set_pc(CPUState *cs, vaddr value)
{
    cpu_env(cs)->pc = value & ~1u;
}

static vaddr c33_cpu_get_pc(CPUState *cs)
{
    return cpu_env(cs)->pc;
}

static TCGTBCPUState c33_get_tb_cpu_state(CPUState *cs)
{
    return (TCGTBCPUState){ .pc = cpu_env(cs)->pc };
}

static void c33_cpu_synchronize_from_tb(CPUState *cs,
                                        const TranslationBlock *tb)
{
    tcg_debug_assert(!tcg_cflags_has(cs, CF_PCREL));
    cpu_env(cs)->pc = tb->pc;
}

static void c33_restore_state_to_opc(CPUState *cs,
                                     const TranslationBlock *tb,
                                     const uint64_t *data)
{
    CPUC33State *env = cpu_env(cs);

    env->pc = data[0];
    if (data[1] & C33_UNIT_RESTORE_SP) {
        env->sp = env->unit_sp;
    }
}

static int c33_cpu_mmu_index(CPUState *cs, bool ifetch)
{
    return MMU_USER_IDX;
}

static void c33_cpu_reset_hold(Object *obj, ResetType type)
{
    CPUState *cs = CPU(obj);
    C33CPU *cpu = C33_CPU(cs);
    C33CPUClass *ccc = C33_CPU_GET_CLASS(obj);

    if (ccc->parent_phases.hold) {
        ccc->parent_phases.hold(obj, type);
    }

    memset(&cpu->env, 0, offsetof(CPUC33State, end_reset_fields));
    c33_set_psr(&cpu->env, C33_PSR_USER);
    cpu->env.idir = 0x06000000;
    cpu->env.lock_addr = -1;
    /*
     * The first signaling NaN, then the first quiet one, quieted. An invalid
     * operation gives a positive NaN with every fraction bit set. The
     * inexact flag has no reader; with it set, softfloat uses the host FPU
     * for normal operands.
     */
    set_float_rounding_mode(float_round_nearest_even, &cpu->env.fp_status);
    set_float_2nan_prop_rule(float_2nan_prop_s_ab, &cpu->env.fp_status);
    set_float_default_nan_pattern(0b01111111, &cpu->env.fp_status);
    set_float_exception_flags(float_flag_inexact, &cpu->env.fp_status);
    cs->exception_index = -1;
}

static void c33_cpu_realizefn(DeviceState *dev, Error **errp)
{
    CPUState *cs = CPU(dev);
    C33CPUClass *ccc = C33_CPU_GET_CLASS(dev);
    Error *local_err = NULL;

    cpu_common_realize(cs, &local_err);
    if (local_err != NULL) {
        error_propagate(errp, local_err);
        return;
    }

    c33_cpu_register_gdb_regs(cs);
    qemu_init_vcpu(cs);
    cpu_reset(cs);

    ccc->parent_realize(dev, errp);
}

static ObjectClass *c33_cpu_class_by_name(const char *cpu_model)
{
    ObjectClass *oc;
    char *typename;

    typename = g_strdup_printf(C33_CPU_TYPE_NAME("%s"), cpu_model);
    oc = object_class_by_name(typename);
    g_free(typename);

    return oc;
}

static void c33_any_initfn(Object *obj)
{
}

static const TCGCPUOps c33_tcg_ops = {
    .guest_default_memory_order = 0,
    .mttcg_supported = true,

    .initialize = c33_translate_init,
    .translate_code = c33_translate_code,
    .get_tb_cpu_state = c33_get_tb_cpu_state,
    .synchronize_from_tb = c33_cpu_synchronize_from_tb,
    .restore_state_to_opc = c33_restore_state_to_opc,
    .mmu_index = c33_cpu_mmu_index,
};

static void c33_cpu_class_init(ObjectClass *oc, const void *data)
{
    C33CPUClass *ccc = C33_CPU_CLASS(oc);
    CPUClass *cc = CPU_CLASS(ccc);
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    device_class_set_parent_realize(dc, c33_cpu_realizefn,
                                    &ccc->parent_realize);
    resettable_class_set_parent_phases(rc, NULL, c33_cpu_reset_hold, NULL,
                                       &ccc->parent_phases);

    cc->class_by_name = c33_cpu_class_by_name;
    cc->dump_state = c33_cpu_dump_state;
    cc->set_pc = c33_cpu_set_pc;
    cc->get_pc = c33_cpu_get_pc;
    cc->gdb_core_xml_file = "c33-core.xml";
    cc->gdb_read_register = c33_cpu_gdb_read_register;
    cc->gdb_write_register = c33_cpu_gdb_write_register;
    cc->tcg_ops = &c33_tcg_ops;
}

static const TypeInfo c33_cpus_type_infos[] = {
    { /* base class should be registered first */
        .name = TYPE_C33_CPU,
        .parent = TYPE_CPU,
        .instance_size = sizeof(C33CPU),
        .instance_align = __alignof(C33CPU),
        .abstract = true,
        .class_size = sizeof(C33CPUClass),
        .class_init = c33_cpu_class_init,
    },
    {
        .parent = TYPE_C33_CPU,
        .instance_init = c33_any_initfn,
        .name = C33_CPU_TYPE_NAME("any"),
    },
};

DEFINE_TYPES(c33_cpus_type_infos)
