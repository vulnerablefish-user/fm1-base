/* SPDX-License-Identifier: MPL-2.0 */
/* Host test of device/storage.c's pool laid out as MANIFOLD 1.0.4's (app.h): 64 patch slots and Bluetooth's object
 * pooled in 69 sectors from 0x97000, where 1.0 had 16 slot pairs (the pool's first 32 sectors) and Bluetooth's pair at
 * 0xDE000 (past the pool: moved in), the panel's pair at 0xDC000 left alone. APP_STORE_POOL_FOREIGN recognises both
 * MANIFOLD patches and valid MSP1 Song Projects, while removing foreign or malformed records.
 *   - boot: the legacy patches and an MSP1 project load, Bluetooth's moves in (its old pair erased), the panel stays,
 *     malformed/foreign copies are removed; again: nothing changes
 *   - every one of the 64 slots saved, three times over: each loads its last, Bluetooth's still loads
 *   - random saves with power cuts: each slot loads as it was or as saved */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../../song_project.h"

static uint8_t nor[0x100000];
static int fail_after = -1;            /* power-cut injection: every program and erase after N fails */
static int read_fail_sector = -1;       /* flash-read failure injection: one pool sector */
static uint32_t ops;
static int st_read(uint32_t off, void *dst, uint32_t n)
{
    if (read_fail_sector >= 0 &&
        off < 0x97000u + ((uint32_t)read_fail_sector + 1u) * 4096u &&
        off + n > 0x97000u + (uint32_t)read_fail_sector * 4096u)
        return -1;
    memcpy(dst, nor + off, n);
    return 0;
}
static int cut(void)
{
    ops++;
    if (fail_after == 0)
        return 1;
    if (fail_after > 0)
        fail_after--;
    return 0;
}
static int st_erase(uint32_t off)
{
    if (cut())
        return -9;
    memset(nor + off, 0xFF, 4096);
    return 0;
}
static int st_prog(uint32_t off, const void *src, uint32_t n)
{
    const uint8_t *s = src;
    uint32_t i;
    if (cut())
        return -9;
    if ((off & 0xFFu) + n > 256u) {
        printf("page wrap at %#x\n", off);
        exit(1);
    }
    for (i = 0; i < n; i++)
        nor[off + i] &= s[i];
    return 0;
}
#include "../include/plat.h"
#define N_PATCH 64
enum { OBJ_SETTINGS, OBJ_PANEL, OBJ_P0, OBJ_BLE = OBJ_P0 + 16, OBJ_P16, OBJ_NOBJ = OBJ_P16 + N_PATCH - 16 };
#define APP_STORE_MAP {0xFC000u, 0xDC000u, \
    0x97000u, 0x99000u, 0x9B000u, 0x9D000u, 0x9F000u, 0xA1000u, 0xA3000u, 0xA5000u, \
    0xA7000u, 0xA9000u, 0xAB000u, 0xAD000u, 0xAF000u, 0xB1000u, 0xB3000u, 0xB5000u, \
    0xDE000u}
#define APP_STORE_POOL
#define APP_STORE_POOL_BASE 0x97000u
#define APP_STORE_POOL_N 69u
#define APP_STORE_POOL_OLD 73u
#define APP_STORE_POOL_OBJ0 OBJ_P0
#define APP_STORE_POOL_OBJN (OBJ_NOBJ - OBJ_P0)
static int patch_magic(const uint8_t *p, uint32_t n)
{
    return n >= 4u && p[1] == 0x50u && p[2] == 0x4Eu && p[3] == 0x4Du && (p[0] == 0x38u || p[0] == 0x39u);
}
#define APP_STORE_POOL_FOREIGN(obj, p, n) ((obj) != OBJ_BLE && !patch_magic((p), (n)) && !song_project_wire_valid((const uint8_t *)(p), (size_t)(n)))
#include "../device/storage.c"

static const uint32_t OLD_MAP[OBJ_NOBJ] = APP_STORE_MAP;
static int bad;
static void check(const char *what, int ok)
{
    printf("%-72s %s\n", what, ok ? "ok" : "FAIL");
    bad += !ok;
}
static void put(uint32_t base, uint32_t obj, uint32_t slot, uint32_t seq, const uint8_t *p, uint32_t len)
{
    st_hdr_t h;
    memset(nor + base, 0xFF, ST_SECTOR);
    memcpy(nor + base + ST_PAYLOAD_OFF, p, len);
    memset(&h, 0, sizeof h);
    h.magic = ST_MAGIC, h.type = (uint16_t)obj, h.slot = (uint16_t)slot, h.seq = seq, h.len = len;
    h.crc = st_crc32(p, len);
    h.rsv[0] = h.rsv[1] = 0xFFFFFFFFu;
    h.hcrc = st_crc32(&h, sizeof h - 4u);
    memcpy(nor + base, &h, sizeof h);
}
#define PLEN 3052u                                   /* a MANIFOLD patch */
static void patch(uint8_t *p, uint32_t salt)          /* "MNP9", then bytes of its own */
{
    p[0] = 0x39, p[1] = 0x50, p[2] = 0x4E, p[3] = 0x4D;
    for (uint32_t i = 4; i < PLEN; i++)
        p[i] = (uint8_t)(salt * 131u + i * 7u + (i >> 8));
}
static uint8_t want[OBJ_NOBJ][ST_PAYLOAD_MAX];
static int want_len[OBJ_NOBJ];
static uint8_t project_wire[SONG_PROJECT_MAX_SIZE], bad_project[SONG_PROJECT_MAX_SIZE];
static size_t project_len;
static song_project_t project;
static int loads_as(uint32_t obj, const uint8_t *p, int len)
{
    static uint8_t got[ST_PAYLOAD_MAX];
    int n = st_load(obj, got, sizeof got);
    return len <= 0 ? n < 0 : n == len && !memcmp(got, p, (size_t)len);
}
static int all_load(void)
{
    for (uint32_t o = OBJ_PANEL; o < OBJ_NOBJ; o++)
        if (!loads_as(o, want[o], want_len[o])) {
            printf("  object %u\n", (unsigned)o);
            return 0;
        }
    return 1;
}
static uint32_t slot_obj(uint32_t s) { return s < 16u ? OBJ_P0 + s : OBJ_P16 + s - 16u; }

int main(void)
{
    uint8_t old[ST_PAYLOAD_MAX], junk[600];
    uint32_t s, o, i;
    project_len = 0u;
    /* 1.0's flash: 12 of 16 slots, some with an older copy in the other half; Bluetooth's at 0xDE000; the panel */
    memset(nor, 0xFF, sizeof nor);
    st_pool_scan = APP_STORE_POOL_OLD;
    for (s = 0; s < 16u; s++) {
        o = OBJ_P0 + s;
        if (s % 4u == 3u)
            continue;
        patch(want[o], o);
        want_len[o] = PLEN;
        if (s % 3u == 0u) {
            patch(old, o + 99u);
            put(OLD_MAP[o] + (s & 1u) * ST_SECTOR, o, s & 1u, 4u, old, PLEN);
            put(OLD_MAP[o] + !(s & 1u) * ST_SECTOR, o, !(s & 1u), 5u, want[o], PLEN);
        } else {
            put(OLD_MAP[o] + (s & 1u) * ST_SECTOR, o, s & 1u, 1u, want[o], PLEN);
        }
    }
    /* Slot 4 is otherwise empty: give it a valid MSP1 project in its legacy copy. */
    memset(&project, 0, sizeof project);
    project.source_slot = 0u;
    project.page_count = 1u;
    project.pages[0].scene = 0u;
    if (!song_project_encode(&project, project_wire, sizeof project_wire, &project_len)) {
        printf("could not encode MSP1 pool-test fixture\n");
        return 1;
    }
    o = OBJ_P0 + 3u;
    memcpy(want[o], project_wire, project_len);
    want_len[o] = (int)project_len;
    put(OLD_MAP[o], o, 0u, 1u, project_wire, (uint32_t)project_len);

    /* A newer malformed MSP1 copy must be discarded, exposing the valid older one. */
    memcpy(bad_project, project_wire, project_len);
    bad_project[28] ^= 0x01u; /* corrupt the MSP1 checksum; storage-sector CRC remains valid */
    put(0x97000u + 41u * ST_SECTOR, o, 41u, 77u, bad_project, (uint32_t)project_len);

    for (i = 0; i < 200u; i++)
        want[OBJ_BLE][i] = (uint8_t)(i * 3u + 1u);
    want_len[OBJ_BLE] = 200;
    put(0xDE000u, OBJ_BLE, 0, 6u, want[OBJ_BLE], 200);
    patch(old, 7u);
    put(0xDF000u, OBJ_BLE, 1, 5u, old, 200);          /* (its older copy) */
    for (i = 0; i < 64u; i++)
        want[OBJ_PANEL][i] = (uint8_t)(0xA0u + i);
    want_len[OBJ_PANEL] = 64;
    put(0xDC000u, OBJ_PANEL, 0, 2u, want[OBJ_PANEL], 64);
    /* another firmware's records where 1.0 never wrote: one newer than slot 1's own copy, one in bank C's range,
     * and a sector of something else entirely */
    memset(junk, 0x5A, sizeof junk);
    put(0x97000u + 40u * ST_SECTOR, OBJ_P0 + 1u, 40, 77u, junk, sizeof junk);
    put(0x97000u + 50u * ST_SECTOR, OBJ_P16 + 20u, 50, 3u, junk, sizeof junk);
    memset(nor + 0x97000u + 60u * ST_SECTOR, 0x12, 300);
    check("before the boot: slot 2 reads another firmware's record", !loads_as(OBJ_P0 + 1u, want[OBJ_P0 + 1u], PLEN));

    check("boot: everything moved (st_pool_boot 0)", st_pool_boot() == 0);
    check("the 12 slots of 1.0 load as before, Bluetooth's and the panel's too", all_load());
    check("valid MSP1 project survives pool boot and loads unchanged",
          loads_as(OBJ_P0 + 3u, want[OBJ_P0 + 3u], want_len[OBJ_P0 + 3u]));
    check("newer malformed MSP1 copy is erased, valid older project remains",
          nor[0x97000u + 41u * ST_SECTOR] == 0xFFu);
    check("Bluetooth's old pair at 0xDE000 erased", nor[0xDE000u] == 0xFFu && nor[0xDF000u] == 0xFFu);
    check("the panel's pair at 0xDC000 left where it was", nor[0xDC000u] != 0xFFu);
    check("the foreign records gone (sectors 40, 50)", nor[0x97000u + 40u * ST_SECTOR] == 0xFFu &&
          nor[0x97000u + 50u * ST_SECTOR] == 0xFFu);
    check("boot again: nothing to do, everything still loads", st_pool_boot() == 0 && all_load());

    /* Status must distinguish a real empty slot from valid patch/project data,
     * a damaged matching record, and a flash read failure. */
    check("status: an unused slot is confirmed empty", st_status(slot_obj(15u)) == PLAT_STORE_EMPTY);
    check("status: a patch slot is present", st_status(slot_obj(0u)) == PLAT_STORE_PRESENT);
    check("status: an MSP1 project slot is present", st_status(slot_obj(3u)) == PLAT_STORE_PRESENT);
    {
        int test_sector = -1;
        uint32_t j;
        for (j = 0; j < APP_STORE_POOL_N; j++) {
            uint32_t k;
            uint32_t off = 0x97000u + j * ST_SECTOR;
            for (k = 0; k < ST_SECTOR && nor[off + k] == 0xFFu; k++)
                ;
            if (k == ST_SECTOR) {
                test_sector = (int)j;
                break;
            }
        }
        check("status test: found an erased pool sector", test_sector >= 0);
        if (test_sector >= 0) {
            uint32_t test_off = 0x97000u + (uint32_t)test_sector * ST_SECTOR;
            put(test_off, slot_obj(15u), (uint32_t)test_sector, 90u, junk, sizeof junk);
            nor[test_off + ST_PAYLOAD_OFF] ^= 0x01u; /* storage payload CRC now fails */
            check("status: an unrecoverable matching record is unknown",
                  st_status(slot_obj(15u)) == PLAT_STORE_UNKNOWN);
            memset(nor + test_off, 0xFF, ST_SECTOR);
        }
    }
    read_fail_sector = 0;
    check("status: a flash read failure never reports empty", st_status(slot_obj(15u)) == PLAT_STORE_UNKNOWN);
    read_fail_sector = -1;

    for (i = 0; i < 3u; i++)                          /* every slot, three times: each loads its last */
        for (s = 0; s < N_PATCH; s++) {
            o = slot_obj(s);
            patch(want[o], o * 7u + i);
            want_len[o] = PLEN;
            if (st_save(o, want[o], PLEN)) {
                printf("  save slot %u round %u failed\n", (unsigned)s, (unsigned)i);
                bad++;
            }
        }
    check("64 slots saved three times over: each loads its last, Bluetooth's too", all_load());
    check("room left for a save (a sector to spare)", st_pool_room() >= 1);
    check("boot again: everything loads", st_pool_boot() == 0 && all_load());

    {   /* random saves, a power cut in some: a slot loads as it was or as saved, the others as they were */
        uint32_t rng = 12345u, cuts = 0;
        int ok = 1;
        for (i = 0; i < 400u && ok; i++) {
            uint8_t nw[ST_PAYLOAD_MAX];
            int rc;
            rng = rng * 1103515245u + 12345u;
            s = (rng >> 8) % N_PATCH;
            o = slot_obj(s);
            patch(nw, rng);
            fail_after = (rng >> 20) % 4u == 0u ? (int)((rng >> 12) % 16u) : -1;
            rc = st_save(o, nw, PLEN);
            fail_after = -1;
            if (rc == 0) {
                memcpy(want[o], nw, PLEN);
            } else {
                cuts++;
                st_pool_boot();                       /* (the power back: a boot) */
                if (loads_as(o, nw, PLEN))
                    memcpy(want[o], nw, PLEN);        /* (cut after the commit record: saved) */
            }
            ok = all_load();
        }
        printf("  (%u saves, %u cut)\n", (unsigned)i, (unsigned)cuts);
        check("400 random saves with power cuts: every slot as it was or as saved", ok);
    }
    printf(bad ? "storage_pool_manifold: %d FAILED\n" : "storage_pool_manifold: all ok\n", bad);
    return bad != 0;
}
