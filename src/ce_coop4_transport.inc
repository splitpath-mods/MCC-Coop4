/* Included by ce_coop4.c only when C4_K11_TRANSPORT=1.
   0.6.0: negotiation and EMPTY blocks. 0.6.1: every block carries the low 8 bits
   of the host's game tick (a per-record phase check on every client), and the
   Dev flavor refuses world commands pending an all-peer commit contract (see "Kit11 Dev
   commands" in ce_coop4_logic.h for the contract). A Normal build has no command
   producer and refuses every Dev opcode at decode. */
typedef struct {
    uint64_t pad; uint8_t *buffer; uint32_t capacity, bit;
    uint8_t write, grow, overflow, pad2, swap;
} C4TransportBits;
typedef void (*C4BitWriteFn)(void *, const void *, int32_t);
typedef void (*C4TransportCopyFn)(void *, int32_t, void *, int32_t, int32_t);
static SerFn o_input_ser, o_input_des;
/* schema tag 17: tick tag in every block, COMMAND blocks in the Dev flavor.
   Tag 16 (0.6.0, empty blocks with a zero tag) never proves against this build. */
static const C4K11Caps g_k11_caps = {C4_PROTOCOL_VERSION, C4_KIT11_DEV, 17};
static C4K11Peer g_k11_peers[C4_MAX_PLAYERS];
static C4K11CodeSlot g_k11_formats[C4_RING];
static C4K11Slot g_k11_received[C4_RING];
/* host: what each tick record carries, written BEFORE the stock recorder creates the
   record (0x571E0 calls the sender 0x55F60 at once) */
typedef struct { int32_t record; uint8_t used, has_cmd, seq; uint32_t tick; C4K11Block cmd; } C4K11HostSlot;
static C4K11HostSlot g_k11_host[C4_RING];
static C4DevTx g_dev_tx; /* host: the one command in flight and its acks */
static C4DevRx g_dev_rx; /* client: commands decoded but not consumed yet, ack state */
static void *g_k11_session;
static void *g_k11_peer, *g_k11_table;
static uint32_t g_k11_identity;
static bool g_k11_failed;
static bool g_k11_phase_bad;              /* client: a record was consumed at another tick than the host created it */
static volatile LONG g_k11_phase_logged, g_k11_lost_logged;
static int32_t g_tick_rec; static bool g_tick_had; /* game thread: the record this tick dequeued (set by hk_inject) */
static void c4_auth_fill(C4AuthSnapshot *s);
static uint8_t *c4_object(uint32_t handle);
static int c4_map_id(void);
#if C4_KIT11_DEV
static void c4_dev_publish(const C4AuthSnapshot *s, bool valid, const bool live[C4_MAX_PLAYERS]);
#endif

/* Call under g_lock. A wire failure remains latched until the session wrapper
   changes. Identity changes withdraw proof, including master/slot/load changes. */
static bool c4_k11_scope(C4AuthSnapshot *s) {
    void *session = AT(void *, RVA_SESSION_PTR);
    if (session != g_k11_session) {
        g_k11_session = session; g_k11_identity = 0; g_k11_failed = false; g_k11_phase_bad = false;
        memset(g_k11_peers, 0, sizeof g_k11_peers);
        memset(g_k11_formats, 0, sizeof g_k11_formats);
        memset(g_k11_received, 0, sizeof g_k11_received);
        memset(g_k11_host, 0, sizeof g_k11_host);
        C4DevTxReset(&g_dev_tx); C4DevRxReset(&g_dev_rx);
    }
    uint8_t *peer = peer_session();
    void *table = peer ? *(void **)(peer + 0x48) : NULL;
    if (peer != g_k11_peer || table != g_k11_table) {
        g_k11_peer = peer; g_k11_table = table; g_k11_identity = 0;
        memset(g_k11_peers, 0, sizeof g_k11_peers);
    }
    c4_auth_fill(s); s->generation = 1; s->digest = C4AuthDigest(s);
    if (s->digest != g_k11_identity) {
        g_k11_identity = s->digest;
        memset(g_k11_peers, 0, sizeof g_k11_peers);
    }
    uint32_t reasons = C4ValidateAuthSnapshot(s, NULL);
    /* g_loading is the HOST's aggregate readiness tracker and is never cleared
       by clients. Clients may decode a block during that local state; a command
       is still bound only by a host whose own snapshot is fully valid. */
    if (s->local_logical > 0) reasons &= ~C4_AUTH_F_LOAD;
    return reasons == 0 && !g_k11_failed;
}
static void c4_k11_live(const C4AuthSnapshot *s, bool live[C4_MAX_PLAYERS]) {
    live[0] = false;
    for (int i = 1; i < C4_MAX_PLAYERS; i++)
        live[i] = i < s->members && s->member[i].connected && !g_cl[i].dead;
}
static void c4_k11_fail(const char *reason) {
    if (!g_k11_failed) c4_event("{\"event\":\"transport_refused\",\"reason\":\"%s\",\"experimental\":true}", reason);
    g_k11_failed = true;
}
static void c4_k11_eof(C4TransportBits *bits) {
    bits->bit = bits->capacity * 8u;
}
static bool c4_k11_remaining(const C4TransportBits *b, uint32_t n) {
    return !b->write && !b->overflow && b->capacity <= UINT32_MAX / 8u &&
           b->bit <= b->capacity * 8u && n <= b->capacity * 8u - b->bit;
}
static void hk_input_ser(void *self, void *holder, void *bits) {
    o_input_ser(self, holder, bits);
    if (!g_active || !holder || !*(void **)holder) return;
    int32_t seq; memcpy(&seq, *(uint8_t **)holder + C4_PKT_SEQ, 4);
    /* chunks 2 and 3 echo the last command this PC consumed and its result digest */
    AcquireSRWLockShared(&g_lock);
    uint8_t ack_seq = g_dev_rx.ack_seq, ack_digest = g_dev_rx.ack_digest;
    ReleaseSRWLockShared(&g_lock);
    uint8_t frame = C4K11FrameChunk(seq, &g_k11_caps, ack_seq, ack_digest);
    ((C4BitWriteFn)(void *)(g_ce + 0x1503e0))(bits, &frame, 7);
}
static void hk_input_des(void *self, void *bits, void *holder) {
    o_input_des(self, bits, holder);
    if (!g_active || !holder || !*(void **)holder) return;
    uint8_t *payload = *(uint8_t **)holder; payload[0x3a] = 0;
    C4TransportBits *b = bits;
    if (!c4_k11_remaining(b, 7)) return; /* truncated input cannot prove a peer */
    ((C4TransportCopyFn)(void *)(g_ce + RVA_BITCOPY))(payload + 0x3a, 0, b->buffer, (int32_t)b->bit, 7);
    b->bit += 7;
}
/* Called only for a newer input accepted by Kit10's per-logical-id filter. */
static void c4_k11_feed(int src, int32_t seq, uint8_t frame) {
    C4AuthSnapshot s;
    if (!c4_k11_scope(&s) || s.local_logical != 0) return;
    int previous = g_k11_peers[src].state;
    bool restarted = g_cl[src].valid && seq < g_cl[src].seq;
    int state = C4K11PeerFeed(&g_k11_peers[src], &g_k11_caps, seq, frame, restarted);
    if (previous != state) c4_event("{\"event\":\"transport_peer\",\"logical\":%d,\"state\":%d,\"reason\":\"%s\"}", src, state, C4K11PeerReason(state));
    /* a marked frame from a proven peer also carries its command ack */
    if (state == C4_K11_PEER_PROVEN && (frame & C4_K11_FRAME_MARK)) {
        uint8_t before = g_dev_tx.ack[src];
        C4DevTxAckFrame(&g_dev_tx, src, seq, (uint8_t)(frame & 0x3Fu));
        if (before != g_dev_tx.ack[src])
            c4_event("{\"event\":\"dev_ack\",\"logical\":%d,\"seq\":%u,\"ack\":\"%s\",\"peer_digest\":%u,\"host_digest\":%u}",
                     src, g_dev_tx.seq, g_dev_tx.ack[src] == C4_DEV_ACK_OK ? "ok" : "mismatch", frame & 0x3Fu, g_dev_tx.digest);
    }
}
/* Retain each record's initial eligibility so proof arriving late cannot change
   a baseline record. Current proof is still mandatory on EVERY send of an EMPTY
   block, including retries: an unproven peer must never receive a changed wire.
   Proof withdrawal strips the empty block on retries; both encodings normalize
   to identical native records.
   A COMMAND record is different: its block is part of the simulation. It was
   bound while every live client was proven, and it is sent with its block on
   every send, whatever happens to the proof afterwards. */
static bool c4_k11_send_block(int32_t record) {
    C4AuthSnapshot s;
    bool valid = c4_k11_scope(&s);
    const C4K11HostSlot *h = &g_k11_host[(uint32_t)record % C4_RING];
    bool known = h->used && h->record == record;
    if (known && h->has_cmd) return true;
    bool live[C4_MAX_PLAYERS];
    c4_k11_live(&s, live);
    int who, why;
    bool enabled = valid && known && C4AuthHostAuthorized(&s) && C4K11AllProven(g_k11_peers, live, &who, &why);
    int32_t code;
    if (C4K11CodeGet(g_k11_formats, record, &code)) {
        if (code == C4_K11_CODE_TICK_BLOCK && !known) return true; /* a block record whose slot is gone: explicit LOST below */
        return enabled && code == C4_K11_CODE_TICK_BLOCK;
    }
    C4K11CodeNote(g_k11_formats, record, enabled ? C4_K11_CODE_TICK_BLOCK : 0);
    return enabled;
}
/* the block of a record the host decided to send with one (call under g_lock) */
static void c4_k11_block(int32_t record, uint8_t bytes[C4_K11_BLOCK_BYTES]) {
    const C4K11HostSlot *h = &g_k11_host[(uint32_t)record % C4_RING];
    if (!h->used || h->record != record) { /* never an EMPTY block for a record we know nothing about */
        C4K11LostBlock(&g_k11_caps, record, bytes);
        if (InterlockedIncrement(&g_k11_lost_logged) <= 4) c4_event("{\"event\":\"transport_lost\",\"rec\":%d}", record);
        return;
    }
    C4K11Block block;
    if (h->has_cmd) block = h->cmd;
    else {
        memset(&block, 0, sizeof block);
        block.protocol = g_k11_caps.protocol; block.flavor_dev = g_k11_caps.flavor_dev;
        block.cmd_seq = h->seq; block.map_tag = C4_DEV_TICK_TAG(h->tick);
    }
    C4K11BlockPack(&block, record, bytes);
}
/* EOF only stops subsequent messages; the engine STILL queues this message.
   Keep the marker on failure, latch, and refuse it at the existing handler.
   A valid marker is normalized only after the entire block validates and, for a
   command, after it is stored for the tick that will consume the record. */
static void c4_k11_read_block(uint8_t *rec, C4TransportBits *b) {
    if (*(int32_t *)(rec + REC_CODE) != C4_K11_CODE_TICK_BLOCK) return;
    AcquireSRWLockExclusive(&g_lock);
    C4AuthSnapshot s; bool valid = c4_k11_scope(&s);
    uint8_t bytes[C4_K11_BLOCK_BYTES]; C4K11Block block;
    int32_t number = *(int32_t *)(rec + REC_TICK);
    const char *why = "invalid or unproven block";
    bool ok = valid && s.local_logical > 0 && c4_k11_remaining(b, C4_K11_BLOCK_BITS);
    if (ok) {
        ((C4TransportCopyFn)(void *)(g_ce + RVA_BITCOPY))(bytes, 0, b->buffer, (int32_t)b->bit, C4_K11_BLOCK_BITS);
        b->bit += C4_K11_BLOCK_BITS;
        ok = C4K11BlockUnpack(bytes, number, &g_k11_caps, &block) == C4_K11_BLK_OK;
    }
    if (ok && block.state == C4_K11_STATE_LOST) { ok = false; why = "host lost the block of a record"; }
    /* the only commands are the Dev ones; the 0.6.0 diagnostic marker has no apply point */
    if (ok && block.state == C4_K11_STATE_COMMAND) { ok = false; why = "world commands disabled: all-peer commit not proven"; }
    if (ok && C4K11RingStore(g_k11_received, number, bytes) < 0) { ok = false; why = "two different blocks for one record"; }
    if (ok && block.state == C4_K11_STATE_COMMAND && C4DevRxStore(&g_dev_rx, number, &block) < 0) { ok = false; why = "command could not be retained"; }
    if (ok) *(int32_t *)(rec + REC_CODE) = 0;
    else { c4_k11_fail(why); c4_k11_eof(b); }
    ReleaseSRWLockExclusive(&g_lock);
}
static bool c4_k11_admit(void *wrap) {
    uint8_t *rec = payload_of(wrap);
    if (!rec) return false;
    AcquireSRWLockExclusive(&g_lock);
    C4AuthSnapshot s; c4_k11_scope(&s);
    bool ok = !g_k11_failed && *(int32_t *)(rec + REC_CODE) != C4_K11_CODE_TICK_BLOCK;
    ReleaseSRWLockExclusive(&g_lock);
    return ok;
}

#if C4_KIT11_DEV
#define C4_DEV_FLAG_STRIDE 0x5c
#define RVA_GAME_SAVE 0xac368c
static int c4_dev_flag_count(void) {
    uint8_t *scen = AT(uint8_t *, RVA_SCENARIO);
    if (!scen) return 0;
    int32_t count = *(int32_t *)(scen + 0x4e4);
    return (count > 0 && count <= 4096 && *(int32_t *)(scen + 0x4e8)) ? count : 0;
}
#endif

/* ---------------- Dev commands: engine application (Dev flavor only) ----------------
   Everything below runs on the game thread inside the 0xAB14E0 hook, after the
   original returned: on every PC that is the same point of the same simulation
   tick (input collected, world update not started). It reads only simulation
   state and calls only the engine functions the level scripts and the stock co-op
   respawn call, so every in-sync PC does the same thing with the same result:
     regroup        0xAD2FBC(player, anchor unit, anchor centre) + 0xBA83EC, the call
                    the stock co-op respawn 0xAD03C0 makes at 0xAD058F to put a player
                    next to a living one (placement search 0xAD2920 / 0xBB019C, global
                    simulation RNG for the fallback offsets);
     teleport_flag  0xC57B9C(unit, flag, 1) + 0xBA83EC, the body of the stock
                    volume_teleport_players_not_inside loop (0xC57255..0xC57267);
     save           0xAC368C, what the game_save native 0xB1E15C calls;
     revert         0xAC360C, what the game_revert native 0xB1E1D4 calls. */
#if C4_KIT11_DEV && defined(C4_TEST)
#define RVA_SAVE_REQUEST 0x2b23704  /* word 0x101 written by 0xAC36B4 when the request is taken */
/* the live unit object of a player slot (NULL: free slot, no unit, stale handle) */
static uint8_t *c4_dev_unit(int slot, uint32_t *handle, uint32_t *unit) {
    uint8_t *base = AT(uint8_t *, RVA_PLAYER_DATA);
    if (!C4PlayerSlot(base, slot, handle, unit) || *unit == NO_HANDLE) return NULL;
    return c4_object(*unit);
}
static uint8_t c4_dev_apply(const C4K11Block *cmd, char *detail, size_t cap) {
    uint32_t arg = C4DevPayloadArg(cmd->payload);
    uint8_t *base = AT(uint8_t *, RVA_PLAYER_DATA);
    int slots = C4PlayerSlotCount(base);
    detail[0] = 0;
    switch (cmd->opcode) {
    case C4_DEV_OP_REGROUP: {
        int anchor = (int)(arg & 0xff);
        uint32_t ah, au;
        if (anchor >= slots) return C4_DEV_RES_BAD_ARG;
        uint8_t *ao = c4_dev_unit(anchor, &ah, &au);
        if (!ao) return C4_DEV_RES_NO_ANCHOR;
        if (*(uint32_t *)(ao + 0xd8) != NO_HANDLE) return C4_DEV_RES_ANCHOR_SEATED;
        int moved = 0, unplaced = 0, seated = 0, absent = 0;
        for (int i = 0; i < slots && i < C4_MAX_UNITS; i++) {
            if (i == anchor) continue;
            uint32_t h, u;
            uint8_t *o = c4_dev_unit(i, &h, &u);
            if (!o) { absent++; continue; }
            /* a seated player is left alone: the stock call would pull it out of its seat */
            if (*(uint32_t *)(o + 0xd8) != NO_HANDLE) { seated++; continue; }
            /* re-read the anchor every time: placement may move memory, never keep a pointer across it */
            ao = c4_object(au);
            if (!ao) break;
            float centre[3]; memcpy(centre, ao + 0x5c, sizeof centre);
            bool ok = (FN(PlayerPlaceFn, RVA_PLAYER_PLACE)(h, au, centre) & 0xff) != 0;
            FN(Unit1Fn, RVA_INTERP_RESET)(u);
            if (ok) moved++; else unplaced++;
        }
        snprintf(detail, cap, ",\"anchor\":%d,\"moved\":%d,\"unplaced\":%d,\"seated\":%d,\"absent\":%d", anchor, moved, unplaced, seated, absent);
        return moved || unplaced ? C4_DEV_RES_OK : C4_DEV_RES_NOTHING;
    }
    case C4_DEV_OP_TELEPORT_FLAG: {
        int flag = (int)(arg & 0xffff), slot = (int)(arg >> 24);
        bool party = (arg >> 16) & 1u;
        if (flag >= c4_dev_flag_count() || (!party && slot >= slots)) return C4_DEV_RES_BAD_ARG;
        int moved = 0, seated = 0, absent = 0;
        for (int i = 0; i < slots && i < C4_MAX_UNITS; i++) {
            if (!party && i != slot) continue;
            uint32_t h, u;
            uint8_t *o = c4_dev_unit(i, &h, &u);
            if (!o) { absent++; continue; }
            if (*(uint32_t *)(o + 0xd8) != NO_HANDLE) { seated++; continue; }
            o_teleport_flag(u, (uint64_t)flag, 1); /* the trampoline: no follower expansion */
            FN(Unit1Fn, RVA_INTERP_RESET)(u);
            moved++;
        }
        snprintf(detail, cap, ",\"flag\":%d,\"party\":%d,\"slot\":%d,\"moved\":%d,\"seated\":%d,\"absent\":%d", flag, party, slot, moved, seated, absent);
        return moved ? C4_DEV_RES_OK : C4_DEV_RES_NOTHING;
    }
    case C4_DEV_OP_SAVE: {
        FN(Unit0Fn, RVA_GAME_SAVE)();
        bool taken = AT(uint16_t, RVA_SAVE_REQUEST) == 0x101;
        snprintf(detail, cap, ",\"save_request\":%u", AT(uint16_t, RVA_SAVE_REQUEST));
        return taken ? C4_DEV_RES_OK : C4_DEV_RES_NOT_REQUESTED;
    }
    case C4_DEV_OP_REVERT:
        FN(Unit0Fn, RVA_GAME_REVERT)();
        snprintf(detail, cap, ",\"revert_flag\":%u", AT(uint8_t, 0x2b23702));
        return C4_DEV_RES_OK;
    default:
        return C4_DEV_RES_BAD_ARG;
    }
}
#endif /* C4_KIT11_DEV */

/* Host, game thread: capture the tick tag before the stock recorder sends.
   World requests are dropped before binding; this version always returns false. */
static bool c4_k11_host_pre(int32_t record) {
    uint8_t *gt = AT(uint8_t *, RVA_GAME_TIME);
    bool bound = false;
    AcquireSRWLockExclusive(&g_lock);
    C4AuthSnapshot s; bool valid = c4_k11_scope(&s);
    C4K11HostSlot *h = &g_k11_host[(uint32_t)record % C4_RING];
    memset(h, 0, sizeof *h);
    h->record = record; h->used = 1; h->tick = gt ? *(uint32_t *)(gt + 0xc) : 0;
#if C4_KIT11_DEV
    bool live[C4_MAX_PLAYERS];
    c4_k11_live(&s, live);
    uint8_t before = g_dev_tx.state;
    C4DevTxTick(&g_dev_tx, live);
    C4DevTxDrop(&g_dev_tx); /* no all-peer commit contract: never emit COMMAND */
    c4_dev_publish(&s, valid, live);
    bool dropped = before == C4_DEV_TX_QUEUED && g_dev_tx.state == C4_DEV_TX_IDLE && g_dev_tx.dropped;
    bool settled = before == C4_DEV_TX_WAIT && g_dev_tx.state == C4_DEV_TX_IDLE;
    uint8_t acks[C4_MAX_PLAYERS]; memcpy(acks, g_dev_tx.ack, sizeof acks);
    uint8_t seq = g_dev_tx.seq, op = g_dev_tx.opcode;
#else
    (void)valid;
#endif
    h->seq = g_dev_tx.seq;
    ReleaseSRWLockExclusive(&g_lock);
#if C4_KIT11_DEV
    if (dropped) c4_event("{\"event\":\"dev_command_dropped\",\"cmd\":\"%s\",\"reason\":\"not bindable for %u ticks (load, unproven client or authority)\"}",
                          C4DevOpcodeName(op), C4_DEV_QUEUE_TIMEOUT_TICKS);
    if (settled) c4_event("{\"event\":\"dev_command_settled\",\"seq\":%u,\"cmd\":\"%s\",\"acks\":[%u,%u,%u]}", seq, C4DevOpcodeName(op), acks[1], acks[2], acks[3]);
#endif
    return bound;
}
/* Every PC, game thread, after the stock recorder returned. Discard an unused
   host slot or compare the client's consumed record with the host tick tag.
   No world command is applied here. */
static void c4_k11_tick_post(bool host, int32_t record, bool bound) {
    if (host) {
        bool created = AT(int32_t, RVA_NEXT_TICK) == record + 1;
        AcquireSRWLockExclusive(&g_lock);
        C4K11HostSlot *h = &g_k11_host[(uint32_t)record % C4_RING];
        if (h->used && h->record == record) {
            if (!created) { /* nothing was recorded, so nothing was sent: take it all back */
                C4K11CodeSlot *f = &g_k11_formats[(uint32_t)record % C4_RING];
                if (bound) { C4DevTxUnbind(&g_dev_tx); if (f->used && f->record == record) f->used = 0; }
                memset(h, 0, sizeof *h);
            }
        }
        ReleaseSRWLockExclusive(&g_lock);
        return;
    }
    bool had = g_tick_had; g_tick_had = false;
    if (!had) return;
    record = g_tick_rec;
    uint8_t *gt = AT(uint8_t *, RVA_GAME_TIME);
    uint32_t tick = gt ? *(uint32_t *)(gt + 0xc) : 0;
    uint8_t bytes[C4_K11_BLOCK_BYTES]; C4K11Block block, cmd;
    bool shift = false, have_cmd = false; int admit = C4_DEV_ADMIT_APPLY; uint8_t tag = 0;
    memset(&cmd, 0, sizeof cmd);
    AcquireSRWLockExclusive(&g_lock);
    C4AuthSnapshot s; c4_k11_scope(&s);
    if (gt && C4K11RingGet(g_k11_received, record, bytes) && C4K11BlockUnpack(bytes, record, &g_k11_caps, &block) == C4_K11_BLK_OK &&
        block.state != C4_K11_STATE_LOST && block.map_tag != C4_DEV_TICK_TAG(tick)) {
        shift = true; tag = block.map_tag; g_k11_phase_bad = true;
    }
    have_cmd = C4DevRxTake(&g_dev_rx, record, &cmd);
    if (have_cmd) admit = C4DevRxAdmit(&g_dev_rx, &cmd, tick, gt && !g_k11_phase_bad);
    ReleaseSRWLockExclusive(&g_lock);
    if (shift && InterlockedIncrement(&g_k11_phase_logged) <= 8)
        c4_event("{\"event\":\"phase_shift\",\"tick\":%u,\"rec\":%d,\"host_tick_tag\":%u,\"local_tick_tag\":%u,\"applied\":%d,\"gen\":%ld,\"map\":%d}",
                 tick, record, tag, C4_DEV_TICK_TAG(tick), AT(int32_t, RVA_APPLIED), g_map_gen, c4_map_id());
    (void)have_cmd; (void)admit; /* COMMAND is refused before admission. */
}

/* ---------------- Dev menu bridge (host render/window thread <-> game thread) ----------------
   The overlay threads never read engine memory. The game thread publishes what
   the menu needs (c4_dev_publish, once per host tick, under g_lock); the menu
   reads that copy and queues a request, also under g_lock. The game thread
   re-checks everything against live engine state when it binds the command. */
#if C4_KIT11_DEV
static C4DevStatus g_dev_pub;     /* g_lock */
static LONG g_dev_flags_gen = -1; /* game thread */
/* call under g_lock, host game thread */
static void c4_dev_publish(const C4AuthSnapshot *s, bool valid, const bool live[C4_MAX_PLAYERS]) {
    int who, why;
    g_dev_pub.available = 1;
    g_dev_pub.published_ms = GetTickCount64();
    g_dev_pub.authorized = valid && C4AuthHostAuthorized(s);
    g_dev_pub.loading = s->loading != 0;
    g_dev_pub.proven = C4K11AllProven(g_k11_peers, live, &who, &why);
    g_dev_pub.who = (uint8_t)(who < 0 ? 0 : who);
    g_dev_pub.failed = g_k11_failed;
    g_dev_pub.any_live = 0;
    g_dev_pub.local_slot = s->local_logical;
    for (int i = 0; i < C4_MAX_PLAYERS; i++) {
        g_dev_pub.live[i] = live[i]; g_dev_pub.peer_state[i] = g_k11_peers[i].state;
        g_dev_pub.any_live |= live[i];
    }
    if (g_dev_flags_gen != g_map_gen) { /* cutscene flag names of the loaded scenario, once per level */
        g_dev_flags_gen = g_map_gen;
        memset(g_dev_pub.flag_name, 0, sizeof g_dev_pub.flag_name);
        uint8_t *scen = AT(uint8_t *, RVA_SCENARIO);
        int count = c4_dev_flag_count();
        uint8_t *flags = count ? c4_tag_address(*(int32_t *)(scen + 0x4e8)) : NULL;
        g_dev_pub.flag_total = flags ? count : 0;
        for (int i = 0; flags && i < count && i < C4_DEV_FLAGS; i++) {
            const char *name = (const char *)(flags + (size_t)i * C4_DEV_FLAG_STRIDE + 4);
            for (int k = 0; k < 31 && name[k]; k++) g_dev_pub.flag_name[i][k] = (name[k] >= 0x20 && name[k] < 0x7f) ? name[k] : '?';
        }
    }
}
static int c4_dev_gate_locked(void) {
    bool fresh = g_dev_pub.available && GetTickCount64() - g_dev_pub.published_ms < 1500;
    if (!fresh) return C4_DEV_GATE_IDLE;
    int gate = C4DevGate(true, true, g_dev_pub.authorized, g_dev_pub.loading, g_dev_pub.any_live, g_dev_pub.proven,
                         g_dev_pub.failed, g_dev_tx.state);
    return gate == C4_DEV_GATE_OK ? C4_DEV_GATE_COMMIT : gate;
}
static bool c4_dev_status(C4DevStatus *out) {
    AcquireSRWLockShared(&g_lock);
    *out = g_dev_pub;
    out->available = 1;
    out->tx = g_dev_tx;
    out->gate = (uint8_t)c4_dev_gate_locked();
    ReleaseSRWLockShared(&g_lock);
    return true;
}
/* Host menu: queue one command. Returns C4_DEV_GATE_OK when it was queued. */
static int c4_dev_request(int opcode, uint32_t arg) {
    AcquireSRWLockExclusive(&g_lock);
    int gate = c4_dev_gate_locked();
    int req = gate == C4_DEV_GATE_OK ? C4DevTxRequest(&g_dev_tx, opcode, arg) : -1;
    ReleaseSRWLockExclusive(&g_lock);
    if (gate == C4_DEV_GATE_OK && req != C4_DEV_REQ_OK) gate = C4_DEV_GATE_BUSY;
    c4_event("{\"event\":\"dev_request\",\"cmd\":\"%s\",\"opcode\":%d,\"arg\":%u,\"gate\":%d,\"gate_text\":\"%s\",\"queued\":%s}",
             C4DevOpcodeName(opcode), opcode, arg, gate, C4DevGateText(gate), gate == C4_DEV_GATE_OK ? "true" : "false");
    return gate;
}
#endif
