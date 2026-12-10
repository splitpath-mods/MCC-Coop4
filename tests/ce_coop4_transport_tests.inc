/* Offline fixture: execute the shipped receive loop with bounded, caller-owned
   channel/registry/queue storage. Only descriptor allocation/lifetime callbacks
   are substitutes; framing, queue insertion and stock handler are engine code. */
static uint8_t rx_payload[8][REC_STRIDE];
static unsigned rx_created, rx_read, rx_released;
static int rx_abandon;
#if C4_K11_TRANSPORT
static bool rx_tick;
#endif
static void rx_create(void *self, void *wrap) {
    (void)self;
    CHECK(rx_created < 8);
    *(void **)wrap = rx_payload[rx_created++ & 7u];
}
static void rx_release(void *self, void *wrap) {
    (void)self; rx_released++;
    memset(wrap, 0, 16);
}
static void rx_read_payload(void *self, void *bits, void *wrap, void *scratch) {
    (void)self; (void)scratch;
    rx_read++;
#if C4_K11_TRANSPORT
    if (rx_tick) hk_tick_des(NULL, bits, wrap);
    else
#endif
    ((SerFn)(void *)(g_ce + 0x57a00))(NULL, bits, wrap);
    if (rx_abandon && rx_read == 1) {
        FakeBits *b = bits;
        b->bit = b->capacity * 8u;
    }
}

#if C4_K11_TRANSPORT
static void test_engine_tick_datagram(const uint8_t *wire, unsigned size, bool valid) {
    typedef void (*ReceiveFn)(void *, int32_t, int32_t, uint8_t, void *);
    static uint8_t session[0x200], channel[CHANNEL_STRIDE], queue[4 * 24];
    static uint8_t entries[256 * 48], desc[8], registry[8], buffer[512];
    static uint8_t pending[4 * REC_STRIDE], apply[4 * REC_STRIDE];
    static void *vt[24];
    const uintptr_t special_rva[] = {0x2d603c4, 0x2d603bc, 0x2d603b0, 0x2d603c8, 0x2d26898};
    int32_t saved_special[5];
    uint8_t *saved_registry = AT(uint8_t *, 0x2e3bd88);
    for (int i = 0; i < 5; i++) { saved_special[i] = AT(int32_t, special_rva[i]); AT(int32_t, special_rva[i]) = -1; }
    vt[0] = (void *)rx_create; vt[3] = (void *)rx_release; vt[7] = (void *)fake_get; vt[20] = (void *)rx_read_payload;
    *(void ***)desc = vt; *(uint8_t **)registry = entries;
    *(uint8_t **)(entries + 12 * 48) = desc; *(int32_t *)(entries + 12 * 48 + 8) = 3;
    AT(uint8_t *, 0x2e3bd88) = registry;
    memset(session, 0, sizeof session); memset(channel, 0, sizeof channel); memset(queue, 0, sizeof queue);
    *(uint8_t **)(session + 0x48) = channel; *(int32_t *)(channel + 8) = 0;
    *(uint8_t **)(channel + 0xc0) = queue; *(int32_t *)(channel + 0xc8) = 4;
    /* Two complete message ids. The second must be skipped when the first is
       malformed. Prefixing id also exercises non-zero bit offsets in hooks. */
    CHECK(size + 1 < sizeof buffer); buffer[0] = 12; memcpy(buffer + 1, wire, size);
    unsigned length = size + 1;
    if (valid) {
        buffer[length++] = 12;
        uint8_t plain[REC_STRIDE] = {0}, *record = plain, ext[C4_ACTION_BYTES] = {0};
        *(int32_t *)(plain + REC_TICK) = 101;
        FakeBits baseline = {0}; baseline.buffer = buffer + length;
        baseline.capacity = sizeof buffer - length; baseline.write = 1;
        o_tick_ser(NULL, &record, &baseline);
        ((ActIoFn)(void *)(g_ce + RVA_ACT_SER))(ext, &baseline);
        ((ActIoFn)(void *)(g_ce + RVA_ACT_SER))(ext, &baseline);
        CHECK(baseline.bit == C4_K11_KIT10_TICK_BITS && !baseline.overflow);
        length += baseline.bit / 8; /* proof-withdrawn retry: same native record, no block */
    }
    else { buffer[length++] = 12; memset(buffer + length, 0, 169); length += 169; }
    rx_created = rx_read = rx_released = 0; rx_abandon = 0; rx_tick = true;
    memset(rx_payload, 0, sizeof rx_payload); g_k11_session = NULL;
    FakeBits r = {0}; r.buffer = buffer; r.capacity = length;
    ((ReceiveFn)(void *)(g_ce + 0x1ce8f0))(session, 0, 0, 0, &r);
    CHECK(r.bit == length * 8u && !r.overflow);
    CHECK(rx_read == (unsigned)(valid ? 2 : 1));
    CHECK(*(int32_t *)(channel + 0xd8) == (valid ? 2 : 1));
    memset(g_coop_obj, 0, 0x100);
    *(uint8_t **)(g_coop_obj + 8) = apply; *(int32_t *)(g_coop_obj + 0x14) = 4;
    AT(uint8_t *, 0x2b04e38) = pending; AT(int32_t, 0x2b04e40) = 0; AT(int32_t, 0x2b04e44) = 4;
    AT(int32_t, RVA_NEXT_TICK) = 101;
    for (unsigned i = 0; i < rx_read; i++) hk_handler(g_coop_obj, 0, 12, 0, queue + i * 24 + 8, NULL, NULL, 0);
    CHECK(AT(int32_t, RVA_NEXT_TICK) == (valid ? 102 : 101));
    CHECK(*(int32_t *)(g_coop_obj + 0x10) == (valid ? 1 : 0));
    CHECK(*(int32_t *)(g_coop_obj + 0x28) == (valid ? 1 : 0));
    if (valid) CHECK(*(int32_t *)(apply + REC_TICK) == 101 && *(int32_t *)(apply + REC_CODE) == 0);
    AT(uint8_t *, 0x2e3bd88) = saved_registry;
    for (int i = 0; i < 5; i++) AT(int32_t, special_rva[i]) = saved_special[i];
    rx_tick = false;
}

static void test_engine_transport(void) {
    const int logical[4] = {0, 1, 2, 3};
    make_session(0, logical, 0);
    *(int32_t *)(g_peer + 0x50) = 4;
    g_session_seen = g_outer; memset(g_cl, 0, sizeof g_cl);
    g_k11_session = NULL; g_loading = false; g_pending.active = false;
    g_ctx_seen = true; g_ctx_host = 1; g_ctx_client = 0;
    AT(int32_t, RVA_ROLE) = 0; AT(uint8_t, RVA_IS_HOST) = 1;
    AT(int16_t, RVA_COUNT) = 4;
    AT(int32_t, RVA_MSG_INPUT) = 11; AT(int32_t, RVA_MSG_TICK) = 12;
    o_input_ser = (SerFn)(void *)(g_ce + 0x57a10);
    o_input_des = (SerFn)(void *)(g_ce + 0x57a00);
    HandlerFn saved_handler = o_handler;
    o_handler = (HandlerFn)(void *)(g_ce + RVA_HANDLER);
    memset(g_coop_obj, 0, 0x100); /* zero out-queue count: stock ACK loops are empty */
    uint8_t input[C4_INPUT_BYTES], decoded[C4_INPUT_BYTES], wrap[16]; FakeObj obj;
    uint8_t bytes[2048], first[2048], legacy[2048];
    /* Before proof the serializer remains exactly Kit10. */
    uint8_t rec[REC_STRIDE] = {0}, decoded_rec[REC_STRIDE] = {0};
    *(int32_t *)(rec + REC_TICK) = 100;
    uint8_t *rp = rec, *dp = decoded_rec;
    FakeBits w = {0}; w.buffer = legacy; w.capacity = sizeof legacy; w.write = 1;
    memset(legacy, 0, sizeof legacy); hk_tick_ser(NULL, &rp, &w);
    CHECK(w.bit == C4_K11_KIT10_TICK_BITS);
    /* The stock input reader, our pad extraction, existing logical routing and
       the REAL stock handler all participate in this proof. */
    for (int seq = 1; seq <= 12; seq++) for (int src = 1; src <= 3; src++) {
        make_packet(input, seq, -1, 0, 0);
        input[C4_PKT_FLAG_B] = 1;
        uint8_t *ip = input, *op = decoded;
        memset(bytes, 0, sizeof bytes);
        FakeBits iw = {0}; iw.buffer = bytes; iw.capacity = sizeof bytes; iw.write = 1;
        hk_input_ser(NULL, &ip, &iw);
        CHECK(iw.bit == 496 && !iw.overflow); /* 489+7; id adds 8 */
        FakeBits ir = {0}; ir.buffer = bytes; ir.capacity = iw.bit / 8;
        memset(decoded, 0xee, sizeof decoded); hk_input_des(NULL, &ir, &op);
        CHECK(ir.bit == iw.bit && !ir.overflow);
        CHECK(decoded[0x3a] == C4K11FrameChunk(seq, &g_k11_caps, 0, 0));
        make_wrapper(wrap, &obj, decoded);
        hk_handler(g_coop_obj, src, 11, 0, wrap, NULL, NULL, 0);
        CHECK(g_cl[src].pkt[0x3a] == 0 && g_synth[0x3a] == 0);
        CHECK(g_coop_obj[0x30 + 0x3a] == 0); /* sidecar never copied into stock state */
    }
    for (int i = 1; i <= 3; i++) CHECK(g_k11_peers[i].state == C4_K11_PEER_PROVEN);
    memset(bytes, 0, sizeof bytes); w = (FakeBits){0}; w.buffer = bytes; w.capacity = sizeof bytes; w.write = 1;
    hk_tick_ser(NULL, &rp, &w);
    CHECK(w.bit == C4_K11_KIT10_TICK_BITS && !memcmp(bytes, legacy, w.bit / 8));
    /* 0.6.1: a block exists only for a record the recorder hook announced (its game
       tick rides in the block); an unannounced record stays baseline */
    static uint8_t game_time[0x40];
    uint8_t *saved_time = AT(uint8_t *, RVA_GAME_TIME), *saved_scen = AT(uint8_t *, RVA_SCENARIO), *saved_pd = AT(uint8_t *, RVA_PLAYER_DATA);
    AT(uint8_t *, RVA_GAME_TIME) = game_time; AT(uint8_t *, RVA_SCENARIO) = NULL; AT(uint8_t *, RVA_PLAYER_DATA) = NULL;
    *(int32_t *)(game_time + 0xc) = 0x1234;
    *(int32_t *)(rec + REC_TICK) = 99;
    w = (FakeBits){0}; w.buffer = bytes; w.capacity = sizeof bytes; w.write = 1;
    hk_tick_ser(NULL, &rp, &w); CHECK(w.bit == C4_K11_KIT10_TICK_BITS);
    CHECK(!c4_k11_host_pre(101));
    *(int32_t *)(rec + REC_TICK) = 101;
    memset(bytes, 0, sizeof bytes); w = (FakeBits){0}; w.buffer = bytes; w.capacity = sizeof bytes; w.write = 1;
    hk_tick_ser(NULL, &rp, &w);
    CHECK(w.bit == C4_K11_TICK_BLOCK_BITS && !w.overflow);
    { C4K11Block eb; CHECK(C4K11BlockUnpack(bytes + C4_K11_KIT10_TICK_BITS / 8, 101, &g_k11_caps, &eb) == C4_K11_BLK_OK &&
                           eb.state == C4_K11_STATE_EMPTY && eb.map_tag == 0x34 && eb.cmd_seq == 0); }
    CHECK(*(int32_t *)(rec + REC_CODE) == 0); /* engine record untouched */
    memcpy(first, bytes, sizeof first);
    memset(bytes, 0, sizeof bytes); w = (FakeBits){0}; w.buffer = bytes; w.capacity = sizeof bytes; w.write = 1;
    hk_tick_ser(NULL, &rp, &w);
    CHECK(w.bit == C4_K11_TICK_BLOCK_BITS && !memcmp(first, bytes, w.bit / 8));
#if C4_KIT11_DEV
    /* Even a request inserted below the menu gate cannot bind in production. */
    static uint8_t cmdwire[2048];
    CHECK(C4DevTxRequest(&g_dev_tx, C4_DEV_OP_SAVE, 7) == C4_DEV_REQ_OK && !c4_k11_host_pre(110));
    CHECK(g_dev_tx.dropped && g_dev_tx.issued == 0);
    *(int32_t *)(rec + REC_TICK) = 110;
    memset(cmdwire, 0, sizeof cmdwire); w = (FakeBits){0}; w.buffer = cmdwire; w.capacity = sizeof cmdwire; w.write = 1;
    hk_tick_ser(NULL, &rp, &w);
    CHECK(w.bit == C4_K11_TICK_BLOCK_BITS && !w.overflow && *(int32_t *)(rec + REC_CODE) == 0);
    *(int32_t *)(rec + REC_TICK) = 101;
#endif
    /* A legacy or different-flavor peer withdraws proof. New records revert to
       baseline, including resends. The empty-only formats normalize identically. */
    make_packet(decoded, 13, -1, 0, 0); make_wrapper(wrap, &obj, decoded);
    hk_handler(g_coop_obj, 3, 11, 0, wrap, NULL, NULL, 0);
    CHECK(g_k11_peers[3].state == C4_K11_PEER_LEGACY);
    memset(bytes, 0, sizeof bytes); w = (FakeBits){0}; w.buffer = bytes; w.capacity = sizeof bytes; w.write = 1;
    hk_tick_ser(NULL, &rp, &w);
    CHECK(w.bit == C4_K11_KIT10_TICK_BITS);
#if C4_KIT11_DEV
    /* The refused request produced only EMPTY: proof loss strips it safely. */
    *(int32_t *)(rec + REC_TICK) = 110;
    memset(bytes, 0, sizeof bytes); w = (FakeBits){0}; w.buffer = bytes; w.capacity = sizeof bytes; w.write = 1;
    hk_tick_ser(NULL, &rp, &w);
    CHECK(w.bit == C4_K11_KIT10_TICK_BITS);
#endif
    *(int32_t *)(rec + REC_TICK) = 102;
    w = (FakeBits){0}; w.buffer = bytes; w.capacity = sizeof bytes; w.write = 1;
    hk_tick_ser(NULL, &rp, &w); CHECK(w.bit == C4_K11_KIT10_TICK_BITS);
    for (int seq = 100500; seq <= 100511; seq++) {
        make_packet(decoded, seq, -1, 0, 0);
        decoded[0x3a] = C4K11FrameChunk(seq, &g_k11_caps, 0, 0);
        make_wrapper(wrap, &obj, decoded);
        hk_handler(g_coop_obj, 3, 11, 0, wrap, NULL, NULL, 0);
    }
    CHECK(g_k11_peers[3].state == C4_K11_PEER_PROVEN);
    make_packet(decoded, 0, -1, 0, 0); decoded[0x3a] = C4K11FrameChunk(0, &g_k11_caps, 0, 0);
    make_wrapper(wrap, &obj, decoded); hk_handler(g_coop_obj, 3, 11, 0, wrap, NULL, NULL, 0);
    CHECK(g_k11_peers[3].state == C4_K11_PEER_UNPROVEN && g_k11_peers[3].good == 1);
    C4K11Caps other = g_k11_caps; other.flavor_dev ^= 1;
    for (int seq = 14; seq <= 25; seq++) {
        make_packet(decoded, seq, -1, 0, 0);
        decoded[0x3a] = C4K11FrameChunk(seq, &other, 0, 0);
        make_wrapper(wrap, &obj, decoded);
        hk_handler(g_coop_obj, 3, 11, 0, wrap, NULL, NULL, 0);
    }
    CHECK(g_k11_peers[3].state == C4_K11_PEER_FLAVOR);
    *(int32_t *)(rec + REC_TICK) = 103;
    w = (FakeBits){0}; w.buffer = bytes; w.capacity = sizeof bytes; w.write = 1;
    hk_tick_ser(NULL, &rp, &w); CHECK(w.bit == C4_K11_KIT10_TICK_BITS);
    *(int32_t *)(rec + REC_CODE) = C4_REC_CODE_REVERT;
    w = (FakeBits){0}; w.buffer = bytes; w.capacity = sizeof bytes; w.write = 1;
    hk_tick_ser(NULL, &rp, &w); CHECK(w.bit == C4_K11_KIT10_TICK_BITS);

    /* Client: good blocks normalize to the native tick code. Bad CRC, truncated
       block, mismatched flavor, command block and LOST are all refused BEFORE
       the stock handler can advance next_rec or acknowledge them. */
    for (int fault = 0; fault <= 5; fault++) {
        make_session(1, logical, 0); *(int32_t *)(g_peer + 0x50) = 4;
        g_ctx_host = 0; g_ctx_client = 1;
        AT(int32_t, RVA_ROLE) = 1; AT(uint8_t, RVA_IS_HOST) = 0;
        g_k11_session = NULL; g_loading = true; /* clients never clear the host-only aggregate flag */
        memcpy(bytes, first, sizeof bytes);
        if (fault == 1) bytes[C4_K11_KIT10_TICK_BITS / 8] ^= 1;
        if (fault >= 3) {
            C4K11Block b = {0}; b.protocol = g_k11_caps.protocol; b.flavor_dev = g_k11_caps.flavor_dev;
            if (fault == 3) b.flavor_dev ^= 1;
            if (fault == 4) { b.state = C4_K11_STATE_COMMAND; b.opcode = C4_K11_OP_DIAG_MARKER; b.target = 7; b.cmd_seq = 1; }
            if (fault == 5) b.state = C4_K11_STATE_LOST;
            C4K11BlockPack(&b, 101, bytes + C4_K11_KIT10_TICK_BITS / 8);
        }
        memset(decoded_rec, 0, sizeof decoded_rec);
        FakeBits r = {0}; r.buffer = bytes; r.capacity = C4_K11_TICK_BLOCK_BITS / 8 - (fault == 2);
        hk_tick_des(NULL, &r, &dp);
        CHECK(r.bit == r.capacity * 8u && !r.overflow);
        make_wrapper(wrap, &obj, decoded_rec);
        CHECK(c4_k11_admit(wrap) == (fault == 0));
        if (fault) {
            int32_t before = AT(int32_t, RVA_NEXT_TICK);
            hk_handler(g_coop_obj, 0, 12, 0, wrap, NULL, NULL, 0);
            CHECK(AT(int32_t, RVA_NEXT_TICK) == before && g_k11_failed);
            *(int32_t *)(decoded_rec + REC_CODE) = 0;
            CHECK(!c4_k11_admit(wrap)); /* sticky even after a later baseline message */
        } else {
            CHECK(*(int32_t *)(decoded_rec + REC_CODE) == 0);
            uint8_t block[16]; CHECK(C4K11RingGet(g_k11_received, 101, block));
        }
        test_engine_tick_datagram(bytes, C4_K11_TICK_BLOCK_BITS / 8 - (fault == 2), fault == 0);
    }
#if C4_KIT11_DEV
    /* Forge a correctly encoded Dev COMMAND; the real reader must refuse it. */
    { C4K11Block b = {0}; b.protocol = g_k11_caps.protocol; b.flavor_dev = 1;
      b.state = C4_K11_STATE_COMMAND; b.cmd_seq = 1; b.opcode = C4_DEV_OP_SAVE;
      b.target = C4_K11_TARGET_PARTY; b.map_tag = 0x34; b.payload = C4DevPayload(0x1234, 7);
      C4K11BlockPack(&b, 110, cmdwire + C4_K11_KIT10_TICK_BITS / 8); }
    make_session(1, logical, 0); *(int32_t *)(g_peer + 0x50) = 4;
    g_ctx_host = 0; g_ctx_client = 1; AT(int32_t, RVA_ROLE) = 1; AT(uint8_t, RVA_IS_HOST) = 0;
    g_k11_session = NULL; g_loading = true;
    memset(decoded_rec, 0, sizeof decoded_rec);
    { FakeBits r = {0}; r.buffer = cmdwire; r.capacity = C4_K11_TICK_BLOCK_BITS / 8;
      hk_tick_des(NULL, &r, &dp);
      C4K11Block got;
      CHECK(r.bit == r.capacity * 8u && g_k11_failed && *(int32_t *)(decoded_rec + REC_CODE) == C4_K11_CODE_TICK_BLOCK);
      make_wrapper(wrap, &obj, decoded_rec); CHECK(!c4_k11_admit(wrap));
      CHECK(!C4DevRxTake(&g_dev_rx, 110, &got)); }
#endif
    AT(uint8_t *, RVA_GAME_TIME) = saved_time; AT(uint8_t *, RVA_SCENARIO) = saved_scen; AT(uint8_t *, RVA_PLAYER_DATA) = saved_pd;
    o_handler = saved_handler;
    printf("engine: experimental capability routing, stable resend, empty block and handler rejection verified\n");
}

#if C4_KIT11_DEV
/* The engine functions the Dev commands call, checked against the mapped engine:
   the stock call sites that use them the same way, and the real game_save leaf. */
static void test_engine_dev(void) {
    static const struct { uint32_t call; uint32_t target; } k_sites[] = {
        {0xad058f, RVA_PLAYER_PLACE},  /* co-op respawn 0xAD03C0: place a player next to a living one */
        {0xc57260, RVA_TELEPORT_FLAG}, /* volume_teleport_players_not_inside: flag teleport ... */
        {0xc57267, RVA_INTERP_RESET},  /* ... followed by the interpolation reset */
        {0xad302e, 0xad2920},          /* 0xAD2FBC -> the placement search */
    };
    for (size_t i = 0; i < sizeof k_sites / sizeof k_sites[0]; i++) {
        CHECK(g_ce[k_sites[i].call] == 0xE8);
        CHECK(k_sites[i].call + 5 + *(const int32_t *)(g_ce + k_sites[i].call + 1) == k_sites[i].target);
    }
    CHECK(g_ce[0xac362b] == 0xE9); /* game_revert ends in the tail jump the natives rely on */
    /* 0xAC368C really is the leaf that takes a save request, and refuses it in a cinematic */
    static uint8_t cinematic[0x40];
    uint8_t *saved_cine = AT(uint8_t *, 0x2ea0208), *saved_pd = AT(uint8_t *, RVA_PLAYER_DATA);
    uint16_t saved_req = AT(uint16_t, RVA_SAVE_REQUEST); uint8_t saved_b = AT(uint8_t, 0x2b23706);
    AT(uint8_t *, 0x2ea0208) = cinematic; AT(uint8_t *, RVA_PLAYER_DATA) = NULL;
    memset(cinematic, 0, sizeof cinematic); AT(uint16_t, RVA_SAVE_REQUEST) = 0; AT(uint8_t, 0x2b23706) = 0;
    C4K11Block save; memset(&save, 0, sizeof save); save.opcode = C4_DEV_OP_SAVE;
    char detail[160];
    CHECK(c4_dev_apply(&save, detail, sizeof detail) == C4_DEV_RES_OK);
    CHECK(AT(uint16_t, RVA_SAVE_REQUEST) == 0x101 && AT(uint8_t, 0x2b23706) == 1 && strstr(detail, "\"save_request\":257"));
    AT(uint16_t, RVA_SAVE_REQUEST) = 0; cinematic[0xb] = 1;
    CHECK(c4_dev_apply(&save, detail, sizeof detail) == C4_DEV_RES_NOT_REQUESTED && AT(uint16_t, RVA_SAVE_REQUEST) == 0);
    /* with no player array (nothing loaded) the placement commands refuse instead of calling the engine */
    C4K11Block rg; memset(&rg, 0, sizeof rg); rg.opcode = C4_DEV_OP_REGROUP;
    CHECK(c4_dev_apply(&rg, detail, sizeof detail) == C4_DEV_RES_BAD_ARG);
    AT(uint8_t *, 0x2ea0208) = saved_cine; AT(uint8_t *, RVA_PLAYER_DATA) = saved_pd;
    AT(uint16_t, RVA_SAVE_REQUEST) = saved_req; AT(uint8_t, 0x2b23706) = saved_b;
    printf("engine: Dev command call sites and the real game_save request verified\n");
}
#endif
#endif

static void test_engine_receive(void) {
    typedef void (*ReceiveFn)(void *, int32_t, int32_t, uint8_t, void *);
    static uint8_t session[0x200], channel[CHANNEL_STRIDE], queue[8 * 24];
    static uint8_t entries[256 * 48], desc[8], registry[8], buffer[256];
    static void *vt[24];
    uint8_t *saved_registry = AT(uint8_t *, 0x2e3bd88);
    int32_t special[5];
    const uintptr_t special_rva[] = {0x2d603c4, 0x2d603bc, 0x2d603b0, 0x2d603c8, 0x2d26898};
    for (int i = 0; i < 5; i++) { special[i] = AT(int32_t, special_rva[i]); AT(int32_t, special_rva[i]) = -1; }
    memset(vt, 0, sizeof vt); vt[0] = (void *)rx_create; vt[3] = (void *)rx_release;
    vt[20] = (void *)rx_read_payload;
    *(void ***)desc = vt; *(uint8_t **)registry = entries;
    *(uint8_t **)(entries + 11 * 48) = desc;
    *(int32_t *)(entries + 11 * 48 + 8) = 3; /* unsequenced session message */
    AT(uint8_t *, 0x2e3bd88) = registry;
    memset(session, 0, sizeof session); *(uint8_t **)(session + 0x48) = channel;
    uint8_t input[C4_INPUT_BYTES]; make_packet(input, 44, 0, 0, 0);
    uint8_t *ip = input;
    FakeBits w; memset(&w, 0, sizeof w); memset(buffer, 0, sizeof buffer);
    w.buffer = buffer; w.capacity = sizeof buffer; w.write = 1;
    typedef void (*WriteFn)(void *, const void *, int32_t);
    WriteFn write = (WriteFn)(void *)(g_ce + 0x1503e0);
    uint8_t id = 11, pad = 0;
    for (int i = 0; i < 2; i++) {
        write(&w, &id, 8);
        ((SerFn)(void *)(g_ce + 0x57a10))(NULL, &ip, &w);
        write(&w, &pad, 7);
    }
    CHECK(w.bit == 2 * 504u && !w.overflow);
    for (int abandon = 0; abandon <= 1; abandon++) {
        memset(channel, 0, sizeof channel); memset(queue, 0, sizeof queue);
        *(int32_t *)(channel + 8) = 0;
        *(uint8_t **)(channel + 0xc0) = queue;
        *(int32_t *)(channel + 0xc8) = 8;
        rx_created = rx_read = rx_released = 0; rx_abandon = abandon;
        memset(rx_payload, 0, sizeof rx_payload);
        FakeBits r; memset(&r, 0, sizeof r); r.buffer = buffer; r.capacity = w.bit / 8;
        ((ReceiveFn)(void *)(g_ce + 0x1ce8f0))(session, 0, 0, 0, &r);
        CHECK(!r.overflow && r.bit == w.bit);
        CHECK(AT(void *, RVA_DES_CTX) == NULL);
        CHECK(rx_read == (unsigned)(abandon ? 1 : 2));
        CHECK(*(int32_t *)(channel + 0xd8) == (abandon ? 1 : 2));
        CHECK(*(int32_t *)queue == 11);
        CHECK(*(uint8_t **)(queue + 8) == rx_payload[0]);
        CHECK(*(int32_t *)(rx_payload[0] + C4_PKT_SEQ) == 44);
        /* Moving to EOF skips the next message, but the current invalid message
           is STILL queued. This is not a rejection mechanism. */
    }
    AT(uint8_t *, 0x2e3bd88) = saved_registry;
    for (int i = 0; i < 5; i++) AT(int32_t, special_rva[i]) = special[i];
    printf("engine: receive EOF stops parsing but retains current message (negative recovery proof)\n");
}
