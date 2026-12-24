/* Separate volumes (spu.h, Mix groups). The original mix must stay bit-exact
 * at 100 percent, a group must move only its own sources (reverb send
 * included), and a tag must wait for its KEYON. Includes src/spu.c directly. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "../src/spu.c"
uint64_t s_frame_count;
static uint64_t guest_cycles;
uint64_t psx_get_cycle_count(void) {return guest_cycles;}
void audio_trace_pcm(int t,const int16_t *s,int n) {(void)t;(void)s;(void)n;}
void audio_trace_event(uint16_t k,uint32_t a,uint32_t b) {(void)k;(void)a;(void)b;}
void psx_irq_raise(uint32_t b,uint32_t d) {(void)b;(void)d;}
uint32_t crc32_update(uint32_t c,const uint8_t *p,size_t n) {(void)p;(void)n;return c;}
bool spu_shadow_enabled(void) {return false;}
void spu_shadow_reset(void) {}
void spu_shadow_process(int16_t *p,int n) {(void)p;(void)n;}
#define CHECK(x) do {if(!(x)) {fprintf(stderr,"line %d: %s\n",__LINE__,#x);exit(1);}}while(0)

enum { MUSIC = 1, EFFECTS = 2, VOICES = 3, FRAMES = 4096 };
enum { WITH_MUSIC = 1, WITH_EFFECT = 2, WITH_CD = 4, WITH_REVERB = 8, WITH_STAND_IN = 16 };

static void w16(uint32_t a, uint16_t v) { spu_write(a, v); }

/* A looping note on voices 0 (music) and 1 (effect), and a CD line. */
static void play(int what, int tag, int16_t *out) {
    uint32_t rng = 12345;
    guest_cycles = 0;
    spu_init();
    for (int i = 0; i < 16; i++) {
        uint8_t *b = spu_ram + 0x2000 + i * 16;
        b[0] = 0x02;
        b[1] = i == 15 ? 3 : i == 0 ? 4 : 0;
        for (int k = 2; k < 16; k++) b[k] = (uint8_t)((rng = rng * 1103515245u + 12345u) >> 16);
    }
    if (what & WITH_REVERB) {
        w16(0x1F801DA2u, 0xF000);          /* mBASE */
        w16(0x1F801D84u, 0x3000); w16(0x1F801D86u, 0x3000);
        w16(0x1F801DC4u, 0x6000);          /* vIIR */
        w16(0x1F801DC6u, 0x4000);          /* vCOMB1 */
        for (uint32_t a = 0x1F801DD4u; a < 0x1F801DFCu; a += 2) w16(a, (uint16_t)(0x100 + (a & 0x7F)));
        w16(0x1F801DFCu, 0x7FFF); w16(0x1F801DFEu, 0x7FFF);
        w16(0x1F801D98u, 3);               /* EON: both voices */
    }
    w16(0x1F801D80u, 0x3FFF); w16(0x1F801D82u, 0x3FFF);
    w16(0x1F801DB0u, 0x5000); w16(0x1F801DB2u, 0x5000);
    w16(0x1F801DAAu, (uint16_t)(0xC001 | (what & WITH_REVERB ? 0x84 : 0)));
    if (tag) {
        CHECK(spu_set_voice_group(0, MUSIC, 0));
        CHECK(spu_set_voice_group(1, EFFECTS, 0));
        CHECK(spu_set_cd_group(VOICES));
    }
    for (int v = 0; v < 2; v++) {
        const uint32_t r = 0x1F801C00u + (uint32_t)v * 16;
        w16(r + 0, 0x1800); w16(r + 2, 0x1000);
        w16(r + 4, (uint16_t)(v ? 0x1333 : 0x0C00));
        w16(r + 6, 0x2000 >> 3);
        w16(r + 8, 0x00FF); w16(r + 10, 0x0000);
    }
    uint16_t kon = (uint16_t)((what & WITH_MUSIC ? 1 : 0) | (what & WITH_EFFECT ? 2 : 0));
    if (kon) w16(0x1F801D88u, kon);
    if (what & WITH_CD) {
        static int16_t cd[FRAMES * 2];
        for (int i = 0; i < FRAMES * 2; i++)
            cd[i] = (int16_t)((int)((rng = rng * 1103515245u + 12345u) >> 18) - 8192);
        if (what & WITH_STAND_IN) {   /* the same line, heard over another one on the disc */
            static int16_t other[FRAMES * 2];
            for (int i = 0; i < FRAMES * 2; i++) other[i] = (int16_t)(-cd[i] / 2);
            CHECK(spu_replace_cd(cd, FRAMES));
            spu_cd_audio_push(other, FRAMES);
        } else {
            spu_cd_audio_push(cd, FRAMES);
        }
    }
    guest_cycles += (uint64_t)FRAMES * SPU_CYCLES_PER_SAMPLE;
    spu_catch_up();
    CHECK(spu_output_pop(out, FRAMES) == FRAMES);
}

static void volumes(int music, int effects, int voice_lines) {
    CHECK(spu_set_group_volume(MUSIC, music));
    CHECK(spu_set_group_volume(EFFECTS, effects));
    CHECK(spu_set_group_volume(VOICES, voice_lines));
}
static int loudest(const int16_t *s) {
    int m = 0;
    for (int i = 0; i < FRAMES * 2; i++) { int a = s[i] < 0 ? -s[i] : s[i]; if (a > m) m = a; }
    return m;
}

static int16_t a[FRAMES * 2], b[FRAMES * 2];
#define SAME() (memcmp(a, b, sizeof a) == 0)

/* The next 64 frames of a disc that plays 5000, with the CD input at 0x7FFF. */
static void disc_plays_on(int16_t *out) {
    static int16_t cd[64 * 2];
    for (int i = 0; i < 64 * 2; i++) cd[i] = 5000;
    spu_cd_audio_push(cd, 64);
    guest_cycles += 64u * SPU_CYCLES_PER_SAMPLE;
    spu_catch_up();
    CHECK(spu_output_pop(out, 64) == 64);
}

/* Another sound in place of the disc's (spu.h, CD replacement). */
static void replacement(void) {
    /* It is mixed, sent to the reverb and scaled exactly as the disc's is. */
    for (int reverb = 0; reverb <= WITH_REVERB; reverb += WITH_REVERB)
        for (int percent = 0; percent <= 100; percent += 50) {
            volumes(100, 100, percent);
            play(WITH_MUSIC | WITH_CD | reverb, 1, a);
            play(WITH_MUSIC | WITH_CD | WITH_STAND_IN | reverb, 1, b);
            CHECK(SAME());
            play(WITH_CD | reverb, 1, a);   /* the path with no voice playing */
            play(WITH_CD | WITH_STAND_IN | reverb, 1, b);
            CHECK(SAME());
        }
    volumes(100, 100, 100);

    /* The guest still sees the disc: capture buffers, queue and snapshot. */
    static int16_t out[64 * 2];
    guest_cycles = 0;
    spu_init();
    w16(0x1F801D80u, 0x3FFF); w16(0x1F801D82u, 0x3FFF);
    w16(0x1F801DB0u, 0x7FFF); w16(0x1F801DB2u, 0x7FFF);
    w16(0x1F801DAAu, 0xC001);
    disc_plays_on(out);
    const int16_t disc = out[63 * 2];
    CHECK(disc > 1000);
    const int16_t line[4 * 2] = {-9000, 9000, -9000, 9000, -9000, 9000, -9000, 9000};
    const uint32_t n = spu_snapshot_bytes();
    uint8_t *before = malloc(n), *after = malloc(n);
    CHECK(before && after);
    spu_snapshot_write(before);
    CHECK(spu_replace_cd(line, 4));
    spu_snapshot_write(after);
    CHECK(memcmp(before, after, n) == 0);
    free(before); free(after);
    disc_plays_on(out);
    CHECK(out[0] < -1000 && out[1] > 1000 && out[3 * 2] < -1000);
    for (int i = 4 * 2; i < 64 * 2; i++) CHECK(out[i] == 0);   /* over, and the disc stays unheard */
    CHECK(cd_frame_count == 0);
    int16_t captured;
    memcpy(&captured, spu_ram + 70 * 2, sizeof captured);
    CHECK(captured == 5000);
    /* Given back, it is the disc again; a new session starts with the disc. */
    CHECK(spu_replace_cd(NULL, 0));
    disc_plays_on(out);
    CHECK(out[0] == disc && out[63 * 2] == disc);
    CHECK(spu_replace_cd(line, 4) && cd_replacement);
    spu_init();
    CHECK(!cd_replacement);
}

int main(void) {
    const int all = WITH_MUSIC | WITH_EFFECT | WITH_CD;
    for (int reverb = 0; reverb <= WITH_REVERB; reverb += WITH_REVERB) {
        /* Tagged at 100 percent is the untagged mix, bit for bit. */
        volumes(100, 100, 100);
        play(all | reverb, 0, a);
        CHECK(loudest(a) > 1000 && loudest(a) < 32767);
        play(all | reverb, 1, b);
        CHECK(SAME());
        /* Each group at 0 leaves exactly the mix without that source. */
        volumes(0, 100, 100);
        play(all | reverb, 1, a);
        volumes(100, 100, 100);
        play((WITH_EFFECT | WITH_CD) | reverb, 1, b);
        CHECK(SAME());
        volumes(100, 0, 100);
        play(all | reverb, 1, a);
        volumes(100, 100, 100);
        play((WITH_MUSIC | WITH_CD) | reverb, 1, b);
        CHECK(SAME());
        volumes(100, 100, 0);
        play(all | reverb, 1, a);
        volumes(100, 100, 100);
        play((WITH_MUSIC | WITH_EFFECT) | reverb, 1, b);
        CHECK(SAME());
        /* All off is silence, and untagged sound ignores every volume. */
        volumes(0, 0, 0);
        play(all | reverb, 1, a);
        CHECK(loudest(a) == 0);
        play(all | reverb, 0, a);
        volumes(100, 100, 100);
        play(all | reverb, 0, b);
        CHECK(SAME());
    }
    /* Half volume is about half as loud. */
    play(WITH_MUSIC, 1, a);
    volumes(50, 100, 100);
    play(WITH_MUSIC, 1, b);
    CHECK(abs(loudest(a) - 2 * loudest(b)) <= 4);

    /* A tag waits for the KEYON, then stays for later ones. */
    spu_init();
    CHECK(spu_set_voice_group(5, EFFECTS, 0) && voice_group[5] == 0);
    key_on(1u << 5);
    CHECK(voice_group[5] == EFFECTS);
    key_on(1u << 5);
    CHECK(voice_group[5] == EFFECTS);
    CHECK(spu_set_voice_group(5, MUSIC, 1) && voice_group[5] == MUSIC);
    /* Neither tags nor volumes are guest state. */
    const uint32_t n = spu_snapshot_bytes();
    uint8_t *before = malloc(n), *after = malloc(n);
    CHECK(before && after);
    spu_snapshot_write(before);
    CHECK(spu_set_voice_group(6, EFFECTS, 1) && spu_set_cd_group(VOICES));
    volumes(10, 20, 30);
    spu_snapshot_write(after);
    CHECK(n == spu_snapshot_bytes() && !memcmp(before, after, n));
    free(before); free(after);

    CHECK(!spu_set_voice_group(SPU_VOICE_COUNT, MUSIC, 0) && !spu_set_voice_group(0, SPU_MIX_GROUPS, 0));
    CHECK(!spu_set_cd_group(SPU_MIX_GROUPS));
    CHECK(!spu_set_group_volume(0, 50) && !spu_set_group_volume(SPU_MIX_GROUPS, 50));
    CHECK(spu_set_group_volume(MUSIC, 500) && spu_get_group_volume(MUSIC) == 100);
    CHECK(spu_set_group_volume(MUSIC, -5) && spu_get_group_volume(MUSIC) == 0);
    /* A new session forgets the tags and keeps the player's volumes. */
    spu_init();
    CHECK(!voice_group[6] && !cd_group && spu_get_group_volume(EFFECTS) == 20);
    replacement();
    puts("spu mix groups: ok");
    return 0;
}
