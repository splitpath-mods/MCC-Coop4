/* Exercises the real hook code (src/ce_coop4.c) two ways:
   1. against a fake CE image (zeroed memory with synthetic session/channel
      tables) to simulate a 4-player host and a client;
   2. against the real four-player-chain halo1.dll mapped without running it
      (DONT_RESOLVE_DLL_REFERENCES): hook/patch byte checks, MinHook trampoline
      creation at every target, and a tick record round trip through the
      engine's own serializer/deserializer including the two extra actions. */
#define C4_TEST 1
#include "../src/ce_coop4.c"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

/* Calls a function with a forged return address, as the engine's script natives call the
   hooked follower functions: the five arguments land in rcx..r9/[rsp+0x28] and the return
   address slot holds `fake_ret`, so the detour's __builtin_return_address(0) reads it.
   The detour's own ret lands on fake_ret, which the caller arranges to be a 5-byte
   "add rsp,0x28; ret" pad that restores this frame and returns to the test. */
__attribute__((naked)) static void c4_call_detour(void *fn, uint64_t a, uint64_t b, uint64_t c, uint64_t fake_ret) {
    __asm__ volatile(
        "sub $0x28, %rsp\n\t"
        "mov %rcx, %r10\n\t"
        "mov %rdx, %rcx\n\t"
        "mov %r8, %rdx\n\t"
        "mov %r9, %r8\n\t"
        "mov 0x50(%rsp), %rax\n\t"
        "push %rax\n\t"
        "jmp *%r10\n\t"
    );
}
static uint64_t nop_volume_object(uint64_t v, uint64_t o) { (void)v; (void)o; return 0; }
static void nop_teleport_flag(uint64_t o, uint64_t f, uint64_t p) { (void)o; (void)f; (void)p; }
static void nop_add_equipment(uint64_t u, uint64_t pr, uint64_t rs) { (void)u; (void)pr; (void)rs; }

/* ---------- fake engine pieces ---------- */
static uint8_t *g_coop_obj;
static uint8_t g_seen_payload[C4_INPUT_BYTES];
static int g_handler_calls;
static void fake_handler(void *self, int32_t src, int32_t msg, int32_t r9, void *wrap, void *a6, void *a7, uint64_t a8) {
    (void)src; (void)msg; (void)r9; (void)a6; (void)a7; (void)a8;
    uint8_t *pl = payload_of(wrap);
    CHECK(pl != NULL);
    if (!pl) return;
    memcpy(g_seen_payload, pl, C4_INPUT_BYTES);
    int32_t seq; memcpy(&seq, pl + C4_PKT_SEQ, 4);
    if (*(int32_t *)((uint8_t *)self + 0x60) < seq) *(int32_t *)((uint8_t *)self + 0x60) = seq;
    g_handler_calls++;
}
static int g_send_dest[8], g_send_calls;
static int32_t g_send_time_at_call[8];
static uint64_t fake_hostsend(void) {
    if (AT(uint8_t, RVA_SENT_FLAG)) return 0;
    AT(uint8_t, RVA_SENT_FLAG) = 1;
    uint8_t *recs = AT(uint8_t *, RVA_OUTQ_PTR);
    g_send_time_at_call[g_send_calls] = *(int32_t *)(recs + REC_SENT_MS);
    g_send_dest[g_send_calls++] = AT(int32_t, RVA_DEST);
    for (int i = 0; i < 3; i++) *(int32_t *)(recs + i * REC_STRIDE + REC_SENT_MS) = 999; /* stock marks sent */
    return 1;
}
static void fake_record(uint8_t *a) { (void)a; }
static void fake_inject(uint8_t *a, uint32_t *m) { (void)a; *m |= 2; }
static uint64_t fake_dequeue(void *out) { (void)out; return 1; }
static void fake_load(void *a, void *b, int32_t c, uint8_t d, uint8_t e) { (void)a; (void)b; (void)c; (void)d; (void)e; }

/* A message wrapper as the engine builds it: {payload, object}. The getter models the
   stock one (0x577B0 `mov rax,[rdx]`): the payload comes from the SECOND argument, the
   wrapper; the object holds nothing useful. A caller that passes only the object (mod
   0.1.0-0.5.2) hands it a stray RDX: counted in g_getter_bad instead of dereferenced. */
typedef struct { void **vt; uint64_t not_the_payload; } FakeObj;
static void *g_live_wrap; static int g_getter_calls, g_getter_bad;
static void *fake_obj_get(void *self, void *wrapper) {
    g_getter_calls++;
    if (wrapper != g_live_wrap || self != *(void **)((uint8_t *)wrapper + 8)) { g_getter_bad++; return NULL; }
    return *(void **)wrapper;
}
static void *g_obj_vt[8];
static void make_wrapper(uint8_t wrap[16], FakeObj *obj, uint8_t *payload) {
    g_obj_vt[6] = (void *)fake_obj_get; g_obj_vt[7] = (void *)fake_obj_get;
    obj->vt = g_obj_vt; obj->not_the_payload = 0xdeadbeefdeadbeefull;
    *(void **)wrap = payload;
    *(void **)(wrap + 8) = obj;
    g_live_wrap = wrap;
}

static uint8_t *g_peer, *g_channels, *g_outer;
static void make_session(int local_channel, const int logical_of_channel[4], int master_channel) {
    memset(g_peer, 0, 0x400); memset(g_channels, 0, 4 * CHANNEL_STRIDE);
    *(uint8_t **)(g_outer + 0x30) = g_peer;
    *(int32_t *)(g_peer + 0x30) = local_channel;
    *(int32_t *)(g_peer + 0x34) = master_channel;
    *(uint8_t **)(g_peer + 0x48) = g_channels;
    for (int l = 0; l < 32; l++) *(int32_t *)(g_peer + 0x58 + 4 * l) = -1;
    for (int ch = 0; ch < 4; ch++) {
        *(uint32_t *)(g_channels + ch * CHANNEL_STRIDE) = 0xc7; /* bit1: connected */
        *(int32_t *)(g_channels + ch * CHANNEL_STRIDE + 8) = logical_of_channel[ch];
        *(int32_t *)(g_peer + 0x58 + 4 * logical_of_channel[ch]) = ch;
    }
    AT(uint8_t *, RVA_SESSION_PTR) = g_outer;
}
static void make_packet(uint8_t pkt[C4_INPUT_BYTES], int32_t seq, int32_t last, uint64_t mask, uint8_t action_fill) {
    memset(pkt, 0, C4_INPUT_BYTES);
    memset(pkt, action_fill, C4_ACTION_BYTES);
    pkt[0x19] = 0; pkt[0x1e] = 0; pkt[0x1f] = 0;
    memcpy(pkt + C4_PKT_SEQ, &seq, 4);
    int32_t received = last;
    memcpy(pkt + C4_PKT_RECEIVED, &received, 4);
    memcpy(pkt + C4_PKT_LAST_TICK, &last, 4);
    memcpy(pkt + C4_PKT_ACK_MASK, &mask, 8);
}

static void test_host(void) {
    const int logical[4] = {0, 1, 2, 3};
    make_session(0, logical, 0);
    AT(int32_t, RVA_ROLE) = 0; AT(int32_t, RVA_DEST) = 1; AT(int16_t, RVA_COUNT) = 4;
    AT(int32_t, RVA_MSG_INPUT) = 11; AT(int32_t, RVA_MSG_META) = 13;
    o_handler = fake_handler; o_hostsend = fake_hostsend; o_record = fake_record; o_inject = fake_inject; o_loadcoop = fake_load;
    g_active = 1;

    uint8_t p1[C4_INPUT_BYTES], p2[C4_INPUT_BYTES], p3[C4_INPUT_BYTES], w[16]; FakeObj obj;
    /* only client 2 has spoken: nothing may be acknowledged yet */
    make_packet(p2, 1, 5, 0, 0x22); make_wrapper(w, &obj, p2);
    hk_handler(g_coop_obj, 2, 11, 0, w, NULL, NULL, 0);
    int32_t last; memcpy(&last, g_seen_payload + C4_PKT_LAST_TICK, 4);
    CHECK(g_handler_calls == 1 && last == -1);

    make_packet(p1, 7, 10, 0x0, 0x11); make_wrapper(w, &obj, p1);
    hk_handler(g_coop_obj, 1, 11, 0, w, NULL, NULL, 0);
    make_packet(p2, 2, 8, 0x6, 0x22); make_wrapper(w, &obj, p2);   /* holds 10, 11 */
    hk_handler(g_coop_obj, 2, 11, 0, w, NULL, NULL, 0);
    make_packet(p3, 3, 9, 0x3, 0x33); make_wrapper(w, &obj, p3);   /* holds 10, 11 */
    hk_handler(g_coop_obj, 3, 11, 0, w, NULL, NULL, 0);
    uint64_t mask; int32_t seq, received;
    memcpy(&last, g_seen_payload + C4_PKT_LAST_TICK, 4);
    memcpy(&mask, g_seen_payload + C4_PKT_ACK_MASK, 8);
    memcpy(&seq, g_seen_payload + C4_PKT_SEQ, 4);
    memcpy(&received, g_seen_payload + C4_PKT_RECEIVED, 4);
    CHECK(last == 8);                        /* slowest client */
    CHECK((mask & 1) == 0);                  /* tick 9: client 2 lacks it */
    CHECK((mask >> 1) & 1);                  /* tick 10: all three */
    CHECK(((mask >> 2) & 1) == 0);           /* tick 11: client 1 lacks it */
    CHECK(received == 8);
    CHECK(seq == *(int32_t *)(g_coop_obj + 0x60)); /* accepted by stock seq rule */
    CHECK(g_seen_payload[0] == 0x11);        /* slot-1 action stays client 1's */

    /* stale packet from client 3 is ignored but still triggers a synthetic */
    make_packet(p3, 2, 1, 0, 0x99); make_wrapper(w, &obj, p3);
    hk_handler(g_coop_obj, 3, 11, 0, w, NULL, NULL, 0);
    memcpy(&last, g_seen_payload + C4_PKT_LAST_TICK, 4);
    CHECK(last == 8);

    /* host injects players 2/3 */
    uint8_t actions[4][C4_ACTION_BYTES]; uint32_t m = 1;
    memset(actions, 0, sizeof actions);
    hk_inject(&actions[0][0], &m);
    CHECK(m == 0xf);
    CHECK(actions[2][0] == 0x22 && actions[3][0] == 0x33 && actions[2][0x18] == 0);

    /* host records players 2/3 into the extension ring */
    AT(int32_t, RVA_NEXT_TICK) = 77;
    actions[2][0x19] = 0xff;
    hk_record(&actions[0][0]);
    uint8_t ext[2][C4_ACTION_BYTES];
    CHECK(C4RingGet(g_host_ring, 77, ext));
    CHECK(ext[0][0] == 0x22 && ext[0][0x18] == 0xff && ext[0][0x19] == 0xff && ext[1][0] == 0x33);

    /* stock sender runs once per client with identical record selection */
    static uint8_t recs[5 * REC_STRIDE];
    for (int i = 0; i < 5; i++) *(int32_t *)(recs + i * REC_STRIDE + REC_SENT_MS) = 100 + i;
    AT(uint8_t *, RVA_OUTQ_PTR) = recs; AT(int32_t, RVA_OUTQ_COUNT) = 5; AT(uint8_t, RVA_SENT_FLAG) = 0;
    g_send_calls = 0;
    CHECK(hk_hostsend() == 1);
    CHECK(g_send_calls == 3 && g_send_dest[0] == 1 && g_send_dest[1] == 2 && g_send_dest[2] == 3);
    CHECK(g_send_time_at_call[0] == 100 && g_send_time_at_call[1] == 100 && g_send_time_at_call[2] == 100);
    CHECK(AT(int32_t, RVA_DEST) == 1);
    CHECK(hk_hostsend() == 0 || g_send_calls == 3); /* flag already set this frame */

    /* metadata from client 3 lands on player 3 */
    uint8_t meta[15]; memset(meta, 0x5a, sizeof meta); make_wrapper(w, &obj, meta);
    hk_handler(g_coop_obj, 3, 13, 0, w, NULL, NULL, 0);
    static uint8_t pdata[0x40 + 4 * 0xc20];
    memset(pdata, 0, sizeof pdata);
    *(int16_t *)(pdata + 0x20) = 4; *(int32_t *)(pdata + 0x34) = 0x40;
    *(int16_t *)(pdata + 0x40 + 3 * 0xc20) = 0x1234;
    AT(uint8_t *, RVA_PLAYER_DATA) = pdata;
    apply_metadata(0);
    CHECK(pdata[0x40 + 3 * 0xc20 + 0xae] == 0x5a && pdata[0x40 + 3 * 0xc20 + 0xae + 14] == 0x5a);
    CHECK(!g_meta_pending[3]);
}

static uint64_t fake_load_reset(void *a, void *b, void *c, void *d) { (void)a; (void)b; (void)c; (void)d; AT(uint8_t, RVA_LOAD_LATCH) = 1; return 0; }
static void test_client(void) {
    /* channel 0 = me (logical 2), channel 1 = host (logical 0) */
    const int logical[4] = {2, 0, 1, 3};
    make_session(0, logical, 1);
    AT(int32_t, RVA_ROLE) = 1; /* stock setne result */
    hk_loadcoop(NULL, NULL, 0, 0, 1);
    CHECK(AT(int32_t, RVA_ROLE) == 2);

    uint8_t ext[2][C4_ACTION_BYTES];
    memset(ext[0], 0x44, sizeof ext[0]); memset(ext[1], 0x55, sizeof ext[1]);
    ext[0][0x18] = 0xfe; ext[0][0x19] = 0xff;
    C4RingPut(g_client_ring, 40, ext);
    static uint8_t q[REC_STRIDE];
    *(int32_t *)(q + REC_TICK) = 40;
    AT(uint8_t *, RVA_APPLYQ_PTR) = q; AT(int32_t, RVA_APPLYQ_COUNT) = 1;
    o_dequeue = fake_dequeue;
    uint8_t out[0x60];
    hk_dequeue(out);
    uint8_t actions[4][C4_ACTION_BYTES]; uint32_t m = 3;
    memset(actions, 0, sizeof actions);
    hk_inject(&actions[0][0], &m);
    CHECK(m == 0xf);
    CHECK(actions[2][0] == 0x44 && actions[2][0x19] == 0xfe && actions[2][0x18] == 0 && actions[3][0] == 0x55);
    CHECK(g_stat_ext_hit == 1 && g_stat_ext_miss == 0);
    /* no dequeue this frame: players 2/3 untouched */
    memset(actions, 0, sizeof actions); m = 3;
    hk_inject(&actions[0][0], &m);
    CHECK(m == 3 && actions[2][0] == 0);

    /* 0.7.3 load hold (2026-12-14): the latch flips at old-world tick 19728; the next
       level's first record must stay queued until this client's own LoadLevelCoop */
    static uint8_t hold_time[0x10];
    ResetFn saved_reset = o_load_reset; o_load_reset = fake_load_reset;
    AT(uint8_t *, RVA_GAME_TIME) = hold_time; *(int32_t *)(hold_time + 0xc) = 19728;
    AT(uint8_t, RVA_LOAD_LATCH) = 0;
    hk_load_reset(NULL, NULL, NULL, NULL);
    CHECK(g_load_hold && g_load_hold_tick == 19728);
    *(int32_t *)(q + REC_TICK) = 20398; AT(int32_t, RVA_APPLYQ_COUNT) = 1;
    g_have_deq = false;
    CHECK(hk_dequeue(out) == 0 && !g_have_deq);      /* old world: held */
    *(int32_t *)(hold_time + 0xc) = 19729;
    CHECK(hk_dequeue(out) == 0 && g_load_hold_blocked == 2);
    hk_loadcoop(NULL, NULL, 0, 0, 1);                /* own load starts: released */
    CHECK(!g_load_hold);
    *(int32_t *)(hold_time + 0xc) = 0;
    CHECK(hk_dequeue(out) == 1 && g_have_deq && g_deq_tick == 20398);
    /* a world that restarted (tick below the latch) is never held */
    AT(uint8_t, RVA_LOAD_LATCH) = 0; *(int32_t *)(hold_time + 0xc) = 500;
    hk_load_reset(NULL, NULL, NULL, NULL);
    CHECK(g_load_hold);
    *(int32_t *)(hold_time + 0xc) = 0;
    CHECK(hk_dequeue(out) == 1 && !g_load_hold);
    /* the host never holds */
    AT(int32_t, RVA_ROLE) = 0; AT(uint8_t, RVA_LOAD_LATCH) = 0; *(int32_t *)(hold_time + 0xc) = 900;
    hk_load_reset(NULL, NULL, NULL, NULL);
    CHECK(!g_load_hold);
    AT(int32_t, RVA_ROLE) = 2; AT(uint8_t, RVA_LOAD_LATCH) = 0;
    AT(uint8_t *, RVA_GAME_TIME) = NULL; AT(int32_t, RVA_APPLYQ_COUNT) = 0;
    o_load_reset = saved_reset; g_have_deq = false;
}


/* ---------- 0.3.0: ready AND, drops, peer retarget, start-gate clamp, log formatter ---------- */
static int32_t fake_count(uint8_t *session) { return *(int32_t *)(session + 0x128); }
static uint8_t g_count_session[0x200];
static int32_t g_count_seen_inside;
static void fake_mm_start(void *a, void *b, void *c, void *d) { (void)a; (void)b; (void)c; (void)d; g_count_seen_inside = hk_players_count(g_count_session); }
static char g_fmt_out[600];
static void fmt(const char *f, ...) { va_list ap; va_start(ap, f); c4_format_safe(g_fmt_out, sizeof g_fmt_out, f, ap); va_end(ap); }
static int32_t g_v3_seq = 5000;
static void v3_send(int k, int32_t last, uint8_t ready) {
    static uint8_t pkt[4][C4_INPUT_BYTES], w[16]; static FakeObj obj;
    make_packet(pkt[k], ++g_v3_seq, last, 0, (uint8_t)(0x10 * k));
    pkt[k][C4_PKT_FLAG_B] = ready;
    make_wrapper(w, &obj, pkt[k]);
    hk_handler(g_coop_obj, k, 11, 0, w, NULL, NULL, 0);
}
static int32_t seen_last(void) { int32_t v; memcpy(&v, g_seen_payload + C4_PKT_LAST_TICK, 4); return v; }

static void test_v3(void) {
    const int logical[4] = {0, 1, 2, 3};
    make_session(0, logical, 0);
    AT(int32_t, RVA_ROLE) = 0; AT(int32_t, RVA_DEST) = 1; AT(int16_t, RVA_COUNT) = 4;
    g_session_seen = NULL; /* new session: fresh client state */

    /* ready = AND over live clients (Kit5 OR-ed) */
    v3_send(1, 5, 1); v3_send(2, 5, 1);
    CHECK(g_seen_payload[C4_PKT_FLAG_B] == 0);          /* client 3 not heard from yet */
    v3_send(3, 1, 0);
    CHECK(g_seen_payload[C4_PKT_FLAG_B] == 0);
    v3_send(3, 1, 1);
    CHECK(g_seen_payload[C4_PKT_FLAG_B] == 1);
    CHECK(seen_last() == 1);                               /* slowest client holds the ack */

    /* level load: stale flags cleared, flags arriving right after are ignored */
    reset_ready("test");
    v3_send(1, 5, 1); v3_send(2, 5, 1); v3_send(3, 1, 1);
    CHECK(g_seen_payload[C4_PKT_FLAG_B] == 0);
    g_ready_block_until -= C4_READY_BLOCK_MS + 1;
    v3_send(1, 5, 1); v3_send(2, 5, 1); v3_send(3, 1, 1);
    CHECK(g_seen_payload[C4_PKT_FLAG_B] == 1);

    /* level load in progress: a silent client is NOT dropped (it is loading) */
    CHECK(!g_loading);
    reset_ready("test-load");
    CHECK(g_loading);
    g_cl[3].last_ms -= C4_SILENT_DROP_MS + 1;
    v3_send(1, 5, 1);
    CHECK(!g_cl[3].dead);
    g_load_started -= C4_LOAD_GRACE_MS + C4_SILENT_DROP_MS + 2; /* load hung past the grace */
    v3_send(1, 5, 1);
    CHECK(g_cl[3].dead && g_stat_dropped == 1);
    g_cl[3].dead = false; g_stat_dropped = 0;
    g_ready_block_until = 0;
    v3_send(1, 5, 1); v3_send(2, 5, 1); v3_send(3, 1, 1);  /* everyone loaded: load ends */
    CHECK(!g_loading && g_seen_payload[C4_PKT_FLAG_B] == 1);

    /* client 3 goes silent for 15 s: dropped, no longer holds acks back */
    g_cl[3].last_ms -= C4_SILENT_DROP_MS + 1;
    v3_send(1, 5, 1);
    CHECK(g_cl[3].dead && g_stat_dropped == 1);
    CHECK(seen_last() == 5);
    CHECK(g_seen_payload[C4_PKT_FLAG_B] == 1);
    v3_send(3, 9, 1);                                      /* late packet: stays dropped */
    CHECK(g_cl[3].dead && seen_last() == 5);
    uint8_t actions[4][C4_ACTION_BYTES]; uint32_t m = 1;
    memset(actions, 0x77, sizeof actions);
    hk_inject(&actions[0][0], &m);
    CHECK(m == 0xf && actions[2][0] == 0x20 && actions[3][0] == 0 && actions[3][5] == 0);
    static uint8_t recs[3 * REC_STRIDE];
    AT(uint8_t *, RVA_OUTQ_PTR) = recs; AT(int32_t, RVA_OUTQ_COUNT) = 3; AT(uint8_t, RVA_SENT_FLAG) = 0;
    g_send_calls = 0;
    hk_hostsend();
    CHECK(g_send_calls == 2 && g_send_dest[0] == 1 && g_send_dest[1] == 2);

    /* a client never heard from is dropped after 90 s */
    g_session_seen = NULL;
    v3_send(1, 5, 1);                                      /* session reset; 2/3 unknown */
    g_session_since -= C4_NEVER_DROP_MS + 1;
    g_loading = false;                                     /* the session's first load is over */
    g_cl[1].last_ms = GetTickCount64();
    v3_send(1, 6, 1);
    CHECK(g_cl[2].dead && g_cl[3].dead && !g_cl[1].dead);
    CHECK(g_seen_payload[C4_PKT_FLAG_B] == 1 && seen_last() == 6);

    /* host peer stays on a connected, live client (#18) */
    AT(int32_t, RVA_DEST) = 3;                             /* dead */
    retarget_dest(g_peer, "test", -1);
    CHECK(AT(int32_t, RVA_DEST) == 1);
    g_session_seen = NULL; v3_send(2, 1, 0);               /* fresh session, everyone alive */
    *(uint32_t *)(g_channels + 1 * CHANNEL_STRIDE) = 0xc5; /* logical 1 disconnected (bit 1 clear) */
    retarget_dest(g_peer, "test", -1);
    CHECK(AT(int32_t, RVA_DEST) == 2);
    retarget_dest(g_peer, "test", 1);                      /* preferred 1 not connected: keep 2 */
    CHECK(AT(int32_t, RVA_DEST) == 2);
    *(uint32_t *)(g_channels + 1 * CHANNEL_STRIDE) = 0xc7;
    retarget_dest(g_peer, "test", 1);
    CHECK(AT(int32_t, RVA_DEST) == 1);

    /* 0.6.2: a member the network layer disconnected is dropped after 1 s, even
       mid-load, and no longer holds acks back or receives sends */
    g_session_seen = NULL; v3_send(1, 1, 0); v3_send(2, 1, 0); v3_send(3, 1, 0);
    reset_ready("test-disc"); CHECK(g_loading);
    g_stat_dropped = 0;
    *(uint32_t *)(g_channels + 2 * CHANNEL_STRIDE) = 0xc5;   /* logical 2 left */
    v3_send(1, 2, 0);
    CHECK(!g_cl[2].dead && g_cl[2].disc_since != 0);         /* not yet: may be a blip */
    *(uint32_t *)(g_channels + 2 * CHANNEL_STRIDE) = 0xc7;   /* blip ends */
    v3_send(1, 3, 0);
    CHECK(!g_cl[2].dead && g_cl[2].disc_since == 0);
    *(uint32_t *)(g_channels + 2 * CHANNEL_STRIDE) = 0xc5;
    v3_send(1, 4, 0);
    g_cl[2].disc_since -= C4_DISCONNECT_DROP_MS + 1;
    v3_send(1, 5, 0);
    CHECK(g_cl[2].dead && g_stat_dropped == 1 && !g_cl[1].dead && !g_cl[3].dead);
    AT(uint8_t *, RVA_OUTQ_PTR) = recs; AT(int32_t, RVA_OUTQ_COUNT) = 3; AT(uint8_t, RVA_SENT_FLAG) = 0;
    g_send_calls = 0;
    hk_hostsend();
    CHECK(g_send_calls == 2 && g_send_dest[0] == 1 && g_send_dest[1] == 3);
    *(uint32_t *)(g_channels + 2 * CHANNEL_STRIDE) = 0xc7;
    g_stat_dropped = 0;

    /* start gate: PlayersCount reads at most 2 only inside matchmaking start */
    o_players_count = fake_count; o_mm_start = fake_mm_start;
    *(int32_t *)(g_count_session + 0x128) = 4;
    CHECK(hk_players_count(g_count_session) == 4);
    hk_mm_start(NULL, NULL, NULL, NULL);
    CHECK(g_count_seen_inside == 2 && g_mm_thread == 0);
    CHECK(hk_players_count(g_count_session) == 4);
    *(int32_t *)(g_count_session + 0x128) = 1;
    hk_mm_start(NULL, NULL, NULL, NULL);
    CHECK(g_count_seen_inside == 1);                       /* solo stays "single" */

    /* loading-screen callback resets once per load (latch 0 -> 1), not every frame */
    o_load_reset = fake_load_reset;
    AT(uint8_t, RVA_LOAD_LATCH) = 0;
    LONG resets = g_stat_load_reset;
    hk_load_reset(NULL, NULL, NULL, NULL);
    hk_load_reset(NULL, NULL, NULL, NULL);
    CHECK(g_stat_load_reset == resets + 1);

    /* log formatter: real ~MP~ line, bad pointers, odd conversions */
    fmt("~MP~ AddPlayer sMasterUID: %s, Total players: %d, Reserver players: %d\n", "abc", 4, 0);
    CHECK(!strcmp(g_fmt_out, "~MP~ AddPlayer sMasterUID: abc, Total players: 4, Reserver players: 0\n"));
    fmt("%s|%5.2f|%x|%I64d|%ls|%.2s|%c|%%|%n|%08X", (char *)(uintptr_t)0x1234, 1.5, 255, (long long)-7, L"wide", "xyz", 'Q', (void *)NULL, 0xbeefu);
    CHECK(!strncmp(g_fmt_out, "<bad ", 5));
    CHECK(strstr(g_fmt_out, ">| 1.50|ff|-7|wide|xy|Q|%||0000BEEF") != NULL);
    if (!strstr(g_fmt_out, ">| 1.50|ff|-7|wide|xy|Q|%||0000BEEF")) printf("formatter gave: %s\n", g_fmt_out);
    char esc[64];
    c4_json_escape(esc, sizeof esc, "a\"b\\c\n\xff");
    CHECK(!strcmp(esc, "a\\\"b\\\\c\\u000a\\u00ff"));
    g_active = 1;
}

/* ---------- 0.4.0: host/client bytes, desync canary ---------- */
static void test_v4(void) {
    uint8_t ctx[0x40];
    memset(ctx, 0, sizeof ctx);
    CHECK(c4_fix_host_client_bytes(NULL, 0) == -1);
    CHECK(c4_fix_host_client_bytes(ctx, -1) == -1);
    CHECK(c4_fix_host_client_bytes(ctx, 0) == 0 && ctx[0x32] == 1 && ctx[0x33] == 0);   /* host */
    CHECK(c4_fix_host_client_bytes(ctx, 0) == -2);
    memset(ctx, 0, sizeof ctx);                                                           /* neither: would run commands locally */
    CHECK(c4_fix_host_client_bytes(ctx, 3) == 0 && ctx[0x32] == 0 && ctx[0x33] == 1);
    ctx[0x32] = 0; ctx[0x33] = 1;                                                          /* stock client mark */
    CHECK(c4_fix_host_client_bytes(ctx, 2) == -2);
    ctx[0x32] = 1; ctx[0x33] = 0;                                                          /* wrong: client marked host */
    CHECK(c4_fix_host_client_bytes(ctx, 1) == 1 && ctx[0x32] == 0 && ctx[0x33] == 1);
    CHECK(ctx[0x31] == 0 && ctx[0x34] == 0);                                               /* neighbours untouched */

    static uint8_t game_time[0x40];
    AT(uint8_t *, RVA_GAME_TIME) = game_time;
    AT(uint32_t, RVA_GLOBAL_RNG) = 0x12345678u;
    LONG before = g_canary_logged;
    *(int32_t *)(game_time + 0xc) = C4_CANARY_TICKS * 3; c4_canary();
    *(int32_t *)(game_time + 0xc) = C4_CANARY_TICKS * 3 + 1; c4_canary();
    *(int32_t *)(game_time + 0xc) = 0; c4_canary();                 /* restart to 0: epoch counts, nothing logged at tick 0 */
    CHECK(g_canary_logged == before + 1 && g_canary_epoch == 1);
    AT(uint8_t *, RVA_GAME_TIME) = NULL;
    c4_canary();
    CHECK(g_canary_logged == before + 1);
    /* 0.5.1: a checkpoint revert (tick goes back) samples at once and starts a new epoch */
    AT(uint8_t *, RVA_GAME_TIME) = game_time;
    *(int32_t *)(game_time + 0xc) = C4_CANARY_TICKS * 4; c4_canary();
    CHECK(g_canary_logged == before + 2);
    g_last_volume = 81;
    *(int32_t *)(game_time + 0xc) = C4_CANARY_TICKS * 2 + 7; c4_canary();
    CHECK(g_canary_logged == before + 3 && g_canary_epoch == 2 && g_last_volume == -1);
    *(int32_t *)(game_time + 0xc) = C4_CANARY_TICKS * 2 + 8; c4_canary(); /* not a sample tick */
    CHECK(g_canary_logged == before + 3);
    InterlockedIncrement(&g_map_gen);                                  /* new level load: epoch restarts */
    *(int32_t *)(game_time + 0xc) = 30; c4_canary();
    CHECK(g_canary_epoch == 0 && g_canary_logged == before + 3);
    int players = -1;
    CHECK(c4_state_digest(&players) == 2166136261u && players == 0); /* no player table: empty digest */
    AT(uint8_t *, RVA_GAME_TIME) = NULL;
}

/* ---------- real engine ---------- */
typedef struct { uint64_t pad; uint8_t *buffer; uint32_t capacity; uint32_t bit; uint8_t write, grow, overflow, pad2, swap; uint8_t rest[0x23]; } FakeBits;

static LONG CALLBACK report_fault(EXCEPTION_POINTERS *e) {
    uintptr_t at = (uintptr_t)e->ExceptionRecord->ExceptionAddress;
    printf("FAULT code=%08lx at rva=0x%llx (abs %p) info=%llx/%llx rcx=%llx rdx=%llx r8=%llx\n",
           e->ExceptionRecord->ExceptionCode, (unsigned long long)(at - (uintptr_t)g_ce), (void *)at,
           (unsigned long long)e->ExceptionRecord->ExceptionInformation[0], (unsigned long long)e->ExceptionRecord->ExceptionInformation[1],
           (unsigned long long)e->ContextRecord->Rcx, (unsigned long long)e->ContextRecord->Rdx, (unsigned long long)e->ContextRecord->R8);
    fflush(stdout);
    return EXCEPTION_CONTINUE_SEARCH;
}

/* DONT_RESOLVE_DLL_REFERENCES leaves the IAT unbound; bind what the serializer
   path needs (CRT memcpy etc.) without running the engine's initialisers. */
static void bind_imports(HMODULE m) {
    uint8_t *base = (uint8_t *)m;
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress); d->Name; d++) {
        const char *name = (const char *)(base + d->Name);
        if (_strnicmp(name, "VCRUNTIME", 9) && _strnicmp(name, "api-ms-win-crt", 14) && _stricmp(name, "KERNEL32.dll")) continue;
        HMODULE lib = LoadLibraryA(name);
        if (!lib) continue;
        IMAGE_THUNK_DATA64 *names = (IMAGE_THUNK_DATA64 *)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA64 *iat = (IMAGE_THUNK_DATA64 *)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, iat++) {
            if (IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal)) continue;
            FARPROC f = GetProcAddress(lib, ((IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData))->Name);
            if (!f) continue;
            DWORD old; VirtualProtect(&iat->u1.Function, 8, PAGE_READWRITE, &old);
            iat->u1.Function = (ULONGLONG)(uintptr_t)f;
            VirtualProtect(&iat->u1.Function, 8, old, &old);
        }
    }
}

/* ---------- session join: real stock serializer -> our decoder -> deferral ---------- */
static int g_install_calls; static int32_t g_install_pairs[8][2]; static int32_t g_install_count, g_install_local;
static void fake_install(uint8_t *session, int32_t master, int64_t *vec) {
    (void)session; (void)master;
    g_install_calls++;
    g_install_count = (int32_t)vec[1]; g_install_local = (int32_t)vec[2];
    memcpy(g_install_pairs, (void *)(uintptr_t)vec[0], (size_t)g_install_count * 8);
}
static void fake_chan_update(uint8_t *s, uint32_t c) { (void)s; (void)c; }

static void join_test(void) {
    /* VM view: channel 0 = me, 1 = host (master), 2 = PC. Host channels: 0 host, 1 PC, 2 VM-a. */
    static uint8_t session[0x400], table[4 * CHANNEL_STRIDE];
    static int32_t remap[4];
    memset(session, 0, sizeof session); memset(table, 0, sizeof table);
    *(int32_t *)(session + 0x30) = 0; *(int32_t *)(session + 0x34) = -1;
    *(uint8_t **)(session + 0x48) = table; *(int32_t *)(session + 0x50) = 3;
    uint8_t *host_ch = table + 1 * CHANNEL_STRIDE;
    remap[0] = 1; remap[1] = -1; remap[2] = -1; remap[3] = -1; /* gossip so far: host itself only */
    *(int32_t **)(host_ch + 0xa0) = remap; *(int32_t *)(host_ch + 0xa8) = 1;

    /* stock serializer writes {count, pairs, local} */
    static int32_t pairs_in[3][2] = {{0, 0}, {1, 1}, {2, 2}};
    struct { int32_t *ptr; int32_t count; int32_t cap; int32_t local; int32_t pad; } payload = {&pairs_in[0][0], 3, 3, 3, 0};
    void *payload_ptr = &payload;
    static uint8_t buf[256];
    FakeBits w; memset(&w, 0, sizeof w); w.buffer = buf; w.capacity = sizeof buf; w.write = 1;
    ((SerFn)(void *)(g_ce + 0x1d5690))(NULL, &payload_ptr, &w);
    CHECK(w.bit == 32 + 3 * 64 + 32);

    /* decode with our replacement, session context set the way 0x1CF2F0 does */
    int64_t ctx[2] = {(int64_t)(uintptr_t)session, 1};
    *(int64_t **)(g_ce + RVA_DES_CTX) = ctx;
    static int32_t vec_storage[16];
    int64_t vec[3] = {(int64_t)(uintptr_t)vec_storage, 0, 0};
    *(int32_t *)((uint8_t *)vec + 0xc) = 8; /* capacity: no engine realloc needed */
    FakeBits r; memset(&r, 0, sizeof r); r.buffer = buf; r.capacity = (w.bit + 7) / 8;
    hk_assign_des(vec, (uint8_t *)&r, 0);
    CHECK(r.bit == w.bit && !r.overflow);
    CHECK((int32_t)vec[1] == 3 && (int32_t)vec[2] == 3);
    CHECK(vec_storage[0] == 1 && vec_storage[2] == -1 && vec_storage[4] == -1); /* bounds-checked, no OOB read */
    CHECK(g_raw.valid && g_raw.raw[1][0] == 1 && g_raw.raw[2][0] == 2);

    /* installer: unresolved -> deferred, stock installer not called (no rejection) */
    o_install = fake_install; o_chan_update = fake_chan_update; g_install_calls = 0;
    hk_install(session, 1, vec);
    CHECK(g_install_calls == 0 && g_pending.active);
    hk_chan_update(session, 1);
    CHECK(g_install_calls == 0 && g_pending.active); /* still waiting */

    /* gossip arrives: host channel 1 (PC) = my 2, host channel 2 (VM-a): unknown here (n=3) */
    remap[1] = 2; *(int32_t *)(host_ch + 0xa8) = 2;
    hk_chan_update(session, 1);
    CHECK(g_install_calls == 0); /* VM-a still unresolved, within grace period */
    g_pending.since -= C4_DEFER_MS + 1;
    hk_chan_update(session, 1);
    CHECK(g_install_calls == 1 && !g_pending.active);
    CHECK(g_install_count == 2 && g_install_local == 3);
    CHECK(g_install_pairs[0][0] == 1 && g_install_pairs[0][1] == 0 && g_install_pairs[1][0] == 2 && g_install_pairs[1][1] == 1);

    /* fully resolvable assignment installs immediately with translated pairs */
    remap[2] = 2; *(int32_t *)(host_ch + 0xa8) = 3; *(int32_t *)(session + 0x50) = 3;
    memset(&r, 0, sizeof r); r.buffer = buf; r.capacity = (w.bit + 7) / 8;
    hk_assign_des(vec, (uint8_t *)&r, 0);
    g_install_calls = 0;
    hk_install(session, 1, vec);
    CHECK(g_install_calls == 1 && g_install_count == 3 && !g_pending.active);
    *(int64_t **)(g_ce + RVA_DES_CTX) = NULL;
    printf("engine: session-join assignment decode/defer/partial verified\n");
}

/* ---------- 0.5.3: log stub register contract, payload getter contract, mm_wait ---------- */
/* c4_test_probe(target, in, out): loads every volatile register, the flags and xmm0-5
   from `in`, puts four stack arguments above a home space filled with 0x5a, calls
   `target` the way the engine calls the log stub (rcx = format) and stores what it
   finds afterwards in `out` (home = the four home slots, stack = the stack arguments). */
typedef struct {
    uint64_t rax, rcx, rdx, r8, r9, r10, r11, flags;   /* 0x00 */
    uint64_t stack[4];                                  /* 0x40 */
    uint8_t xmm[6][16];                                 /* 0x60 */
    uint64_t home[4];                                   /* 0xc0 */
} C4Probe;
void c4_test_probe(void *target, const C4Probe *in, C4Probe *out);
__asm__(
    "    .text\n"
    "    .globl c4_test_probe\n"
    "c4_test_probe:\n"
    "    push %rbx\n"
    "    push %rsi\n"
    "    push %rdi\n"
    "    push %rbp\n"
    "    sub $0x48, %rsp\n"
    "    mov %rcx, %rbx\n"
    "    mov %rdx, %rsi\n"
    "    mov %r8, %rdi\n"
    "    movabs $0x5a5a5a5a5a5a5a5a, %rax\n"
    "    mov %rax, 0x00(%rsp)\n"
    "    mov %rax, 0x08(%rsp)\n"
    "    mov %rax, 0x10(%rsp)\n"
    "    mov %rax, 0x18(%rsp)\n"
    "    mov 0x40(%rsi), %rax\n"
    "    mov %rax, 0x20(%rsp)\n"
    "    mov 0x48(%rsi), %rax\n"
    "    mov %rax, 0x28(%rsp)\n"
    "    mov 0x50(%rsi), %rax\n"
    "    mov %rax, 0x30(%rsp)\n"
    "    mov 0x58(%rsi), %rax\n"
    "    mov %rax, 0x38(%rsp)\n"
    "    movdqu 0x60(%rsi), %xmm0\n"
    "    movdqu 0x70(%rsi), %xmm1\n"
    "    movdqu 0x80(%rsi), %xmm2\n"
    "    movdqu 0x90(%rsi), %xmm3\n"
    "    movdqu 0xa0(%rsi), %xmm4\n"
    "    movdqu 0xb0(%rsi), %xmm5\n"
    "    mov 0x10(%rsi), %rdx\n"
    "    mov 0x18(%rsi), %r8\n"
    "    mov 0x20(%rsi), %r9\n"
    "    mov 0x28(%rsi), %r10\n"
    "    mov 0x30(%rsi), %r11\n"
    "    pushq 0x38(%rsi)\n"
    "    popfq\n"
    "    mov 0x08(%rsi), %rcx\n"
    "    mov 0x00(%rsi), %rax\n"
    "    call *%rbx\n"
    "    mov %rax, 0x00(%rdi)\n"
    "    mov %rcx, 0x08(%rdi)\n"
    "    mov %rdx, 0x10(%rdi)\n"
    "    mov %r8, 0x18(%rdi)\n"
    "    mov %r9, 0x20(%rdi)\n"
    "    mov %r10, 0x28(%rdi)\n"
    "    mov %r11, 0x30(%rdi)\n"
    "    pushfq\n"
    "    pop %rax\n"
    "    mov %rax, 0x38(%rdi)\n"
    "    cld\n"
    "    mov 0x20(%rsp), %rax\n"
    "    mov %rax, 0x40(%rdi)\n"
    "    mov 0x28(%rsp), %rax\n"
    "    mov %rax, 0x48(%rdi)\n"
    "    mov 0x30(%rsp), %rax\n"
    "    mov %rax, 0x50(%rdi)\n"
    "    mov 0x38(%rsp), %rax\n"
    "    mov %rax, 0x58(%rdi)\n"
    "    movdqu %xmm0, 0x60(%rdi)\n"
    "    movdqu %xmm1, 0x70(%rdi)\n"
    "    movdqu %xmm2, 0x80(%rdi)\n"
    "    movdqu %xmm3, 0x90(%rdi)\n"
    "    movdqu %xmm4, 0xa0(%rdi)\n"
    "    movdqu %xmm5, 0xb0(%rdi)\n"
    "    mov 0x00(%rsp), %rax\n"
    "    mov %rax, 0xc0(%rdi)\n"
    "    mov 0x08(%rsp), %rax\n"
    "    mov %rax, 0xc8(%rdi)\n"
    "    mov 0x10(%rsp), %rax\n"
    "    mov %rax, 0xd0(%rdi)\n"
    "    mov 0x18(%rsp), %rax\n"
    "    mov %rax, 0xd8(%rdi)\n"
    "    add $0x48, %rsp\n"
    "    pop %rbp\n"
    "    pop %rdi\n"
    "    pop %rsi\n"
    "    pop %rbx\n"
    "    ret\n");
#define PROBE_FLAGS 0xcd5u /* CF PF AF ZF SF DF OF */
#define PROBE_HOME 0x5a5a5a5a5a5a5a5aull
static void probe_fill(C4Probe *in, const char *fmt, bool direction_flag) {
    memset(in, 0, sizeof *in);
    in->rax = 0xa1a1a1a1a1a1a1a1ull; in->rcx = (uint64_t)(uintptr_t)fmt; in->rdx = 0xd2d2d2d2d2d2d2d2ull;
    in->r8 = 0x0808080808080808ull; in->r9 = 0x0909090909090909ull; in->r10 = 0x1010101010101010ull; in->r11 = 0x1111111111111111ull;
    in->flags = 0x202u | (direction_flag ? PROBE_FLAGS : PROBE_FLAGS & ~0x400u);
    for (int i = 0; i < 4; i++) in->stack[i] = 0x5700000000000000ull + (uint64_t)i;
    for (int i = 0; i < 6; i++) for (int k = 0; k < 16; k++) in->xmm[i][k] = (uint8_t)(0xc0 + i * 16 + k);
}
static bool probe_regs_kept(const C4Probe *in, const C4Probe *out) {
    bool ok = out->rax == in->rax && out->rcx == in->rcx && out->rdx == in->rdx && out->r8 == in->r8 && out->r9 == in->r9 &&
              out->r10 == in->r10 && out->r11 == in->r11 && (out->flags & PROBE_FLAGS) == (in->flags & PROBE_FLAGS) &&
              !memcmp(out->stack, in->stack, sizeof in->stack) && !memcmp(out->xmm, in->xmm, sizeof in->xmm);
    if (!ok) printf("probe: rax %llx rcx %llx rdx %llx r8 %llx r9 %llx r10 %llx r11 %llx flags %llx xmm0 %02x%02x\n",
                    (unsigned long long)out->rax, (unsigned long long)out->rcx, (unsigned long long)out->rdx, (unsigned long long)out->r8,
                    (unsigned long long)out->r9, (unsigned long long)out->r10, (unsigned long long)out->r11, (unsigned long long)out->flags,
                    out->xmm[0][0], out->xmm[0][1]);
    return ok;
}
/* what the stock stub leaves behind: everything as it was, rdx/r8/r9 in their home slots */
static bool probe_preserved(const C4Probe *in, const C4Probe *out) {
    bool home = out->home[0] == PROBE_HOME && out->home[1] == in->rdx && out->home[2] == in->r8 && out->home[3] == in->r9;
    if (!home) printf("probe: home %llx %llx %llx %llx\n", (unsigned long long)out->home[0], (unsigned long long)out->home[1],
                      (unsigned long long)out->home[2], (unsigned long long)out->home[3]);
    return probe_regs_kept(in, out) && home;
}
/* an ordinary C logger, entered the way 0.3.0-0.5.2 entered c4_mp_log */
static volatile int g_plain_calls;
static void plain_c_logger(const char *fmt, ...) {
    char text[64]; va_list ap; va_start(ap, fmt);
    c4_format_safe(text, sizeof text, fmt, ap); va_end(ap);
    g_plain_calls += 1 + (int)strlen(text) + (int)(GetTickCount64() & 1);
}

static void test_v53(void) {
    uint8_t *code = VirtualAlloc(NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    CHECK(code != NULL);
    if (!code) return;
    C4Probe in, out;

    /* the probe on the stock stub's own 16 bytes: this is the contract */
    memcpy(code, k_stub_old, sizeof k_stub_old);
    probe_fill(&in, "stock", true); memset(&out, 0, sizeof out);
    c4_test_probe(code, &in, &out);
    CHECK(probe_preserved(&in, &out));
    /* negative controls: the probe sees a clobbered rax, and an ordinary C function
       entered like the stock stub (the 0.3.0-0.5.2 arrangement) does not keep the contract */
    static const uint8_t k_clobber[3] = {0x31, 0xc0, 0xc3}; /* xor eax,eax; ret */
    memcpy(code + 0x40, k_clobber, sizeof k_clobber);
    memset(&out, 0xee, sizeof out);
    c4_test_probe(code + 0x40, &in, &out);
    CHECK(out.rax == 0 && out.rdx == in.rdx && out.home[1] == PROBE_HOME);
    probe_fill(&in, "plain %d", false); memset(&out, 0, sizeof out);
    c4_test_probe((void *)plain_c_logger, &in, &out);
    bool plain_kept = out.rax == in.rax && out.rcx == in.rcx && out.rdx == in.rdx && out.r8 == in.r8 && out.r9 == in.r9 &&
                      out.r10 == in.r10 && out.r11 == in.r11 && !memcmp(out.xmm, in.xmm, sizeof in.xmm);
    CHECK(!plain_kept && g_plain_calls);

    /* the thunk through the stub bytes the mod installs (jmp [rip+0] <thunk>) */
    build_stub_jump();
    memcpy(code + 0x80, k_stub_new, sizeof k_stub_new);
    CHECK(*(void **)(k_stub_new + 6) == (void *)c4_mp_log_thunk);
    /* ordinary path: three register and four stack arguments, direction flag set */
    static const char fmt7[] = "%s|%d|%llx|%d|%s|%I64d|%u\n";
    static const char want7[] = "reg|-7|1122334455667788|42|stack|-5|4294967294";
    probe_fill(&in, fmt7, true);
    in.rdx = (uint64_t)(uintptr_t)"reg"; in.r8 = 0xdeadbeeffffffff9ull; in.r9 = 0x1122334455667788ull;
    in.stack[0] = 0xabcdef000000002aull; in.stack[1] = (uint64_t)(uintptr_t)"stack"; in.stack[2] = (uint64_t)-5; in.stack[3] = 0xfffffffeull;
    LONG logged = g_stat_mplog, dropped = g_stat_mplog_dropped;
    g_mplog_window = 0; g_mplog_in_window = 0; g_mplog_last[0] = 0;
    memset(&out, 0, sizeof out);
    c4_test_probe(code + 0x80, &in, &out);
    CHECK(probe_preserved(&in, &out));
    CHECK(g_stat_mplog == logged + 1 && g_stat_mplog_dropped == dropped);
    CHECK(!strcmp(g_mplog_last, want7));
    if (strcmp(g_mplog_last, want7)) printf("thunk logged: %s\n", g_mplog_last);
    /* a pointer argument the logger cannot read changes the thread's last error inside
       it (VirtualQuery on a kernel address); the caller must not see that */
    probe_fill(&in, "bad %s", false); in.rdx = 0xffff800000000000ull; memset(&out, 0, sizeof out);
    SetLastError(0x1234);
    c4_test_probe(code + 0x80, &in, &out);
    CHECK(GetLastError() == 0x1234);
    CHECK(probe_preserved(&in, &out) && !strncmp(g_mplog_last, "bad <bad ", 9));
    /* rate-limited path (more than 200 lines in a second): dropped, same contract */
    logged = g_stat_mplog; dropped = g_stat_mplog_dropped;
    g_mplog_window = GetTickCount64(); g_mplog_in_window = 200; g_mplog_last[0] = 0;
    probe_fill(&in, fmt7, true); in.rdx = (uint64_t)(uintptr_t)"reg"; in.stack[1] = (uint64_t)(uintptr_t)"stack";
    memset(&out, 0, sizeof out);
    SetLastError(0x4321);
    c4_test_probe(code + 0x80, &in, &out);
    CHECK(GetLastError() == 0x4321);
    CHECK(probe_preserved(&in, &out));
    CHECK(g_stat_mplog == logged && g_stat_mplog_dropped == dropped + 1 && g_mplog_last[0] == 0);
    g_mplog_window = 0; g_mplog_in_window = 0;
    /* a caller whose stack is off by 8 (nothing obliges the engine's callers of this
       stub to keep the C alignment): lea rsp,[rsp-0x30]; call [thunk]; lea rsp,[rsp+0x30]; ret */
    static const uint8_t k_misalign[17] = {0x48,0x8d,0x64,0x24,0xd0, 0xff,0x15,0x0a,0x00,0x00,0x00, 0x48,0x8d,0x64,0x24,0x30, 0xc3};
    void *thunk = (void *)c4_mp_log_thunk;
    memcpy(code + 0xc0, k_misalign, sizeof k_misalign); memcpy(code + 0xc0 + 21, &thunk, 8);
    probe_fill(&in, "misaligned %d %d %d", true); in.rdx = 1; in.r8 = 2; in.r9 = 3; memset(&out, 0, sizeof out);
    c4_test_probe(code + 0xc0, &in, &out);
    CHECK(probe_regs_kept(&in, &out) && !strcmp(g_mplog_last, "misaligned 1 2 3"));
    CHECK(out.home[1] == PROBE_HOME);                       /* (the home slots written were the inner caller's) */
    /* unwind data: a stack walk or exception dispatch from inside a log call gets past the thunk */
    DWORD64 image = 0;
    RUNTIME_FUNCTION *rf = RtlLookupFunctionEntry((DWORD64)(uintptr_t)c4_mp_log_thunk + 0x20, &image, NULL);
    CHECK(rf != NULL && image + rf->BeginAddress == (DWORD64)(uintptr_t)c4_mp_log_thunk);
    VirtualFree(code, 0, MEM_RELEASE);

    /* payload getter contract: the wrapper is the second argument and holds the payload */
    uint8_t payload[C4_INPUT_BYTES] = {0x42}, wrap[16], other[16]; FakeObj obj;
    make_wrapper(wrap, &obj, payload);
    g_getter_calls = 0;
    CHECK(payload_of(wrap) == payload && g_getter_calls == 1 && g_getter_bad == 0);
    memcpy(other, wrap, 16);                               /* the getter refuses anything but the live wrapper */
    CHECK(payload_of(other) == NULL && g_getter_bad == 1);
    g_getter_bad = 0;
    *(void **)wrap = NULL;
    CHECK(payload_of(wrap) == NULL && g_getter_bad == 0);  /* a wrapper without payload */
    memset(other, 0, sizeof other);
    CHECK(payload_of(other) == NULL && payload_of(NULL) == NULL && g_getter_calls == 3); /* no object: getter not called */
    c4_init_fake_wrap();                                   /* the synthetic host wrapper, both slots */
    CHECK(payload_of(g_fake_wrap) == g_synth);
    CHECK(((PayloadGetFn)g_fake_vt[6])(g_fake_obj, g_fake_wrap) == (void *)g_synth);
    /* metadata with an empty wrapper is skipped, input with one goes to the stock handler untouched */
    const int logical[4] = {0, 1, 2, 3};
    make_session(0, logical, 0);
    AT(int32_t, RVA_ROLE) = 0; AT(int16_t, RVA_COUNT) = 4;
    make_wrapper(wrap, &obj, NULL);
    memset(g_meta_pending, 0, sizeof g_meta_pending);
    int calls = g_handler_calls;
    hk_handler(g_coop_obj, 2, 13, 0, wrap, NULL, NULL, 0);
    CHECK(!g_meta_pending[2] && g_handler_calls == calls && g_getter_bad == 0);
    uint8_t meta[15]; memset(meta, 0x6b, sizeof meta); make_wrapper(wrap, &obj, meta);
    hk_handler(g_coop_obj, 2, 13, 0, wrap, NULL, NULL, 0);
    CHECK(g_meta_pending[2] && g_meta[2][0] == 0x6b && g_meta[2][14] == 0x6b && g_getter_bad == 0);
    g_meta_pending[2] = false;

    /* mm_wait snapshot: fields, bounds, bad pointers */
    static uint8_t session[0x100], table[3 * CHANNEL_STRIDE], queue[2 * 0x50];
    static const char want_list[] = "[0,-1,0,0,-1,-1,0],[71,0,6,2,31,9,1],[0,-1,0,0,-1,-1,0]";
    char list[640];
    memset(session, 0, sizeof session); memset(table, 0, sizeof table); memset(queue, 0, sizeof queue);
    *(int32_t *)(session + 0x30) = 0; *(int32_t *)(session + 0x34) = -1;
    *(uint8_t **)(session + 0x48) = table; *(int32_t *)(session + 0x50) = 3;
    for (int i = 0; i < 3; i++) *(int32_t *)(table + i * CHANNEL_STRIDE + 8) = -1;
    uint8_t *host_ch = table + CHANNEL_STRIDE;
    *(uint32_t *)host_ch = 0x47; *(int32_t *)(host_ch + 8) = 0; *(uint16_t *)(host_ch + 0x98) = 6;
    *(uint8_t **)(host_ch + 0xb0) = queue; *(int32_t *)(host_ch + 0xb8) = 2; *(int32_t *)(host_ch + 0xd8) = 1;
    *(int32_t *)queue = 31; *(uint16_t *)(queue + 4) = 9;  /* head sequence 9 after 6: a gap */
    CHECK(c4_mm_wait_channels(session, list, sizeof list) == 3);
    CHECK(!strcmp(list, want_list));
    if (strcmp(list, want_list)) printf("mm_wait list: %s\n", list);
    *(uint8_t **)(host_ch + 0xb0) = (uint8_t *)(uintptr_t)0xffff800000001000ull; /* unreadable queue: not read */
    CHECK(c4_mm_wait_channels(session, list, sizeof list) == 3 && strstr(list, "[71,0,6,2,-1,-1,1]") != NULL);
    *(uint8_t **)(session + 0x48) = (uint8_t *)(uintptr_t)0x1234;               /* unreadable table */
    CHECK(c4_mm_wait_channels(session, list, sizeof list) == 0 && list[0] == 0);
    *(uint8_t **)(session + 0x48) = table; *(int32_t *)(session + 0x50) = -5;
    CHECK(c4_mm_wait_channels(session, list, sizeof list) == 0);
    uint8_t *edge = VirtualAlloc(NULL, 0x2000, MEM_RESERVE, PAGE_NOACCESS);        /* table running into unmapped memory */
    if (edge && VirtualAlloc(edge, 0x1000, MEM_COMMIT, PAGE_READWRITE)) {
        *(uint8_t **)(session + 0x48) = edge + 0x1000 - CHANNEL_STRIDE; *(int32_t *)(session + 0x50) = 1000;
        CHECK(c4_mm_wait_channels(session, list, sizeof list) == 0 && list[0] == 0);
        *(int32_t *)(session + 0x50) = 1;
        CHECK(c4_mm_wait_channels(session, list, sizeof list) == 1);
        VirtualFree(edge, 0, MEM_RELEASE);
    }
    CHECK(c4_mm_wait_channels(NULL, list, sizeof list) == -1);
    CHECK(c4_mm_wait_channels((uint8_t *)(uintptr_t)0xffff800000000000ull, list, sizeof list) == -1);
    /* logged only while a thread is in the matchmaking loop, at most every 5 s, capped */
    *(uint8_t **)(session + 0x48) = table; *(int32_t *)(session + 0x50) = 3; *(uint8_t **)(host_ch + 0xb0) = queue;
    ChanUpdateFn saved_update = o_chan_update;
    o_chan_update = fake_chan_update;
    g_mm_wait_logs = 0; g_mm_chan_updates = 0; g_mm_wait_next = 0;
    hk_chan_update(session, 1);
    CHECK(g_mm_wait_logs == 0 && g_mm_chan_updates == 0);  /* not in matchmaking */
    InterlockedExchange(&g_mm_thread, (LONG)GetCurrentThreadId());
    hk_chan_update(session, 1); hk_chan_update(session, 1);
    CHECK(g_mm_wait_logs == 1 && g_mm_chan_updates == 2);
    g_mm_wait_next = 0; hk_chan_update(session, 1);
    CHECK(g_mm_wait_logs == 2);
    g_mm_wait_logs = C4_MM_WAIT_LOG_MAX; g_mm_wait_next = 0; hk_chan_update(session, 1);
    CHECK(g_mm_wait_logs == C4_MM_WAIT_LOG_MAX);
    InterlockedExchange(&g_mm_thread, 0);
    o_chan_update = saved_update;
    CHECK(host_ch[0] == 0x47 && *(int32_t *)(host_ch + 0xb8) == 2 && *(uint16_t *)(queue + 4) == 9); /* nothing written */
}

#include "ce_coop4_transport_tests.inc"

static void engine_test(const wchar_t *path) {
    AddVectoredExceptionHandler(1, report_fault);
    HMODULE ce = LoadLibraryExW(path, NULL, DONT_RESOLVE_DLL_REFERENCES);
    CHECK(ce != NULL);
    if (!ce) return;
    bind_imports(ce);
    uint8_t *saved_ce = g_ce;
    g_ce = (uint8_t *)ce;
    {
        uint8_t control[0x34], neutral[C4_ACTION_BYTES];
        memset(control, 0xcc, sizeof control); memset(neutral, 0xcc, sizeof neutral);
        ((void (*)(uint32_t, void *))(void *)(g_ce + 0xa9a984))(UINT32_MAX, control);
        ((void (*)(const void *, void *))(void *)(g_ce + 0xa9a8a4))(control, neutral);
        CHECK(*(uint32_t *)neutral == 0);
        CHECK(*(uint32_t *)(neutral + 0xc) == 0 && *(uint32_t *)(neutral + 0x10) == 0 && *(uint32_t *)(neutral + 0x14) == 0);
        CHECK(neutral[0x19] == 0xff && *(uint16_t *)(neutral + 0x1a) == 0xffff && *(uint16_t *)(neutral + 0x1c) == 0xffff);
        printf("engine: native neutral action flags=%x indices=%02x/%04x/%04x\n", *(uint32_t *)neutral, neutral[0x19], *(uint16_t *)(neutral + 0x1a), *(uint16_t *)(neutral + 0x1c));
        /* The actual native collector, not a fabricated DI/WM_INPUT path. */
        static uint8_t record[0xcc00], baseline[4 * C4_ACTION_BYTES], time[0x10];
        uint8_t metadata[16] = {0};
        uint8_t *saved_session = AT(uint8_t *, RVA_SESSION_PTR), *saved_time = AT(uint8_t *, RVA_GAME_TIME);
        uint8_t net = AT(uint8_t, RVA_NET_PATH);
        const int logical[4] = {0, 1, 2, 3};
        make_session(0, logical, 0); g_active = 1;
        AT(uint8_t, RVA_NET_PATH) = 1; AT(uint8_t *, RVA_GAME_TIME) = time;
        AT(void *, 0x2d91330) = NULL;
        AT(uint8_t, 0x2c983d0) = 15;
        for (int i = 0; i < 4; i++) {
            memcpy(baseline + i * C4_ACTION_BYTES, neutral, sizeof neutral);
            *(uint32_t *)(baseline + i * C4_ACTION_BYTES) = 0xffff;
            float facing[2] = {1.25f + (float)i, -0.5f};
            memcpy(baseline + i * C4_ACTION_BYTES + 4, facing, 8);
            float move = 1.0f;
            memcpy(baseline + i * C4_ACTION_BYTES + 0xc, &move, 4);
            memcpy(baseline + i * C4_ACTION_BYTES + 0x14, &move, 4);
        }
        memcpy(g_ce + 0x2c983d4, baseline, sizeof baseline);
        o_collect = (CollectFn)(void *)(g_ce + RVA_COLLECT);
        g_test_menu_capture = false;
        hk_collect(1, record, metadata);
        CHECK(!memcmp(record + 0xc, baseline, sizeof baseline));
        CHECK(*(uint32_t *)(record + 8) == 15);
        float new_facing[2] = {2.5f, 0.75f};
        memcpy(g_ce + 0x2c983d4 + 4, new_facing, 8);
        g_test_menu_capture = true;
        hk_collect(1, record, metadata);
        uint8_t expected[C4_ACTION_BYTES]; memcpy(expected, neutral, sizeof expected);
        memcpy(expected + 4, baseline + 4, 8);
        CHECK(!memcmp(record + 0xc, expected, sizeof expected));
        CHECK(!memcmp(record + 0xc + C4_ACTION_BYTES, baseline + C4_ACTION_BYTES, 3 * C4_ACTION_BYTES));
        CHECK(*(uint32_t *)(record + 8) == 15 && g_input_filtered == 1);
        CHECK(!memcmp(g_ce + 0x2c983d4 + 4, new_facing, 8)); /* original input untouched */
        /* 0.6.2: the latched tick is blocked again at inject and record time,
           even if something rebuilt slot 0 in between; other slots untouched */
        memcpy(record + 0xc, baseline, sizeof baseline);         /* rebuilt with movement */
        c4_menu_reapply("inject", record + 0xc);
        CHECK(!memcmp(record + 0xc, expected, sizeof expected));
        memcpy(record + 0xc, baseline, sizeof baseline);
        c4_menu_reapply("record", record + 0xc);
        CHECK(!memcmp(record + 0xc, expected, sizeof expected));
        CHECK(!memcmp(record + 0xc + C4_ACTION_BYTES, baseline + C4_ACTION_BYTES, 3 * C4_ACTION_BYTES));
        CHECK(g_menu_tick);
        g_test_menu_capture = false;
        hk_collect(1, record, metadata);
        CHECK(!memcmp(record + 0xc, g_ce + 0x2c983d4, sizeof baseline));
        CHECK(!g_menu_tick);
        memcpy(record + 0xc, baseline, sizeof baseline);
        c4_menu_reapply("record", record + 0xc);               /* menu closed: no change */
        CHECK(!memcmp(record + 0xc, baseline, sizeof baseline));
        /* A client replays the host stream; its UI never filters received actions. */
        make_session(1, logical, 0); g_test_menu_capture = true;
        hk_collect(1, record, metadata);
        CHECK(!memcmp(record + 0xc, g_ce + 0x2c983d4, sizeof baseline));
        CHECK(!g_menu_tick);
        memcpy(record + 0xc, baseline, sizeof baseline);
        c4_menu_reapply("record", record + 0xc);               /* client: never filtered */
        CHECK(!memcmp(record + 0xc, baseline, sizeof baseline));
        g_test_menu_capture = false;
        AT(uint8_t *, RVA_SESSION_PTR) = saved_session; AT(uint8_t *, RVA_GAME_TIME) = saved_time;
        AT(uint8_t, RVA_NET_PATH) = net;
        puts("engine: local host menu input neutralized before remote merge; other players/client replay unchanged");
    }
    printf("engine stage: %s\n","verify"); fflush(stdout);
    const char *why = c4_verify_image(g_ce);
    CHECK(why == NULL);
    if (why) printf("verify failed at %s\n", why);

    printf("engine stage: %s\n","hooks"); fflush(stdout);
    CHECK(MH_Initialize() == MH_OK);
    void *trampolines[32];
    size_t n = sizeof g_hooks / sizeof g_hooks[0];
    for (size_t i = 0; i < n; i++) {
        MH_STATUS s = MH_CreateHook(g_ce + g_hooks[i].rva, g_hooks[i].detour, &trampolines[i]);
        if (s != MH_OK) printf("hook %s status %d\n", g_hooks[i].name, s);
        CHECK(s == MH_OK);
    }
    for (size_t i = 0; i < n; i++) MH_RemoveHook(g_ce + g_hooks[i].rva);
    MH_Uninitialize();

    /* 0.3.0 patches: all-or-nothing install on the real image, the log stub
       really jumps into the mod's formatter, and restore gives back the bytes */
    printf("engine stage: %s\n","patches"); fflush(stdout);
    build_stub_jump();
    CHECK(apply_patches(g_ce, true));
    CHECK(c4_verify_image(g_ce) != NULL);
    CHECK(*(uint32_t *)(g_ce + RVA_MM_TIMEOUT + 1) == C4_MM_TIMEOUT_MS);
    CHECK(*(uint32_t *)(g_ce + RVA_LAUNCH_OVERALL + 1) == C4_LAUNCH_TIMEOUT_MS);
    CHECK(*(uint32_t *)(g_ce + RVA_LAUNCH_STATE_WAIT + 1) == C4_LAUNCH_TIMEOUT_MS);
    CHECK(g_ce[RVA_LAUNCH_OVERALL + 5] == 0x76 && g_ce[RVA_LAUNCH_STATE_WAIT + 5] == 0x76); /* jbe kept */
    LONG logged = g_stat_mplog;
    ((void (*)(const char *, ...))(void *)(g_ce + RVA_LOG_STUB))("~MP~ stub test %d %s\n", 7, "ok");
    CHECK(g_stat_mplog == logged + 1 && !strcmp(g_mplog_last, "~MP~ stub test 7 ok"));
    /* 0.5.3: the patched stub in the real image leaves the caller's registers as the
       stock one does (0x3F074E keeps the session-id string in rax across this call) */
    CHECK(g_ce[RVA_LOG_STUB] == 0xff && g_ce[RVA_LOG_STUB + 1] == 0x25 &&
          *(void **)(g_ce + RVA_LOG_STUB + 6) == (void *)c4_mp_log_thunk);
    static int32_t refcount = 2;
    C4Probe in, out; probe_fill(&in, "~MP~ OnClientJoind SessionID %s ClientID :%d", false);
    in.rax = (uint64_t)(uintptr_t)&refcount; in.rdx = (uint64_t)(uintptr_t)"{sid}:0"; in.r8 = 3;
    memset(&out, 0, sizeof out);
    c4_test_probe(g_ce + RVA_LOG_STUB, &in, &out);
    CHECK(probe_preserved(&in, &out) && g_stat_mplog == logged + 2);
    CHECK(!strcmp(g_mplog_last, "~MP~ OnClientJoind SessionID {sid}:0 ClientID :3"));
    if (out.rax == in.rax) *(int32_t *)(uintptr_t)out.rax -= 1; /* what 0x3F0753 does next */
    CHECK(refcount == 1);
    /* 0.5.3: the real stock payload getter (vtable slots 6 and 7 of the messages) reads RDX */
    static const uint8_t k_getter[4] = {0x48, 0x8b, 0x02, 0xc3}; /* mov rax,[rdx]; ret */
    CHECK(!memcmp(g_ce + 0x577b0, k_getter, 4));
    if (!memcmp(g_ce + 0x577b0, k_getter, 4)) {
        void *vt[8] = {0}; void *obj[1] = {vt}; uint8_t wrap[16], payload[C4_INPUT_BYTES] = {0x77};
        vt[6] = g_ce + 0x577b0; vt[7] = g_ce + 0x577b0;
        *(void **)wrap = payload; *(void **)(wrap + 8) = obj;
        CHECK(payload_of(wrap) == payload);
        *(void **)wrap = NULL;
        CHECK(payload_of(wrap) == NULL);                    /* empty wrapper: callers skip the copy */
        uint8_t synth_wrap[16];                              /* the synthetic wrapper read by the stock getter */
        memcpy(synth_wrap, g_fake_wrap, 16); *(void **)(synth_wrap + 8) = obj;
        CHECK(payload_of(synth_wrap) == g_synth);
    }
    CHECK(apply_patches(g_ce, false));
    CHECK(c4_verify_image(g_ce) == NULL);

    /* ---- follower-hook return-address checks (2026-11-17 live trace) ----
       The three gated hooks compare __builtin_return_address(0) against g_ce + RET_*.
       Verify offline without running engine code: (1) every RET_* sits 5 bytes after a
       call to the hooked engine function; (2) the detour's builtin really sees the
       return address a call site pushes. (2) calls the detour directly with stubbed
       o_* trampolines and a fake return address pushed by c4_call_detour; the detour's
       own ret lands on a 5-byte "add rsp,0x30; ret" pad written over the native's
       continuation, which brings the stack back to the test. */
    printf("engine stage: %s\n", "retcheck"); fflush(stdout);
    static const struct { uint32_t ret_rva; uint32_t fn_rva; const char *name; } k_rets[] = {
        {RET_OBJECT_TELEPORT, RVA_TELEPORT_FLAG, "object_teleport"},
        {RET_ADD_EQUIPMENT, RVA_ADD_EQUIPMENT, "player_add_equipment"},
        {RET_VOLUME_TEST_OBJECT, RVA_VOLUME_TEST_OBJECT, "volume_test_object"},
    };
    for (size_t i = 0; i < sizeof k_rets / sizeof k_rets[0]; i++) {
        CHECK(g_ce[k_rets[i].ret_rva - 5] == 0xE8);
        int32_t rel = *(const int32_t *)(g_ce + k_rets[i].ret_rva - 4);
        CHECK(g_ce + k_rets[i].ret_rva + rel == g_ce + k_rets[i].fn_rva);
    }
    {   /* 0.7.3: the player spawn's equipment call (respawn loadout) */
        CHECK(g_ce[RET_SPAWN_EQUIPMENT - 5] == 0xE8);
        int32_t rel = *(const int32_t *)(g_ce + RET_SPAWN_EQUIPMENT - 4);
        CHECK(g_ce + RET_SPAWN_EQUIPMENT + rel == g_ce + RVA_ADD_EQUIPMENT);
    }
    static const uint8_t k_pad[5] = {0x48, 0x83, 0xc4, 0x28, 0xc3}; /* add rsp,0x28; ret */
    /* the detour's ret consumes the pushed fake return, so the pad unwinds only the
       0x28 the caller reserved below its own return address */
    uint8_t saved[3][6];
    for (size_t i = 0; i < 3; i++) memcpy(saved[i], g_ce + k_rets[i].ret_rva - 1, 6);
    VolumeObjectFn saved_volume = o_volume_object; o_volume_object = nop_volume_object;
    TeleportFlagFn saved_teleport = o_teleport_flag; o_teleport_flag = nop_teleport_flag;
    Unit3Fn saved_equip = o_add_equipment; o_add_equipment = nop_add_equipment;
    /* the mapped image's pointer variables are unrelocated file values, not live data */
    uint8_t *saved_players = AT(uint8_t *, RVA_PLAYER_DATA); AT(uint8_t *, RVA_PLAYER_DATA) = NULL;
    /* wrong return address: the gate must reject it */
    for (size_t i = 0; i < 3; i++) write_code(g_ce + k_rets[i].ret_rva - 1, k_pad, 5);
    g_last_volume = -1;
    c4_call_detour((void *)hk_volume_test_object, 0x1234, 0xffffffffull, 0, (uint64_t)(uintptr_t)(g_ce + k_rets[2].ret_rva - 1));
    CHECK(g_last_volume == -1);
    /* right return address: the gate must accept it */
    for (size_t i = 0; i < 3; i++) write_code(g_ce + k_rets[i].ret_rva, k_pad, 5);
    c4_call_detour((void *)hk_volume_test_object, 0x1234, 0xffffffffull, 0, (uint64_t)(uintptr_t)(g_ce + k_rets[2].ret_rva));
    CHECK(g_last_volume == 0x1234);
    c4_call_detour((void *)hk_teleport_flag, 0xffffffffull, 7, 1, (uint64_t)(uintptr_t)(g_ce + k_rets[0].ret_rva));
    uint8_t *saved_scen = AT(uint8_t *, RVA_SCENARIO); AT(uint8_t *, RVA_SCENARIO) = NULL; /* (unrelocated file value) */
    c4_call_detour((void *)hk_add_equipment, 0xffffffffull, 0, 0, (uint64_t)(uintptr_t)(g_ce + k_rets[1].ret_rva));
    AT(uint8_t *, RVA_SCENARIO) = saved_scen;
    for (size_t i = 0; i < 3; i++) write_code(g_ce + k_rets[i].ret_rva - 1, saved[i], 6);
    o_volume_object = saved_volume; o_teleport_flag = saved_teleport; o_add_equipment = saved_equip;
    AT(uint8_t *, RVA_PLAYER_DATA) = saved_players;
    CHECK(c4_verify_image(g_ce) == NULL);

    /* round trip through the engine's own tick serializer/deserializer */
    o_tick_ser = (SerFn)(void *)(g_ce + RVA_TICK_SER);
    o_tick_des = (SerFn)(void *)(g_ce + RVA_TICK_DES);
    g_active = 1;
    static uint8_t rec[REC_STRIDE], rec2[REC_STRIDE];
    float yaw = 1.25f, pitch = -0.5f, tx = 0.75f, ty = -1.0f, trig = 1.0f;
    for (int a = 0; a < 2; a++) {
        uint8_t *w = rec + a * C4_ACTION_BYTES;
        uint32_t flags = 0x1234u + (uint32_t)a;
        memcpy(w, &flags, 4); memcpy(w + 0xc, &yaw, 4); memcpy(w + 0x10, &pitch, 4);
        memcpy(w + 0x14, &tx, 4); memcpy(w + 0x18 + 0x8, &trig, 4);
    }
    (void)ty;
    *(int32_t *)(rec + REC_CODE) = 0; *(int32_t *)(rec + REC_TICK) = 12345;
    uint8_t ext[2][C4_ACTION_BYTES];
    memcpy(ext[0], rec, C4_ACTION_BYTES); memcpy(ext[1], rec + C4_ACTION_BYTES, C4_ACTION_BYTES);
    *(uint32_t *)ext[0] = 0xabcd; *(uint32_t *)ext[1] = 0x4321;
    C4RingPut(g_host_ring, 12345, ext);

    static uint8_t buf[8192], buf2[8192];
    FakeBits wbits; memset(&wbits, 0, sizeof wbits);
    wbits.buffer = buf; wbits.capacity = sizeof buf; wbits.write = 1;
    printf("engine stage: %s\n","serialize"); fflush(stdout);
    uint8_t *rp = rec;
    hk_tick_ser(NULL, &rp, &wbits);
    unsigned written = wbits.bit;
    CHECK(!wbits.overflow && written > 0);

    FakeBits rbits; memset(&rbits, 0, sizeof rbits);
    rbits.buffer = buf; rbits.capacity = (written + 7) / 8; rbits.write = 0;
    uint8_t *rp2 = rec2;
    memset(g_client_ring, 0, sizeof g_client_ring);
    printf("engine stage: %s\n","deserialize"); fflush(stdout);
    hk_tick_des(NULL, &rbits, &rp2);
    CHECK(!rbits.overflow);
    CHECK(rbits.bit == written);   /* reader consumed exactly the writer's bits */
    CHECK(*(int32_t *)(rec2 + REC_TICK) == 12345 && *(int32_t *)(rec2 + REC_CODE) == 0);
    CHECK(*(uint32_t *)rec2 == 0x1234u && *(uint32_t *)(rec2 + C4_ACTION_BYTES) == 0x1235u);
    uint8_t got[2][C4_ACTION_BYTES];
    CHECK(C4RingGet(g_client_ring, 12345, got));
    CHECK(*(uint32_t *)got[0] == 0xabcd && *(uint32_t *)got[1] == 0x4321);

    /* canonical: re-serializing what we decoded yields identical bits */
    C4RingPut(g_host_ring, 12345, got);
    FakeBits w2; memset(&w2, 0, sizeof w2);
    w2.buffer = buf2; w2.capacity = sizeof buf2; w2.write = 1;
    hk_tick_ser(NULL, &rp2, &w2);
    CHECK(w2.bit == written && memcmp(buf, buf2, (written + 7) / 8) == 0);

    /* command records carry zero extension actions */
    *(int32_t *)(rec + REC_CODE) = 0xd;
    FakeBits w3; memset(&w3, 0, sizeof w3); memset(buf2, 0, sizeof buf2);
    w3.buffer = buf2; w3.capacity = sizeof buf2; w3.write = 1;
    hk_tick_ser(NULL, &rp, &w3);
    FakeBits r3; memset(&r3, 0, sizeof r3);
    r3.buffer = buf2; r3.capacity = (w3.bit + 7) / 8;
    memset(rec2, 0, sizeof rec2);
    hk_tick_des(NULL, &r3, &rp2);
    CHECK(r3.bit == w3.bit && *(int32_t *)(rec2 + REC_CODE) == 0xd);
    CHECK(C4RingGet(g_client_ring, 12345, got) && *(uint32_t *)got[0] == 0 && *(uint32_t *)got[1] == 0);
    printf("engine: tick record with extension = %u bits (stock part + 2 actions)\n", written);
    /* ---- Kit11 transport research: the proposed framing through the engine's own bit
       I/O. Offline only: no hook writes or reads a block in this build. ---- */
    {
        typedef void (*BitWriteFn)(void *, const void *, int32_t);
        BitWriteFn bit_write = (BitWriteFn)(void *)(g_ce + 0x1503e0);
        BitCopyFn bit_copy = (BitCopyFn)(void *)(g_ce + RVA_BITCOPY);
        ActIoFn wr_act = (ActIoFn)(void *)(g_ce + RVA_ACT_SER), rd_act = (ActIoFn)(void *)(g_ce + RVA_ACT_DES);
        CHECK(written == C4_K11_KIT10_TICK_BITS);          /* Kit10 record: 1344 bits + id = 169 bytes, no pad */
        C4K11Caps caps = {C4_PROTOCOL_VERSION, C4_KIT11_DEV ? 1 : 0, 3};
        C4K11Tx tx; C4K11TxReset(&tx); C4K11TxRequestMarker(&tx, 0x1122334455667788ull);
        uint8_t blk[C4_K11_BLOCK_BYTES], got_blk[C4_K11_BLOCK_BYTES];
        C4K11TxBlock(&tx, &caps, 0x5a, 12345, blk);
        int32_t wire_code = -1;
        CHECK(C4K11CodeToWire(0, true, &wire_code) && wire_code == C4_K11_CODE_TICK_BLOCK);
        *(int32_t *)(rec + REC_CODE) = wire_code;
        FakeBits kw; memset(&kw, 0, sizeof kw); memset(buf2, 0, sizeof buf2);
        kw.buffer = buf2; kw.capacity = sizeof buf2; kw.write = 1;
        printf("engine stage: %s\n","k11 block write"); fflush(stdout);
        o_tick_ser(NULL, &rp, &kw);                        /* stock part, carrying the marker code */
        wr_act(ext[0], &kw); wr_act(ext[1], &kw);          /* Kit10's two actions */
        bit_write(&kw, blk, (int32_t)C4_K11_BLOCK_BITS);   /* the block */
        CHECK(!kw.overflow && kw.bit == C4_K11_TICK_BLOCK_BITS);
        CHECK(((kw.bit + 8u) & 7u) == 0 && (kw.bit + 8u) / 8u == 185u); /* with the id: 185 bytes, zero pad */

        FakeBits kr; memset(&kr, 0, sizeof kr);
        kr.buffer = buf2; kr.capacity = kw.bit / 8;
        memset(rec2, 0, sizeof rec2);
        printf("engine stage: %s\n","k11 block read"); fflush(stdout);
        o_tick_des(NULL, &kr, &rp2);
        int32_t real_code = -1; bool has_block = false;
        CHECK(*(int32_t *)(rec2 + REC_CODE) == C4_K11_CODE_TICK_BLOCK); /* the 4-bit field passes code 2 raw */
        CHECK(C4K11CodeFromWire(*(int32_t *)(rec2 + REC_CODE), &real_code, &has_block) && real_code == 0 && has_block);
        uint8_t e2[2][C4_ACTION_BYTES];
        rd_act(e2[0], &kr); rd_act(e2[1], &kr);
        CHECK(*(uint32_t *)e2[0] == 0xabcd && *(uint32_t *)e2[1] == 0x4321);
        CHECK(!kr.overflow && kr.capacity * 8u >= kr.bit + C4_K11_BLOCK_BITS);
        bit_copy(got_blk, 0, kr.buffer, (int32_t)kr.bit, (int32_t)C4_K11_BLOCK_BITS); kr.bit += C4_K11_BLOCK_BITS;
        CHECK(kr.bit == kw.bit && !memcmp(blk, got_blk, sizeof blk));
        C4K11Block cmd; memset(&cmd, 0, sizeof cmd);
        CHECK(C4K11BlockUnpack(got_blk, *(int32_t *)(rec2 + REC_TICK), &caps, &cmd) == C4_K11_BLK_OK);
        CHECK(cmd.state == C4_K11_STATE_COMMAND && cmd.opcode == C4_K11_OP_DIAG_MARKER && cmd.payload == 0x1122334455667788ull && cmd.cmd_seq == 1);

        /* a datagram cut inside the block: the reader can see it before reading and never
           needs the stream's overflow flag (which would stall the receive loop) */
        FakeBits kt; memset(&kt, 0, sizeof kt);
        kt.buffer = buf2; kt.capacity = kw.bit / 8 - 1;
        memset(rec2, 0, sizeof rec2);
        o_tick_des(NULL, &kt, &rp2); rd_act(e2[0], &kt); rd_act(e2[1], &kt);
        CHECK(!kt.overflow && kt.capacity * 8u < kt.bit + C4_K11_BLOCK_BITS);

        /* events and barriers keep their exact Kit10 bytes: code 7 (the engine's revert barrier) */
        *(int32_t *)(rec + REC_CODE) = C4_REC_CODE_REVERT;
        FakeBits kb; memset(&kb, 0, sizeof kb); memset(buf2, 0, sizeof buf2);
        kb.buffer = buf2; kb.capacity = sizeof buf2; kb.write = 1;
        hk_tick_ser(NULL, &rp, &kb);
        CHECK(kb.bit == C4_K11_KIT10_TICK_BITS);
        FakeBits kbr; memset(&kbr, 0, sizeof kbr); kbr.buffer = buf2; kbr.capacity = kb.bit / 8;
        memset(rec2, 0, sizeof rec2);
        hk_tick_des(NULL, &kbr, &rp2);
        CHECK(kbr.bit == kb.bit && *(int32_t *)(rec2 + REC_CODE) == C4_REC_CODE_REVERT);
        CHECK(C4K11CodeFromWire(C4_REC_CODE_REVERT, &real_code, &has_block) && real_code == C4_REC_CODE_REVERT && !has_block);
        *(int32_t *)(rec + REC_CODE) = 0;

        /* client -> host carrier: the stock MSG_RAW_INPUT serializer (0x57A10, not hooked by
           Kit10) writes 489 bits, so with the 8-bit id the message has 7 pad bits; the stock
           reader (0x57A00 -> 0x54FD0) consumes the same 489 and leaves payload bytes
           0x3A..0x3B alone */
        static uint8_t in_pkt[C4_INPUT_BYTES], out_pkt[C4_INPUT_BYTES];
        make_packet(in_pkt, 4242, 77, 0x8000000000000001ull, 0);
        in_pkt[C4_PKT_FLAG_A] = 1; in_pkt[C4_PKT_FLAG_B] = 1;
        uint8_t *ip = in_pkt, *op = out_pkt;
        FakeBits iw; memset(&iw, 0, sizeof iw); memset(buf2, 0, sizeof buf2);
        iw.buffer = buf2; iw.capacity = sizeof buf2; iw.write = 1;
        printf("engine stage: %s\n","raw input write"); fflush(stdout);
        ((SerFn)(void *)(g_ce + 0x57a10))(NULL, &ip, &iw);
        CHECK(!iw.overflow && iw.bit == 489u && 8u - ((iw.bit + 8u) & 7u) == 7u);
        memset(out_pkt, 0xEE, sizeof out_pkt);
        FakeBits ir; memset(&ir, 0, sizeof ir); ir.buffer = buf2; ir.capacity = (iw.bit + 7) / 8;
        printf("engine stage: %s\n","raw input read"); fflush(stdout);
        ((SerFn)(void *)(g_ce + 0x57a00))(NULL, &ir, &op);
        CHECK(!ir.overflow && ir.bit == iw.bit);
        CHECK(!memcmp(out_pkt + C4_PKT_SEQ, in_pkt + C4_PKT_SEQ, 8) && out_pkt[C4_PKT_FLAG_A] == 1 && out_pkt[C4_PKT_FLAG_B] == 1);
        CHECK(!memcmp(out_pkt + C4_PKT_LAST_TICK, in_pkt + C4_PKT_LAST_TICK, 12));
        CHECK(out_pkt[0x3a] == 0xEE && out_pkt[0x3b] == 0xEE); /* never written by the reader */
        printf("engine: k11 tick+block = %u bits, raw input = %u bits (7 pad bits with the id)\n", kw.bit, iw.bit);
    }
    test_engine_receive();
#if C4_K11_TRANSPORT
    test_engine_transport();
#if C4_KIT11_DEV
    test_engine_dev();
#endif
#endif
    join_test();
    g_ce = saved_ce;
}

/* ---------- 0.5.0: campaign scripts for players 3 and 4 ----------
   Fake engine functions are reached through absolute-jump stubs written at their
   RVAs in the fake image; "caller" stubs reproduce the script natives' call sites so
   the hooks see the return addresses they check. */
#define V5_UNITS 4
static uint8_t g_v5_obj[8][0x400];          /* fake objects, handle low word = index */
static uint8_t g_v5_players[0x38 + 4 * 0xc20];
static uint32_t g_v5_list[16][8]; static int g_v5_list_n[16], g_v5_lists;
static int g_v5_inside[8];                  /* per object index: inside the tested volume */
static uint32_t g_v5_log[64][4]; static int g_v5_logn;
static void v5_rec(uint32_t what, uint32_t a, uint32_t b, uint32_t c) {
    if (g_v5_logn < 64) { g_v5_log[g_v5_logn][0] = what; g_v5_log[g_v5_logn][1] = a; g_v5_log[g_v5_logn][2] = b; g_v5_log[g_v5_logn][3] = c; g_v5_logn++; }
}
static int v5_count(uint32_t what, uint32_t a) { int n = 0; for (int i = 0; i < g_v5_logn; i++) n += g_v5_log[i][0] == what && (a == 0xffffffffu || g_v5_log[i][1] == a); return n; }
static uint32_t v5_unit(int i) { return 0xE0000000u | (uint32_t)(i + 1); } /* salt e000, index i+1 */
enum { R_TELEPORT = 1, R_INTERP, R_SUSPEND, R_EXIT, R_MAGIC, R_ENTER, R_EQUIP, R_DAMAGE, R_PLACE };
static char g_v5_seat[64]; static uint32_t g_v5_magic_list_obj;
static uint8_t *fake_object_get(uint32_t h, uint32_t mask) { (void)mask; return (h & 0xffff) < 8 && h != 0xffffffffu ? g_v5_obj[h & 0xffff] : NULL; }
static uint32_t fake_unit_player(uint32_t unit) { for (int i = 0; i < V5_UNITS; i++) if (unit == v5_unit(i)) return 0xE1000000u | (uint32_t)i; return 0xffffffffu; }
static uint64_t fake_player_place(uint32_t player, uint32_t near_unit, const float *pos) { (void)pos; v5_rec(R_PLACE, player, near_unit, 0); return 1; }
static void fake_interp(uint64_t o) { v5_rec(R_INTERP, (uint32_t)o, 0, 0); }
static int32_t fake_list_new(void) { if (g_v5_lists >= 16) return -1; g_v5_list_n[g_v5_lists] = 0; return 0x7000 << 16 | g_v5_lists++; }
static void fake_list_add(uint32_t list, uint32_t o) { int l = (int)(list & 0xffff); if (g_v5_list_n[l] < 8) g_v5_list[l][g_v5_list_n[l]++] = o; }
static uint32_t fake_list_first(uint32_t list, int32_t *ref) { int l = (int)(list & 0xffff); *ref = l << 8; return g_v5_list_n[l] ? g_v5_list[l][0] : 0xffffffffu; }
static uint32_t fake_list_next(void *unused, int32_t *ref) { (void)unused; int l = *ref >> 8, k = (*ref & 0xff) + 1; *ref = l << 8 | k; return k < g_v5_list_n[l] ? g_v5_list[l][k] : 0xffffffffu; }
static void fake_teleport(uint64_t o, uint64_t flag, uint64_t fix) { v5_rec(R_TELEPORT, (uint32_t)o, (uint32_t)flag, (uint32_t)(fix & 0xff)); }
static void fake_suspend(uint64_t u, uint64_t s) { v5_rec(R_SUSPEND, (uint32_t)u, (uint32_t)(s & 0xff), 0); }
static void fake_exit(uint64_t u) { v5_rec(R_EXIT, (uint32_t)u, 0, 0); }
static uint64_t fake_magic(uint64_t veh, const char *seat, uint64_t list) {
    int32_t ref; g_v5_magic_list_obj = fake_list_first((uint32_t)list, &ref);
    snprintf(g_v5_seat, sizeof g_v5_seat, "%s", seat ? seat : "");
    v5_rec(R_MAGIC, (uint32_t)veh, g_v5_magic_list_obj, (uint32_t)list);
    return 0;
}
static void fake_enter(uint64_t u, uint64_t veh, const char *seat) { (void)seat; v5_rec(R_ENTER, (uint32_t)u, (uint32_t)veh, 0); }
static void fake_equip(uint64_t u, uint64_t prof, uint64_t reset) { v5_rec(R_EQUIP, (uint32_t)u, (uint32_t)prof, (uint32_t)(reset & 0xff)); }
static void fake_damage(uint64_t e, uint64_t o) { v5_rec(R_DAMAGE, (uint32_t)o, (uint32_t)e, 0); }
static uint64_t g_v5_list_result;
static int g_v5_reverts;
static void fake_revert(void) { g_v5_reverts++; }
static uint64_t fake_volume_list(uint64_t v, uint64_t l, uint64_t all) { (void)v; (void)l; (void)all; return g_v5_list_result; }
static uint64_t fake_volume_object(uint64_t v, uint64_t o) { (void)v; return (o & 0xffff) < 8 ? (uint64_t)g_v5_inside[o & 0xffff] : 0; }

static void v5_exec(uintptr_t rva, size_t n) { DWORD old; VirtualProtect(g_ce + rva, n, PAGE_EXECUTE_READWRITE, &old); }
static void v5_jump(uintptr_t rva, void *fn) {
    v5_exec(rva, 14);
    uint8_t s[14] = {0xff, 0x25, 0, 0, 0, 0}; memcpy(s + 6, &fn, 8); memcpy(g_ce + rva, s, 14);
}
/* sub rsp,0x28 ; call <call_rva> -> jmp hook ; add rsp,0x28 ; ret. Returns the entry. */
static void *v5_caller(uintptr_t ret_rva, void *hook) {
    uintptr_t call = ret_rva - 5, entry = call - 4, far_rva = ret_rva + 0x40;
    v5_exec(entry, 0x60);
    uint8_t *p = g_ce + entry;
    p[0] = 0x48; p[1] = 0x83; p[2] = 0xec; p[3] = 0x28;
    p[4] = 0xe8; int32_t rel = (int32_t)(far_rva - ret_rva); memcpy(p + 5, &rel, 4);
    p[9] = 0x48; p[10] = 0x83; p[11] = 0xc4; p[12] = 0x28; p[13] = 0xc3;
    v5_jump(far_rva, hook);
    return g_ce + entry;
}
static bool v5_load_fixture(const char *name, uint8_t **pool_out, uint8_t **scen_out, uint8_t **names_out) {
    char path[256]; snprintf(path, sizeof path, "build/ce-coop4/fixtures/hs-%s.bin", name);
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END); long size = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)size); bool ok = b && fread(b, 1, (size_t)size, f) == (size_t)size; fclose(f);
    if (!ok) { free(b); return false; }
    uint32_t nc, ns, sc, gc, ss; memcpy(&nc, b + 4, 4); memcpy(&ns, b + 8, 4); memcpy(&sc, b + 12, 4); memcpy(&gc, b + 16, 4); memcpy(&ss, b + 20, 4);
    size_t gofs = ((size_t)sc * 92 + 0xfff) & ~(size_t)0xfff; /* globals after the scripts */
    size_t sofs = (gofs + (size_t)gc * 92 + 0xfff) & ~(size_t)0xfff; /* strings after the globals */
    uint8_t *pool = calloc(1, 0x38 + (size_t)nc * ns), *names = calloc(1, sofs + ss + 16), *scen = calloc(1, 0x600);
    b += 4; /* (C4H2 header has one more field than the layout below assumes) */
    memcpy(pool + 0x38, b + 20, (size_t)nc * ns);
    uint16_t stride = (uint16_t)ns, count = (uint16_t)nc; int32_t off = 0x38;
    memcpy(pool + 0x22, &stride, 2); memcpy(pool + 0x2e, &count, 2); memcpy(pool + 0x34, &off, 4);
    memcpy(names, b + 20 + (size_t)nc * ns, sc * 92);                 /* scripts at tag address 0x1000 */
    memcpy(names + gofs, b + 20 + (size_t)nc * ns + sc * 92, gc * 92);  /* globals at 0x1000 + gofs */
    int32_t v; v = (int32_t)sc; memcpy(scen + 0x49c, &v, 4); v = 0x1000; memcpy(scen + 0x4a0, &v, 4);
    v = (int32_t)gc; memcpy(scen + 0x4a8, &v, 4); v = 0x1000 + (int32_t)gofs; memcpy(scen + 0x4ac, &v, 4);
    memcpy(names + sofs, b + 20 + (size_t)nc * ns + (sc + gc) * 92, ss);   /* strings at 0x1000 + sofs */
    v = (int32_t)ss; memcpy(scen + 0x488, &v, 4); v = 0x1000 + (int32_t)sofs; memcpy(scen + 0x494, &v, 4);
    free(b - 4);
    *pool_out = pool; *scen_out = scen; *names_out = names;
    return true;
}
static void v5_set_players(int n) {
    memset(g_v5_players, 0, sizeof g_v5_players);
    uint16_t stride = 0xc20; int16_t count = 4; int32_t off = 0x38;
    memcpy(g_v5_players + 0x22, &stride, 2); memcpy(g_v5_players + 0x2e, &count, 2); memcpy(g_v5_players + 0x34, &off, 4);
    for (int i = 0; i < 4; i++) {
        /* v5_unit(k) is the scripts' player k: (players) is the slot order REVERSED
           (list_add prepends), so script player k sits in slot n-1-k (host = slot 0) */
        uint16_t salt = (uint16_t)(0xE100 + i); uint32_t u = i < n ? v5_unit(n - 1 - i) : 0xffffffffu;
        memcpy(g_v5_players + off + i * 0xc20, &salt, 2); memcpy(g_v5_players + off + i * 0xc20 + 0x64, &u, 4);
    }
    AT(uint8_t *, RVA_PLAYER_DATA) = g_v5_players;
}
static void v5_reset(void) { g_v5_logn = 0; g_v5_lists = 0; memset(g_v5_inside, 0, sizeof g_v5_inside); for (int i = 0; i < 8; i++) *(uint32_t *)(g_v5_obj[i] + 0xd8) = 0xffffffffu; }

static void test_party_size(void) {
    CHECK(c4_parse_party_size("3\r\n", 3) == 3);
    CHECK(c4_parse_party_size("\xef\xbb\xbf" "2", 4) == 2);   /* UTF-8 BOM from PowerShell */
    CHECK(c4_parse_party_size(" 4 ", 3) == 4);
    CHECK(c4_parse_party_size("5", 1) == 4 && c4_parse_party_size("34", 2) == 4 && c4_parse_party_size("", 0) == 4);
    CHECK(c4_parse_party_size("x", 1) == 4 && c4_parse_party_size("1", 1) == 4);
    c4_set_party_size(3);
    CHECK(g_party_size == 3 && k_party_min_new[6] == 3 && k_party_count_new[1] == 3 && k_meta_new[1] == 0x7);
    CHECK(memcmp(k_party_min_new, k_party_min_old, 6) == 0 && k_party_count_new[0] == 0xb8);
    c4_set_party_size(2);
    CHECK(k_party_min_new[6] == 2 && k_party_count_new[1] == 2 && k_meta_new[1] == 0x3); /* stock two-player values */
    c4_set_party_size(9);
    CHECK(g_party_size == 4 && k_party_min_new[6] == 4 && k_meta_new[1] == 0xf);
}

static void test_v5(void) {
    test_party_size();
    uint8_t *saved_players = AT(uint8_t *, RVA_PLAYER_DATA);
    v5_jump(RVA_OBJECT_GET, (void *)fake_object_get); v5_jump(RVA_UNIT_PLAYER, (void *)fake_unit_player);
    v5_jump(RVA_PLAYER_PLACE, (void *)fake_player_place); v5_jump(RVA_INTERP_RESET, (void *)fake_interp);
    v5_jump(RVA_GAME_REVERT, (void *)fake_revert);
    v5_jump(RVA_LIST_NEW, (void *)fake_list_new); v5_jump(RVA_LIST_ADD, (void *)fake_list_add);
    v5_jump(RVA_LIST_FIRST, (void *)fake_list_first); v5_jump(RVA_LIST_NEXT, (void *)fake_list_next);
    o_teleport_flag = fake_teleport; o_suspend = fake_suspend; o_exit_vehicle = fake_exit; o_load_magic = fake_magic;
    o_enter_vehicle = fake_enter; o_add_equipment = fake_equip; o_damage = fake_damage;
    o_volume_list = fake_volume_list; o_volume_object = fake_volume_object;
    typedef void (*Call3)(uint64_t, uint64_t, uint64_t);
    typedef uint64_t (*CallVto)(uint64_t, uint64_t);
    Call3 call_teleport = (Call3)v5_caller(RET_OBJECT_TELEPORT, (void *)hk_teleport_flag);
    Call3 call_equip = (Call3)v5_caller(RET_ADD_EQUIPMENT, (void *)hk_add_equipment);
    CallVto call_vto = (CallVto)v5_caller(RET_VOLUME_TEST_OBJECT, (void *)hk_volume_test_object);
    const uint32_t p0 = v5_unit(0), p1 = v5_unit(1), p2 = v5_unit(2), p3 = v5_unit(3);

    /* object_teleport on player0: players 3 and 4 go to the same flag (placement flag 1) */
    v5_set_players(4); v5_reset();
    call_teleport(p0, 7, 1);
    CHECK(v5_count(R_TELEPORT, p0) == 1 && v5_count(R_TELEPORT, p2) == 1 && v5_count(R_TELEPORT, p3) == 1 && v5_count(R_TELEPORT, p1) == 0);
    CHECK(v5_count(R_INTERP, p2) == 1 && v5_count(R_INTERP, p3) == 1);
    CHECK(g_v5_log[1][2] == 7 && g_v5_log[1][3] == 1);
    v5_reset(); call_teleport(p1, 7, 1);            /* player1: the scripts handle it */
    CHECK(v5_count(R_TELEPORT, 0xffffffffu) == 1);
    v5_reset(); hk_teleport_flag(p0, 7, 1);          /* not from object_teleport (e.g. the yank): untouched */
    CHECK(v5_count(R_TELEPORT, 0xffffffffu) == 1);
    v5_set_players(2); v5_reset(); call_teleport(p0, 7, 1); /* two players: nothing extra */
    CHECK(v5_count(R_TELEPORT, 0xffffffffu) == 1);
    v5_set_players(3); v5_reset(); call_teleport(p0, 7, 1); /* three players: one follower */
    CHECK(v5_count(R_TELEPORT, 0xffffffffu) == 2 && v5_count(R_TELEPORT, p2) == 1);

    /* unit_suspended */
    v5_set_players(4); v5_reset();
    hk_suspend(p0, 1);
    CHECK(v5_count(R_SUSPEND, p0) == 1 && v5_count(R_SUSPEND, p2) == 1 && v5_count(R_SUSPEND, p3) == 1 && v5_count(R_SUSPEND, p1) == 0);
    /* unit_exit_vehicle: only followers riding player0's vehicle */
    v5_reset();
    *(uint32_t *)(g_v5_obj[1] + 0xd8) = 0xE0000006u; *(uint32_t *)(g_v5_obj[3] + 0xd8) = 0xE0000006u; *(uint32_t *)(g_v5_obj[4] + 0xd8) = 0xE0000007u;
    hk_exit_vehicle(p0);
    CHECK(v5_count(R_EXIT, p0) == 1 && v5_count(R_EXIT, p2) == 1 && v5_count(R_EXIT, p3) == 0);
    /* vehicle_load_magic: followers board a free seat of the same kind, one list each */
    v5_reset();
    int32_t list = fake_list_new(); fake_list_add((uint32_t)list, p0);
    hk_load_magic(0xE0000006u, "P-riderLF", (uint32_t)list);
    CHECK(v5_count(R_MAGIC, 0xE0000006u) == 3);
    CHECK(g_v5_log[1][2] == p2 && g_v5_log[2][2] == p3 && strcmp(g_v5_seat, "p-rider") == 0);
    v5_reset();                                      /* (players) list: everyone already in it */
    list = fake_list_new(); fake_list_add((uint32_t)list, p0); fake_list_add((uint32_t)list, p1);
    fake_list_add((uint32_t)list, p2); fake_list_add((uint32_t)list, p3);
    hk_load_magic(0xE0000006u, "p-riderlf", (uint32_t)list);
    CHECK(v5_count(R_MAGIC, 0xffffffffu) == 1);
    v5_reset();                                      /* a list without player0: untouched */
    list = fake_list_new(); fake_list_add((uint32_t)list, p1);
    hk_load_magic(0xE0000006u, "p-riderlf", (uint32_t)list);
    CHECK(v5_count(R_MAGIC, 0xffffffffu) == 1);
    /* unit_enter_vehicle */
    v5_reset();
    hk_enter_vehicle(p0, 0xE0000007u, "W-driver");
    CHECK(v5_count(R_ENTER, p0) == 1 && v5_count(R_MAGIC, 0xE0000007u) == 2 && strcmp(g_v5_seat, "w-") == 0);
    /* starting profiles shaped like a10's: 0-2 empty (1 = a10_coop_profile), 3-4 pistol */
    static uint8_t eq_scen[0x400], eq_prof[5 * 0x68], eq_time[0x10];
    for (int i = 0; i < 5; i++) { memset(eq_prof + i * 0x68 + 0x34, 0xff, 4); memset(eq_prof + i * 0x68 + 0x48, 0xff, 4); }
    memset(eq_prof + 3 * 0x68 + 0x34, 0x11, 4); memset(eq_prof + 4 * 0x68 + 0x34, 0x11, 4);
    *(int32_t *)(eq_scen + 0x348) = 5; *(int32_t *)(eq_scen + 0x34c) = 0x1000;
    AT(uint8_t *, RVA_SCENARIO) = eq_scen; AT(uint8_t *, RVA_GAME_TIME) = eq_time;
    AT(int64_t, RVA_TAG_BASE) = 0; AT(int64_t, RVA_TAG_MEMORY) = (int64_t)(intptr_t)eq_prof - 0x1000;
    InterlockedIncrement(&g_map_gen);
    Call3 call_spawn = (Call3)v5_caller(RET_SPAWN_EQUIPMENT, (void *)hk_add_equipment);
    /* player_add_equipment, only from the script native */
    v5_reset();
    *(int32_t *)(eq_time + 0xc) = 4000;
    call_equip(p0, 3, 1);
    CHECK(v5_count(R_EQUIP, p0) == 1 && v5_count(R_EQUIP, p2) == 1 && v5_count(R_EQUIP, p3) == 1);
    v5_reset(); hk_add_equipment(p0, 3, 1);
    CHECK(v5_count(R_EQUIP, 0xffffffffu) == 1);
    /* 0.7.3 respawn: the empty co-op profile is followed by the scripts' armed one */
    v5_reset(); *(int32_t *)(eq_time + 0xc) = 5000;
    call_spawn(p1, 1, 1);
    CHECK(v5_count(R_EQUIP, p1) == 2 && g_v5_log[0][2] == 1 && g_v5_log[1][2] == 3 && g_v5_log[1][3] == 0);
    v5_reset(); call_spawn(p1, 3, 1);                /* a profile with a weapon: stock */
    CHECK(v5_count(R_EQUIP, 0xffffffffu) == 1);
    v5_reset(); *(int32_t *)(eq_time + 0xc) = 3000;  /* reverted to before the armory */
    call_spawn(p1, 1, 1);
    CHECK(v5_count(R_EQUIP, 0xffffffffu) == 1);
    v5_reset(); *(int32_t *)(eq_time + 0xc) = 5000; InterlockedIncrement(&g_map_gen); /* next level */
    call_spawn(p1, 1, 1);
    CHECK(v5_count(R_EQUIP, 0xffffffffu) == 1);
    v5_reset(); call_spawn(p1, 9, 1);                /* index past the table: untouched */
    CHECK(v5_count(R_EQUIP, 0xffffffffu) == 1);
    AT(uint8_t *, RVA_SCENARIO) = NULL; AT(uint8_t *, RVA_GAME_TIME) = NULL;

    /* 0.5.2: all-player tests keep the stock answer (R3-11: no gather, nobody placed) */
    v5_reset(); g_v5_list_result = 0;
    list = fake_list_new();
    for (int i = 0; i < 4; i++) fake_list_add((uint32_t)list, v5_unit(i));
    g_v5_inside[3] = 1;                              /* one player inside, three outside */
    CHECK((hk_volume_test_list(12, (uint32_t)list, 1) & 0xff) == 0 && v5_count(R_PLACE, 0xffffffffu) == 0);
    g_v5_list_result = 1;
    CHECK((hk_volume_test_list(12, (uint32_t)list, 1) & 0xff) == 1);

    /* lethal volumes from the real maps' syntax (fixtures from tools/Export-CeScriptFixtures.py) */
    uint8_t *pool, *scen, *names;
    if (v5_load_fixture("a10", &pool, &scen, &names)) {
        AT(uint8_t *, RVA_HS_SYNTAX) = pool; AT(uint8_t *, RVA_SCENARIO) = scen;
        AT(int64_t, RVA_TAG_BASE) = 0; AT(int64_t, RVA_TAG_MEMORY) = (int64_t)(intptr_t)names - 0x1000;
        InterlockedIncrement(&g_map_gen);
        v5_set_players(4); v5_reset(); g_v5_reverts = 0;
        g_v5_inside[3] = 1;                                   /* player 3 trapped in blam_burn_trap (volume 39) */
        call_vto(39, p0);                                     /* the script tests player0 after the door closes */
        CHECK(g_lethal_count == 1 && g_lethal[0].kind == C4_LETHAL_REVERT && g_v5_reverts == 1);
        v5_reset(); g_v5_reverts = 0; g_v5_inside[2] = 1;     /* only player 2 inside: the script's own test covers it */
        call_vto(39, p0);
        CHECK(g_v5_reverts == 0);
        v5_reset(); g_v5_reverts = 0; call_vto(39, p0);       /* nobody trapped */
        CHECK(g_v5_reverts == 0 && v5_count(R_DAMAGE, 0xffffffffu) == 0);
    } else printf("NOTE no a10 script fixture; revert simulation skipped\n");
    if (v5_load_fixture("c20", &pool, &scen, &names)) {
        AT(uint8_t *, RVA_HS_SYNTAX) = pool; AT(uint8_t *, RVA_SCENARIO) = scen;
        AT(int64_t, RVA_TAG_BASE) = 0; AT(int64_t, RVA_TAG_MEMORY) = (int64_t)(intptr_t)names - 0x1000;
        InterlockedIncrement(&g_map_gen);
        v5_set_players(4); v5_reset();
        g_v5_inside[2] = 1; g_v5_inside[3] = 1; g_v5_inside[4] = 0; /* players 2 and 3 in fall_killer1 (volume 144) */
        call_vto(144, p0);
        CHECK(g_lethal_count == 5);
        /* c20's player-2 lines sit under the never-true coop global: the mod covers player 2 and 3 */
        CHECK(v5_count(R_DAMAGE, p1) == 1 && v5_count(R_DAMAGE, p2) == 1 && v5_count(R_DAMAGE, p3) == 0);
        v5_reset(); g_v5_inside[2] = 1; call_vto(144, p1);    /* the test of player1 triggers nothing */
        CHECK(v5_count(R_DAMAGE, 0xffffffffu) == 0);
        v5_reset(); g_v5_inside[2] = 1; hk_volume_test_object(144, p0); /* not from the script native */
        CHECK(v5_count(R_DAMAGE, 0xffffffffu) == 0);
        v5_reset(); g_v5_inside[3] = 1; call_vto(10, p0);     /* a volume no rule names */
        CHECK(v5_count(R_DAMAGE, 0xffffffffu) == 0);
    } else printf("NOTE no c20 script fixture; lethal TEST simulation skipped\n");
    if (v5_load_fixture("c40", &pool, &scen, &names)) {
        AT(uint8_t *, RVA_HS_SYNTAX) = pool; AT(uint8_t *, RVA_SCENARIO) = scen;
        AT(int64_t, RVA_TAG_MEMORY) = (int64_t)(intptr_t)names - 0x1000;
        InterlockedIncrement(&g_map_gen);
        v5_set_players(4); v5_reset(); g_v5_list_result = 1;
        list = fake_list_new(); for (int i = 0; i < 4; i++) fake_list_add((uint32_t)list, v5_unit(i));
        hk_volume_test_list(81, (uint32_t)list, 0);            /* (sleep_until (volume_test_objects kill_box_1 (players))) */
        c4_lethal_refresh();                                   /* (the hooks refresh lazily on the first rule lookup) */
        CHECK(g_lethal_count == 4 && g_last_volume == 81);
        uint32_t effect = 0;
        for (int i = 0; i < g_lethal_count; i++) if (g_lethal[i].volume == 81) effect = g_lethal[i].effect;
        v5_reset(); g_v5_inside[2] = 1; g_v5_inside[4] = 1;    /* players 2 and 4 in the kill box */
        hk_damage_object(effect, p0);                          /* the script kills player0 */
        CHECK(v5_count(R_DAMAGE, p0) == 1 && v5_count(R_DAMAGE, p1) == 1 && v5_count(R_DAMAGE, p3) == 1 && v5_count(R_DAMAGE, p2) == 0);
        v5_reset(); g_v5_inside[2] = 1; hk_damage_object(effect + 1, p0); /* another effect: no rule */
        CHECK(v5_count(R_DAMAGE, 0xffffffffu) == 1);
    } else printf("NOTE no c40 script fixture; lethal WAKE simulation skipped\n");
    AT(uint8_t *, RVA_HS_SYNTAX) = NULL; AT(uint8_t *, RVA_SCENARIO) = NULL;
    AT(uint8_t *, RVA_PLAYER_DATA) = saved_players;
    g_last_volume = -1;
}

#include "ce_coop4_dev_tests.inc"

/* ---------- Kit11: authority snapshot publication through the real fill path ---------- */
static void test_auth_publish(void) {
    C4AuthSnapshot snap;
    const int logical[4] = {0, 1, 2, 3};

    /* a clean host session */
    make_session(0, logical, 0);
    *(int32_t *)(g_peer + 0x50) = 4; /* channel count (make_session leaves it zero) */
    AT(int32_t, RVA_ROLE) = 0;
    AT(int16_t, RVA_COUNT) = 4;
    AT(uint8_t, RVA_IS_HOST) = 1;
    g_loading = false;
    g_pending.active = false;
    g_ctx_seen = true;
    g_ctx_host = 1;
    g_ctx_client = 0;
    c4_auth_publish("test_host", true);
    CHECK(c4_overlay_snapshot(&snap));
    CHECK(snap.host_authorized);
    CHECK(snap.local_logical == 0 && snap.members == 4 && snap.master_channel == 0 && snap.channel_count == 4);
    CHECK(snap.member[1].connected && snap.member[1].inverse_ok);
    CHECK(snap.generation >= 1);
    CHECK(C4ValidateAuthSnapshot(&snap, NULL) == 0);

    /* an unchanged world keeps the generation: the publisher contract holds */
    uint32_t gen = snap.generation;
    c4_auth_publish("test_host_again", true);
    CHECK(c4_overlay_snapshot(&snap) && snap.generation == gen);

    /* a client PC: fully valid snapshot, never host-authorized */
    make_session(2, logical, 0);
    *(int32_t *)(g_peer + 0x50) = 4;
    AT(int32_t, RVA_ROLE) = 2;
    AT(uint8_t, RVA_IS_HOST) = 0;
    g_ctx_host = 0;
    g_ctx_client = 1;
    c4_auth_publish("test_client", true);
    CHECK(c4_overlay_snapshot(&snap));
    CHECK(!snap.host_authorized && snap.local_logical == 2);
    CHECK(C4ValidateAuthSnapshot(&snap, NULL) == 0);

    /* a peer that claims host mid-migration: refused, not guessed */
    AT(uint8_t, RVA_IS_HOST) = 1;
    c4_auth_publish("test_migration", true);
    CHECK(c4_overlay_snapshot(&snap) && !snap.host_authorized);
    CHECK(C4ValidateAuthSnapshot(&snap, NULL) & C4_AUTH_F_MIGRATE);
    AT(uint8_t, RVA_IS_HOST) = 0;

    /* a channel count beyond the readable table refuses the whole snapshot */
    make_session(0, logical, 0);
    *(int32_t *)(g_peer + 0x50) = C4_AUTH_MAX_CHANNELS + 1;
    AT(int32_t, RVA_ROLE) = 0;
    AT(uint8_t, RVA_IS_HOST) = 1;
    g_ctx_host = 1;
    g_ctx_client = 0;
    c4_auth_publish("test_span", true);
    CHECK(c4_overlay_snapshot(&snap) && !snap.host_authorized);
    CHECK(C4ValidateAuthSnapshot(&snap, NULL) & C4_AUTH_F_SPAN);

    /* no session at all: published but refused */
    AT(uint8_t *, RVA_SESSION_PTR) = NULL;
    c4_auth_publish("test_none", true);
    CHECK(c4_overlay_snapshot(&snap) && !snap.host_authorized);
    CHECK(C4ValidateAuthSnapshot(&snap, NULL) & C4_AUTH_F_WRAPPER);

    /* the overlay diagnostics sink is safe with no log open (c4_event drops it) */
    c4_overlay_event("\"event\":\"overlay_test\"");
}

/* ---------- 0.6.0: read-only record trace (Kit11 transport research) ---------- */
static void test_rec_trace(void) {
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    GetTempPathW(MAX_PATH, dir); GetTempFileNameW(dir, L"c4t", 0, path);
    HANDLE saved_log = g_log;
    g_log = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    CHECK(g_log != INVALID_HANDLE_VALUE);
    static uint8_t rec[REC_STRIDE], queue[2 * REC_STRIDE], game_time[0x40];
    AT(uint8_t *, RVA_SESSION_PTR) = (uint8_t *)(uintptr_t)0x1000; /* never dereferenced by the trace */
    AT(int32_t, RVA_NEXT_TICK) = 901; AT(int32_t, RVA_APPLIED) = 55; AT(uint8_t, RVA_NET_PATH) = 1;
    AT(uint8_t *, RVA_GAME_TIME) = game_time; *(int32_t *)(game_time + 0xc) = C4_CANARY_TICKS * 7;
    LONG logged = g_rec_code_logged, conflicts = g_rec_code_conflicts;
    /* plain tick records are remembered but not logged */
    *(int32_t *)(rec + REC_CODE) = 0; *(int32_t *)(rec + REC_TICK) = 900;
    c4_rec_trace("ser", rec);
    CHECK(g_rec_code_logged == logged);
    /* the revert barrier is logged once; resends are silent */
    *(int32_t *)(rec + REC_CODE) = 7; *(int32_t *)(rec + REC_TICK) = 901;
    c4_rec_trace("ser", rec); c4_rec_trace("ser", rec); c4_rec_trace("ser", rec);
    CHECK(g_rec_code_logged == logged + 1 && g_rec_code_conflicts == conflicts);
    /* the same record number with another code is a conflict and is logged */
    *(int32_t *)(rec + REC_CODE) = 0;
    c4_rec_trace("des", rec);
    CHECK(g_rec_code_logged == logged + 2 && g_rec_code_conflicts == conflicts + 1);
    /* an unknown code is logged as such */
    *(int32_t *)(rec + REC_CODE) = 6; *(int32_t *)(rec + REC_TICK) = 902;
    c4_rec_trace("des", rec);
    CHECK(g_rec_code_logged == logged + 3);
    /* a new session starts a new stream: the old numbers are forgotten */
    AT(uint8_t *, RVA_SESSION_PTR) = (uint8_t *)(uintptr_t)0x2000;
    *(int32_t *)(rec + REC_CODE) = 7; *(int32_t *)(rec + REC_TICK) = 901;
    c4_rec_trace("des", rec);
    CHECK(g_rec_code_logged == logged + 4 && g_rec_code_conflicts == conflicts + 1);
    /* the trace only reads: record and counters are untouched */
    CHECK(*(int32_t *)(rec + REC_CODE) == 7 && *(int32_t *)(rec + REC_TICK) == 901);
    CHECK(AT(int32_t, RVA_NEXT_TICK) == 901 && AT(int32_t, RVA_APPLIED) == 55 && AT(uint8_t, RVA_NET_PATH) == 1);

    /* apply-queue head as the canary reports it */
    AT(int32_t, RVA_APPLYQ_COUNT) = 0; AT(uint8_t *, RVA_APPLYQ_PTR) = queue;
    CHECK(c4_applyq_head() == -1);
    *(int32_t *)(queue + REC_TICK) = 4321; AT(int32_t, RVA_APPLYQ_COUNT) = 2;
    CHECK(c4_applyq_head() == 4321);
    AT(uint8_t *, RVA_APPLYQ_PTR) = NULL;
    CHECK(c4_applyq_head() == -1);
    AT(uint8_t *, RVA_APPLYQ_PTR) = queue;
    g_canary_last_tick = -1;
    LONG can = g_canary_logged;
    c4_canary();
    CHECK(g_canary_logged == can + 1);

    /* the lines really written */
    static char text[8192]; DWORD got = 0;
    SetFilePointer(g_log, 0, NULL, FILE_BEGIN);
    CHECK(ReadFile(g_log, text, sizeof text - 1, &got, NULL)); text[got] = 0;
    CHECK(strstr(text, "{\"event\":\"rec_code\",\"role\":\"ser\",\"rec\":901,\"code\":7,\"kind\":\"barrier\",\"conflict\":false,\"tick\":1050,\"next_rec\":901,\"applied\":55,") != NULL);
    CHECK(strstr(text, "\"role\":\"des\",\"rec\":901,\"code\":0,\"kind\":\"tick\",\"conflict\":true") != NULL);
    CHECK(strstr(text, "\"rec\":902,\"code\":6,\"kind\":\"unknown\"") != NULL);
    CHECK(strstr(text, "\"next_rec\":901,\"applyq_head\":4321,\"applied\":55,\"net\":1}") != NULL);
    int lines = 0; for (DWORD i = 0; i < got; i++) lines += text[i] == '\n';
    CHECK(lines == 5); /* four rec_code events and one canary */
    /* A load trace snapshots the last input and upcoming queue without consuming
       it. The first input after a late tick reset must retain its exact record. */
    LONG saved_gen = g_map_gen;
    c4_edge_trace(1050, true, 4320);
    c4_edge_load();
    g_map_gen++;
    c4_edge_trace(1050, true, 4321); /* candidate late old-world inject */
    c4_edge_trace(0, true, 4322);    /* first new-world input */
    CHECK(AT(int32_t, RVA_APPLIED) == 55 && AT(int32_t, RVA_APPLYQ_COUNT) == 2 && c4_applyq_head() == 4321);
    SetFilePointer(g_log, 0, NULL, FILE_BEGIN);
    CHECK(ReadFile(g_log, text, sizeof text - 1, &got, NULL)); text[got] = 0;
    CHECK(strstr(text, "\"phase\":\"unload_last_input\"") && strstr(text, "\"phase\":\"last_before_reset\""));
    CHECK(strstr(text, "\"tick\":0,\"had\":1,\"rec\":4322") && strstr(text, "\"queue\":[[4321,"));
    CHECK(!c4_span_readable((void *)(uintptr_t)1, 0x14));
    g_map_gen = saved_gen;
    CloseHandle(g_log); g_log = saved_log;
    AT(uint8_t *, RVA_SESSION_PTR) = NULL; AT(uint8_t *, RVA_GAME_TIME) = NULL;
    AT(int32_t, RVA_NEXT_TICK) = 0; AT(int32_t, RVA_APPLIED) = 0; AT(uint8_t, RVA_NET_PATH) = 0;
    AT(int32_t, RVA_APPLYQ_COUNT) = 0; AT(uint8_t *, RVA_APPLYQ_PTR) = NULL;
}

/* ---------- public beta: log decoration and engine-text scrubbing ---------- */
static void test_beta_logging(void) {
    char line[128];
    strcpy(line, "{\"event\":\"x\",\"a\":1}");
    int n = c4_decorate_line(line, (int)strlen(line), sizeof line, 7, 1234);
    CHECK(n == (int)strlen(line) && !strcmp(line, "{\"event\":\"x\",\"a\":1,\"log_seq\":7,\"log_ms\":1234}"));
    strcpy(line, "{}");
    n = c4_decorate_line(line, 2, sizeof line, 1, 2);
    CHECK(!strcmp(line, "{\"log_seq\":1,\"log_ms\":2}") && n == (int)strlen(line));
    strcpy(line, "not json");
    CHECK(c4_decorate_line(line, 8, sizeof line, 1, 2) == 8 && !strcmp(line, "not json"));
    char tight[24] = "{\"event\":\"x\"}"; /* no room: left as it was */
    CHECK(c4_decorate_line(tight, (int)strlen(tight), sizeof tight, 1, 2) == 13 && !strcmp(tight, "{\"event\":\"x\"}"));

    char s[200];
    strcpy(s, "peer 192.168.1.20:3074 joined");
    c4_scrub_text(s); CHECK(!strcmp(s, "peer xxx.xxx.x.xx:3074 joined"));
    strcpy(s, "xuid 2535412345678901 tick 4294967294 v1.2.3");
    c4_scrub_text(s); CHECK(!strcmp(s, "xuid ################ tick 4294967294 v1.2.3"));
    strcpy(s, "C:\\Users\\Some Name\\AppData x");
    c4_scrub_text(s); CHECK(!strcmp(s, "C:\\Users\\*********\\AppData x"));
    strcpy(s, "C:\\Users\\alice/AppData");
    c4_scrub_text(s); CHECK(!strcmp(s, "C:\\Users\\*****/AppData"));
    strcpy(s, "~MP~ OnClientJoind SessionID {00000000-0000-0000-0000-000000000000}:0 ClientID :3");
    c4_scrub_text(s); CHECK(!strcmp(s, "~MP~ OnClientJoind SessionID {00000000-0000-0000-0000-000000000000}:0 ClientID :3"));
    strcpy(s, "build 1234.1.1.1 ok");
    c4_scrub_text(s); CHECK(!strcmp(s, "build 1234.1.1.1 ok"));
}

int wmain(int argc, wchar_t **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    g_ce = VirtualAlloc(NULL, 0x2f00000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_coop_obj = calloc(1, 0x100); g_peer = calloc(1, 0x400); g_channels = calloc(4, CHANNEL_STRIDE); g_outer = calloc(1, 0x100);
    if (!g_ce || !g_coop_obj || !g_peer || !g_channels || !g_outer) return 2;
    (void)&c4_open_log; (void)&write_code; /* used only by the DLL build */
    c4_init_fake_wrap();
    test_host();
    test_client();
    test_v3();
    test_v4();
    test_v53();
    test_v5();
    test_auth_publish();
    test_rec_trace();
    test_beta_logging();
#if C4_K11_TRANSPORT
    test_dev_sim();
#elif C4_KIT11_DEV
    { C4DevStatus st; CHECK(c4_dev_status(&st) && !st.available && st.gate == C4_DEV_GATE_TRANSPORT); /* Dev without the transport: nothing can be queued */
      CHECK(c4_dev_request(C4_DEV_OP_REVERT, 0) == C4_DEV_GATE_TRANSPORT); }
#endif
    CHECK(g_getter_bad == 0); /* every message read above went through get(obj, wrapper) */
    if (argc > 1) engine_test(argv[1]);
    else printf("SKIP engine test (no halo1.dll path given)\n");
    if (failures) { printf("%d failure(s)\n", failures); return 1; }
    printf("PASS ce_coop4 simulation%s\n", argc > 1 ? " + real engine" : "");
    return 0;
}
