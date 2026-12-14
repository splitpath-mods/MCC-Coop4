#include "ce_coop4_logic.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static void test_conversion(void) {
    uint8_t game[0x30], wire[0x30], back[0x30];
    for (int i = 0; i < 0x30; i++) game[i] = (uint8_t)(i * 7 + 3);
    game[0x18] = 0; game[0x19] = 0xFE; /* -2 */
    C4GameToWire(game, wire);
    CHECK(wire[0x18] == 0xFE && wire[0x19] == 0xFF); /* sign-extended int16 */
    CHECK(wire[0x1e] == 0 && wire[0x1f] == 0);
    CHECK(memcmp(wire, game, 0x18) == 0);
    CHECK(memcmp(wire + 0x1a, game + 0x1a, 4) == 0);
    CHECK(memcmp(wire + 0x20, game + 0x20, 0x10) == 0);
    C4WireToGame(wire, back);
    CHECK(back[0x18] == 0 && back[0x19] == 0xFE);
    CHECK(memcmp(back, game, 0x18) == 0);
    CHECK(back[0x1e] == 0 && back[0x1f] == 0); /* wire 0x1e is always zero */
    CHECK(memcmp(back + 0x20, game + 0x20, 0x10) == 0);
}

static void test_acks(void) {
    int32_t last; uint64_t mask;
    C4Ack a[3] = {{true, 10, 0}, {true, 12, 0}, {true, 11, 0}};
    C4CombineAcks(a, 3, &last, &mask);
    CHECK(last == 10 && mask == 0); /* client 0 has not got 11 */

    /* client 0 holds 12 out of order; others have 11 and 12 */
    a[0].mask = 1u << 1;              /* tick 12 */
    a[2].mask = 1u;                   /* client with last 11 also holds 12 */
    C4CombineAcks(a, 3, &last, &mask);
    CHECK(last == 10);
    CHECK((mask & 1u) == 0);          /* tick 11 missing at client 0 */
    CHECK((mask >> 1) & 1u);          /* tick 12 everyone */

    C4Ack silent[2] = {{true, 50, ~0ull}, {false, 0, 0}};
    C4CombineAcks(silent, 2, &last, &mask);
    CHECK(last == -1 && mask == 0);   /* silent client blocks pruning */

    C4CombineAcks(NULL, 0, &last, &mask);
    CHECK(last == -1 && mask == 0);

    C4Ack one[1] = {{true, 5, 0x5}};
    C4CombineAcks(one, 1, &last, &mask);
    CHECK(last == 5 && mask == 0x5);  /* single client passes through unchanged */
}

static void test_seq(void) {
    CHECK(C4SeqIsNewer(false, 0, 0));
    CHECK(C4SeqIsNewer(true, 5, 6));
    CHECK(!C4SeqIsNewer(true, 6, 6));
    CHECK(!C4SeqIsNewer(true, 6, 5));
    CHECK(C4SeqIsNewer(true, 500000, 3)); /* restart */
    CHECK(!C4SeqIsNewer(true, 200000, 99999)); /* old delayed packet, not a restart */
    CHECK(!C4SeqIsNewer(true, 200000, -5));
}

static void test_ring(void) {
    static C4ExtEntry ring[C4_RING];
    uint8_t act[2][0x30], out[2][0x30];
    memset(act, 0x11, sizeof act);
    C4RingPut(ring, 7, act);
    CHECK(C4RingGet(ring, 7, out) && memcmp(out, act, sizeof act) == 0);
    CHECK(!C4RingGet(ring, 7 + (int32_t)C4_RING, out));
    uint8_t zero[2][0x30] = {{0}};
    CHECK(memcmp(out, zero, sizeof zero) == 0);
    CHECK(!C4RingGet(ring, 8, out));
}

static void test_mask(void) {
    CHECK(C4MetadataMask(0) == 0xE);
    CHECK(C4MetadataMask(2) == 0xB);
    CHECK(C4MetadataMask(3) == 0x7);
}

/* ---------- 0.5.0 campaign scripts ---------- */
static void test_follower_seat(void) {
    char s[64];
    C4FollowerSeat("P-riderLF", s, sizeof s); CHECK(strcmp(s, "p-rider") == 0);
    C4FollowerSeat("p-riderrb", s, sizeof s); CHECK(strcmp(s, "p-rider") == 0);
    C4FollowerSeat("W-driver", s, sizeof s); CHECK(strcmp(s, "w-") == 0);
    C4FollowerSeat("driver", s, sizeof s); CHECK(strcmp(s, "driver") == 0);
    C4FollowerSeat("", s, sizeof s); CHECK(s[0] == 0);
    C4FollowerSeat(NULL, s, sizeof s); CHECK(s[0] == 0);
    C4FollowerSeat("P-riderLF", s, 4); CHECK(strcmp(s, "p-") == 0); /* truncated, still terminated */
}
static void test_followers(void) {
    uint32_t units[4] = {0xA0001, 0xB0002, 0xC0003, 0xD0004}, f[C4_MAX_UNITS];
    CHECK(C4Followers(units, 4, 0xA0001, f) == 2 && f[0] == 0xC0003 && f[1] == 0xD0004);
    CHECK(C4Followers(units, 3, 0xA0001, f) == 1 && f[0] == 0xC0003);
    CHECK(C4Followers(units, 4, 0xB0002, f) == 0); /* player1: the scripts handle player1 themselves */
    CHECK(C4Followers(units, 2, 0xA0001, f) == 0); /* two players: nothing to follow */
    CHECK(C4Followers(units, 4, 0xffffffffu, f) == 0);
}
static void test_respawn_and_load_hold(void) {
    /* starting profiles, values as dumped from a10.map / a30.map */
    uint8_t empty[0x68], pistol[0x68];
    memset(empty, 0, sizeof empty); memset(empty + 0x34, 0xff, 4); memset(empty + 0x48, 0xff, 4);
    memcpy(pistol, empty, sizeof pistol); memset(pistol + 0x34, 0x12, 4);
    CHECK(C4ProfileEmpty(empty));
    CHECK(!C4ProfileEmpty(pistol));
    uint8_t frags[0x68]; memcpy(frags, empty, sizeof frags); frags[0x50] = 2;
    CHECK(!C4ProfileEmpty(frags));
    CHECK(!C4ProfileEmpty(NULL));
    /* a10: bridge0_profile (3) given at tick 4000 of level gen 0 */
    CHECK(C4RespawnProfile(3, 4000, 0, 0, 5200) == 3);
    CHECK(C4RespawnProfile(3, 4000, 0, 0, 4000) == 3);
    CHECK(C4RespawnProfile(3, 4000, 0, 0, 3999) == -1); /* reverted to before the armory */
    CHECK(C4RespawnProfile(3, 4000, 0, 1, 5200) == -1); /* next level */
    CHECK(C4RespawnProfile(-1, 0, 0, 0, 5200) == -1);   /* never armed */
    /* 2026-12-14: latch at a10 tick 19728; the bad dequeue came at the same tick */
    CHECK(C4LoadHoldDequeue(true, 2, 19728, 19728));
    CHECK(C4LoadHoldDequeue(true, 1, 19728, 19730));
    CHECK(!C4LoadHoldDequeue(true, 2, 19728, 0));   /* the new world's tick 0 */
    CHECK(!C4LoadHoldDequeue(true, 0, 19728, 19728)); /* the host never holds */
    CHECK(!C4LoadHoldDequeue(false, 2, 19728, 19728));
    CHECK(!C4LoadHoldDequeue(true, 2, 0, 5));        /* no old world (first load) */
    CHECK(!C4LoadHoldDequeue(true, -1, 19728, 19728)); /* offline */
}

static void test_player_units(void) {
    static uint8_t arr[0x38 + 5 * 0x70];
    memset(arr, 0, sizeof arr);
    uint16_t stride = 0x70; int16_t count = 5; int32_t data = 0x38;
    memcpy(arr + 0x22, &stride, 2); memcpy(arr + 0x2e, &count, 2); memcpy(arr + 0x34, &data, 4);
    const uint32_t unit[5] = {0x10001, 0xffffffffu, 0x30003, 0x40004, 0x50005};
    const uint16_t salt[5] = {0xe001, 0xe002, 0, 0xe004, 0xe005};
    for (int i = 0; i < 5; i++) {
        memcpy(arr + data + i * stride, &salt[i], 2);
        memcpy(arr + data + i * stride + 0x64, &unit[i], 4);
    }
    uint32_t out[C4_MAX_UNITS];
    /* slot 1 has no unit (dead/waiting), slot 2 is free: (players) = slots 0, 3, 4 */
    CHECK(C4PlayerUnits(arr, out) == 3 && out[0] == 0x10001 && out[1] == 0x40004 && out[2] == 0x50005);
    CHECK(C4PlayerUnits(NULL, out) == 0);
    /* the scripts' (players) is reversed (list_add prepends): player0 = slot 4,
       player1 = slot 3, and the host (slot 0) is the follower */
    CHECK(C4ScriptPlayerUnits(arr, out) == 3 && out[0] == 0x50005 && out[1] == 0x40004 && out[2] == 0x10001);
    uint32_t f[C4_MAX_UNITS];
    CHECK(C4Followers(out, 3, 0x50005, f) == 1 && f[0] == 0x10001);
    CHECK(C4Followers(out, 3, 0x10001, f) == 0);
    CHECK(C4ScriptPlayerUnits(NULL, out) == 0);
    /* only the first two slots: slot 1 has no unit, so the host alone is player0 */
    count = 2; memcpy(arr + 0x2e, &count, 2);
    CHECK(C4ScriptPlayerUnits(arr, out) == 1 && out[0] == 0x10001);
}
static uint32_t rd32le(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
/* garbage syntax must not crash or loop */
static void test_lethal_garbage(void) {
    static uint8_t nodes[4096 * 0x14];
    static int32_t parent[4096];
    uint32_t x = 12345;
    for (size_t i = 0; i < sizeof nodes; i++) { x = x * 1103515245u + 12345u; nodes[i] = (uint8_t)(x >> 16); }
    C4ScriptView v = {nodes, 4096, 0x14, NULL, 0, NULL, 0, NULL, 0};
    C4LethalRule r[C4_MAX_LETHAL];
    int n = C4LethalRules(&v, parent, r, C4_MAX_LETHAL);
    CHECK(n >= 0 && n <= C4_MAX_LETHAL);
    C4ScriptView bad = {nodes, 0, 0x14, NULL, 0, NULL, 0, NULL, 0};
    CHECK(C4LethalRules(&bad, parent, r, C4_MAX_LETHAL) == 0);
}
/* the real maps' script syntax (tools/Export-CeScriptFixtures.py) against the
   rules an independent Python reading expects */
static void test_lethal_maps(const char *dir) {
    static const char *maps[] = {"a10", "a30", "a50", "b30", "b40", "c10", "c20", "c40", "d20", "d40"};
    static int32_t parent[65536];
    int found = 0, total = 0;
    for (unsigned m = 0; m < sizeof maps / sizeof maps[0]; m++) {
        char path[512];
        snprintf(path, sizeof path, "%s/hs-%s.bin", dir, maps[m]);
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END); long size = ftell(f); fseek(f, 0, SEEK_SET);
        uint8_t *buf = (uint8_t *)malloc((size_t)size);
        bool ok = buf && fread(buf, 1, (size_t)size, f) == (size_t)size;
        fclose(f);
        CHECK(ok && memcmp(buf, "C4H2", 4) == 0);
        if (!ok) { free(buf); continue; }
        uint32_t nc = rd32le(buf + 4), ns = rd32le(buf + 8), sc = rd32le(buf + 12), gc = rd32le(buf + 16), ss = rd32le(buf + 20);
        const uint8_t *p = buf + 24;
        C4ScriptView v = {p, (int32_t)nc, (int32_t)ns, p + (size_t)nc * ns, (int32_t)sc, p + (size_t)nc * ns + sc * 92, (int32_t)gc,
                          (const char *)(p + (size_t)nc * ns + (sc + gc) * 92), (int32_t)ss};
        const uint8_t *exp = p + (size_t)nc * ns + (sc + gc) * 92 + ss;
        uint32_t want = rd32le(exp); exp += 4;
        C4LethalRule r[C4_MAX_LETHAL];
        int n = C4LethalRules(&v, parent, r, C4_MAX_LETHAL);
        CHECK(n == (int)want);
        int matched = 0;
        for (uint32_t i = 0; i < want; i++) {
            int16_t vol; memcpy(&vol, exp + i * 8, 2);
            uint8_t kind = exp[i * 8 + 2], cov = exp[i * 8 + 3]; uint32_t eff = rd32le(exp + i * 8 + 4);
            for (int j = 0; j < n; j++)
                if (r[j].volume == vol && r[j].kind == kind && r[j].covered == cov && r[j].effect == eff) { matched++; break; }
        }
        CHECK(matched == (int)want);
        printf("  lethal %s: %d rules (expected %u)\n", maps[m], n, want);
        total += n; found++;
        free(buf);
    }
    if (!found) printf("NOTE no script fixtures in %s; real-map lethal test skipped\n", dir);
    else CHECK(found == 10 && total == 18); /* a10 1 (burn-trap revert), a30 2, b30 1, c20 5, c40 4, d40 5 */
}

/* ---------- Kit11 authority snapshot ---------- */
static C4AuthSnapshot auth_base(int local_logical) {
    /* a clean 4-member session: host = channel 0 = master, logical i -> channel i */
    C4AuthSnapshot s;
    memset(&s, 0, sizeof s);
    s.generation = 7;
    s.flavor_dev = 0;
    s.protocol = C4_PROTOCOL_VERSION;
    s.wrapper_present = 1;
    s.session_present = 1;
    s.table_readable = 1;
    s.members = 4;
    s.channel_count = 4;
    s.local_logical = local_logical;
    s.local_channel = local_logical;
    s.master_channel = 0;
    s.role_byte = local_logical;
    s.is_host_flag = local_logical == 0;
    s.ctx_seen = 1;
    s.ctx_host = local_logical == 0 ? 1 : 0;
    s.ctx_client = local_logical > 0 ? 1 : 0;
    s.map_gen = 3;
    for (int i = 0; i < 4; i++) { s.member[i].channel = i; s.member[i].connected = 1; s.member[i].inverse_ok = 1; }
    s.digest = C4AuthDigest(&s);
    return s;
}

static void test_auth_snapshot(void) {
    /* valid host */
    C4AuthSnapshot host = auth_base(0);
    CHECK(C4ValidateAuthSnapshot(&host, NULL) == 0);
    CHECK(C4AuthHostAuthorized(&host));
    host.digest = C4AuthDigest(&host);

    /* valid client: fully trustworthy, just not the host */
    C4AuthSnapshot client = auth_base(2);
    CHECK(C4ValidateAuthSnapshot(&client, NULL) == 0);
    CHECK(!C4AuthHostAuthorized(&client));

    /* partial assignment: logical 3 has no channel yet */
    C4AuthSnapshot partial = auth_base(0);
    partial.member[3].channel = -1;
    uint32_t r = C4ValidateAuthSnapshot(&partial, NULL);
    CHECK(r & C4_AUTH_F_ASSIGN);
    CHECK(!C4AuthHostAuthorized(&partial));
    /* the local member unmapped is also a local-mapping failure */
    C4AuthSnapshot partial_local = auth_base(3);
    partial_local.member[3].channel = -1;
    r = C4ValidateAuthSnapshot(&partial_local, NULL);
    CHECK(r & C4_AUTH_F_ASSIGN);
    CHECK(r & C4_AUTH_F_LOCAL);
    CHECK(!C4AuthHostAuthorized(&partial_local));

    /* duplicate mapping: two logical ids share channel 1 */
    C4AuthSnapshot dup = auth_base(0);
    dup.member[2].channel = 1;
    CHECK(C4ValidateAuthSnapshot(&dup, NULL) & C4_AUTH_F_DUP);

    /* out-of-range channel: table has 4 entries, logical 2 claims 7 */
    C4AuthSnapshot range = auth_base(0);
    range.member[2].channel = 7;
    CHECK(C4ValidateAuthSnapshot(&range, NULL) & C4_AUTH_F_SPAN);
    /* and a channel count beyond the table bound */
    C4AuthSnapshot span = auth_base(0);
    span.channel_count = C4_AUTH_MAX_CHANNELS + 1;
    CHECK(C4ValidateAuthSnapshot(&span, NULL) & C4_AUTH_F_SPAN);
    span.channel_count = -1;
    CHECK(C4ValidateAuthSnapshot(&span, NULL) & C4_AUTH_F_SPAN);

    /* stale generation: went backwards against the previous publish */
    C4AuthSnapshot prev = auth_base(0);
    prev.generation = 9;
    C4AuthSnapshot stale = auth_base(0);
    stale.generation = 8;
    stale.digest = C4AuthDigest(&stale);
    CHECK(C4ValidateAuthSnapshot(&stale, &prev) & C4_AUTH_F_STALE);
    /* same generation but a different authority world: publisher contradiction */
    C4AuthSnapshot flip = auth_base(1);
    flip.generation = 9;
    flip.digest = C4AuthDigest(&flip);
    CHECK(C4ValidateAuthSnapshot(&flip, &prev) & C4_AUTH_F_STALE);
    /* a monotonic generation with a changed world is fine */
    flip.generation = 10;
    CHECK(!(C4ValidateAuthSnapshot(&flip, &prev) & C4_AUTH_F_STALE));

    /* disagreement: engine role byte does not match the mapping */
    C4AuthSnapshot role = auth_base(1);
    role.role_byte = 2;
    CHECK(C4ValidateAuthSnapshot(&role, NULL) & C4_AUTH_F_ROLE);
    /* load-context bytes disagree too */
    C4AuthSnapshot ctx = auth_base(0);
    ctx.ctx_client = 1;
    CHECK(C4ValidateAuthSnapshot(&ctx, NULL) & C4_AUTH_F_ROLE);
    /* master not mapped to logical 0 */
    C4AuthSnapshot master = auth_base(0);
    master.master_channel = 2;
    CHECK(C4ValidateAuthSnapshot(&master, NULL) & C4_AUTH_F_MASTER);
    /* forward/inverse mapping disagree: channel record reads back another id */
    C4AuthSnapshot inv = auth_base(0);
    inv.member[1].inverse_ok = 0;
    CHECK(C4ValidateAuthSnapshot(&inv, NULL) & C4_AUTH_F_MAP);
    /* load in progress: refuse */
    C4AuthSnapshot load = auth_base(0);
    load.loading = 1;
    CHECK(C4ValidateAuthSnapshot(&load, NULL) & C4_AUTH_F_LOAD);
    /* no session at all */
    C4AuthSnapshot none = auth_base(0);
    none.session_present = 0;
    CHECK(C4ValidateAuthSnapshot(&none, NULL) & C4_AUTH_F_SESSION);
    CHECK(C4ValidateAuthSnapshot(NULL, NULL) != 0);

    /* a peer that claims host mid-migration: host flag set while it is
       logical 2, and the current master no longer sits on logical 0's channel */
    C4AuthSnapshot mig = auth_base(2);
    mig.is_host_flag = 1;
    mig.role_byte = 0;
    mig.master_channel = 2; /* logical 0 still maps to channel 0: the master is not logical 0 */
    r = C4ValidateAuthSnapshot(&mig, NULL);
    CHECK(r & C4_AUTH_F_MIGRATE);
    CHECK(r & C4_AUTH_F_MASTER);
    CHECK(!C4AuthHostAuthorized(&mig)); /* refused: reject disagreement, never guess */

    /* reason listing stays bounded and in bit order */
    const char *names[12];
    int n = C4AuthReasons(C4_AUTH_F_MIGRATE | C4_AUTH_F_MASTER | C4_AUTH_F_ROLE, names, 12);
    CHECK(n == 3 && strcmp(names[0], "master_not_host") == 0 && strcmp(names[1], "role_disagree") == 0 &&
          strcmp(names[2], "migration") == 0);
    CHECK(C4AuthReasons(0, names, 12) == 0);
}

/* ---------- Kit11 host-menu policy ---------- */
static void test_menu_state(void) {
    C4MenuState m;
    C4MenuReset(&m);
    CHECK(!m.open);

    /* opens only on a fresh edge, focused, host, no transition */
    CHECK(C4MenuUpdate(&m, true, false, true, true, false, 5, 3) == 0 && m.open);
    CHECK(m.open_generation == 5 && m.open_map_gen == 3);
    /* auto-repeat (no fresh edge) never re-triggers anything */
    CHECK(C4MenuUpdate(&m, false, false, true, true, false, 5, 3) == 0 && m.open);

    /* close on Escape */
    CHECK(C4MenuUpdate(&m, false, true, true, true, false, 5, 3) == C4_MENU_CLOSE_ESCAPE && !m.open);
    /* the toggle key is symmetric: a fresh edge while open closes it */
    CHECK(C4MenuUpdate(&m, true, false, true, true, false, 5, 3) == 0 && m.open);
    CHECK(C4MenuUpdate(&m, true, false, true, true, false, 5, 3) == C4_MENU_CLOSE_TOGGLE && !m.open);
    /* close on focus loss (next frame, no keys) */
    CHECK(C4MenuUpdate(&m, true, false, true, true, false, 5, 3) == 0 && m.open);
    CHECK(C4MenuUpdate(&m, false, false, false, true, false, 5, 3) == C4_MENU_CLOSE_FOCUS_LOST && !m.open);
    /* close on host loss (snapshot stopped saying host) */
    CHECK(C4MenuUpdate(&m, true, false, true, true, false, 6, 3) == 0 && m.open);
    CHECK(C4MenuUpdate(&m, false, false, true, false, false, 6, 3) == C4_MENU_CLOSE_AUTHORITY_LOST && !m.open);
    /* close on a level-load transition observed while open */
    CHECK(C4MenuUpdate(&m, true, false, true, true, false, 6, 3) == 0 && m.open);
    CHECK(C4MenuUpdate(&m, false, false, true, true, true, 6, 3) == C4_MENU_CLOSE_TRANSITION && !m.open);
    /* close on a map-generation change even without the loading flag */
    CHECK(C4MenuUpdate(&m, true, false, true, true, false, 6, 3) == 0 && m.open);
    CHECK(C4MenuUpdate(&m, false, false, true, true, false, 6, 4) == C4_MENU_CLOSE_TRANSITION && !m.open);

    /* never opens unfocused / not host / mid-transition, even on the edge */
    CHECK(C4MenuUpdate(&m, true, false, false, true, false, 5, 3) == 0 && !m.open);
    CHECK(C4MenuUpdate(&m, true, false, true, false, false, 5, 3) == 0 && !m.open);
    CHECK(C4MenuUpdate(&m, true, false, true, true, true, 5, 3) == 0 && !m.open);
}

static void test_menu_refusals(void) {
    /* visibility: Spawn everywhere, the rest only in Dev */
    CHECK(C4MenuCommandVisible(C4_MENU_CMD_SPAWN, false) && C4MenuCommandVisible(C4_MENU_CMD_SPAWN, true));
    CHECK(!C4MenuCommandVisible(C4_MENU_CMD_CHECKPOINT, false) && C4MenuCommandVisible(C4_MENU_CMD_CHECKPOINT, true));
    CHECK(!C4MenuCommandVisible(C4_MENU_CMD_TELEPORT, false) && C4MenuCommandVisible(C4_MENU_CMD_TELEPORT, true));
    CHECK(!C4MenuCommandVisible(C4_MENU_CMD_NOCLIP, false) && C4MenuCommandVisible(C4_MENU_CMD_NOCLIP, true));
    CHECK(!C4MenuCommandVisible(-1, true) && !C4MenuCommandVisible(C4_MENU_CMD_COUNT, true));

    /* the command gate NEVER allows anything in this build */
    for (int cmd = 0; cmd < C4_MENU_CMD_COUNT; cmd++)
        for (int dev = 0; dev <= 1; dev++)
            for (int host = 0; host <= 1; host++)
                CHECK(C4MenuCommandAllowed(cmd, dev != 0, host != 0) != C4_REFUSAL_NONE);

    /* a Dev command id is refused as dev-only even with authority in Normal */
    CHECK(C4MenuCommandAllowed(C4_MENU_CMD_TELEPORT, false, true) == C4_REFUSAL_DEV_ONLY);
    CHECK(C4MenuCommandAllowed(C4_MENU_CMD_TELEPORT, false, false) == C4_REFUSAL_DEV_ONLY);
    CHECK(C4MenuCommandAllowed(C4_MENU_CMD_NOCLIP, true, true) == C4_REFUSAL_MECHANISM_UNVERIFIED);
    CHECK(C4MenuCommandAllowed(C4_MENU_CMD_SPAWN, true, true) == C4_REFUSAL_NOT_IMPLEMENTED);
    CHECK(C4MenuCommandAllowed(C4_MENU_CMD_SPAWN, true, false) == C4_REFUSAL_AUTHORITY);
    /* the exact displayed strings */
    CHECK(strcmp(C4MenuRefusalText(C4_REFUSAL_NOT_IMPLEMENTED), "not implemented in this build") == 0);
    CHECK(strcmp(C4MenuRefusalText(C4_REFUSAL_AUTHORITY), "authority") == 0);
    CHECK(strcmp(C4MenuRefusalText(C4_REFUSAL_MECHANISM_UNVERIFIED), "mechanism unverified") == 0);

    /* the compiled flavor of THIS test binary hides the Dev placeholders */
#if C4_KIT11_DEV
    CHECK(C4MenuCommandVisible(C4_MENU_CMD_TELEPORT, C4_KIT11_DEV != 0));
#else
    CHECK(!C4MenuCommandVisible(C4_MENU_CMD_TELEPORT, C4_KIT11_DEV != 0));
#endif
}

static void test_menu_input(void) {
    /* closed menu: everything passes through, remote input untouched */
    for (uint32_t msg = 0x0100u; msg <= 0x0107u; msg++) CHECK(!C4MenuConsumeMessage(false, msg));
    for (uint32_t msg = 0x0200u; msg <= 0x020Eu; msg++) CHECK(!C4MenuConsumeMessage(false, msg));
    CHECK(!C4MenuConsumeMessage(false, 0x00ffu)); /* WM_INPUT: never consumed anywhere */

    /* open menu: local keyboard/mouse is consumed by the menu only */
    CHECK(C4MenuConsumeMessage(true, 0x0100u));  /* WM_KEYDOWN */
    CHECK(C4MenuConsumeMessage(true, 0x0102u));  /* WM_CHAR */
    CHECK(C4MenuConsumeMessage(true, 0x0201u));  /* WM_LBUTTONDOWN */
    CHECK(C4MenuConsumeMessage(true, 0x020Au));  /* WM_MOUSEWHEEL */
    /* raw input and device events pass through even while open */
    CHECK(!C4MenuConsumeMessage(true, 0x00ffu)); /* WM_INPUT */
    CHECK(!C4MenuConsumeMessage(true, 0x0119u)); /* WM_DEVICECHANGE */
    CHECK(!C4MenuConsumeMessage(true, 0x0008u)); /* WM_KILLFOCUS: the engine still sees focus changes */

    /* fresh key-down edges only (auto-repeat filtered) */
    CHECK(C4FreshKeyDown(false));
    CHECK(!C4FreshKeyDown(true));
}

/* ---------- Kit11 transport protocol helpers (offline; no hook uses them yet) ---------- */
static const C4K11Caps k_me = {C4_PROTOCOL_VERSION, C4_KIT11_DEV ? 1 : 0, 0x15};

static void test_k11_codes(void) {
    /* every code the engine produces (0x571E0, 0x56330 from 0xAC2830, 0x56D31) */
    static const int32_t engine[] = {0, 1, 5, 7, 9, 0xA, 0xC, 0xD, 0xE, 0xF};
    for (unsigned i = 0; i < sizeof engine / sizeof engine[0]; i++) {
        int32_t wire, code; bool has;
        CHECK(engine[i] != C4_K11_CODE_TICK_BLOCK);            /* the marker never collides */
        CHECK(C4K11CodeToWire(engine[i], false, &wire) && wire == engine[i]); /* Kit10 bytes unchanged */
        CHECK(C4K11CodeFromWire(engine[i], &code, &has) && code == engine[i] && !has);
        if (engine[i] != 0) { CHECK(!C4K11CodeToWire(engine[i], true, &wire) && wire == engine[i]); } /* no block on events/barriers */
    }
    int32_t wire, code; bool has;
    CHECK(C4K11CodeToWire(0, true, &wire) && wire == 2);
    CHECK(C4K11CodeFromWire(2, &code, &has) && code == 0 && has);
    CHECK(C4K11CodeKind(0xB) == C4_REC_IGNORED && C4K11CodeFromWire(0xB, &code, &has) && code == 0xB && !has);
    static const int32_t unknown[] = {3, 4, 6, 8, 16, -1};
    for (unsigned i = 0; i < sizeof unknown / sizeof unknown[0]; i++) {
        CHECK(C4K11CodeKind(unknown[i]) == C4_REC_UNKNOWN);
        CHECK(!C4K11CodeFromWire(unknown[i], &code, &has) && code == unknown[i] && !has);
        CHECK(!C4K11CodeToWire(unknown[i], false, &wire));
    }
    CHECK(!C4K11CodeToWire(2, false, &wire)); /* a real record never has code 2 */
    /* the superseded remap (0 -> 1, 0xE -> 5) would have hit two barrier codes */
    CHECK(C4K11CodeKind(1) == C4_REC_BARRIER && C4K11CodeKind(5) == C4_REC_BARRIER);
    CHECK(C4K11CodeChangesBranch(1) && C4K11CodeChangesBranch(7) && C4K11CodeChangesBranch(9));
    CHECK(!C4K11CodeChangesBranch(5) && !C4K11CodeChangesBranch(0xA) && !C4K11CodeChangesBranch(0) && !C4K11CodeChangesBranch(0xD));
    /* sizes: both formats are byte-exact with the 8-bit id, so there is no pad to hide in */
    CHECK((C4_K11_KIT10_TICK_BITS + 8u) % 8u == 0 && (C4_K11_KIT10_TICK_BITS + 8u) / 8u == 169u);
    CHECK((C4_K11_TICK_BLOCK_BITS + 8u) % 8u == 0 && (C4_K11_TICK_BLOCK_BITS + 8u) / 8u == 185u);
    CHECK(3u * 185u == 555u && 555u < 1241u);
}

/* feeds `count` frames starting at *seq, one per sequence number */
static int k11_feed_run(C4K11Peer *p, const C4K11Caps *sender, int32_t *seq, int count) {
    int st = p->state;
    for (int i = 0; i < count; i++, (*seq)++) st = C4K11PeerFeed(p, &k_me, *seq, C4K11FrameChunk(*seq, sender, 0, 0), false);
    return st;
}

static void test_k11_frames(void) {
    C4K11Peer p; int32_t seq = 100;
    for (int32_t s = 0; s < 8; s++) {
        uint8_t c = C4K11FrameChunk(s, &k_me, 0x2A, 0x33);
        CHECK((c & 0x40u) && !(c & 0x80u));
    }
    CHECK((C4K11FrameChunk(4, &k_me, 0, 0) & 0x3Fu) == C4_PROTOCOL_VERSION);
    CHECK((C4K11FrameChunk(5, &k_me, 0, 0) & 0x1Fu) == 0x15u);
    CHECK((C4K11FrameChunk(6, &k_me, 0x2A, 0) & 0x3Fu) == 0x2Au && (C4K11FrameChunk(7, &k_me, 0, 0x33) & 0x3Fu) == 0x33u);

    /* clean stream: proven on exactly the 8th frame, not before */
    C4K11PeerReset(&p);
    CHECK(k11_feed_run(&p, &k_me, &seq, 7) == C4_K11_PEER_UNPROVEN);
    CHECK(k11_feed_run(&p, &k_me, &seq, 1) == C4_K11_PEER_PROVEN);
    CHECK(k11_feed_run(&p, &k_me, &seq, 500) == C4_K11_PEER_PROVEN); /* counter saturates, stays proven */

    /* Kit10 / stock zeros never prove, however many arrive */
    C4K11PeerReset(&p);
    for (int32_t s = 0; s < 1000; s++) CHECK(C4K11PeerFeed(&p, &k_me, s, 0, false) == C4_K11_PEER_LEGACY);
    /* one unmarked frame withdraws an existing proof at once; re-proving needs 8 fresh frames */
    C4K11PeerReset(&p); seq = 0;
    CHECK(k11_feed_run(&p, &k_me, &seq, 12) == C4_K11_PEER_PROVEN);
    CHECK(C4K11PeerFeed(&p, &k_me, seq++, 0x15, false) == C4_K11_PEER_LEGACY);
    CHECK(k11_feed_run(&p, &k_me, &seq, 7) != C4_K11_PEER_PROVEN);
    CHECK(k11_feed_run(&p, &k_me, &seq, 1) == C4_K11_PEER_PROVEN);
    CHECK(C4K11PeerFeed(&p, &k_me, seq++, 0xC1, false) == C4_K11_PEER_LEGACY); /* 8-bit garbage is not a frame */

    /* loss: only every 3rd packet arrives; each chunk names itself by seq, so it still proves */
    C4K11PeerReset(&p);
    int st = C4_K11_PEER_UNPROVEN, fed = 0;
    for (int32_t s = 0; s < 60 && st != C4_K11_PEER_PROVEN; s += 3, fed++) st = C4K11PeerFeed(&p, &k_me, s, C4K11FrameChunk(s, &k_me, 0, 0), false);
    CHECK(st == C4_K11_PEER_PROVEN && fed == 8);
    /* loss that hides an identity chunk: only chunks 2 and 3 arrive -> never proven (fail closed) */
    C4K11PeerReset(&p);
    for (int32_t s = 0; s < 400; s++) if ((s & 3) >= 2) CHECK(C4K11PeerFeed(&p, &k_me, s, C4K11FrameChunk(s, &k_me, 0, 0), false) == C4_K11_PEER_UNPROVEN);
    /* a sender whose sequence steps by 4 only ever shows one chunk: also never proven */
    C4K11PeerReset(&p);
    for (int32_t s = 0; s < 400; s += 4) CHECK(C4K11PeerFeed(&p, &k_me, s, C4K11FrameChunk(s, &k_me, 0, 0), false) == C4_K11_PEER_UNPROVEN);

    /* mismatches are reported by kind and never prove */
    C4K11Caps other = k_me; other.protocol = (uint8_t)(k_me.protocol + 1);
    C4K11PeerReset(&p); seq = 0;
    CHECK(k11_feed_run(&p, &other, &seq, 40) == C4_K11_PEER_PROTOCOL);
    other = k_me; other.flavor_dev = (uint8_t)!k_me.flavor_dev;
    C4K11PeerReset(&p); seq = 0;
    CHECK(k11_feed_run(&p, &other, &seq, 40) == C4_K11_PEER_FLAVOR);
    other = k_me; other.build_tag = 0x0A;
    C4K11PeerReset(&p); seq = 0;
    CHECK(k11_feed_run(&p, &other, &seq, 40) == C4_K11_PEER_BUILD);
    other = k_me; other.protocol = 0; /* protocol 0 is not a protocol */
    C4K11PeerReset(&p); seq = 0;
    CHECK(k11_feed_run(&p, &other, &seq, 40) == C4_K11_PEER_PROTOCOL);
    CHECK(!strcmp(C4K11PeerReason(C4_K11_PEER_FLAVOR), "flavor mismatch") && !strcmp(C4K11PeerReason(C4_K11_PEER_PROTOCOL), "protocol mismatch"));

    /* identity changing mid-stream (client swapped builds): proof withdrawn, and the new one must be earned */
    C4K11PeerReset(&p); seq = 0;
    CHECK(k11_feed_run(&p, &k_me, &seq, 16) == C4_K11_PEER_PROVEN);
    other = k_me; other.build_tag = 0x0A;
    CHECK(k11_feed_run(&p, &other, &seq, 40) == C4_K11_PEER_BUILD);
    CHECK(k11_feed_run(&p, &k_me, &seq, 3) != C4_K11_PEER_PROVEN);
    CHECK(k11_feed_run(&p, &k_me, &seq, 12) == C4_K11_PEER_PROVEN);

    /* sequence restart (client rejoined the stream): proof starts again from zero */
    C4K11PeerReset(&p); seq = 500000;
    CHECK(k11_feed_run(&p, &k_me, &seq, 16) == C4_K11_PEER_PROVEN);
    CHECK(C4SeqIsNewer(true, seq, 3));
    CHECK(C4K11PeerFeed(&p, &k_me, 3, C4K11FrameChunk(3, &k_me, 0, 0), true) == C4_K11_PEER_UNPROVEN && p.good == 1);
    /* chunks 2/3 carry the client's apply confirmation */
    C4K11PeerReset(&p);
    C4K11PeerFeed(&p, &k_me, 2, C4K11FrameChunk(2, &k_me, 0x2A, 0x11), false);
    C4K11PeerFeed(&p, &k_me, 3, C4K11FrameChunk(3, &k_me, 0x2A, 0x11), false);
    CHECK(p.last_cmd_seq == 0x2A && p.result_digest == 0x11);

    /* host decision over the party */
    C4K11Peer peers[C4_MAX_PLAYERS]; bool live[C4_MAX_PLAYERS] = {true, true, true, false};
    int who, why;
    for (int k = 0; k < C4_MAX_PLAYERS; k++) C4K11PeerReset(&peers[k]);
    CHECK(!C4K11AllProven(peers, live, &who, &why) && who == 1 && why == C4_K11_PEER_UNPROVEN);
    seq = 0; k11_feed_run(&peers[1], &k_me, &seq, 8);
    CHECK(!C4K11AllProven(peers, live, &who, &why) && who == 2);
    C4K11PeerFeed(&peers[2], &k_me, 0, 0, false); /* player 3 runs Kit10 */
    CHECK(!C4K11AllProven(peers, live, &who, &why) && who == 2 && why == C4_K11_PEER_LEGACY);
    seq = 0; C4K11PeerReset(&peers[2]); k11_feed_run(&peers[2], &k_me, &seq, 8);
    CHECK(C4K11AllProven(peers, live, &who, &why) && who == -1);
    live[3] = true; /* a fourth, unproven player joins the live set: blocks stop */
    CHECK(!C4K11AllProven(peers, live, &who, &why) && who == 3);
    live[1] = live[2] = live[3] = false; /* host alone: nothing to send to, nothing proven */
    CHECK(!C4K11AllProven(peers, live, &who, &why) && who == -1);
}

static void test_k11_block(void) {
    uint8_t buf[C4_K11_BLOCK_BYTES], buf2[C4_K11_BLOCK_BYTES];
    C4K11Block b, out;
    memset(&b, 0, sizeof b);
    b.protocol = k_me.protocol; b.flavor_dev = k_me.flavor_dev; b.state = C4_K11_STATE_COMMAND; b.cmd_seq = 0xA5;
    b.opcode = C4_K11_OP_DIAG_MARKER; b.target = C4_K11_TARGET_PARTY; b.map_tag = 0x5A; b.payload = 0x0123456789ABCDEFull;
    C4K11BlockPack(&b, 77777, buf);
    CHECK(buf[0] == 0xB1 && (buf[1] >> 4) == 0x1); /* magic 0xB11, MSB first */
    CHECK(C4K11BlockUnpack(buf, 77777, &k_me, &out) == C4_K11_BLK_OK);
    CHECK(out.protocol == b.protocol && out.flavor_dev == b.flavor_dev && out.state == b.state && out.cmd_seq == 0xA5 &&
          out.opcode == b.opcode && out.target == 7 && out.map_tag == 0x5A && out.payload == b.payload);
    C4K11BlockPack(&out, 77777, buf2);
    CHECK(!memcmp(buf, buf2, sizeof buf)); /* canonical: one encoding */
    CHECK(C4K11Crc16(0xFFFFu, (const uint8_t *)"123456789", 9) == 0x29B1u); /* CCITT-FALSE check value */

    /* the CRC binds the block to its record: the same bytes on another record are refused */
    CHECK(C4K11BlockUnpack(buf, 77778, &k_me, &out) == C4_K11_BLK_CRC);
    /* every single-bit corruption is refused (magic bits as MAGIC, the rest as CRC) */
    for (unsigned bit = 0; bit < C4_K11_BLOCK_BITS; bit++) {
        memcpy(buf2, buf, sizeof buf); buf2[bit >> 3] ^= (uint8_t)(0x80u >> (bit & 7u));
        int e = C4K11BlockUnpack(buf2, 77777, &k_me, &out);
        CHECK(e == (bit < 12 ? C4_K11_BLK_MAGIC : C4_K11_BLK_CRC));
    }
    /* every two-bit corruption inside the body is refused too (CRC-16 detects all double errors at this length) */
    for (unsigned i = 12; i < C4_K11_BLOCK_BITS; i++) for (unsigned j = i + 1; j < C4_K11_BLOCK_BITS; j++) {
        memcpy(buf2, buf, sizeof buf);
        buf2[i >> 3] ^= (uint8_t)(0x80u >> (i & 7u)); buf2[j >> 3] ^= (uint8_t)(0x80u >> (j & 7u));
        CHECK(C4K11BlockUnpack(buf2, 77777, &k_me, &out) != C4_K11_BLK_OK);
    }
    /* all zeros (a Kit10 peer's next bytes) and all ones are not blocks */
    memset(buf2, 0, sizeof buf2); CHECK(C4K11BlockUnpack(buf2, 0, &k_me, &out) == C4_K11_BLK_MAGIC);
    memset(buf2, 0xFF, sizeof buf2); CHECK(C4K11BlockUnpack(buf2, 0, &k_me, &out) == C4_K11_BLK_MAGIC);

    /* well-formed blocks that must still be refused */
    C4K11Block t;
#define K11_REFUSE(setup, expect) do { t = b; setup; C4K11BlockPack(&t, 5, buf2); CHECK(C4K11BlockUnpack(buf2, 5, &k_me, &out) == (expect)); } while (0)
    K11_REFUSE(t.protocol = (uint8_t)(k_me.protocol + 1), C4_K11_BLK_PROTOCOL);
    K11_REFUSE(t.protocol = 0, C4_K11_BLK_PROTOCOL);
    K11_REFUSE(t.flavor_dev = (uint8_t)!k_me.flavor_dev, C4_K11_BLK_FLAVOR);
    K11_REFUSE(t.state = C4_K11_STATE_INVALID, C4_K11_BLK_STATE);
    K11_REFUSE(t.opcode = C4_K11_OP_NONE, C4_K11_BLK_CANON);
    K11_REFUSE(t.opcode = 2, C4_K11_BLK_OPCODE);                    /* undefined in protocol 1 */
    K11_REFUSE(t.target = 0, C4_K11_BLK_TARGET);
    K11_REFUSE(t.target = 5, C4_K11_BLK_TARGET);
    K11_REFUSE((t.state = C4_K11_STATE_EMPTY), C4_K11_BLK_CANON);    /* empty with a command body */
    K11_REFUSE((t.state = C4_K11_STATE_EMPTY, t.opcode = 0, t.target = 0), C4_K11_BLK_CANON); /* empty with payload */
    K11_REFUSE((t.state = C4_K11_STATE_LOST, t.opcode = 0, t.target = 0, t.payload = 0), C4_K11_BLK_CANON); /* lost with seq/map */
    /* a Dev opcode: dev-only in Normal; in Dev the defined ones (0.6.1: 32..35) decode, the rest are undefined */
    K11_REFUSE(t.opcode = C4_K11_OP_DEV_FIRST, k_me.flavor_dev ? C4_K11_BLK_OK : C4_K11_BLK_DEV_ONLY);
    K11_REFUSE(t.opcode = C4_DEV_OP_LAST + 1, k_me.flavor_dev ? C4_K11_BLK_OPCODE : C4_K11_BLK_DEV_ONLY);
    K11_REFUSE(t.opcode = 63, k_me.flavor_dev ? C4_K11_BLK_OPCODE : C4_K11_BLK_DEV_ONLY);
#undef K11_REFUSE
    /* reserved bits set with a matching CRC */
    C4K11BlockPack(&b, 5, buf2);
    buf2[13] |= 0x01;
    { uint8_t r[4] = {5, 0, 0, 0}; uint16_t c = C4K11Crc16(C4K11Crc16(0xFFFFu, r, 4), buf2, 14); buf2[14] = (uint8_t)(c >> 8); buf2[15] = (uint8_t)c; }
    CHECK(C4K11BlockUnpack(buf2, 5, &k_me, &out) == C4_K11_BLK_RESERVED);

    /* empty and lost blocks */
    C4K11Tx tx; C4K11TxReset(&tx);
    C4K11TxBlock(&tx, &k_me, 0x33, 9, buf);
    CHECK(C4K11BlockUnpack(buf, 9, &k_me, &out) == C4_K11_BLK_OK && out.state == C4_K11_STATE_EMPTY && out.cmd_seq == 0 && out.map_tag == 0x33);
    C4K11LostBlock(&k_me, 9, buf2);
    CHECK(C4K11BlockUnpack(buf2, 9, &k_me, &out) == C4_K11_BLK_OK && out.state == C4_K11_STATE_LOST);
    CHECK(memcmp(buf, buf2, sizeof buf) != 0); /* "lost" is never the empty encoding */

    /* retained ring: resend is identical, a different block for the same record is a failure */
    static C4K11Slot ring[C4_RING];
    memset(ring, 0, sizeof ring);
    CHECK(C4K11RingStore(ring, 9, buf) == 0 && C4K11RingStore(ring, 9, buf) == 1 && C4K11RingStore(ring, 9, buf2) == -1);
    CHECK(C4K11RingGet(ring, 9, buf2) && !memcmp(buf, buf2, sizeof buf)); /* first copy kept */
    CHECK(!C4K11RingGet(ring, 9 + (int32_t)C4_RING, buf2));               /* overwritten/unknown record: miss, zeroed */
    CHECK(buf2[0] == 0 && C4K11BlockUnpack(buf2, 9, &k_me, &out) == C4_K11_BLK_MAGIC); /* a miss can never parse as empty */
    CHECK(!C4K11RingGet(ring, 10, buf2));
    static C4K11CodeSlot codes[C4_RING];
    memset(codes, 0, sizeof codes);
    int32_t code;
    CHECK(C4K11CodeNote(codes, 40, 7) == 0 && C4K11CodeNote(codes, 40, 7) == 1 && C4K11CodeNote(codes, 40, 0) == -1);
    CHECK(C4K11CodeGet(codes, 40, &code) && code == 7 && !C4K11CodeGet(codes, 41, &code));
}

/* A small lockstep model: one host, clients that consume the same record stream. */
typedef struct { C4K11Apply ap; C4K11Slot ring[C4_RING]; C4K11CodeSlot codes[C4_RING]; int markers; uint64_t last_payload; int32_t marker_record; } K11Node;
static K11Node *k11_node(void) { K11Node *n = calloc(1, sizeof *n); C4K11ApplyReset(&n->ap); return n; }
static int k11_consume_tick(K11Node *n, int32_t rec, bool expect_block, uint8_t map) {
    uint8_t blk[C4_K11_BLOCK_BYTES]; C4K11Block cmd;
    bool have = C4K11RingGet(n->ring, rec, blk);
    int r = C4K11ApplyTick(&n->ap, n->codes, rec, expect_block, have ? blk : NULL, &k_me, map, &cmd);
    if (r == C4_K11_APPLY_MARKER) { n->markers++; n->last_payload = cmd.payload; n->marker_record = rec; }
    return r;
}

static void test_k11_apply(void) {
    K11Node *host = k11_node(), *cl = k11_node(), *late = k11_node();
    C4K11Tx tx; C4K11TxReset(&tx);
    uint8_t blk[C4_K11_BLOCK_BYTES];
    const uint8_t map = 0x5A;
    int32_t rec = 1000;

    /* Kit10-format phase (nobody proven): records flow, nothing can be applied, a request stays pending */
    CHECK(C4K11TxRequestMarker(&tx, 0x1111) && !C4K11TxRequestMarker(&tx, 0x2222));
    for (int i = 0; i < 5; i++, rec++) {
        C4K11CodeNote(host->codes, rec, 0); C4K11CodeNote(cl->codes, rec, 0); C4K11CodeNote(late->codes, rec, 0);
        CHECK(k11_consume_tick(host, rec, false, map) == C4_K11_APPLY_NONE);
        CHECK(k11_consume_tick(cl, rec, false, map) == C4_K11_APPLY_NONE);
        CHECK(k11_consume_tick(late, rec, false, map) == C4_K11_APPLY_NONE);
    }
    CHECK(tx.pending && host->markers == 0);

    /* proven phase: the pending marker rides the next tick record; the client gets the records
       out of order and twice, `late` gets them 40 records behind; all apply at the same record */
    int32_t first_block = rec, marker_at = rec;
    for (int i = 0; i < 50; i++, rec++) {
        if (i == 20) CHECK(C4K11TxRequestMarker(&tx, 0xBEEF0000u + (unsigned)i));
        C4K11TxBlock(&tx, &k_me, map, rec, blk);
        C4K11CodeNote(host->codes, rec, 0);
        CHECK(C4K11RingStore(host->ring, rec, blk) == 0);
        int r = k11_consume_tick(host, rec, true, map);
        CHECK(r == ((i == 0 || i == 20) ? C4_K11_APPLY_MARKER : C4_K11_APPLY_NONE));
        if (i == 20) marker_at = rec;
    }
    CHECK(host->markers == 2 && host->ap.last_seq == 2 && !tx.pending);
    /* a resend re-reads the same retained bytes */
    uint8_t again[C4_K11_BLOCK_BYTES];
    CHECK(C4K11RingGet(host->ring, marker_at, blk) && C4K11RingGet(host->ring, marker_at, again) && !memcmp(blk, again, sizeof blk));
    /* delivery to the client: pairs swapped, every record delivered twice */
    for (int32_t r = first_block; r < rec; r += 2) {
        for (int pass = 0; pass < 2; pass++) for (int32_t q = r + 1; q >= r; q--) {
            if (q >= rec) continue;
            CHECK(C4K11RingGet(host->ring, q, blk));
            CHECK(C4K11RingStore(cl->ring, q, blk) == pass);     /* 0 first time, 1 = identical duplicate */
            CHECK(C4K11CodeNote(cl->codes, q, 0) == pass);
        }
    }
    for (int32_t r = first_block; r < rec; r++) k11_consume_tick(cl, r, true, map); /* the engine consumes in order */
    CHECK(!cl->ap.failed && cl->markers == 2 && cl->marker_record == marker_at && cl->last_payload == host->last_payload);
    CHECK(cl->ap.last_digest == host->ap.last_digest && cl->ap.applied == host->ap.applied);
    for (int32_t r = first_block; r < rec; r++) {
        C4K11RingGet(host->ring, r, blk); C4K11RingStore(late->ring, r, blk); C4K11CodeNote(late->codes, r, 0);
    }
    for (int32_t r = first_block; r < rec; r++) k11_consume_tick(late, r, true, map);
    CHECK(!late->ap.failed && late->markers == 2 && late->marker_record == marker_at && late->ap.last_digest == host->ap.last_digest);

    /* events, a save and a revert between ticks: the revert is counted by ITS record even
       though the game tick may be identical before and after (same-tick restore) */
    int32_t ev = rec;
    static const int32_t between[] = {0xD, 7, 0xE};
    for (unsigned i = 0; i < 3; i++, rec++) { C4K11CodeNote(host->codes, rec, between[i]); C4K11CodeNote(cl->codes, rec, between[i]); }
    C4K11TxDrop(&tx); /* host rule: unsent requests die at a restore */
    C4K11TxBlock(&tx, &k_me, map, rec, blk);
    C4K11CodeNote(host->codes, rec, 0); C4K11RingStore(host->ring, rec, blk);
    C4K11CodeNote(cl->codes, rec, 0); C4K11RingStore(cl->ring, rec, blk);
    CHECK(host->ap.branch == 0 && cl->ap.branch == 0);
    CHECK(k11_consume_tick(host, rec, true, map) == C4_K11_APPLY_NONE && k11_consume_tick(cl, rec, true, map) == C4_K11_APPLY_NONE);
    CHECK(host->ap.branch == 1 && cl->ap.branch == 1 && host->ap.branch_record == ev + 1 && cl->ap.branch_record == ev + 1);
    CHECK(host->ap.last_seq == 2 && cl->ap.applied == 2); /* applied commands are not replayed by the restore */
    rec++;
    /* map reset and map change are branches too; codes 5 and 0xA are not */
    static const int32_t more[] = {9, 5, 0xA, 1};
    for (unsigned i = 0; i < 4; i++, rec++) C4K11CodeNote(host->codes, rec, more[i]);
    C4K11TxBlock(&tx, &k_me, map, rec, blk); C4K11CodeNote(host->codes, rec, 0); C4K11RingStore(host->ring, rec, blk);
    CHECK(k11_consume_tick(host, rec, true, map) == C4_K11_APPLY_NONE && host->ap.branch == 3 && host->ap.branch_record == rec - 1);

    /* ---- faults: each one latches, and a latched peer never applies again ---- */
#define K11_FRESH(n, at) do { free(n); n = k11_node(); C4K11CodeNote(n->codes, (at), 0); CHECK(k11_consume_tick(n, (at), false, map) == C4_K11_APPLY_NONE); } while (0)
    K11Node *f = NULL;
    C4K11Tx ftx;
    /* 1. block expected but never retained (client ring miss) */
    K11_FRESH(f, 10); C4K11CodeNote(f->codes, 11, 0);
    CHECK(k11_consume_tick(f, 11, true, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_BLOCK_MISSING && f->ap.fail_record == 11);
    /* ...and stays failed even when a perfectly good command arrives next */
    C4K11TxReset(&ftx); C4K11TxRequestMarker(&ftx, 1); C4K11TxBlock(&ftx, &k_me, map, 12, blk);
    C4K11CodeNote(f->codes, 12, 0); C4K11RingStore(f->ring, 12, blk);
    CHECK(k11_consume_tick(f, 12, true, map) == C4_K11_APPLY_FAILED && f->markers == 0 && f->ap.fail_reason == C4_K11_FAIL_BLOCK_MISSING);
    CHECK(!strcmp(C4K11FailReason(f->ap.fail_reason), "block missing"));
    /* 2. host ring miss is sent as LOST and latches the receiver */
    K11_FRESH(f, 10); C4K11LostBlock(&k_me, 11, blk); C4K11CodeNote(f->codes, 11, 0); C4K11RingStore(f->ring, 11, blk);
    CHECK(k11_consume_tick(f, 11, true, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_BLOCK_LOST);
    /* 3. corrupted block */
    K11_FRESH(f, 10); C4K11TxReset(&ftx); C4K11TxBlock(&ftx, &k_me, map, 11, blk); blk[9] ^= 0x10;
    C4K11CodeNote(f->codes, 11, 0); C4K11RingStore(f->ring, 11, blk);
    CHECK(k11_consume_tick(f, 11, true, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_BLOCK_INVALID && f->ap.fail_detail == C4_K11_BLK_CRC);
    /* 4. a block retained under the wrong record (off-by-one ring bug) fails its CRC */
    K11_FRESH(f, 10); C4K11TxReset(&ftx); C4K11TxRequestMarker(&ftx, 7); C4K11TxBlock(&ftx, &k_me, map, 12, blk);
    C4K11CodeNote(f->codes, 11, 0); C4K11RingStore(f->ring, 11, blk);
    CHECK(k11_consume_tick(f, 11, true, map) == C4_K11_APPLY_FAILED && f->ap.fail_detail == C4_K11_BLK_CRC && f->markers == 0);
    /* 5. skipped command: sequence jumps 0 -> 2 */
    K11_FRESH(f, 10); C4K11TxReset(&ftx); ftx.seq = 1; C4K11TxRequestMarker(&ftx, 7); C4K11TxBlock(&ftx, &k_me, map, 11, blk);
    C4K11CodeNote(f->codes, 11, 0); C4K11RingStore(f->ring, 11, blk);
    CHECK(k11_consume_tick(f, 11, true, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_SEQ && f->markers == 0);
    /* 6. skipped command seen on an EMPTY block (no need to wait for the next command) */
    K11_FRESH(f, 10); C4K11TxReset(&ftx); ftx.seq = 1; C4K11TxBlock(&ftx, &k_me, map, 11, blk);
    C4K11CodeNote(f->codes, 11, 0); C4K11RingStore(f->ring, 11, blk);
    CHECK(k11_consume_tick(f, 11, true, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_SEQ);
    /* 7. the same command twice (replay under a new record) */
    K11_FRESH(f, 10); C4K11TxReset(&ftx); C4K11TxRequestMarker(&ftx, 7); C4K11TxBlock(&ftx, &k_me, map, 11, blk);
    C4K11CodeNote(f->codes, 11, 0); C4K11RingStore(f->ring, 11, blk);
    CHECK(k11_consume_tick(f, 11, true, map) == C4_K11_APPLY_MARKER);
    ftx.seq = 0; C4K11TxRequestMarker(&ftx, 7); C4K11TxBlock(&ftx, &k_me, map, 12, blk);
    C4K11CodeNote(f->codes, 12, 0); C4K11RingStore(f->ring, 12, blk);
    CHECK(k11_consume_tick(f, 12, true, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_SEQ && f->markers == 1);
    /* 8. the same record consumed twice, and a record going backwards */
    K11_FRESH(f, 10);
    CHECK(k11_consume_tick(f, 10, false, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_RECORD_REPLAY);
    K11_FRESH(f, 10); C4K11CodeNote(f->codes, 9, 0);
    CHECK(k11_consume_tick(f, 9, false, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_RECORD_REPLAY);
    /* 8b. a simulation tick that dequeued a barrier or an event (the stock dequeue 0x57100 does
       not look at the code), or a record this peer never decoded */
    K11_FRESH(f, 10); C4K11CodeNote(f->codes, 11, 7);
    CHECK(k11_consume_tick(f, 11, false, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_NOT_TICK && f->ap.fail_detail == 7 && f->ap.branch == 0);
    K11_FRESH(f, 10); C4K11CodeNote(f->codes, 11, 0xD);
    CHECK(k11_consume_tick(f, 11, false, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_NOT_TICK);
    K11_FRESH(f, 10);
    CHECK(k11_consume_tick(f, 11, false, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_RECORD_GAP && f->ap.fail_record == 11);
    K11_FRESH(f, 10); C4K11CodeNote(f->codes, 11, 6);
    CHECK(k11_consume_tick(f, 11, false, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_CODE && f->ap.fail_record == 11);
    CHECK(!strcmp(C4K11FailReason(C4_K11_FAIL_NOT_TICK), "event or barrier consumed as a tick"));
    /* 9. a record between two ticks that this peer never saw */
    K11_FRESH(f, 10); C4K11CodeNote(f->codes, 12, 0);
    CHECK(k11_consume_tick(f, 12, false, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_RECORD_GAP && f->ap.fail_record == 11);
    K11_FRESH(f, 10);
    CHECK(k11_consume_tick(f, 10 + (int32_t)C4_RING + 1, false, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_RECORD_GAP);
    /* 10. a tick record swallowed without a simulation tick (0x56330 pops the head blindly) */
    K11_FRESH(f, 10); C4K11CodeNote(f->codes, 11, 0); C4K11CodeNote(f->codes, 12, 0);
    CHECK(k11_consume_tick(f, 12, false, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_TICK_SKIPPED && f->ap.fail_record == 11);
    K11_FRESH(f, 10); C4K11CodeNote(f->codes, 11, 2); C4K11CodeNote(f->codes, 12, 0);
    CHECK(k11_consume_tick(f, 12, false, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_TICK_SKIPPED);
    /* 11. an unknown record code in the stream */
    K11_FRESH(f, 10); C4K11CodeNote(f->codes, 11, 6); C4K11CodeNote(f->codes, 12, 0);
    CHECK(k11_consume_tick(f, 12, false, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_CODE && f->ap.fail_detail == 6);
    /* 12. a command scoped to another map */
    K11_FRESH(f, 10); C4K11TxReset(&ftx); C4K11TxRequestMarker(&ftx, 7); C4K11TxBlock(&ftx, &k_me, 0x01, 11, blk);
    C4K11CodeNote(f->codes, 11, 0); C4K11RingStore(f->ring, 11, blk);
    CHECK(k11_consume_tick(f, 11, true, map) == C4_K11_APPLY_FAILED && f->ap.fail_reason == C4_K11_FAIL_MAP && f->markers == 0);
    /* 13. a block from the other flavor / next protocol on a "proven" session */
    C4K11Caps other = k_me; other.flavor_dev = (uint8_t)!k_me.flavor_dev;
    K11_FRESH(f, 10); C4K11TxReset(&ftx); C4K11TxBlock(&ftx, &other, map, 11, blk);
    C4K11CodeNote(f->codes, 11, 0); C4K11RingStore(f->ring, 11, blk);
    CHECK(k11_consume_tick(f, 11, true, map) == C4_K11_APPLY_FAILED && f->ap.fail_detail == C4_K11_BLK_FLAVOR);
    other = k_me; other.protocol++;
    K11_FRESH(f, 10); C4K11TxReset(&ftx); C4K11TxBlock(&ftx, &other, map, 11, blk);
    C4K11CodeNote(f->codes, 11, 0); C4K11RingStore(f->ring, 11, blk);
    CHECK(k11_consume_tick(f, 11, true, map) == C4_K11_APPLY_FAILED && f->ap.fail_detail == C4_K11_BLK_PROTOCOL);
    /* 14. the 8-bit command sequence wraps cleanly through 255 -> 0 */
    K11_FRESH(f, 10); C4K11TxReset(&ftx);
    for (int i = 0; i < 600; i++) {
        int32_t r = 11 + i;
        C4K11TxRequestMarker(&ftx, (uint64_t)i); C4K11TxBlock(&ftx, &k_me, map, r, blk);
        C4K11CodeNote(f->codes, r, 0); C4K11RingStore(f->ring, r, blk);
        CHECK(k11_consume_tick(f, r, true, map) == C4_K11_APPLY_MARKER);
    }
    CHECK(f->markers == 600 && f->ap.applied == 600 && f->ap.last_seq == (uint8_t)600 && !f->ap.failed);
    /* 15. block mode off then on again (a client lost proof): no command could ride in between */
    K11_FRESH(f, 10); C4K11TxReset(&ftx);
    C4K11TxRequestMarker(&ftx, 1); C4K11TxBlock(&ftx, &k_me, map, 11, blk); C4K11CodeNote(f->codes, 11, 0); C4K11RingStore(f->ring, 11, blk);
    CHECK(k11_consume_tick(f, 11, true, map) == C4_K11_APPLY_MARKER);
    C4K11CodeNote(f->codes, 12, 0); CHECK(k11_consume_tick(f, 12, false, map) == C4_K11_APPLY_NONE);
    C4K11TxBlock(&ftx, &k_me, map, 13, blk); C4K11CodeNote(f->codes, 13, 0); C4K11RingStore(f->ring, 13, blk);
    CHECK(k11_consume_tick(f, 13, true, map) == C4_K11_APPLY_NONE && !f->ap.failed && f->ap.last_seq == 1);
#undef K11_FRESH
    CHECK(C4K11ResultDigest(5, &(C4K11Block){.cmd_seq = 1, .opcode = 1, .payload = 2}) < 64);
    CHECK(C4K11ResultDigest(5, &(C4K11Block){.cmd_seq = 1, .opcode = 1, .payload = 2}) == C4K11ResultDigest(5, &(C4K11Block){.cmd_seq = 1, .opcode = 1, .payload = 2}));
    free(f); free(host); free(cl); free(late);
}

/* Datagram walk: the receiver has no per-message length, so a reader that takes the
   wrong number of bits for one record misparses everything after it. Models three
   records per datagram in both formats, as [id:8][payload] with no pad. */
static unsigned k11_walk(const uint8_t *codes4, int n, bool reader_is_kit11, unsigned total_bits) {
    unsigned pos = 0; int i = 0;
    while (i < n && total_bits - pos >= 8) {
        pos += 8;
        unsigned need = C4_K11_KIT10_TICK_BITS;
        int32_t code; bool has = false;
        if (reader_is_kit11 && C4K11CodeFromWire(codes4[i], &code, &has) && has) need += C4_K11_BLOCK_BITS;
        if (total_bits - pos < need) return ~0u;
        pos += need; i++;
    }
    return pos;
}
static void test_k11_framing_model(void) {
    /* mixed datagram: a resent old-format record between two block-format records */
    const uint8_t mixed[3] = {2, 0, 2};
    unsigned bits = 3 * 8 + 3 * C4_K11_KIT10_TICK_BITS + 2 * C4_K11_BLOCK_BITS;
    CHECK(k11_walk(mixed, 3, true, bits) == bits);
    /* a Kit11 reader walks pure Kit10 datagrams unchanged, events and barriers included */
    const uint8_t kit10[3] = {0, 7, 0xD};
    bits = 3 * 8 + 3 * C4_K11_KIT10_TICK_BITS;
    CHECK(k11_walk(kit10, 3, true, bits) == bits && k11_walk(kit10, 3, false, bits) == bits);
    /* why blocks are sent only after every client is proven: a Kit10 reader loses its place
       on the first block-format record (it stops 128 bits early and reads the block as an id) */
    bits = 3 * 8 + 3 * C4_K11_KIT10_TICK_BITS + 2 * C4_K11_BLOCK_BITS;
    CHECK(k11_walk(mixed, 3, false, bits) != bits);
    /* the superseded remap would have made a Kit11 reader take 128 extra bits on the engine's
       own map-change barrier (code 1): with code 2 as the marker it does not */
    const uint8_t barrier[1] = {1};
    CHECK(k11_walk(barrier, 1, true, 8 + C4_K11_KIT10_TICK_BITS) == 8 + C4_K11_KIT10_TICK_BITS);
    /* budget: three 185-byte messages fit the 1241-byte datagram budget with 686 to spare */
    CHECK(3u * ((C4_K11_TICK_BLOCK_BITS + 8u) / 8u) + 686u == 1241u);
}

/* ---------- 0.6.1: Dev commands (pure protocol, state machines, lockstep model) ---------- */
static void test_dev_slots(void) {
    static uint8_t arr[0x38 + 4 * 0xc20];
    memset(arr, 0, sizeof arr);
    uint16_t stride = 0xc20; int16_t count = 4; int32_t data = 0x38;
    memcpy(arr + 0x22, &stride, 2); memcpy(arr + 0x2e, &count, 2); memcpy(arr + 0x34, &data, 4);
    const uint32_t unit[4] = {0x10001, 0xffffffffu, 0x30003, 0x40004};
    const uint16_t salt[4] = {0xe001, 0xe002, 0, 0xe004};
    for (int i = 0; i < 4; i++) { memcpy(arr + data + i * stride, &salt[i], 2); memcpy(arr + data + i * stride + 0x64, &unit[i], 4); }
    uint32_t h = 0, u = 0;
    CHECK(C4PlayerSlotCount(arr) == 4 && C4PlayerSlotCount(NULL) == 0);
    /* slots are NOT compacted: slot 3 stays slot 3 although slot 1 is dead and slot 2 is free */
    CHECK(C4PlayerSlot(arr, 0, &h, &u) && h == 0xe0010000u && u == 0x10001);
    CHECK(C4PlayerSlot(arr, 1, &h, &u) && h == 0xe0020001u && u == 0xffffffffu); /* dead: slot exists, no unit */
    CHECK(!C4PlayerSlot(arr, 2, &h, &u));                                          /* free slot */
    CHECK(C4PlayerSlot(arr, 3, &h, &u) && h == 0xe0040003u && u == 0x40004);
    CHECK(!C4PlayerSlot(arr, 4, &h, &u) && !C4PlayerSlot(arr, -1, &h, &u));
    stride = 0x70; memcpy(arr + 0x22, &stride, 2);
    CHECK(C4PlayerSlotCount(arr) == 0 && !C4PlayerSlot(arr, 0, &h, &u)); /* not the engine's element size: refuse */
}

static void test_dev_codec(void) {
    const C4K11Caps dev = {C4_PROTOCOL_VERSION, 1, 17}, normal = {C4_PROTOCOL_VERSION, 0, 17};
    /* opcodes and payload */
    CHECK(C4DevOpcodeKnown(C4_DEV_OP_REGROUP) && C4DevOpcodeKnown(C4_DEV_OP_REVERT) && C4DevOpcodeKnown(C4_DEV_OP_SAVE) && C4DevOpcodeKnown(C4_DEV_OP_TELEPORT_FLAG));
    CHECK(!C4DevOpcodeKnown(0) && !C4DevOpcodeKnown(C4_K11_OP_DIAG_MARKER) && !C4DevOpcodeKnown(31) && !C4DevOpcodeKnown(C4_DEV_OP_LAST + 1) && !C4DevOpcodeKnown(63));
    uint64_t p = C4DevPayload(0xDEADBEEFu, 0x01010007u);
    CHECK(C4DevPayloadTick(p) == 0xDEADBEEFu && C4DevPayloadArg(p) == 0x01010007u);
    CHECK(C4_DEV_TICK_TAG(0x1234u) == 0x34 && C4_DEV_TICK_TAG(256u) == 0);
    CHECK(!strcmp(C4DevOpcodeName(C4_DEV_OP_REGROUP), "regroup") && !strcmp(C4DevOpcodeName(7), "none"));

    /* a bound command block round-trips through the wire block, bound to its record */
    C4DevTx tx; C4DevTxReset(&tx);
    C4K11Block cmd, out; uint8_t bytes[C4_K11_BLOCK_BYTES];
    CHECK(C4DevTxRequest(&tx, C4_DEV_OP_REGROUP, 2) == C4_DEV_REQ_OK);
    CHECK(C4DevTxBind(&tx, &dev, 5000, 777, &cmd));
    CHECK(cmd.state == C4_K11_STATE_COMMAND && cmd.cmd_seq == 1 && cmd.opcode == C4_DEV_OP_REGROUP && cmd.target == C4_K11_TARGET_PARTY);
    CHECK(cmd.map_tag == C4_DEV_TICK_TAG(777) && C4DevPayloadTick(cmd.payload) == 777 && C4DevPayloadArg(cmd.payload) == 2);
    C4K11BlockPack(&cmd, 5000, bytes);
    CHECK(C4K11BlockUnpack(bytes, 5000, &dev, &out) == C4_K11_BLK_OK);
    CHECK(out.cmd_seq == 1 && out.opcode == C4_DEV_OP_REGROUP && out.payload == cmd.payload && out.map_tag == cmd.map_tag);
    CHECK(C4K11BlockUnpack(bytes, 5001, &dev, &out) == C4_K11_BLK_CRC);       /* the same bytes on another record */
    /* peers without the capability refuse: a Normal build never decodes a Dev opcode */
    C4K11Block n = cmd; n.flavor_dev = 0; C4K11BlockPack(&n, 5000, bytes);
    CHECK(C4K11BlockUnpack(bytes, 5000, &normal, &out) == C4_K11_BLK_DEV_ONLY);
    C4K11BlockPack(&cmd, 5000, bytes);
    CHECK(C4K11BlockUnpack(bytes, 5000, &normal, &out) == C4_K11_BLK_FLAVOR); /* a Dev host's block on a Normal peer */
    /* undefined Dev opcodes and a non-party target are refused in Dev too */
    n = cmd; n.opcode = C4_DEV_OP_LAST + 1; C4K11BlockPack(&n, 5000, bytes);
    CHECK(C4K11BlockUnpack(bytes, 5000, &dev, &out) == C4_K11_BLK_OPCODE);
    n = cmd; n.target = 0; C4K11BlockPack(&n, 5000, bytes);
    CHECK(C4K11BlockUnpack(bytes, 5000, &dev, &out) == C4_K11_BLK_TARGET);
    /* an EMPTY block may carry the tick tag and the current sequence, nothing else */
    memset(&n, 0, sizeof n); n.protocol = dev.protocol; n.flavor_dev = 1; n.cmd_seq = 9; n.map_tag = 0x7f;
    C4K11BlockPack(&n, 6, bytes);
    CHECK(C4K11BlockUnpack(bytes, 6, &dev, &out) == C4_K11_BLK_OK && out.state == C4_K11_STATE_EMPTY && out.map_tag == 0x7f && out.cmd_seq == 9);
    n.payload = 1; C4K11BlockPack(&n, 6, bytes);
    CHECK(C4K11BlockUnpack(bytes, 6, &dev, &out) == C4_K11_BLK_CANON);

    /* digest: every input matters (so equal digests mean equal record, tick, command, result and RNG) */
    uint8_t d = C4DevDigest(5000, 1, C4_DEV_OP_REGROUP, 777, C4_DEV_RES_OK, 0x12345678u);
    CHECK(d < 64 && d == C4DevDigest(5000, 1, C4_DEV_OP_REGROUP, 777, C4_DEV_RES_OK, 0x12345678u));
    int differ = 0;
    differ += d != C4DevDigest(5001, 1, C4_DEV_OP_REGROUP, 777, C4_DEV_RES_OK, 0x12345678u);
    differ += d != C4DevDigest(5000, 2, C4_DEV_OP_REGROUP, 777, C4_DEV_RES_OK, 0x12345678u);
    differ += d != C4DevDigest(5000, 1, C4_DEV_OP_SAVE, 777, C4_DEV_RES_OK, 0x12345678u);
    differ += d != C4DevDigest(5000, 1, C4_DEV_OP_REGROUP, 778, C4_DEV_RES_OK, 0x12345678u);
    differ += d != C4DevDigest(5000, 1, C4_DEV_OP_REGROUP, 777, C4_DEV_RES_REFUSED | C4_DEV_ADMIT_TICK, 0x12345678u);
    differ += d != C4DevDigest(5000, 1, C4_DEV_OP_REGROUP, 777, C4_DEV_RES_OK, 0x12345679u);
    CHECK(differ >= 5); /* 6-bit digest: at most one accidental collision tolerated in six variations */
    CHECK(!strcmp(C4DevResultText(C4_DEV_RES_OK), "ok") && strstr(C4DevResultText(C4_DEV_RES_REFUSED | C4_DEV_ADMIT_TICK), "another tick") != NULL);
}

static void test_dev_tx(void) {
    const C4K11Caps dev = {C4_PROTOCOL_VERSION, 1, 17};
    const bool live3[C4_MAX_PLAYERS] = {false, true, true, true}, live1[C4_MAX_PLAYERS] = {false, true, false, false};
    const bool none[C4_MAX_PLAYERS] = {false, false, false, false};
    C4DevTx tx; C4K11Block cmd;
    C4DevTxReset(&tx);
    /* request/busy/unknown */
    CHECK(C4DevTxRequest(&tx, C4_K11_OP_DIAG_MARKER, 0) == C4_DEV_REQ_OPCODE && tx.state == C4_DEV_TX_IDLE);
    CHECK(C4DevTxRequest(&tx, C4_DEV_OP_SAVE, 0) == C4_DEV_REQ_OK && tx.state == C4_DEV_TX_QUEUED);
    CHECK(C4DevTxRequest(&tx, C4_DEV_OP_REVERT, 0) == C4_DEV_REQ_BUSY && tx.opcode == C4_DEV_OP_SAVE); /* one at a time */
    /* bind, then the record is not created: unbind gives the sequence back */
    CHECK(C4DevTxBind(&tx, &dev, 100, 60, &cmd) && tx.seq == 1 && tx.state == C4_DEV_TX_BOUND);
    CHECK(!C4DevTxBind(&tx, &dev, 101, 61, &cmd)); /* never bound twice */
    C4DevTxUnbind(&tx);
    CHECK(tx.seq == 0 && tx.state == C4_DEV_TX_QUEUED);
    CHECK(C4DevTxBind(&tx, &dev, 101, 61, &cmd) && cmd.cmd_seq == 1 && tx.record == 101 && tx.tick == 61);
    C4DevTxApplied(&tx, C4_DEV_RES_OK, 0x21, live3);
    CHECK(tx.state == C4_DEV_TX_WAIT && tx.ack[1] == C4_DEV_ACK_WAIT && tx.ack[2] == C4_DEV_ACK_WAIT && tx.ack[3] == C4_DEV_ACK_WAIT && tx.issued == 1);
    CHECK(C4DevTxRequest(&tx, C4_DEV_OP_REVERT, 0) == C4_DEV_REQ_BUSY); /* no new command before the acks */
    /* acks: digest alone (stale) is ignored; the sequence echo must come first */
    C4DevTxAckFrame(&tx, 1, 7, 0x21);   /* chunk 3 before chunk 2 */
    CHECK(tx.ack[1] == C4_DEV_ACK_WAIT);
    C4DevTxAckFrame(&tx, 1, 10, 0);     /* chunk 2: still the previous sequence */
    C4DevTxAckFrame(&tx, 1, 11, 0x21);
    CHECK(tx.ack[1] == C4_DEV_ACK_WAIT);
    C4DevTxAckFrame(&tx, 1, 14, 1);     /* chunk 2: sequence 1 */
    C4DevTxAckFrame(&tx, 1, 15, 0x21);  /* chunk 3: the same digest as the host */
    CHECK(tx.ack[1] == C4_DEV_ACK_OK);
    C4DevTxAckFrame(&tx, 2, 2, 1); C4DevTxAckFrame(&tx, 2, 3, 0x22); /* another result on P3 */
    CHECK(tx.ack[2] == C4_DEV_ACK_MISMATCH);
    C4DevTxAckFrame(&tx, 2, 6, 1); C4DevTxAckFrame(&tx, 2, 7, 0x21); /* a decided ack never changes */
    CHECK(tx.ack[2] == C4_DEV_ACK_MISMATCH);
    C4DevTxAckFrame(&tx, 0, 2, 1); C4DevTxAckFrame(&tx, 4, 2, 1); C4DevTxAckFrame(&tx, -1, 2, 1); /* out of range: ignored */
    /* client 3 never answers: timeout, then the host may issue again */
    for (unsigned i = 0; i < C4_DEV_ACK_TIMEOUT_TICKS; i++) C4DevTxTick(&tx, live3);
    CHECK(tx.state == C4_DEV_TX_WAIT && tx.ack[3] == C4_DEV_ACK_WAIT);
    C4DevTxTick(&tx, live3);
    CHECK(tx.state == C4_DEV_TX_IDLE && tx.ack[3] == C4_DEV_ACK_TIMEOUT && tx.ack[1] == C4_DEV_ACK_OK && tx.ack[2] == C4_DEV_ACK_MISMATCH);
    /* next command: sequence 2; a dropped client is settled at once */
    CHECK(C4DevTxRequest(&tx, C4_DEV_OP_REVERT, 0) == C4_DEV_REQ_OK && tx.ack[1] == C4_DEV_ACK_NONE);
    CHECK(C4DevTxBind(&tx, &dev, 300, 200, &cmd) && cmd.cmd_seq == 2);
    C4DevTxApplied(&tx, C4_DEV_RES_OK, 5, live3);
    C4DevTxAckFrame(&tx, 1, 2, 2); C4DevTxAckFrame(&tx, 1, 3, 5);
    C4DevTxAckFrame(&tx, 2, 2, 2); C4DevTxAckFrame(&tx, 2, 3, 5);
    C4DevTxTick(&tx, live1); /* client 3 was dropped by the host meanwhile */
    CHECK(tx.state == C4_DEV_TX_IDLE && tx.ack[1] == C4_DEV_ACK_OK && tx.ack[2] == C4_DEV_ACK_OK && tx.ack[3] == C4_DEV_ACK_TIMEOUT);
    /* a queued command that cannot be bound (load, unproven client) is dropped, never sent late */
    CHECK(C4DevTxRequest(&tx, C4_DEV_OP_SAVE, 0) == C4_DEV_REQ_OK);
    for (unsigned i = 0; i < C4_DEV_QUEUE_TIMEOUT_TICKS; i++) C4DevTxTick(&tx, live3);
    CHECK(tx.state == C4_DEV_TX_QUEUED);
    C4DevTxTick(&tx, live3);
    CHECK(tx.state == C4_DEV_TX_IDLE && tx.dropped == 1 && tx.seq == 2 && !C4DevTxBind(&tx, &dev, 400, 300, &cmd));
    /* host alone: applied, nothing to wait for */
    CHECK(C4DevTxRequest(&tx, C4_DEV_OP_SAVE, 0) == C4_DEV_REQ_OK && C4DevTxBind(&tx, &dev, 401, 301, &cmd) && cmd.cmd_seq == 3);
    C4DevTxApplied(&tx, C4_DEV_RES_OK, 1, none);
    CHECK(tx.state == C4_DEV_TX_IDLE);
    /* sequence wraps at 8 bits; the 6-bit echo still tells the newest from the one before */
    tx.seq = 255;
    CHECK(C4DevTxRequest(&tx, C4_DEV_OP_SAVE, 0) == C4_DEV_REQ_OK && C4DevTxBind(&tx, &dev, 500, 400, &cmd) && cmd.cmd_seq == 0);
    C4DevTxApplied(&tx, C4_DEV_RES_OK, 9, live1);
    C4DevTxAckFrame(&tx, 1, 2, 63); C4DevTxAckFrame(&tx, 1, 3, 9); /* echo of 255: the previous command */
    CHECK(tx.ack[1] == C4_DEV_ACK_WAIT);
    C4DevTxAckFrame(&tx, 1, 6, 0); C4DevTxAckFrame(&tx, 1, 7, 9);
    CHECK(tx.ack[1] == C4_DEV_ACK_OK);
}

static void test_dev_rx(void) {
    const C4K11Caps dev = {C4_PROTOCOL_VERSION, 1, 17};
    C4DevTx tx; C4DevRx rx; C4K11Block c1, c2, got;
    C4DevTxReset(&tx); C4DevRxReset(&rx);
    C4DevTxRequest(&tx, C4_DEV_OP_REGROUP, 0); C4DevTxBind(&tx, &dev, 1000, 500, &c1);
    /* retained at decode; an identical resend is fine; a different command for the record latches */
    CHECK(C4DevRxStore(&rx, 1000, &c1) == 0 && C4DevRxStore(&rx, 1000, &c1) == 1 && !rx.failed);
    CHECK(!C4DevRxTake(&rx, 999, &got) && !C4DevRxTake(&rx, 1001, &got)); /* only the record that carries it */
    CHECK(C4DevRxTake(&rx, 1000, &got) && got.payload == c1.payload && !C4DevRxTake(&rx, 1000, &got)); /* exactly once */
    CHECK(C4DevRxAdmit(&rx, &got, 500, true) == C4_DEV_ADMIT_APPLY);
    uint8_t d = C4DevRxResult(&rx, &got, 1000, C4_DEV_RES_OK, 42);
    CHECK(rx.last_seq == 1 && rx.ack_seq == 1 && rx.ack_digest == d && rx.applied == 1);
    CHECK(d == C4DevDigest(1000, 1, C4_DEV_OP_REGROUP, 500, C4_DEV_RES_OK, 42)); /* what the host computes */

    /* refusals: each one latches, applies nothing, and reports a digest the host cannot match */
    C4DevTx t2 = tx; t2.state = C4_DEV_TX_IDLE;
    C4DevTxRequest(&t2, C4_DEV_OP_SAVE, 0); C4DevTxBind(&t2, &dev, 1100, 600, &c2); /* seq 2 */
    C4DevRx r = rx;
    CHECK(C4DevRxAdmit(&r, &c2, 601, true) == C4_DEV_ADMIT_TICK && r.failed && r.fail_reason == C4_DEV_ADMIT_TICK); /* consumed one tick late */
    uint8_t dr = C4DevRxResult(&r, &c2, 1100, (uint8_t)(C4_DEV_RES_REFUSED | C4_DEV_ADMIT_TICK), 42);
    CHECK(r.refused == 1 && r.applied == 1 && r.ack_seq == 2 && dr != C4DevDigest(1100, 2, C4_DEV_OP_SAVE, 600, C4_DEV_RES_OK, 42));
    C4K11Block c3 = c2; c3.cmd_seq = 3;
    CHECK(C4DevRxAdmit(&r, &c3, 600, true) == C4_DEV_ADMIT_FAILED); /* latched: nothing applies afterwards */
    r = rx; CHECK(C4DevRxAdmit(&r, &c2, 599, true) == C4_DEV_ADMIT_TICK);  /* one tick early (the 2026-11-17 VM shift) */
    r = rx; CHECK(C4DevRxAdmit(&r, &c2, 600, false) == C4_DEV_ADMIT_PHASE && r.failed);
    r = rx; CHECK(C4DevRxAdmit(&r, &c3, 600, true) == C4_DEV_ADMIT_SEQ && r.failed);  /* gap */
    r = rx; CHECK(C4DevRxAdmit(&r, &c1, 500, true) == C4_DEV_ADMIT_SEQ);              /* replay */
    r = rx; c3 = c2; c3.opcode = C4_K11_OP_DIAG_MARKER; CHECK(C4DevRxAdmit(&r, &c3, 600, true) == C4_DEV_ADMIT_OPCODE);
    r = rx; c3 = c2; c3.map_tag ^= 1; CHECK(C4DevRxAdmit(&r, &c3, 600, true) == C4_DEV_ADMIT_TICK);
    r = rx; CHECK(C4DevRxAdmit(&r, &c2, 600, true) == C4_DEV_ADMIT_APPLY && !r.failed);
    /* a late resend of the command this PC already consumed is not retained again (it would never be taken) */
    r = rx; CHECK(C4DevRxStore(&r, 1000, &c1) == 1 && !C4DevRxTake(&r, 1000, &got) && !r.failed);
    /* conflicting command for one record, and a full table */
    r = rx; c3 = c2; c3.payload ^= 1;
    CHECK(C4DevRxStore(&r, 1100, &c2) == 0 && C4DevRxStore(&r, 1100, &c3) == -1 && r.failed && r.fail_reason == C4_DEV_ADMIT_STORE);
    r = rx;
    for (int i = 0; i < C4_DEV_RX_SLOTS; i++) { c3 = c2; c3.cmd_seq = (uint8_t)(2 + i); CHECK(C4DevRxStore(&r, 2000 + i, &c3) == 0); }
    CHECK(C4DevRxStore(&r, 3000, &c2) == -1 && r.failed);
}

static void test_dev_gate(void) {
    CHECK(C4DevGate(true, true, true, false, true, true, false, C4_DEV_TX_IDLE) == C4_DEV_GATE_OK);
    CHECK(C4DevGate(false, true, true, false, true, true, false, C4_DEV_TX_IDLE) == C4_DEV_GATE_FLAVOR);   /* Normal: never */
    CHECK(C4DevGate(true, false, true, false, true, true, false, C4_DEV_TX_IDLE) == C4_DEV_GATE_TRANSPORT);
    CHECK(C4DevGate(true, true, false, false, true, true, false, C4_DEV_TX_IDLE) == C4_DEV_GATE_AUTHORITY);
    CHECK(C4DevGate(true, true, false, true, true, true, false, C4_DEV_TX_IDLE) == C4_DEV_GATE_LOADING);
    CHECK(C4DevGate(true, true, true, false, false, false, false, C4_DEV_TX_IDLE) == C4_DEV_GATE_NO_CLIENT);
    CHECK(C4DevGate(true, true, true, false, true, false, false, C4_DEV_TX_IDLE) == C4_DEV_GATE_UNPROVEN);
    CHECK(C4DevGate(true, true, true, false, true, true, true, C4_DEV_TX_IDLE) == C4_DEV_GATE_FAILED);
    CHECK(C4DevGate(true, true, true, false, true, true, false, C4_DEV_TX_QUEUED) == C4_DEV_GATE_BUSY);
    CHECK(C4DevGate(true, true, true, false, true, true, false, C4_DEV_TX_WAIT) == C4_DEV_GATE_BUSY);
    for (int g = 0; g <= C4_DEV_GATE_IDLE; g++) CHECK(C4DevGateText(g)[0] != 0);
    CHECK(!strcmp(C4DevGateText(C4_DEV_GATE_OK), "ready"));
}

/* Lockstep model: one host and three clients share a record stream. Each node has
   its own game tick and "world" (a counter the command changes). The host binds a
   command to the record of tick T; a client applies it in the tick that consumes
   that record. Records are delivered out of order and twice; an event record sits
   between two ticks; one client runs one record out of phase (the VM fault). */
typedef struct { uint32_t tick; int32_t world; int applied_at; C4DevRx rx; C4K11Slot ring[64]; int32_t queue[64]; int qn; int shift; } DevNode;
static void dev_node_receive(DevNode *n, int32_t rec, const uint8_t bytes[C4_K11_BLOCK_BYTES], const C4K11Caps *caps) {
    C4K11Block b;
    if (C4K11BlockUnpack(bytes, rec, caps, &b) != C4_K11_BLK_OK) return;
    C4K11Slot *s = &n->ring[rec & 63];
    if (s->used && s->record == rec) return; /* duplicate */
    s->used = 1; s->record = rec; memcpy(s->block, bytes, C4_K11_BLOCK_BYTES);
    if (b.state == C4_K11_STATE_COMMAND) C4DevRxStore(&n->rx, rec, &b);
}
static void dev_node_tick(DevNode *n, int32_t rec, const C4K11Caps *caps, bool *phase_ok) {
    C4K11Block b, cmd;
    C4K11Slot *s = &n->ring[rec & 63];
    if (s->used && s->record == rec && C4K11BlockUnpack(s->block, rec, caps, &b) == C4_K11_BLK_OK && b.map_tag != C4_DEV_TICK_TAG(n->tick)) *phase_ok = false;
    if (C4DevRxTake(&n->rx, rec, &cmd)) {
        int admit = C4DevRxAdmit(&n->rx, &cmd, n->tick, *phase_ok);
        if (admit == C4_DEV_ADMIT_APPLY) { n->world += (int32_t)C4DevPayloadArg(cmd.payload); n->applied_at = (int)n->tick; }
        C4DevRxResult(&n->rx, &cmd, rec, admit == C4_DEV_ADMIT_APPLY ? C4_DEV_RES_OK : (uint8_t)(C4_DEV_RES_REFUSED | admit), (uint32_t)n->world);
    }
    n->tick++;
}
static void test_dev_lockstep_model(void) {
    const C4K11Caps dev = {C4_PROTOCOL_VERSION, 1, 17};
    const bool live[C4_MAX_PLAYERS] = {false, true, true, true};
    enum { TICKS = 40, CMD_TICK = 17, EVENT_AFTER_TICK = 9 };
    static DevNode node[4];
    memset(node, 0, sizeof node);
    for (int i = 0; i < 4; i++) { C4DevRxReset(&node[i].rx); node[i].applied_at = -1; }
    node[3].shift = 1; /* client 3 consumed one extra record at the level load: every record one tick early */
    C4DevTx tx; C4DevTxReset(&tx);
    static uint8_t wire[64][C4_K11_BLOCK_BYTES]; static int32_t rec_of_tick[64]; static uint8_t is_tick[64];
    int32_t rec = 100; int host_applied_tick = -1; uint8_t host_digest = 0;
    /* host: one record per tick, an event record (no block) after tick 9 */
    for (uint32_t t = 0; t < TICKS; t++) {
        C4K11Block b; memset(&b, 0, sizeof b);
        b.protocol = dev.protocol; b.flavor_dev = 1; b.map_tag = C4_DEV_TICK_TAG(t);
        if (t == CMD_TICK - 2) CHECK(C4DevTxRequest(&tx, C4_DEV_OP_REGROUP, 5) == C4_DEV_REQ_OK);
        bool bound = t == CMD_TICK && C4DevTxBind(&tx, &dev, rec, t, &b);
        b.cmd_seq = tx.seq;
        C4K11BlockPack(&b, rec, wire[rec - 100]); rec_of_tick[t] = rec; is_tick[rec - 100] = 1;
        if (bound) { /* the host applies in the tick that creates the record */
            node[0].world += 5; host_applied_tick = (int)t;
            host_digest = C4DevDigest(rec, b.cmd_seq, b.opcode, t, C4_DEV_RES_OK, (uint32_t)node[0].world);
            C4DevTxApplied(&tx, C4_DEV_RES_OK, host_digest, live);
        }
        rec++;
        if (t == EVENT_AFTER_TICK) rec++; /* an event/barrier record: takes a number, carries nothing, no tick */
    }
    CHECK(host_applied_tick == CMD_TICK && tx.state == C4_DEV_TX_WAIT);
    /* delivery: reversed pairs and every record twice */
    for (int c = 1; c < 4; c++)
        for (int pass = 0; pass < 2; pass++)
            for (int32_t r = rec - 1; r >= 100; r--) if (is_tick[r - 100]) dev_node_receive(&node[c], r, wire[r - 100], &dev);
    /* consumption: clients 1 and 2 in phase, client 3 one record ahead of its tick */
    for (int c = 1; c < 4; c++) {
        bool phase_ok = true;
        for (uint32_t t = 0; t + (uint32_t)node[c].shift < TICKS; t++) dev_node_tick(&node[c], rec_of_tick[t + (uint32_t)node[c].shift], &dev, &phase_ok);
        if (c < 3) CHECK(phase_ok); else CHECK(!phase_ok);
    }
    /* COUNTEREXAMPLE, not a release success: the shifted PC refused after the
       other three changed. This violates all-peer atomicity, so production
       refuses all COMMAND blocks and never binds them. */
    CHECK(node[1].applied_at == CMD_TICK && node[2].applied_at == CMD_TICK && node[1].world == node[0].world && node[2].world == node[0].world);
    CHECK(node[3].applied_at == -1 && node[3].world == 0 && node[3].rx.failed && node[3].rx.refused == 1);
    CHECK(node[0].world != node[3].world);
    CHECK(node[1].rx.ack_digest == host_digest && node[2].rx.ack_digest == host_digest && node[3].rx.ack_digest != host_digest);
    /* the host's status line: OK, OK, MISMATCH */
    for (int c = 1; c < 4; c++) { C4DevTxAckFrame(&tx, c, 2, node[c].rx.ack_seq); C4DevTxAckFrame(&tx, c, 3, node[c].rx.ack_digest); }
    C4DevTxTick(&tx, live);
    CHECK(tx.state == C4_DEV_TX_IDLE && tx.ack[1] == C4_DEV_ACK_OK && tx.ack[2] == C4_DEV_ACK_OK && tx.ack[3] == C4_DEV_ACK_MISMATCH);
    printf("candidate counterexample: post-apply ACK detects divergence too late; production COMMAND disabled\n");
}

static void test_dev_commands(void) {
    test_dev_slots(); test_dev_codec(); test_dev_tx(); test_dev_rx(); test_dev_gate(); test_dev_lockstep_model();
}

int main(int argc, char **argv) {
    test_conversion(); test_acks(); test_seq(); test_ring(); test_mask();
    test_follower_seat(); test_followers(); test_player_units(); test_respawn_and_load_hold(); test_lethal_garbage();
    test_auth_snapshot(); test_menu_state(); test_menu_refusals(); test_menu_input();
    test_k11_codes(); test_k11_frames(); test_k11_block(); test_k11_apply(); test_k11_framing_model();
    test_dev_commands();
    test_lethal_maps(argc > 1 ? argv[1] : "build/ce-coop4/fixtures");
    if (failures) { printf("%d failure(s)\n", failures); return 1; }
    printf("PASS ce_coop4 logic\n");
    return 0;
}
