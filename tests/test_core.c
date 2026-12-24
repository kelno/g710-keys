/* Tests of g710_core.c, the part both builds share: `make check`. */
#include <stdio.h>
#include <string.h>

#include "../src/g710_core.h"

static int failures;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
    } while (0)

static void test_parse(void)
{
    G710Key k;
    CHECK(g710_parse_key("F13", &k) && k.usage == 0x68 && k.mods == 0);
    CHECK(g710_parse_key("f24", &k) && k.usage == 0x73);
    CHECK(g710_parse_key("F1", &k) && k.usage == 0x3A);
    CHECK(g710_parse_key("F12", &k) && k.usage == 0x45);
    CHECK(g710_parse_key("a", &k) && k.usage == 0x04);
    CHECK(g710_parse_key("Z", &k) && k.usage == 0x1D);
    CHECK(g710_parse_key("1", &k) && k.usage == 0x1E);
    CHECK(g710_parse_key("0", &k) && k.usage == 0x27);
    CHECK(g710_parse_key(" Ctrl + Shift+A ", &k) && k.usage == 0x04 && k.mods == (G710_MOD_CTRL | G710_MOD_SHIFT));
    CHECK(g710_parse_key("control+alt+win+F19", &k) && k.usage == 0x6E &&
          k.mods == (G710_MOD_CTRL | G710_MOD_ALT | G710_MOD_WIN));
    CHECK(g710_parse_key("none", &k) && k.usage == 0 && k.mods == 0);
    CHECK(g710_parse_key("Ctrl+none", &k) && k.usage == 0 && k.mods == 0);
    CHECK(g710_parse_key("", &k) && k.usage == 0);
    CHECK(!g710_parse_key("F25", &k));
    CHECK(!g710_parse_key("F0", &k));
    CHECK(!g710_parse_key("F1x", &k));
    CHECK(!g710_parse_key("Hyper+A", &k));
    CHECK(!g710_parse_key("AB", &k));
    CHECK(!g710_parse_key("%", &k));
    for (int s = 0; s < G710_SETS; s++)
        for (int i = 0; i < G710_GKEYS; i++) CHECK(g710_parse_key(G710_DEFAULTS[s][i], &k) && k.usage);
    CHECK(g710_parse_key(G710_MR_DEFAULT, &k) && k.mods == G710_MOD_CTRL);
}

static void test_table_and_lights(void)
{
    G710Key k;
    g710_parse_key("F13", &k);
    CHECK(g710_table_usage(&k) == 0x68);
    g710_parse_key("Ctrl+F13", &k);
    CHECK(g710_table_usage(&k) == 0);
    CHECK(g710_lights(0) == 0x10 && g710_lights(1) == 0x20 && g710_lights(2) == 0x40);
}

/* What the send callback was asked, in order. */
static struct { G710Key key; int up; } sent[16];
static int nsent;
static void record(void *ctx, const G710Key *k, int up)
{
    (void)ctx;
    sent[nsent].key = *k;
    sent[nsent].up = up;
    nsent++;
}

static void test_handle_keys(void)
{
    G710Key sets[G710_SETS][G710_GKEYS], mr;
    for (int s = 0; s < G710_SETS; s++)
        for (int i = 0; i < G710_GKEYS; i++) g710_parse_key(G710_DEFAULTS[s][i], &sets[s][i]);
    g710_parse_key(G710_MR_DEFAULT, &mr);
    G710Input in = {0};
    int changed;

    /* A plain key (set M1, G1): the keyboard types it, nothing is sent. */
    nsent = 0;
    uint8_t g1[2] = {0x01, 0x00}, none[2] = {0, 0};
    CHECK(g710_handle_keys(&in, sets[0], &mr, 0, g1, 2, &changed, record, NULL) == -1 && !changed);
    CHECK(g710_handle_keys(&in, sets[0], &mr, 0, none, 2, &changed, record, NULL) == -1);
    CHECK(nsent == 0);

    /* A combination (set M3, G2): pressed, then released. */
    nsent = 0;
    uint8_t g2[2] = {0x02, 0x00};
    g710_handle_keys(&in, sets[2], &mr, 2, g2, 2, &changed, record, NULL);
    g710_handle_keys(&in, sets[2], &mr, 2, none, 2, &changed, record, NULL);
    CHECK(nsent == 2 && !sent[0].up && sent[1].up && sent[0].key.usage == 0x69 && sent[0].key.mods == G710_MOD_CTRL);

    /* M2 chooses set 1 and changes the M keys; pressing the active set's M key chooses nothing. */
    uint8_t m2[2] = {0x00, 0x20};
    CHECK(g710_handle_keys(&in, sets[0], &mr, 0, m2, 2, &changed, record, NULL) == 1 && changed);
    CHECK(g710_handle_keys(&in, sets[1], &mr, 1, none, 2, &changed, record, NULL) == -1 && changed);
    CHECK(g710_handle_keys(&in, sets[1], &mr, 1, m2, 2, &changed, record, NULL) == -1);
    g710_handle_keys(&in, sets[1], &mr, 1, none, 2, &changed, record, NULL);

    /* MR: its key is sent on press and on release. */
    nsent = 0;
    uint8_t mrkey[2] = {0x00, 0x80};
    g710_handle_keys(&in, sets[0], &mr, 0, mrkey, 2, &changed, record, NULL);
    g710_handle_keys(&in, sets[0], &mr, 0, none, 2, &changed, record, NULL);
    CHECK(nsent == 2 && !sent[0].up && sent[1].up && sent[1].key.usage == 0x6E);

    /* A combination still held when the set changes is released as it was pressed, not as the new set says. */
    nsent = 0;
    g710_handle_keys(&in, sets[2], &mr, 2, g2, 2, &changed, record, NULL);
    g710_handle_keys(&in, sets[0], &mr, 0, none, 2, &changed, record, NULL);
    CHECK(nsent == 2 && sent[1].up && sent[1].key.mods == G710_MOD_CTRL && sent[1].key.usage == 0x69);

    /* Held keys are released when the keyboard goes away. */
    nsent = 0;
    uint8_t both[2] = {0x02, 0x80};
    g710_handle_keys(&in, sets[2], &mr, 2, both, 2, &changed, record, NULL);
    g710_release_held(&in, record, NULL);
    CHECK(nsent == 4 && sent[2].up && sent[3].up);
    g710_release_held(&in, record, NULL);
    CHECK(nsent == 4);

    /* A short report is ignored. */
    CHECK(g710_handle_keys(&in, sets[0], &mr, 0, g1, 1, &changed, record, NULL) == -1);
}

static void test_backlight(void)
{
    /* Reports 0x07 read from the real keyboard. */
    static const uint8_t OFF[4] = {0, 0, 0, 0}, FULL[4] = {0x00, 0x20, 0x00, 0x20}, MIXED[4] = {0xDF, 0x07, 0xDF, 0x01};
    CHECK(g710_backlight_from_power(OFF) == 0);
    CHECK(g710_backlight_from_power(FULL) == 4);
    CHECK(g710_backlight_from_power(MIXED) == 1); /* WASD is at 2 there */

    uint8_t levels[3];
    g710_backlight_to_levels(1, levels);
    CHECK(levels[0] == 3 && levels[1] == 3 && levels[2] == 0);
    g710_backlight_to_levels(9, levels);
    CHECK(levels[0] == 0 && levels[1] == 0 && levels[2] == 0);
}

int main(void)
{
    test_parse();
    test_table_and_lights();
    test_handle_keys();
    test_backlight();
    if (failures) { printf("%d failed\n", failures); return 1; }
    printf("all passed\n");
    return 0;
}
