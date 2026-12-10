/* 0.6.1 Dev commands: four simulated PCs (host + three clients) driven through the
   REAL hooks (hk_inject, hk_record, hk_tick_ser, hk_tick_des, hk_handler, hk_dequeue)
   in the fake image. Each PC has its own copy of the transport state and of a small
   world (game tick, simulation RNG, player objects, save/revert flags). Only the
   engine's bit I/O, record recorder/dequeue and the four engine functions a command
   calls are substitutes; binding, wire, admission, the apply point and the ack path
   are the shipping code. The real serializer, bit I/O and receive loop are covered by
   test_engine_transport / test_engine_dev against the mapped engine. */
#if C4_K11_TRANSPORT
#define DS_BASE 5000
#define DS_WIRE 640
static uint8_t ds_wire[DS_WIRE][40]; static unsigned ds_wire_len[DS_WIRE];
static void ds_bit_write(void *bits, const void *src, int32_t n) {
    FakeBits *b = bits; const uint8_t *s = src;
    for (int32_t i = 0; i < n; i++, b->bit++) {
        if (b->bit >= b->capacity * 8u) { b->overflow = 1; return; }
        uint8_t mask = (uint8_t)(0x80u >> (b->bit & 7u));
        if ((s[i >> 3] >> (7 - (i & 7))) & 1) b->buffer[b->bit >> 3] |= mask; else b->buffer[b->bit >> 3] &= (uint8_t)~mask;
    }
}
static void ds_bitcopy(void *dst, int32_t dst_bit, void *src, int32_t src_bit, int32_t n) {
    uint8_t *d = dst; const uint8_t *s = src;
    for (int32_t i = 0; i < n; i++) {
        int32_t sb = src_bit + i, db = dst_bit + i;
        uint8_t mask = (uint8_t)(0x80u >> (db & 7));
        if ((s[sb >> 3] >> (7 - (sb & 7))) & 1) d[db >> 3] |= mask; else d[db >> 3] &= (uint8_t)~mask;
    }
}
static void ds_tick_ser(void *self, void *holder, void *bits) {
    (void)self; uint8_t *rec = *(uint8_t **)holder;
    ds_bit_write(bits, rec + REC_CODE, 32); ds_bit_write(bits, rec + REC_TICK, 32);
}
static void ds_tick_des(void *self, void *bits, void *holder) {
    (void)self; FakeBits *b = bits; uint8_t *rec = *(uint8_t **)holder;
    ds_bitcopy(rec + REC_CODE, 0, b->buffer, (int32_t)b->bit, 32); b->bit += 32;
    ds_bitcopy(rec + REC_TICK, 0, b->buffer, (int32_t)b->bit, 32); b->bit += 32;
}
static void ds_act_ser(void *act, void *bits) { ds_bit_write(bits, act, 8); }
static void ds_act_des(void *act, void *bits) { FakeBits *b = bits; ds_bitcopy(act, 0, b->buffer, (int32_t)b->bit, 8); b->bit += 8; }

typedef struct {
    C4K11Peer peers[C4_MAX_PLAYERS]; C4K11CodeSlot formats[C4_RING]; C4K11Slot received[C4_RING]; C4K11HostSlot host[C4_RING];
    C4DevTx tx; C4DevRx rx;
#if C4_KIT11_DEV
    C4DevStatus pub; LONG flags_gen;
#endif
    void *k_session, *k_peer, *k_table; uint32_t identity; bool failed, phase_bad, tick_had; int32_t tick_rec;
    C4Client cl[C4_MAX_PLAYERS];
    int32_t tick, next_rec, expected; uint32_t rng;
    uint8_t queue[32][REC_STRIDE]; int qn;
    uint8_t objects[8][0x400]; uint16_t save_req; uint8_t revert_flag;
    int places, teleports, saves, reverts, interps, ticks; int32_t input_seq; int32_t last_teleport_flag;
} DsPeer;
static DsPeer *ds_peer; static int ds_cur = -1;
static uint8_t ds_time[0x40], ds_queue[32][REC_STRIDE], ds_hdr[0x38 + 8 * 0xc], ds_pool[0x34 + 8 * 0x400];
static bool ds_record_on = true, ds_place_ok = true, ds_host_loading;
#if C4_KIT11_DEV
static bool ds_save_blocked;
#endif
static void ds_save_ctx(void) {
    DsPeer *p = &ds_peer[ds_cur];
    memcpy(p->peers, g_k11_peers, sizeof p->peers); memcpy(p->formats, g_k11_formats, sizeof p->formats);
    memcpy(p->received, g_k11_received, sizeof p->received); memcpy(p->host, g_k11_host, sizeof p->host);
    p->tx = g_dev_tx; p->rx = g_dev_rx;
#if C4_KIT11_DEV
    p->pub = g_dev_pub; p->flags_gen = g_dev_flags_gen;
#endif
    p->k_session = g_k11_session; p->k_peer = g_k11_peer; p->k_table = g_k11_table; p->identity = g_k11_identity;
    p->failed = g_k11_failed; p->phase_bad = g_k11_phase_bad; p->tick_had = g_tick_had; p->tick_rec = g_tick_rec;
    memcpy(p->cl, g_cl, sizeof p->cl);
    p->tick = *(int32_t *)(ds_time + 0xc); p->next_rec = AT(int32_t, RVA_NEXT_TICK); p->rng = AT(uint32_t, RVA_GLOBAL_RNG);
    p->qn = AT(int32_t, RVA_APPLYQ_COUNT); memcpy(p->queue, ds_queue, sizeof p->queue);
    memcpy(p->objects, ds_pool + 0x34, sizeof p->objects);
    p->save_req = AT(uint16_t, 0x2b23704); p->revert_flag = AT(uint8_t, 0x2b23702);
}
static void ds_load_ctx(int i) {
    DsPeer *p = &ds_peer[i];
    const int logical[4] = {0, 1, 2, 3};
    make_session(i, logical, 0); *(int32_t *)(g_peer + 0x50) = 4;
    g_session_seen = g_outer; g_pending.active = false; g_ctx_seen = true;
    g_ctx_host = i == 0; g_ctx_client = i != 0; g_loading = i != 0 || ds_host_loading; /* clients never clear the host-only load tracker */
    AT(int32_t, RVA_ROLE) = i; AT(uint8_t, RVA_IS_HOST) = i == 0; AT(int16_t, RVA_COUNT) = 4; AT(int32_t, RVA_DEST) = i == 0 ? 1 : 0;
    memcpy(g_k11_peers, p->peers, sizeof p->peers); memcpy(g_k11_formats, p->formats, sizeof p->formats);
    memcpy(g_k11_received, p->received, sizeof p->received); memcpy(g_k11_host, p->host, sizeof p->host);
    g_dev_tx = p->tx; g_dev_rx = p->rx;
#if C4_KIT11_DEV
    g_dev_pub = p->pub; g_dev_flags_gen = p->flags_gen;
#endif
    g_k11_session = p->k_session; g_k11_peer = p->k_peer; g_k11_table = p->k_table; g_k11_identity = p->identity;
    g_k11_failed = p->failed; g_k11_phase_bad = p->phase_bad; g_tick_had = p->tick_had; g_tick_rec = p->tick_rec;
    memcpy(g_cl, p->cl, sizeof p->cl);
    *(int32_t *)(ds_time + 0xc) = p->tick; AT(int32_t, RVA_NEXT_TICK) = p->next_rec; AT(uint32_t, RVA_GLOBAL_RNG) = p->rng;
    memcpy(ds_queue, p->queue, sizeof p->queue); AT(int32_t, RVA_APPLYQ_COUNT) = p->qn; AT(uint8_t *, RVA_APPLYQ_PTR) = &ds_queue[0][0];
    memcpy(ds_pool + 0x34, p->objects, sizeof p->objects);
    AT(uint16_t, 0x2b23704) = p->save_req; AT(uint8_t, 0x2b23702) = p->revert_flag;
    g_have_deq = false;
}
static void ds_switch(int i) { if (ds_cur >= 0) ds_save_ctx(); ds_load_ctx(i); ds_cur = i; }

/* substitutes for the engine functions a command calls: they change this PC's world
   and, like the engine's placement search, consume the simulation RNG */
static uint64_t ds_place(uint32_t player, uint32_t near_unit, const float *pos) {
    DsPeer *p = &ds_peer[ds_cur];
    int slot = (int)(player & 0xffff);
    uint8_t *o = c4_object(v5_unit(slot));
    CHECK(o != NULL && (player >> 16) == (uint32_t)(0xE100 + slot)); /* the full datum handle, salt included */
    CHECK(near_unit == v5_unit(0));
    AT(uint32_t, RVA_GLOBAL_RNG) = AT(uint32_t, RVA_GLOBAL_RNG) * 0x19660du + 0x3c6ef35fu;
    p->places++;
    if (!ds_place_ok || !o) return 0;
    float at[3]; memcpy(at, pos, sizeof at);
    at[0] += 0.5f * (float)(slot + 1);
    memcpy(o + 0x18, at, sizeof at); memcpy(o + 0x5c, at, sizeof at);
    return 1;
}
static void ds_interp(uint64_t unit) { (void)unit; ds_peer[ds_cur].interps++; }
static void ds_teleport(uint64_t unit, uint64_t flag, uint64_t fix) {
    DsPeer *p = &ds_peer[ds_cur];
    uint8_t *o = c4_object((uint32_t)unit);
    CHECK(o != NULL && (fix & 0xff) == 1);
    float at[3] = {100.0f * (float)flag, 0, 0};
    if (o) { memcpy(o + 0x18, at, sizeof at); memcpy(o + 0x5c, at, sizeof at); }
    p->teleports++; p->last_teleport_flag = (int32_t)flag;
}
#if C4_KIT11_DEV
static void ds_game_save(void) { ds_peer[ds_cur].saves++; if (!ds_save_blocked) AT(uint16_t, 0x2b23704) = 0x101; }
#endif
static void ds_game_revert(void) { ds_peer[ds_cur].reverts++; AT(uint8_t, 0x2b23702) = 1; }

/* the stock recorder 0x571E0: number the record, queue it, SEND IT AT ONCE */
static void ds_send(int32_t r) {
    uint8_t rec[REC_STRIDE] = {0}, *rp = rec;
    *(int32_t *)(rec + REC_TICK) = r;
    CHECK(r >= DS_BASE && r < DS_BASE + DS_WIRE);
    uint8_t out[40]; memset(out, 0, sizeof out);
    FakeBits w; memset(&w, 0, sizeof w); w.buffer = out; w.capacity = sizeof out; w.write = 1;
    hk_tick_ser(NULL, &rp, &w);
    CHECK(!w.overflow && (w.bit & 7u) == 0 && *(int32_t *)(rec + REC_CODE) == 0); /* the engine's record is never changed */
    memcpy(ds_wire[r - DS_BASE], out, sizeof out); ds_wire_len[r - DS_BASE] = w.bit / 8;
}
static void ds_record(uint8_t *actions) {
    (void)actions;
    if (AT(int32_t, RVA_ROLE) != 0 || !ds_record_on) return;
    int32_t r = AT(int32_t, RVA_NEXT_TICK);
    AT(int32_t, RVA_NEXT_TICK) = r + 1;
    ds_send(r);
}
static uint64_t ds_dequeue(void *out) {
    (void)out;
    int32_t n = AT(int32_t, RVA_APPLYQ_COUNT);
    if (n <= 0) return 0;
    memmove(ds_queue[0], ds_queue[1], (size_t)(n - 1) * REC_STRIDE);
    AT(int32_t, RVA_APPLYQ_COUNT) = n - 1;
    return 1;
}
static void ds_inject(uint8_t *a, uint32_t *m) { (void)a; (void)m; uint8_t out[0x60]; hk_dequeue(out); } /* 0xAB13AC: the dequeue is inside the input stage */

static bool ds_block_of(int32_t r, C4K11Block *out) {
    unsigned len = ds_wire_len[r - DS_BASE];
    if (len != (64 + 16 + C4_K11_BLOCK_BITS) / 8) return false;
    return C4K11BlockUnpack(ds_wire[r - DS_BASE] + 10, r, &g_k11_caps, out) == C4_K11_BLK_OK;
}
/* host: one simulation tick. Returns the record created, or -1. */
static int32_t ds_host_tick(void) {
    ds_switch(0);
    int32_t r = AT(int32_t, RVA_NEXT_TICK);
    uint8_t actions[4][C4_ACTION_BYTES]; uint32_t m = 1;
    memset(actions, 0, sizeof actions);
    hk_inject(&actions[0][0], &m);
    hk_record(&actions[0][0]);
    bool created = AT(int32_t, RVA_NEXT_TICK) == r + 1;
    if (created) { *(int32_t *)(ds_time + 0xc) += 1; ds_peer[0].ticks++; } /* no record: the clients cannot run this tick either */
    return created ? r : -1;
}
/* client k: one datagram with record r arrives (resends and reordering allowed) */
static bool ds_deliver(int k, int32_t r) {
    ds_switch(k);
    uint8_t rec[REC_STRIDE] = {0}, *rp = rec, wrap[16]; FakeObj obj;
    uint8_t in[40]; memcpy(in, ds_wire[r - DS_BASE], sizeof in);
    FakeBits rd; memset(&rd, 0, sizeof rd); rd.buffer = in; rd.capacity = ds_wire_len[r - DS_BASE];
    hk_tick_des(NULL, &rd, &rp);
    make_wrapper(wrap, &obj, rec);
    if (!c4_k11_admit(wrap)) return false; /* refused before the stock in-order admission */
    DsPeer *p = &ds_peer[k];
    if (*(int32_t *)(rec + REC_TICK) != p->expected) return true; /* the engine admits strictly in order; a resend is dropped */
    int32_t n = AT(int32_t, RVA_APPLYQ_COUNT);
    CHECK(n < 32);
    memcpy(ds_queue[n], rec, REC_STRIDE); AT(int32_t, RVA_APPLYQ_COUNT) = n + 1; p->expected++;
    return true;
}
/* client k: one simulation tick if a record is queued */
static bool ds_client_tick(int k) {
    ds_switch(k);
    if (AT(int32_t, RVA_APPLYQ_COUNT) <= 0) return false;
    uint8_t actions[4][C4_ACTION_BYTES]; uint32_t m = 3;
    memset(actions, 0, sizeof actions);
    hk_inject(&actions[0][0], &m);
    hk_record(&actions[0][0]);
    *(int32_t *)(ds_time + 0xc) += 1; ds_peer[k].ticks++;
    return true;
}
/* client k -> host: `count` input packets, each carrying the capability/ack frame */
static void ds_inputs(int k, int count, bool legacy) {
    ds_switch(k);
    uint8_t frames[16]; int32_t seq0 = ds_peer[k].input_seq;
    CHECK(count <= 16);
    for (int i = 0; i < count; i++) frames[i] = legacy ? 0 : C4K11FrameChunk(seq0 + i, &g_k11_caps, g_dev_rx.ack_seq, g_dev_rx.ack_digest);
    ds_peer[k].input_seq += count;
    ds_switch(0);
    for (int i = 0; i < count; i++) {
        uint8_t pkt[C4_INPUT_BYTES], wrap[16]; FakeObj obj;
        make_packet(pkt, seq0 + i, -1, 0, 0); pkt[C4_PKT_FLAG_B] = 1; pkt[0x3a] = frames[i];
        make_wrapper(wrap, &obj, pkt);
        hk_handler(g_coop_obj, k, 11, 0, wrap, NULL, NULL, 0);
    }
}
/* one whole lockstep step: host tick, delivery to every client, client ticks, inputs back */
static int32_t ds_step(void) {
    int32_t r = ds_host_tick();
    for (int k = 1; k < 4; k++) {
        if (r >= 0) ds_deliver(k, r);
        ds_client_tick(k);
        ds_inputs(k, 4, false);
    }
    return r;
}
#if C4_KIT11_DEV
static bool ds_same_world(int a, int b) {
    ds_switch(0);
    return ds_peer[a].rng == ds_peer[b].rng && !memcmp(ds_peer[a].objects, ds_peer[b].objects, sizeof ds_peer[a].objects) &&
           ds_peer[a].save_req == ds_peer[b].save_req && ds_peer[a].revert_flag == ds_peer[b].revert_flag;
}
#endif

static void ds_setup(void) {
    ds_peer = calloc(4, sizeof *ds_peer);
    CHECK(ds_peer != NULL);
    memset(ds_wire, 0, sizeof ds_wire); memset(ds_wire_len, 0, sizeof ds_wire_len);
    /* engine substitutes */
    v5_jump(RVA_BITCOPY, (void *)ds_bitcopy); v5_jump(0x1503e0, (void *)ds_bit_write);
    v5_jump(RVA_ACT_SER, (void *)ds_act_ser); v5_jump(RVA_ACT_DES, (void *)ds_act_des);
    v5_jump(RVA_PLAYER_PLACE, (void *)ds_place); v5_jump(RVA_INTERP_RESET, (void *)ds_interp);
    v5_jump(RVA_GAME_REVERT, (void *)ds_game_revert);
#if C4_KIT11_DEV
    v5_jump(RVA_GAME_SAVE, (void *)ds_game_save);
#endif
    o_tick_ser = ds_tick_ser; o_tick_des = ds_tick_des; o_record = ds_record; o_inject = ds_inject; o_dequeue = ds_dequeue;
    o_handler = fake_handler; o_teleport_flag = ds_teleport;
    AT(int32_t, RVA_MSG_INPUT) = 11; AT(int32_t, RVA_MSG_TICK) = 12; AT(int32_t, RVA_MSG_META) = 13;
    /* world: four players, one unit each, objects in a pool the mod's own reader walks */
    v5_set_players(4);
    memset(ds_hdr, 0, sizeof ds_hdr); memset(ds_pool, 0, sizeof ds_pool);
    *(int16_t *)(ds_hdr + 0x2e) = 8; *(int32_t *)(ds_hdr + 0x34) = 0x38;
    for (int i = 0; i < 8; i++) { *(uint16_t *)(ds_hdr + 0x38 + i * 0xc) = 0xE000; *(int32_t *)(ds_hdr + 0x38 + i * 0xc + 8) = i * 0x400; }
    AT(uint8_t *, RVA_OBJECT_HEADERS) = ds_hdr; AT(uint8_t *, RVA_OBJECT_POOL) = ds_pool;
    AT(uint8_t *, RVA_GAME_TIME) = ds_time;
    static uint8_t scen[0x600], flags[3 * 0x5c];
    memset(scen, 0, sizeof scen); memset(flags, 0, sizeof flags);
    strcpy((char *)flags + 4, "start_flag"); strcpy((char *)flags + 0x5c + 4, "bridge_flag"); strcpy((char *)flags + 2 * 0x5c + 4, "exit_flag");
    *(int32_t *)(scen + 0x4e4) = 3; *(int32_t *)(scen + 0x4e8) = 0x1000;
    AT(uint8_t *, RVA_SCENARIO) = scen; AT(int64_t, RVA_TAG_BASE) = 0; AT(int64_t, RVA_TAG_MEMORY) = (int64_t)(intptr_t)flags - 0x1000;
    for (int i = 0; i < 4; i++) {
        DsPeer *p = &ds_peer[i];
        p->tick = 200; p->next_rec = DS_BASE; p->expected = DS_BASE; p->rng = 0xC0FFEE01u; p->input_seq = 1;
#if C4_KIT11_DEV
        p->flags_gen = -1;
#endif
        for (int o = 0; o < 8; o++) {
            *(uint32_t *)(p->objects[o] + 0xd8) = 0xffffffffu;
            float at[3] = {(float)(10 * o), 2.0f, 3.0f};
            memcpy(p->objects[o] + 0x18, at, sizeof at); memcpy(p->objects[o] + 0x5c, at, sizeof at);
        }
    }
    ds_cur = -1; ds_record_on = true; ds_place_ok = true; ds_host_loading = false;
    ds_switch(0);
    /* every client proves the same build: 12 marked frames each */
    for (int k = 1; k < 4; k++) ds_inputs(k, 12, false);
    ds_switch(0);
    for (int k = 1; k < 4; k++) CHECK(g_k11_peers[k].state == C4_K11_PEER_PROVEN);
}
static void ds_teardown(void) {
    ds_switch(0);
    AT(uint8_t *, RVA_OBJECT_HEADERS) = NULL; AT(uint8_t *, RVA_OBJECT_POOL) = NULL; AT(uint8_t *, RVA_GAME_TIME) = NULL;
    AT(uint8_t *, RVA_SCENARIO) = NULL; AT(uint8_t *, RVA_SESSION_PTR) = NULL; AT(uint8_t *, RVA_PLAYER_DATA) = NULL;
    AT(int32_t, RVA_APPLYQ_COUNT) = 0; AT(uint8_t *, RVA_APPLYQ_PTR) = NULL; AT(int32_t, RVA_NEXT_TICK) = 0;
    AT(uint16_t, 0x2b23704) = 0; AT(uint8_t, 0x2b23702) = 0; AT(uint32_t, RVA_GLOBAL_RNG) = 0;
    g_k11_session = (void *)(uintptr_t)1; /* the next test's scope starts clean */
    g_loading = false; g_have_deq = false; g_tick_had = false;
    o_record = fake_record; o_inject = fake_inject; o_dequeue = fake_dequeue;
    free(ds_peer); ds_peer = NULL; ds_cur = -1;
}

#if C4_KIT11_DEV
static void test_dev_sim(void) {
    ds_setup();
    C4K11Block b; C4DevStatus st;
    for (int i = 0; i < 6; i++) {
        int32_t r = ds_step();
        CHECK(ds_block_of(r, &b) && b.state == C4_K11_STATE_EMPTY && b.map_tag == C4_DEV_TICK_TAG(200 + i));
    }
    ds_switch(0);
    CHECK(c4_dev_status(&st) && st.proven && st.gate == C4_DEV_GATE_COMMIT);
    for (int op = C4_DEV_OP_REGROUP; op <= C4_DEV_OP_LAST; op++)
        CHECK(c4_dev_request(op, 0) == C4_DEV_GATE_COMMIT && g_dev_tx.state == C4_DEV_TX_IDLE);
    /* Bypass the UI/request gate: the record producer must still refuse. */
    CHECK(C4DevTxRequest(&g_dev_tx, C4_DEV_OP_REVERT, 0) == C4_DEV_REQ_OK);
    int32_t r = ds_step(); ds_switch(0);
    CHECK(ds_block_of(r, &b) && b.state == C4_K11_STATE_EMPTY && g_dev_tx.issued == 0 && g_dev_tx.dropped);
    for (int k = 0; k < 4; k++) {
        CHECK(ds_peer[k].places == 0 && ds_peer[k].reverts == 0 && ds_peer[k].saves == 0 && ds_peer[k].teleports == 0);
        CHECK(ds_same_world(0, k));
    }
    /* Reproduce the one-record phase shift without a world mutation. */
    r = ds_host_tick();
    for (int k = 1; k < 3; k++) { CHECK(ds_deliver(k, r)); CHECK(ds_client_tick(k)); }
    CHECK(ds_deliver(3, r));
    ds_switch(3); { uint8_t out[0x60]; hk_dequeue(out); g_have_deq = false; }
    ds_step(); ds_switch(0);
    CHECK(ds_peer[3].phase_bad && !ds_peer[1].phase_bad && !ds_peer[2].phase_bad);
    CHECK(c4_dev_request(C4_DEV_OP_REVERT, 0) == C4_DEV_GATE_COMMIT);
    /* Even a correctly encoded, matching-flavor COMMAND cannot reach native admission. */
    r = ds_host_tick();
    memset(&b, 0, sizeof b);
    b.protocol = g_k11_caps.protocol; b.flavor_dev = 1; b.state = C4_K11_STATE_COMMAND;
    b.cmd_seq = 1; b.opcode = C4_DEV_OP_REVERT; b.target = C4_K11_TARGET_PARTY;
    b.map_tag = C4_DEV_TICK_TAG(208);
    b.payload = C4DevPayload(208, 0);
    C4K11BlockPack(&b, r, ds_wire[r - DS_BASE] + 10);
    CHECK(!ds_deliver(1, r));
    ds_switch(0); CHECK(ds_peer[1].failed && ds_peer[1].reverts == 0 && ds_peer[1].qn == 0);
    ds_teardown();
    printf("dev: production world controls refused at menu, producer and receive admission; four-peer empty ticks and phase fault verified\n");
}
#else
/* Normal flavor with the transport: there is no producer, and a Dev command block
   from a (hypothetical) modified host is refused at admission. */
static void test_dev_sim(void) {
    ds_setup();
    C4K11Block b;
    for (int i = 0; i < 3; i++) {
        int32_t r = ds_step();
        CHECK(ds_block_of(r, &b) && b.state == C4_K11_STATE_EMPTY && b.map_tag == C4_DEV_TICK_TAG(200 + i));
    }
    int32_t r = ds_host_tick();
    memset(&b, 0, sizeof b);
    b.protocol = g_k11_caps.protocol; b.flavor_dev = 0; b.state = C4_K11_STATE_COMMAND; b.cmd_seq = 1;
    b.opcode = C4_DEV_OP_REVERT; b.target = C4_K11_TARGET_PARTY; b.map_tag = C4_DEV_TICK_TAG(203); b.payload = C4DevPayload(203, 0);
    C4K11BlockPack(&b, r, ds_wire[r - DS_BASE] + 10);
    CHECK(!ds_deliver(1, r));
    ds_switch(0);
    CHECK(ds_peer[1].failed && ds_peer[1].reverts == 0 && ds_peer[1].qn == 0);
    ds_teardown();
    printf("normal: Dev command block refused at admission; no command producer exists\n");
}
#endif
#endif /* C4_K11_TRANSPORT */
