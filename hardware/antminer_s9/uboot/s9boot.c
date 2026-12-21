// SPDX-License-Identifier: GPL-2.0-or-later
/* S9 inline FITs only. The prefix is a sorting hint, never a boot decision. */
#ifndef S9_HOST
#include <command.h>
#include <fdt_support.h>
#include <nand.h>
#include <time.h>
#include <linux/errno.h>
#endif

#define PAGE_BYTES 2048U
#define BLOCK_BYTES (128U << 10)
#define SLOT_BYTES (16U << 20)
#define FIT_LIMIT (14U << 20)
#define ROUND_PAGE(n) (((n) + PAGE_BYTES - 1) & ~(PAGE_BYTES - 1))

struct slot {
    unsigned id, generation, size;
    unsigned char *data;
    const char *check, *boot;
};

static unsigned bytes_read, selected, elapsed;
static struct mtd_info *flash;

static int fetch(struct slot *s, unsigned skip, unsigned count)
{
    unsigned base = (10U << 20) + s->id * SLOT_BYTES;
    unsigned off, dest = skip;

    if (skip > FIT_LIMIT || count > FIT_LIMIT - skip)
        return -1;
    for (off = base; count && off < base + SLOT_BYTES; off += BLOCK_BYTES) {
        size_t n;
        int ret = nand_block_isbad(flash, off);

        if (ret < 0)
            return -1;
        if (ret)
            continue;
        if (skip >= BLOCK_BYTES) {
            skip -= BLOCK_BYTES;
            continue;
        }
        n = BLOCK_BYTES - skip;
        if (n > count)
            n = count;
        size_t actual = n;
        ret = nand_read(flash, off + skip, &actual, s->data + dest);
        if ((ret && ret != -EUCLEAN) || actual != n)
            return -1;
        bytes_read += n;
        count -= n;
        dest += n;
        skip = 0;
    }
    return count ? -1 : 0;
}

static unsigned word(const unsigned char *p)
{
    return ((unsigned)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

static unsigned hint(struct slot *s)
{
    unsigned char *p = s->data;
    unsigned pos, names, len, size, first, end, g = 0;

    if (fetch(s, 0, PAGE_BYTES) || word(p) != 0xd00dfeed || word(p+20) != 17)
        return 0;
    s->size = word(p+4);
    pos = word(p+8);
    names = word(p+12);
    len = word(p+32);
    size = word(p+36);
    if (s->size < PAGE_BYTES || s->size > FIT_LIMIT || pos < 40 ||
        pos > PAGE_BYTES-8 || pos % 4 || names > s->size || names < pos ||
        size > names-pos || !len || len > PAGE_BYTES || len > s->size-names)
        return 0;
    first = names & ~(PAGE_BYTES-1);
    if (fetch(s, first, ROUND_PAGE(names+len)-first) ||
        word(p+pos) != 1 || word(p+pos+4))
        return 0;
    end = pos+size;
    if (end > PAGE_BYTES)
        end = PAGE_BYTES;
    pos += 8;
    while (pos+4 <= end) {
        unsigned token = word(p+pos), n, index, i;

        pos += 4;
        if (token == 1)
            return g;
        if (token == 4)
            continue;
        if (token != 3 || pos+8 > end)
            return 0;
        n = word(p+pos);
        index = word(p+pos+4);
        pos += 8;
        if (index >= len || n > end-pos)
            return 0;
        if (len-index >= sizeof("generation") &&
            !memcmp(p+names+index, "generation", sizeof("generation"))) {
            if (g || n != 9 || p[pos+8])
                return 0;
            for (i = 0; i < 8; ++i) {
                unsigned c = p[pos+i];
                if (c >= '0' && c <= '9')
                    g = 16*g+c-'0';
                else if (c >= 'a' && c <= 'f')
                    g = 16*g+c-'a'+10;
                else
                    return 0;
            }
            if (!g || g >= 100000000 || (g & 1) != s->id)
                return 0;
        }
        pos += (n+3) & ~3U;
    }
    return 0;
}

static int choose(struct slot *slots)
{
    unsigned start = get_timer(0), i, best;

    bytes_read = selected = 0;
    if (!flash || flash->writesize != PAGE_BYTES || flash->erasesize != BLOCK_BYTES ||
        flash->size < (42U << 20))
        return 1;
    for (i = 0; i < 2; ++i)
        slots[i].generation = hint(&slots[i]);
    best = slots[1].generation > slots[0].generation;
    for (i = 0; i < 2; ++i) {
        struct slot *s = &slots[best ^ i];
        unsigned char header[40];
        if (!s->generation)
            continue;
        memcpy(header, s->data, sizeof(header));
        if (fetch(s, 0, ROUND_PAGE(s->size)) ||
            memcmp(header, s->data, sizeof(header)) || run_command(s->check, 0))
            continue;
        selected = s->generation;
        elapsed = get_timer(start);
        if (!run_command(s->boot, 0))
            return 0;
    }
    return 1;
}

#ifndef S9_HOST
int ft_board_setup(void *blob, struct bd_info *bd)
{
    int node = fdt_path_offset(blob, "/chosen");
    char metric[80];

    const char *args = node < 0 ? NULL : fdt_getprop(blob, node, "bootargs", NULL);
    if (!args || strcmp(args, "console=null"))
        return 0;
    snprintf(metric, sizeof(metric), "console=null s9.boot=%u,%u,%u,%lu",
             selected, bytes_read, elapsed, get_timer(0));
    fdt_setprop_string(blob, node, "bootargs", metric);
    return 0;
}

static int do_s9boot(struct cmd_tbl *cmdtp, int flag, int argc, char *const argv[])
{
    struct slot slots[] = {
        {0, 0, 0, (unsigned char *)0x05000000, "iminfo 05000000", "bootm 05000000"},
        {1, 0, 0, (unsigned char *)0x06000000, "iminfo 06000000", "bootm 06000000"}
    };
    flash = get_nand_dev_by_index(0);
    return choose(slots);
}

U_BOOT_CMD(s9boot, 1, 0, do_s9boot, "boot newest valid S9 FIT", "");
#endif
