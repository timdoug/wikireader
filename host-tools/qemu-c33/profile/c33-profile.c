/*
 * QEMU plugin: count the executions of each translated block and write
 * them at exit, one line per block: address, instructions, count and the
 * code bytes in hex. profile.py totals the file by function.
 *
 *   qemu-c33 -plugin libc33-profile.so[,out=FILE][,every=SECONDS] PROGRAM ...
 *
 * With every=, the file is also written at that interval, for a program that
 * is killed or that ends in a signal.
 */
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <qemu-plugin.h>
QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;
typedef struct {
    uint64_t pc;
    uint32_t n, bytes;
    uint8_t *code;
    struct qemu_plugin_scoreboard *sb;
} Block;

static GHashTable *blocks;
static GMutex lock;
static char *out = "c33-profile.txt";
static int every;

static void tb_trans(struct qemu_plugin_tb *tb, void *u)
{
    size_t n = qemu_plugin_tb_n_insns(tb);
    uint64_t pc = qemu_plugin_tb_vaddr(tb), key = pc << 12 | n;
    g_mutex_lock(&lock);
    Block *b = g_hash_table_lookup(blocks, &key);
    if (!b) {
        b = g_new0(Block, 1);
        b->pc = pc;
        b->n = n;
        /* A unit is at most six halfwords: a branch and the slot, each
         * with two prefixes. */
        b->code = g_malloc(n * 12);
        for (size_t i = 0; i < n; i++) {
            struct qemu_plugin_insn *in = qemu_plugin_tb_get_insn(tb, i);
            size_t s = qemu_plugin_insn_size(in);
            qemu_plugin_insn_data(in, b->code + b->bytes, s);
            b->bytes += s;
        }
        b->sb = qemu_plugin_scoreboard_new(8);
        uint64_t *k = g_new(uint64_t, 1);
        *k = key;
        g_hash_table_insert(blocks, k, b);
    }
    g_mutex_unlock(&lock);
    qemu_plugin_register_vcpu_tb_exec_inline_per_vcpu(tb, QEMU_PLUGIN_INLINE_ADD_U64,
        qemu_plugin_scoreboard_u64(b->sb), 1);
}

static void write_counts(void)
{
    g_autofree char *tmp = g_strconcat(out, ".tmp", NULL);
    FILE *f = fopen(tmp, "w");
    GHashTableIter it;
    void *k;
    Block *b;

    if (!f) {
        perror(tmp);
        return;
    }
    g_mutex_lock(&lock);
    g_hash_table_iter_init(&it, blocks);
    while (g_hash_table_iter_next(&it, &k, (void **)&b)) {
        uint64_t c = qemu_plugin_u64_sum(qemu_plugin_scoreboard_u64(b->sb));
        if (!c)
            continue;
        fprintf(f, "%" PRIx64 " %u %" PRIu64 " ", b->pc, b->n, c);
        for (uint32_t i = 0; i < b->bytes; i++)
            fprintf(f, "%02x", b->code[i]);
        fputc('\n', f);
    }
    g_mutex_unlock(&lock);
    fclose(f);
    rename(tmp, out);
}

static void at_exit(void *p)
{
    write_counts();
}

static gpointer writer(gpointer p)
{
    for (;;) {
        g_usleep(every * G_USEC_PER_SEC);
        write_counts();
    }
    return NULL;
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info, int argc, char **argv)
{
    for (int i = 0; i < argc; i++) {
        if (g_str_has_prefix(argv[i], "out="))
            out = g_strdup(argv[i] + 4);
        else if (g_str_has_prefix(argv[i], "every="))
            every = atoi(argv[i] + 6);
    }
    blocks = g_hash_table_new(g_int64_hash, g_int64_equal);
    qemu_plugin_register_vcpu_tb_trans_cb(id, tb_trans, NULL);
    qemu_plugin_register_atexit_cb(id, at_exit, NULL);
    if (every > 0)
        g_thread_unref(g_thread_new("counts", writer, NULL));
    return 0;
}
