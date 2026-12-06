/*
 * BBK Book 2 peripheral tests
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include <glib/gstdio.h>
#include "qemu/bswap.h"
#include "qobject/qlist.h"
#include "libqtest.h"

#define INTC_BASE 0x10001000
#define INTC_ICSR  (INTC_BASE + 0x00)
#define INTC_ICMR  (INTC_BASE + 0x04)
#define INTC_ICMSR (INTC_BASE + 0x08)
#define INTC_ICMCR (INTC_BASE + 0x0c)
#define INTC_ICPR  (INTC_BASE + 0x10)

typedef struct Book2Test {
    QTestState *qts;
    char *dir;
    char *image;
} Book2Test;

static void book2_setup(Book2Test *s, const void *opaque)
{
    const char boot0[8192] = { 0 };
    g_autoptr(GError) err = NULL;
    g_auto(GStrv) parts = NULL;
    g_autofree char *machine = NULL;
    g_autofree char *quoted = NULL;
    bool written;

    /* The qtest accelerator never runs the CPU; only the loader needs data. */
    s->dir = g_dir_make_tmp("book2-test-XXXXXX", &err);
    g_assert_no_error(err);
    s->image = g_build_filename(s->dir, "msc0.img", NULL);
    written = g_file_set_contents(s->image, boot0, sizeof(boot0), &err);
    g_assert_no_error(err);
    g_assert_true(written);

    /* Escape commas for -machine QemuOpts, then quote for the command line. */
    parts = g_strsplit(s->image, ",", -1);
    machine = g_strjoinv(",,", parts);
#ifdef _WIN32
    quoted = g_strdup_printf("\"%s\"", machine);
#else
    quoted = g_shell_quote(machine);
#endif
    s->qts = qtest_initf("-machine book2,msc0-image=%s", quoted);
}

static void book2_teardown(Book2Test *s, const void *opaque)
{
    qtest_quit(s->qts);
    g_assert_cmpint(g_unlink(s->image), ==, 0);
    g_assert_cmpint(g_rmdir(s->dir), ==, 0);
    g_free(s->image);
    g_free(s->dir);
}

static char *book2_intc_path(QTestState *qts)
{
    const char *path = "/machine/unattached";
    g_autoptr(QDict) reply = qtest_qmp(
        qts, "{'execute': 'qom-list', 'arguments': {'path': %s}}", path);
    QList *children;
    QListEntry *entry;

    g_assert_true(qdict_haskey(reply, "return"));
    children = qdict_get_qlist(reply, "return");
    g_assert_nonnull(children);
    QLIST_FOREACH_ENTRY(children, entry) {
        QDict *child = qobject_to(QDict, qlist_entry_obj(entry));

        if (!strcmp(qdict_get_str(child, "type"), "child<book2-intc>")) {
            return g_strdup_printf("%s/%s", path, qdict_get_str(child, "name"));
        }
    }
    g_assert_not_reached();
}

static void test_intc(Book2Test *s, const void *opaque)
{
    QTestState *qts = s->qts;
    g_autofree char *intc = book2_intc_path(qts);

    g_assert_cmphex(qtest_readl(qts, INTC_ICMR), ==, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, INTC_ICSR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, INTC_ICPR), ==, 0);
    qtest_irq_intercept_out_named(qts, intc, "sysbus-irq");

    /* IRQ0 is not connected to a Book2 peripheral. */
    qtest_set_irq_in(qts, intc, NULL, 0, 1);
    g_assert_cmphex(qtest_readl(qts, INTC_ICSR), ==, 1);
    g_assert_cmphex(qtest_readl(qts, INTC_ICPR), ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));

    qtest_writel(qts, INTC_ICMCR, 1);
    g_assert_cmphex(qtest_readl(qts, INTC_ICMR), ==, UINT32_MAX - 1);
    g_assert_cmphex(qtest_readl(qts, INTC_ICPR), ==, 1);
    g_assert_true(qtest_get_irq(qts, 0));

    /* Writes to the two read-only status registers cannot clear the input. */
    qtest_writel(qts, INTC_ICSR, 0);
    qtest_writel(qts, INTC_ICPR, 0);
    g_assert_cmphex(qtest_readl(qts, INTC_ICSR), ==, 1);
    g_assert_cmphex(qtest_readl(qts, INTC_ICPR), ==, 1);

    qtest_writel(qts, INTC_ICMSR, 1);
    g_assert_cmphex(qtest_readl(qts, INTC_ICMR), ==, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, INTC_ICSR), ==, 1);
    g_assert_cmphex(qtest_readl(qts, INTC_ICPR), ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));

    qtest_writel(qts, INTC_ICMR, 0xa5a5a5a4);
    g_assert_cmphex(qtest_readl(qts, INTC_ICMR), ==, 0xa5a5a5a4);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_set_irq_in(qts, intc, NULL, 0, 0);
    g_assert_cmphex(qtest_readl(qts, INTC_ICSR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, INTC_ICPR), ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));

    qtest_set_irq_in(qts, intc, NULL, 0, 1);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, INTC_ICMR), ==, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, INTC_ICSR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, INTC_ICPR), ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));
}

#define MSC_BASE   0x10021000
#define MSC_STRPCL (MSC_BASE + 0x00)
#define MSC_CMDAT  (MSC_BASE + 0x0c)
#define MSC_BLKLEN (MSC_BASE + 0x18)
#define MSC_NOB    (MSC_BASE + 0x1c)
#define MSC_SNOB   (MSC_BASE + 0x20)
#define MSC_IREG   (MSC_BASE + 0x28)
#define MSC_CMD    (MSC_BASE + 0x2c)
#define MSC_ARG    (MSC_BASE + 0x30)
#define MSC_RXFIFO (MSC_BASE + 0x38)
#define MSC_TXFIFO (MSC_BASE + 0x3c)

#define MSC_START_OP  (1u << 2)
#define MSC_CLOCK_ON  (1u << 1)
#define MSC_R1        1u
#define MSC_DATA_EN   (1u << 3)
#define MSC_WRITE     (1u << 4)
#define MSC_EOT       (1u << 0)
#define MSC_END_RES   (1u << 2)
#define MSC_RX_READY  (1u << 5)
#define MSC_TX_READY  (1u << 6)

static void msc_start(QTestState *qts, uint8_t cmd, uint32_t arg,
                      uint32_t cmdat)
{
    qtest_writeb(qts, MSC_CMD, cmd);
    qtest_writel(qts, MSC_ARG, arg);
    qtest_writel(qts, MSC_CMDAT, cmdat);
    qtest_writew(qts, MSC_STRPCL, MSC_START_OP | MSC_CLOCK_ON);
}

static void test_msc(Book2Test *s, const void *opaque)
{
    QTestState *qts = s->qts;
    uint8_t block[512];
    g_autofree char *image = NULL;
    g_autoptr(GError) err = NULL;
    size_t len;
    bool read_ok;

    /* Select the emulated card (RCA 1) before accessing its data. */
    msc_start(qts, 7, 1u << 16, MSC_R1);
    qtest_clock_step(qts, 100000); /* command response: 100 us */
    qtest_writew(qts, MSC_BLKLEN, sizeof(block));
    qtest_writew(qts, MSC_NOB, 1);

    for (unsigned i = 0; i < sizeof(block); i++) {
        block[i] = i * 29 + i / 256;
    }
    msc_start(qts, 24, 1, MSC_R1 | MSC_DATA_EN | MSC_WRITE);
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(qtest_readw(qts, MSC_IREG) & (MSC_TX_READY | MSC_EOT),
                    ==, MSC_TX_READY);
    for (unsigned i = 0; i < sizeof(block); i += 4) {
        qtest_writel(qts, MSC_TXFIFO, ldl_le_p(block + i));
    }
    g_assert_cmphex(qtest_readw(qts, MSC_IREG) & (MSC_TX_READY | MSC_EOT),
                    ==, MSC_EOT);
    read_ok = g_file_get_contents(s->image, &image, &len, &err);
    g_assert_no_error(err);
    g_assert_true(read_ok);
    g_assert_cmpuint(len, >=, 2 * sizeof(block));
    g_assert_cmpmem(image + sizeof(block), sizeof(block), block, sizeof(block));

    msc_start(qts, 17, 1, MSC_R1 | MSC_DATA_EN);
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(qtest_readw(qts, MSC_IREG) & (MSC_END_RES | MSC_RX_READY),
                    ==, MSC_END_RES);
    qtest_clock_step(qts, 284000); /* data available at 512 * 0.75 us */
    g_assert_cmphex(qtest_readw(qts, MSC_IREG) & (MSC_RX_READY | MSC_EOT),
                    ==, MSC_RX_READY);

    /* Mix narrow reads with 32-bit reads at a non-word-aligned FIFO offset. */
    g_assert_cmphex(qtest_readw(qts, MSC_RXFIFO), ==, lduw_le_p(block));
    for (unsigned i = 2; i + 4 <= sizeof(block); i += 4) {
        uint32_t expected = ldl_le_p(block + i);

        g_assert_cmphex(qtest_readl(qts, MSC_RXFIFO), ==, expected);
    }
    g_assert_cmphex(qtest_readw(qts, MSC_IREG) & MSC_EOT, ==, 0);
    g_assert_cmphex(qtest_readw(qts, MSC_RXFIFO), ==,
                    lduw_le_p(block + sizeof(block) - 2));
    g_assert_cmphex(qtest_readw(qts, MSC_IREG) & (MSC_RX_READY | MSC_EOT),
                    ==, MSC_EOT);
    g_assert_cmphex(qtest_readw(qts, MSC_SNOB), ==, 0);
}

#ifdef CONFIG_PIXMAN
#define LCD_BASE    0x13050000
#define LCD_CFG     (LCD_BASE + 0x000)
#define LCD_DAH     (LCD_BASE + 0x010)
#define LCD_DAV     (LCD_BASE + 0x014)
#define LCD_CTRL    (LCD_BASE + 0x030)
#define LCD_DA(n)   (LCD_BASE + 0x040 + (n) * 0x10)
#define LCD_OSDC    (LCD_BASE + 0x100)
#define LCD_OSDCTRL (LCD_BASE + 0x104)
#define LCD_KEY0    (LCD_BASE + 0x110)
#define LCD_XYP0    (LCD_BASE + 0x120)
#define LCD_NEWDES  (1u << 28)
#define LCD_KEYEN   (1u << 31)
#define LCD_KEYMD   (1u << 30)
#define LCD_RGB565  4
#define LCD_ENABLE  (1u << 3)
#define LCD_OSDEN   1u
#define LCD_FG0EN   (1u << 3)
#define LCD_FG1EN   (1u << 4)

#define PANEL_WIDTH  4
#define PANEL_HEIGHT 2
#define FRAME_PIXELS (PANEL_WIDTH * PANEL_HEIGHT)
#define ROW_BYTES    (PANEL_WIDTH * 2)
#define FG1_OFF_WORDS 1
#define FG1_STRIDE   (ROW_BYTES + FG1_OFF_WORDS * 4)
#define DESC_FG0 0x10000
#define DESC_FG1 0x10020
#define DATA_FG0 0x11000
#define DATA_FG1 0x12000

#define RED   0xff0000u
#define GREEN 0x00ff00u
#define BLUE  0x0000ffu
#define WHITE 0xffffffu

static void lcd_descriptor(QTestState *qts, uint32_t desc, uint32_t src,
                           unsigned w, unsigned h, unsigned off_words)
{
    /* A self-linked extended DMA descriptor; OFFSIZE is in 32-bit words. */
    const uint32_t words[] = { desc, src, 0, w * h / 2, off_words, 0, 0,
                               (h << 16) | w };

    for (unsigned i = 0; i < G_N_ELEMENTS(words); i++) {
        qtest_writel(qts, desc + 4 * i, words[i]);
    }
}

static void lcd_check_frame(QTestState *qts, const char *ppm,
                            const uint32_t expected[FRAME_PIXELS])
{
    g_autofree char *data = NULL;
    g_autofree char *header = g_strdup_printf("P6\n%d %d\n255\n",
                                               PANEL_WIDTH, PANEL_HEIGHT);
    g_autoptr(GError) err = NULL;
    size_t len, header_len = strlen(header);
    bool read_ok;

    qtest_qmp_assert_success(qts, "{'execute': 'screendump', 'arguments':"
                            " {'filename': %s, 'format': 'ppm'}}", ppm);
    read_ok = g_file_get_contents(ppm, &data, &len, &err);
    g_assert_no_error(err);
    g_assert_true(read_ok);
    g_assert_cmpuint(len, ==, header_len + 3 * FRAME_PIXELS);
    g_assert_cmpmem(data, header_len, header, header_len);
    for (unsigned i = 0; i < FRAME_PIXELS; i++) {
        const uint8_t *p = (const uint8_t *)data + header_len + 3 * i;
        uint32_t rgb = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];

        g_assert_cmphex(rgb, ==, expected[i]);
    }
}

static void test_lcd(Book2Test *s, const void *opaque)
{
    QTestState *qts = s->qts;
    g_autofree char *ppm = g_build_filename(s->dir, "lcd.ppm", NULL);
    uint32_t expected[FRAME_PIXELS] = {
        RED, GREEN, BLUE, BLUE,
        BLUE, BLUE, BLUE, BLUE,
    };

    /* Start with two tightly packed planes so scanout can cache the RAM. */
    for (unsigned i = 0; i < FRAME_PIXELS; i++) {
        qtest_writew(qts, DATA_FG1 + 2 * i, 0x001f);
    }
    /* FG0 is a red/green 2x1 overlay. */
    qtest_writew(qts, DATA_FG0, 0xf800);
    qtest_writew(qts, DATA_FG0 + 2, 0x07e0);
    lcd_descriptor(qts, DESC_FG0, DATA_FG0, 2, 1, 0);
    lcd_descriptor(qts, DESC_FG1, DATA_FG1, PANEL_WIDTH, PANEL_HEIGHT, 0);
    qtest_writel(qts, LCD_CFG, LCD_NEWDES);
    qtest_writel(qts, LCD_DAH, PANEL_WIDTH);
    qtest_writel(qts, LCD_DAV, PANEL_HEIGHT);
    qtest_writel(qts, LCD_DA(0), DESC_FG0);
    qtest_writel(qts, LCD_DA(1), DESC_FG1);
    qtest_writel(qts, LCD_OSDC, LCD_OSDEN | LCD_FG0EN | LCD_FG1EN);
    qtest_writel(qts, LCD_OSDCTRL, LCD_RGB565);
    qtest_writel(qts, LCD_CTRL, LCD_RGB565 | LCD_ENABLE);
    qtest_clock_step(qts, 20000000);
    lcd_check_frame(qts, ppm, expected);

    /* Change only the second row without moving or reloading either plane. */
    qtest_writew(qts, DATA_FG1 + ROW_BYTES, 0x07e0);
    expected[PANEL_WIDTH] = GREEN;
    lcd_check_frame(qts, ppm, expected);

    /* The descriptor and frame addresses stay fixed as FG0 changes, too. */
    qtest_writew(qts, DATA_FG0 + 2, 0xffff);
    expected[1] = WHITE;
    lcd_check_frame(qts, ppm, expected);

    /* KEYMD=0 hides only red; KEYMD=1 hides only non-red overlay pixels. */
    qtest_writel(qts, LCD_KEY0, LCD_KEYEN | RED);
    expected[0] = BLUE;
    lcd_check_frame(qts, ppm, expected);

    qtest_writel(qts, LCD_KEY0, LCD_KEYEN | LCD_KEYMD | RED);
    expected[0] = RED;
    expected[1] = BLUE;
    lcd_check_frame(qts, ppm, expected);

    /* Move FG0 without touching its pixels: the old location is restored. */
    qtest_writel(qts, LCD_XYP0, (1u << 16) | 2);
    expected[0] = BLUE;
    expected[PANEL_WIDTH + 2] = RED;
    lcd_check_frame(qts, ppm, expected);

    /* Add a padding word before row 1 and let DMA fetch the descriptor. */
    qtest_writel(qts, DATA_FG1 + ROW_BYTES, 0);
    for (unsigned x = 0; x < PANEL_WIDTH; x++) {
        qtest_writew(qts, DATA_FG1 + FG1_STRIDE + 2 * x, 0xffff);
    }
    lcd_descriptor(qts, DESC_FG1, DATA_FG1, PANEL_WIDTH, PANEL_HEIGHT,
                   FG1_OFF_WORDS);
    qtest_clock_step(qts, 20000000);
    expected[PANEL_WIDTH] = WHITE;
    expected[PANEL_WIDTH + 1] = WHITE;
    expected[PANEL_WIDTH + 3] = WHITE;
    lcd_check_frame(qts, ppm, expected);

    g_assert_cmpint(g_unlink(ppm), ==, 0);
}
#endif

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    if (qtest_has_machine("book2")) {
        qtest_add("/book2/intc", Book2Test, NULL,
                  book2_setup, test_intc, book2_teardown);
        qtest_add("/book2/msc", Book2Test, NULL,
                  book2_setup, test_msc, book2_teardown);
#ifdef CONFIG_PIXMAN
        qtest_add("/book2/lcd", Book2Test, NULL,
                  book2_setup, test_lcd, book2_teardown);
#endif
    }
    return g_test_run();
}
