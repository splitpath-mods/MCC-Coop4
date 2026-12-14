#include "ce_coop4_logic.h"
#include <string.h>

void C4GameToWire(const uint8_t game[C4_ACTION_BYTES], uint8_t wire[C4_ACTION_BYTES]) {
    memcpy(wire, game, C4_ACTION_BYTES);
    int16_t extended = (int16_t)(int8_t)game[0x19];
    memcpy(wire + 0x18, &extended, 2);
    wire[0x1e] = 0; wire[0x1f] = 0;
}

void C4WireToGame(const uint8_t wire[C4_ACTION_BYTES], uint8_t game[C4_ACTION_BYTES]) {
    memcpy(game, wire, C4_ACTION_BYTES);
    game[0x18] = 0;          /* never transmitted; zero on every peer */
    game[0x19] = wire[0x18]; /* low byte of the wire int16 */
}

void C4CombineAcks(const C4Ack *acks, int count, int32_t *out_last, uint64_t *out_mask) {
    int32_t low = 0;
    bool first = true;
    for (int i = 0; i < count; i++) {
        int32_t last = acks[i].valid ? acks[i].last : -1;
        if (first || last < low) { low = last; first = false; }
    }
    if (first) { *out_last = -1; *out_mask = 0; return; }
    uint64_t mask = 0;
    for (int j = 0; j < 64; j++) {
        int64_t tick = (int64_t)low + 1 + j;
        bool everyone = true;
        for (int i = 0; i < count && everyone; i++) {
            if (!acks[i].valid) { everyone = false; break; }
            if (tick <= acks[i].last) continue;
            int64_t bit = tick - acks[i].last - 1;
            everyone = bit < 64 && ((acks[i].mask >> bit) & 1u);
        }
        if (everyone) mask |= (uint64_t)1 << j;
    }
    *out_last = low;
    *out_mask = mask;
}

bool C4SeqIsNewer(bool have_previous, int32_t previous, int32_t incoming) {
    if (!have_previous) return true;
    if (incoming > previous) return true;
    /* A restarted client counts again from (near) zero. A large drop to a
       value that is not near zero is an old, delayed packet: reject it. */
    return incoming < previous - 100000 && incoming >= 0 && incoming < C4_SEQ_RESTART_MAX;
}

void C4RingPut(C4ExtEntry *ring, int32_t tick, const uint8_t act[C4_MAX_PLAYERS - 2][C4_ACTION_BYTES]) {
    C4ExtEntry *e = &ring[(uint32_t)tick % C4_RING];
    e->tick = tick;
    e->used = true;
    memcpy(e->act, act, sizeof e->act);
}

bool C4RingGet(const C4ExtEntry *ring, int32_t tick, uint8_t act[C4_MAX_PLAYERS - 2][C4_ACTION_BYTES]) {
    const C4ExtEntry *e = &ring[(uint32_t)tick % C4_RING];
    if (!e->used || e->tick != tick) { memset(act, 0, (C4_MAX_PLAYERS - 2) * C4_ACTION_BYTES); return false; }
    memcpy(act, e->act, (C4_MAX_PLAYERS - 2) * C4_ACTION_BYTES);
    return true;
}

uint32_t C4MetadataMask(int self) {
    uint32_t mask = (1u << C4_MAX_PLAYERS) - 1u;
    if (self >= 0 && self < C4_MAX_PLAYERS) mask &= ~(1u << self);
    return mask;
}

/* ---------- campaign scripts for players the scripts can't name ---------- */
static uint16_t rd16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

int C4PlayerUnits(const uint8_t *array, uint32_t units[C4_MAX_UNITS]) {
    if (!array) return 0;
    int16_t count = (int16_t)rd16(array + 0x2e);
    uint16_t stride = rd16(array + 0x22);
    int32_t data = (int32_t)rd32(array + 0x34);
    if (count <= 0 || count > 64 || stride < 0x68) return 0;
    int n = 0;
    for (int i = 0; i < count && n < C4_MAX_UNITS; i++) {
        const uint8_t *d = array + data + (size_t)i * stride;
        if (rd16(d) == 0) continue;
        uint32_t unit = rd32(d + 0x64);
        if (unit != 0xffffffffu) units[n++] = unit;
    }
    return n;
}

int C4ScriptPlayerUnits(const uint8_t *array, uint32_t units[C4_MAX_UNITS]) {
    int n = C4PlayerUnits(array, units);
    for (int i = 0, j = n - 1; i < j; i++, j--) { uint32_t t = units[i]; units[i] = units[j]; units[j] = t; }
    return n;
}

bool C4ProfileEmpty(const uint8_t *profile) {
    if (!profile) return false;
    uint32_t primary, secondary;
    memcpy(&primary, profile + 0x34, 4); memcpy(&secondary, profile + 0x48, 4);
    if (primary != 0xffffffffu || secondary != 0xffffffffu) return false;
    for (int i = 0; i < 4; i++) if (profile[0x50 + i]) return false;
    return true;
}

int C4RespawnProfile(int armed_profile, int32_t armed_tick, long armed_gen, long gen, int32_t tick) {
    if (armed_profile < 0 || armed_gen != gen || tick < armed_tick) return -1;
    return armed_profile;
}

bool C4LoadHoldDequeue(bool hold, int logical, int32_t latch_tick, int32_t tick) {
    return hold && logical > 0 && latch_tick > 0 && tick >= latch_tick;
}

int C4PlayerSlotCount(const uint8_t *array) {
    if (!array) return 0;
    int16_t count = (int16_t)rd16(array + 0x2e);
    if (count <= 0 || count > C4_MAX_UNITS || rd16(array + 0x22) != 0xc20) return 0;
    return count;
}

bool C4PlayerSlot(const uint8_t *array, int slot, uint32_t *handle, uint32_t *unit) {
    if (slot < 0 || slot >= C4PlayerSlotCount(array)) return false;
    const uint8_t *d = array + (int32_t)rd32(array + 0x34) + (size_t)slot * 0xc20;
    uint16_t salt = rd16(d);
    if (!salt) return false;
    *handle = ((uint32_t)salt << 16) | (uint32_t)slot;
    *unit = rd32(d + 0x64);
    return true;
}

int C4Followers(const uint32_t *units, int count, uint32_t unit, uint32_t out[C4_MAX_UNITS]) {
    if (count < 3 || unit == 0xffffffffu || units[0] != unit) return 0;
    int n = 0;
    for (int i = 2; i < count && n < C4_MAX_UNITS; i++) out[n++] = units[i];
    return n;
}

void C4FollowerSeat(const char *seat, char *out, unsigned size) {
    if (!size) return;
    unsigned i = 0;
    for (; seat && seat[i] && i + 1 < size; i++) out[i] = (char)(seat[i] >= 'A' && seat[i] <= 'Z' ? seat[i] + 32 : seat[i]);
    out[i] = 0;
    char *rider = strstr(out, "rider");
    char *dash = strchr(out, '-');
    if (rider) rider[5] = 0;
    else if (dash) dash[1] = 0;
}

/* MCC halo1.dll script function indices (table 0x18960F0) */
enum { HF_BEGIN = 0, HF_IF = 2, HF_AND = 5, HF_SLEEP_UNTIL = 21, HF_UNIT = 24, HF_PLAYERS = 52,
       HF_VOLUME_TEST_OBJECT = 55, HF_VOLUME_TEST_OBJECTS = 56, HF_LIST_GET = 70, HF_DAMAGE_OBJECT = 76,
       HF_GAME_REVERT = 353 };
enum { HN_PRIMITIVE = 1, HN_SCRIPT = 2, HN_VARIABLE = 4 };
#define HN_NONE 0xffffffffu
#define HT_TRIGGER_VOLUME 11

static const uint8_t *hs_node(const C4ScriptView *v, uint32_t handle) {
    if (handle == HN_NONE) return NULL;
    uint32_t i = handle & 0xffff;
    if ((int32_t)i >= v->node_count) return NULL;
    const uint8_t *n = v->nodes + (size_t)i * v->node_stride;
    uint16_t salt = rd16(n);
    if (!salt || ((handle >> 16) && (handle >> 16) != salt)) return NULL;
    return n;
}
static uint16_t hn_flags(const uint8_t *n) { return rd16(n + 6); }
static bool hs_is_call(const C4ScriptView *v, uint32_t h, int function) {
    const uint8_t *n = hs_node(v, h);
    return n && !(hn_flags(n) & (HN_PRIMITIVE | HN_SCRIPT)) && (int16_t)rd16(n + 2) == function;
}
/* the argument handles of a call node (the chain after its function-name node) */
static int hs_args(const C4ScriptView *v, uint32_t h, uint32_t *out, int max) {
    const uint8_t *n = hs_node(v, h);
    if (!n || (hn_flags(n) & HN_PRIMITIVE)) return 0;
    const uint8_t *name = hs_node(v, rd32(n + 0x10));
    if (!name) return 0;
    int k = 0;
    for (uint32_t a = rd32(name + 8); a != HN_NONE && k < max; ) {
        const uint8_t *arg = hs_node(v, a);
        if (!arg) break;
        out[k++] = a;
        a = rd32(arg + 8);
    }
    return k;
}
static bool name_is(const uint8_t *records, int32_t count, int index, const char *want) {
    if (!records || index < 0 || index >= count) return false;
    return strncmp((const char *)records + (size_t)index * 92, want, 32) == 0;
}
/* 0 or 1 for a player0/player1 reference: the static scripts (by name),
   (list_get (players) N) and (unit ...) around either; else -1 */
static int hs_player_position(const C4ScriptView *v, uint32_t h, int depth) {
    const uint8_t *n = hs_node(v, h);
    if (!n || depth > 4) return -1;
    uint16_t fl = hn_flags(n);
    if (!(fl & HN_PRIMITIVE) && (fl & HN_SCRIPT)) {
        int s = (int16_t)rd16(n + 2);
        if (name_is(v->scripts, v->script_count, s, "player0")) return 0;
        if (name_is(v->scripts, v->script_count, s, "player1")) return 1;
        return -1;
    }
    uint32_t a[2];
    if (hs_is_call(v, h, HF_UNIT)) return hs_args(v, h, a, 2) == 1 ? hs_player_position(v, a[0], depth + 1) : -1;
    if (hs_is_call(v, h, HF_LIST_GET) && hs_args(v, h, a, 2) == 2 && hs_is_call(v, a[0], HF_PLAYERS)) {
        const uint8_t *c = hs_node(v, a[1]);
        if (c && (hn_flags(c) & HN_PRIMITIVE) && !(hn_flags(c) & HN_VARIABLE)) {
            int16_t k = (int16_t)rd16(c + 0x10);
            return k >= 0 && k < 2 ? k : -1;
        }
    }
    return -1;
}
static bool hs_is_coop_ref(const C4ScriptView *v, uint32_t h) {
    const uint8_t *n = hs_node(v, h);
    if (!n || (hn_flags(n) & (HN_PRIMITIVE | HN_VARIABLE)) != (HN_PRIMITIVE | HN_VARIABLE)) return false;
    uint16_t g = rd16(n + 0x10);
    return !(g & 0x8000) && name_is(v->globals, v->global_count, g, "coop");
}
/* inside an (if coop ...) or (and coop ...): the shipped `coop` global is never set */
static bool hs_coop_guarded(const C4ScriptView *v, const int32_t *parent, uint32_t h) {
    int32_t i = (int32_t)(h & 0xffff);
    for (int depth = 0; depth < 64 && i >= 0; depth++) {
        int32_t p = parent[i];
        if (p < 0) return false;
        const uint8_t *pn = v->nodes + (size_t)p * v->node_stride;
        uint32_t ph = ((uint32_t)rd16(pn) << 16) | (uint32_t)p;
        if (hs_is_call(v, ph, HF_IF) || hs_is_call(v, ph, HF_AND)) {
            uint32_t a[3];
            if (hs_args(v, ph, a, 3) >= 1 && hs_is_coop_ref(v, a[0])) return true;
        }
        i = p;
    }
    return false;
}
static int16_t hs_volume_constant(const C4ScriptView *v, uint32_t h) {
    const uint8_t *n = hs_node(v, h);
    if (!n || !(hn_flags(n) & HN_PRIMITIVE) || (hn_flags(n) & HN_VARIABLE) || rd16(n + 4) != HT_TRIGGER_VOLUME) return -1;
    return (int16_t)rd16(n + 0x10);
}
static void add_rule(C4LethalRule *out, int *count, int max, int16_t volume, uint8_t kind, uint32_t effect, int position, bool covers) {
    for (int i = 0; i < *count; i++)
        if (out[i].volume == volume && out[i].kind == kind && out[i].effect == effect) {
            if (covers) out[i].covered |= (uint8_t)(1u << position);
            return;
        }
    if (*count >= max) return;
    C4LethalRule r = {volume, kind, (uint8_t)(covers ? 1u << position : 0), effect};
    out[(*count)++] = r;
}
static uint32_t hs_handle(const C4ScriptView *v, int32_t i) {
    return ((uint32_t)rd16(v->nodes + (size_t)i * v->node_stride) << 16) | (uint32_t)i;
}

/* A call to the named function. Map files number functions with the editor's table,
   which drifts from MCC's above index 76 (a10 compiles game_revert as 358, MCC's table
   has it at 353), so high functions are matched by the name in the script string data. */
static bool hs_is_named_call(const C4ScriptView *v, uint32_t h, const char *name, int fallback_index) {
    const uint8_t *n = hs_node(v, h);
    if (!n || (hn_flags(n) & (HN_PRIMITIVE | HN_SCRIPT))) return false;
    if (!v->strings) return (int16_t)rd16(n + 2) == fallback_index;
    const uint8_t *pn = hs_node(v, rd32(n + 0x10));
    if (!pn) return false;
    uint32_t off = rd32(pn + 0xc);
    size_t len = strlen(name);
    return off < (uint32_t)v->strings_size && (uint32_t)v->strings_size - off > len &&
           memcmp(v->strings + off, name, len + 1) == 0;
}
/* a call to `name` anywhere inside h (depth-limited) */
static bool hs_contains_call(const C4ScriptView *v, uint32_t h, const char *name, int fallback_index, int depth) {
    if (depth > 12) return false;
    if (hs_is_named_call(v, h, name, fallback_index)) return true;
    uint32_t a[64];
    int k = hs_args(v, h, a, 64);
    for (int i = 0; i < k; i++)
        if (hs_contains_call(v, a[i], name, fallback_index, depth + 1)) return true;
    return false;
}

int C4LethalRules(const C4ScriptView *v, int32_t *parent, C4LethalRule *out, int max) {
    if (!v || !v->nodes || v->node_count <= 0 || v->node_count > 65535 || v->node_stride < 0x14) return 0;
    for (int32_t i = 0; i < v->node_count; i++) parent[i] = -1;
    uint32_t a[64];
    for (int32_t i = 0; i < v->node_count; i++) {
        const uint8_t *n = v->nodes + (size_t)i * v->node_stride;
        if (!rd16(n) || (hn_flags(n) & HN_PRIMITIVE)) continue;
        int k = hs_args(v, hs_handle(v, i), a, 64);
        for (int j = 0; j < k; j++) parent[a[j] & 0xffff] = i;
    }
    int count = 0;
    for (int32_t i = 0; i < v->node_count; i++) {
        uint32_t h = hs_handle(v, i);
        if (!(h >> 16) || !hs_is_call(v, h, HF_DAMAGE_OBJECT) || hs_args(v, h, a, 3) != 2) continue;
        int pos = hs_player_position(v, a[1], 0);
        const uint8_t *eff = hs_node(v, a[0]);
        if (pos < 0 || !eff || !(hn_flags(eff) & HN_PRIMITIVE) || (hn_flags(eff) & HN_VARIABLE)) continue;
        uint32_t effect = rd32(eff + 0x10);
        bool covers = !hs_coop_guarded(v, parent, h);
        /* TEST: up through begin wrappers to the if whose then-branch holds us */
        int32_t cur = i, p = parent[i];
        while (p >= 0 && hs_is_call(v, hs_handle(v, p), HF_BEGIN)) { cur = p; p = parent[p]; }
        int16_t volume = -1; uint8_t kind = C4_LETHAL_TEST;
        uint32_t ia[3], ca[3];
        if (p >= 0 && hs_is_call(v, hs_handle(v, p), HF_IF) && hs_args(v, hs_handle(v, p), ia, 3) >= 2 &&
            (int32_t)(ia[1] & 0xffff) == cur &&
            (hs_is_call(v, ia[0], HF_VOLUME_TEST_OBJECT) || hs_is_call(v, ia[0], HF_VOLUME_TEST_OBJECTS)) &&
            hs_args(v, ia[0], ca, 3) == 2 && hs_player_position(v, ca[1], 0) == pos)
            volume = hs_volume_constant(v, ca[0]);
        /* WAKE: the last (sleep_until (volume_test_objects V (players))) before us in our begin */
        if (volume < 0 && parent[i] >= 0 && hs_is_call(v, hs_handle(v, parent[i]), HF_BEGIN)) {
            uint32_t sib[64];
            int ns = hs_args(v, hs_handle(v, parent[i]), sib, 64);
            for (int s = 0; s < ns && (int32_t)(sib[s] & 0xffff) != i; s++) {
                uint32_t sa[2];
                if (hs_is_call(v, sib[s], HF_SLEEP_UNTIL) && hs_args(v, sib[s], sa, 2) >= 1 &&
                    hs_is_call(v, sa[0], HF_VOLUME_TEST_OBJECTS) && hs_args(v, sa[0], ca, 3) == 2 && hs_is_call(v, ca[1], HF_PLAYERS)) {
                    int16_t vol = hs_volume_constant(v, ca[0]);
                    if (vol >= 0) { volume = vol; kind = C4_LETHAL_WAKE; }
                }
            }
        }
        if (volume >= 0) add_rule(out, &count, max, volume, kind, effect, pos, covers);
    }
    /* REVERT: (if (volume_test_object(s) V playerN) (... (game_revert))), a10's burn trap (R3-01) */
    for (int32_t i = 0; i < v->node_count; i++) {
        uint32_t h = hs_handle(v, i), ia[3], ca[3];
        if (!(h >> 16) || !hs_is_call(v, h, HF_IF) || hs_args(v, h, ia, 3) < 2) continue;
        if (!(hs_is_call(v, ia[0], HF_VOLUME_TEST_OBJECT) || hs_is_call(v, ia[0], HF_VOLUME_TEST_OBJECTS)) || hs_args(v, ia[0], ca, 3) != 2) continue;
        int pos = hs_player_position(v, ca[1], 0);
        int16_t volume = hs_volume_constant(v, ca[0]);
        if (pos < 0 || volume < 0 || !hs_contains_call(v, ia[1], "game_revert", HF_GAME_REVERT, 0)) continue;
        add_rule(out, &count, max, volume, C4_LETHAL_REVERT, 0, pos, !hs_coop_guarded(v, parent, h));
    }
    return count;
}

/* ---------- Kit11 authority/identity snapshot ---------- */
static const char *const k_auth_reason_names[] = {
    "wrapper", "session", "channel_span", "duplicate_mapping", "mapping_mismatch",
    "local_unmapped", "master_not_host", "role_disagree", "migration",
    "assignment_pending", "load_transition", "stale_generation",
};

int C4AuthReasons(uint32_t mask, const char *names[], int max) {
    int n = 0;
    for (unsigned i = 0; i < sizeof k_auth_reason_names / sizeof k_auth_reason_names[0] && n < max; i++)
        if (mask & (1u << i)) names[n++] = k_auth_reason_names[i];
    return n;
}

uint32_t C4AuthDigest(const C4AuthSnapshot *s) {
    C4AuthSnapshot copy = *s; /* the volatile publish fields are not identity */
    copy.generation = 0;
    copy.digest = 0;
    copy.host_authorized = 0;
    uint32_t h = 2166136261u;
    const uint8_t *p = (const uint8_t *)&copy;
    for (size_t i = 0; i < sizeof copy; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

uint32_t C4ValidateAuthSnapshot(const C4AuthSnapshot *s, const C4AuthSnapshot *prev) {
    if (!s) return C4_AUTH_F_WRAPPER | C4_AUTH_F_SESSION;
    uint32_t r = 0;
    if (!s->wrapper_present) r |= C4_AUTH_F_WRAPPER;
    if (!s->session_present) r |= C4_AUTH_F_SESSION;
    if (r) return r; /* nothing below is readable without a session */
    if (s->channel_count < 0 || s->channel_count > C4_AUTH_MAX_CHANNELS || !s->table_readable) r |= C4_AUTH_F_SPAN;
    if (s->members < 1 || s->members > C4_MAX_PLAYERS) r |= C4_AUTH_F_SPAN;
    /* per-member mapping: channels in range, forward/inverse agreement, no
       duplicates; any unmapped member inside the participating set is an
       unresolved (partial) assignment, including an unmapped host */
    for (int i = 0; i < s->members; i++) {
        int32_t ch = s->member[i].channel;
        if (ch == -1) {
            r |= C4_AUTH_F_ASSIGN;
            continue;
        }
        if (ch < 0 || ch >= s->channel_count) { r |= C4_AUTH_F_SPAN; continue; }
        if (!s->member[i].inverse_ok) r |= C4_AUTH_F_MAP;
        for (int j = 0; j < i; j++)
            if (s->member[j].channel == ch) r |= C4_AUTH_F_DUP;
    }
    if (s->assign_pending) r |= C4_AUTH_F_ASSIGN;
    /* local logical id must resolve inside the participating set */
    if (s->local_logical < 0 || s->local_logical >= s->members || s->local_logical >= C4_MAX_PLAYERS) r |= C4_AUTH_F_LOCAL;
    else if (s->member[s->local_logical].channel == -1) r |= C4_AUTH_F_LOCAL;
    /* the current master (host) must be exactly logical 0 */
    if (s->master_channel < 0 || s->master_channel >= s->channel_count) r |= C4_AUTH_F_MASTER;
    else if (s->member[0].channel != s->master_channel) r |= C4_AUTH_F_MASTER;
    /* engine role bytes must agree with the mapping */
    if (s->role_byte != s->local_logical) r |= C4_AUTH_F_ROLE;
    if ((s->is_host_flag != 0) != (s->local_logical == 0)) r |= C4_AUTH_F_MIGRATE;
    if (s->ctx_seen &&
        (s->ctx_host != (s->local_logical == 0 ? 1 : 0) || s->ctx_client != (s->local_logical > 0 ? 1 : 0)))
        r |= C4_AUTH_F_ROLE;
    if (s->loading) r |= C4_AUTH_F_LOAD;
    /* generation contract against the previous published snapshot */
    if (prev && prev->session_present) {
        if (s->generation < prev->generation) r |= C4_AUTH_F_STALE;
        else if (s->generation == prev->generation && s->digest != prev->digest) r |= C4_AUTH_F_STALE;
    }
    return r;
}

bool C4AuthHostAuthorized(const C4AuthSnapshot *s) {
    return s && s->session_present && s->local_logical == 0 && C4ValidateAuthSnapshot(s, NULL) == 0;
}

/* ---------- host-menu policy ---------- */
void C4MenuReset(C4MenuState *st) {
    st->open = false;
    st->open_generation = 0;
    st->open_map_gen = 0;
}

int C4MenuUpdate(C4MenuState *st, bool key_edge_toggle, bool key_edge_escape,
                 bool focused, bool host_authorized, bool transition,
                 uint32_t generation, int32_t map_gen) {
    if (!st->open) {
        if (key_edge_toggle && focused && host_authorized && !transition) {
            st->open = true;
            st->open_generation = generation;
            st->open_map_gen = map_gen;
        }
        return C4_MENU_CLOSE_NONE;
    }
    if (!host_authorized) { st->open = false; return C4_MENU_CLOSE_AUTHORITY_LOST; }
    if (!focused) { st->open = false; return C4_MENU_CLOSE_FOCUS_LOST; }
    if (transition || map_gen != st->open_map_gen) { st->open = false; return C4_MENU_CLOSE_TRANSITION; }
    if (key_edge_toggle) { st->open = false; return C4_MENU_CLOSE_TOGGLE; }
    if (key_edge_escape) { st->open = false; return C4_MENU_CLOSE_ESCAPE; }
    return C4_MENU_CLOSE_NONE;
}

bool C4MenuCommandVisible(int command, bool flavor_dev) {
    if (command < 0 || command >= C4_MENU_CMD_COUNT) return false;
    if (command == C4_MENU_CMD_SPAWN) return true;
    return flavor_dev; /* Checkpoint/Teleport/Noclip are Dev-flavor placeholders */
}

const char *C4MenuRefusalText(int refusal) {
    switch (refusal) {
    case C4_REFUSAL_NOT_IMPLEMENTED: return "not implemented in this build";
    case C4_REFUSAL_AUTHORITY: return "authority";
    case C4_REFUSAL_MECHANISM_UNVERIFIED: return "mechanism unverified";
    case C4_REFUSAL_DEV_ONLY: return "dev flavor only";
    default: return "not implemented in this build";
    }
}

int C4MenuCommandAllowed(int command, bool flavor_dev, bool host_authorized) {
    if (!C4MenuCommandVisible(command, flavor_dev)) return C4_REFUSAL_DEV_ONLY;
    if (!host_authorized) return C4_REFUSAL_AUTHORITY;
    if (command == C4_MENU_CMD_NOCLIP) return C4_REFUSAL_MECHANISM_UNVERIFIED;
    return C4_REFUSAL_NOT_IMPLEMENTED;
}

bool C4FreshKeyDown(bool previous_key_down) { return !previous_key_down; }

/* Window messages the menu owns while it is open. Numeric values so this
   stays free of windows.h; they are the WM_KEYDOWN..WM_SYSDEADCHAR and
   WM_MOUSEMOVE..WM_MOUSEHWHEEL ranges. WM_INPUT and WM_DEVICECHANGE (raw
   input, controllers) are deliberately NOT in this list: they are passed
   through untouched. */
bool C4MenuConsumeMessage(bool menu_open, uint32_t message) {
    if (!menu_open) return false;
    switch (message) {
    case 0x0100u: case 0x0101u: case 0x0102u: case 0x0103u: /* KEYDOWN KEYUP CHAR DEADCHAR */
    case 0x0104u: case 0x0105u: case 0x0106u: case 0x0107u: /* SYSKEYDOWN SYSKEYUP SYSCHAR SYSDEADCHAR */
    case 0x0200u: case 0x0201u: case 0x0202u: case 0x0203u: /* MOUSEMOVE LBUTTONDOWN LBUTTONUP LBUTTONDBLCLK */
    case 0x0204u: case 0x0205u: case 0x0206u:               /* RBUTTONDOWN RBUTTONUP RBUTTONDBLCLK */
    case 0x0207u: case 0x0208u: case 0x0209u:               /* MBUTTONDOWN MBUTTONUP MBUTTONDBLCLK */
    case 0x020Au:                                          /* MOUSEWHEEL */
    case 0x020Bu: case 0x020Cu: case 0x020Du:               /* XBUTTONDOWN XBUTTONUP XBUTTONDBLCLK */
    case 0x020Eu:                                          /* MOUSEHWHEEL */
        return true;
    default:
        return false;
    }
}

/* ---------- Kit11 synchronized diagnostics transport, protocol helpers ----------
   Pure and offline; see the header. No hook calls any of this yet. */
int C4K11CodeKind(int32_t wire_code) {
    switch (wire_code) {
    case 0: return C4_REC_TICK;
    case 1: case 5: case 7: case 9: case 0xA: return C4_REC_BARRIER;
    case C4_K11_CODE_TICK_BLOCK: return C4_REC_TICK_BLOCK;
    case 0xB: return C4_REC_IGNORED;
    case 0xC: case 0xD: case 0xE: case 0xF: return C4_REC_EVENT;
    default: return C4_REC_UNKNOWN; /* 3, 4, 6, 8 and anything outside 4 bits */
    }
}

bool C4K11CodeChangesBranch(int32_t code) {
    return code == C4_REC_CODE_MAP_CHANGE || code == C4_REC_CODE_REVERT || code == C4_REC_CODE_MAP_RESET;
}

bool C4K11CodeToWire(int32_t code, bool with_block, int32_t *wire) {
    *wire = code;
    if (!with_block) return C4K11CodeKind(code) != C4_REC_TICK_BLOCK && C4K11CodeKind(code) != C4_REC_UNKNOWN;
    if (code != 0) return false; /* only a tick record may carry a block */
    *wire = C4_K11_CODE_TICK_BLOCK;
    return true;
}

bool C4K11CodeFromWire(int32_t wire, int32_t *code, bool *has_block) {
    int kind = C4K11CodeKind(wire);
    *code = wire; *has_block = false;
    if (kind == C4_REC_UNKNOWN) return false;
    if (kind == C4_REC_TICK_BLOCK) { *code = 0; *has_block = true; }
    return true;
}

uint8_t C4K11FrameChunk(int32_t seq, const C4K11Caps *caps, uint8_t last_cmd_seq, uint8_t result_digest) {
    uint8_t v;
    switch ((uint32_t)seq & 3u) {
    case 0: v = caps->protocol & 0x3Fu; break;
    case 1: v = (uint8_t)(((caps->flavor_dev ? 1u : 0u) << 5) | (caps->build_tag & 0x1Fu)); break;
    case 2: v = last_cmd_seq & 0x3Fu; break;
    default: v = result_digest & 0x3Fu; break;
    }
    return (uint8_t)(C4_K11_FRAME_MARK | v);
}

void C4K11PeerReset(C4K11Peer *p) { memset(p, 0, sizeof *p); }

static int k11_peer_eval(const C4K11Peer *p, const C4K11Caps *mine) {
    if ((p->seen & 3u) != 3u) return C4_K11_PEER_UNPROVEN; /* need both identity chunks */
    if (p->protocol == 0 || p->protocol != (mine->protocol & 0x3Fu)) return C4_K11_PEER_PROTOCOL;
    if (p->flavor_dev != (mine->flavor_dev ? 1u : 0u)) return C4_K11_PEER_FLAVOR;
    if (p->build_tag != (mine->build_tag & 0x1Fu)) return C4_K11_PEER_BUILD;
    return p->good >= C4_K11_PROVE_FRAMES ? C4_K11_PEER_PROVEN : C4_K11_PEER_UNPROVEN;
}

int C4K11PeerFeed(C4K11Peer *p, const C4K11Caps *mine, int32_t seq, uint8_t chunk7, bool restarted) {
    if (restarted) C4K11PeerReset(p);
    if (!(chunk7 & C4_K11_FRAME_MARK) || (chunk7 & 0x80u)) {
        /* stock and Kit10 writers zero the pad: one such frame withdraws everything */
        C4K11PeerReset(p);
        p->state = C4_K11_PEER_LEGACY;
        return p->state;
    }
    uint8_t v = chunk7 & 0x3Fu;
    uint32_t idx = (uint32_t)seq & 3u;
    if (idx == 0) {
        if ((p->seen & 1u) && p->protocol != v) { p->good = 0; p->seen = 0; } /* identity changed: start over */
        p->protocol = v;
    } else if (idx == 1) {
        uint8_t flavor = (uint8_t)(v >> 5), tag = v & 0x1Fu;
        if ((p->seen & 2u) && (p->flavor_dev != flavor || p->build_tag != tag)) { p->good = 0; p->seen = 0; }
        p->flavor_dev = flavor; p->build_tag = tag;
    } else if (idx == 2) p->last_cmd_seq = v;
    else p->result_digest = v;
    p->seen |= (uint8_t)(1u << idx);
    if (p->good < 255) p->good++;
    p->state = (uint8_t)k11_peer_eval(p, mine);
    return p->state;
}

bool C4K11AllProven(const C4K11Peer peers[C4_MAX_PLAYERS], const bool live[C4_MAX_PLAYERS], int *who, int *why) {
    int n = 0;
    *who = -1; *why = C4_K11_PEER_UNPROVEN;
    for (int k = 1; k < C4_MAX_PLAYERS; k++) {
        if (!live[k]) continue;
        n++;
        if (peers[k].state != C4_K11_PEER_PROVEN) { *who = k; *why = peers[k].state; return false; }
    }
    return n > 0;
}

const char *C4K11PeerReason(int state) {
    switch (state) {
    case C4_K11_PEER_PROVEN: return "proven";
    case C4_K11_PEER_LEGACY: return "peer is not Kit11";
    case C4_K11_PEER_PROTOCOL: return "protocol mismatch";
    case C4_K11_PEER_FLAVOR: return "flavor mismatch";
    case C4_K11_PEER_BUILD: return "build mismatch";
    default: return "not proven yet";
    }
}

uint16_t C4K11Crc16(uint16_t crc, const uint8_t *p, unsigned n) {
    for (unsigned i = 0; i < n; i++) {
        crc ^= (uint16_t)((uint16_t)p[i] << 8);
        for (int b = 0; b < 8; b++) crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
    }
    return crc;
}

static void k11_put(uint8_t *buf, unsigned *pos, uint64_t value, unsigned bits) {
    for (unsigned i = 0; i < bits; i++, (*pos)++)
        if ((value >> (bits - 1 - i)) & 1u) buf[*pos >> 3] |= (uint8_t)(0x80u >> (*pos & 7u));
}
static uint64_t k11_get(const uint8_t *buf, unsigned *pos, unsigned bits) {
    uint64_t v = 0;
    for (unsigned i = 0; i < bits; i++, (*pos)++) v = (v << 1) | ((buf[*pos >> 3] >> (7u - (*pos & 7u))) & 1u);
    return v;
}
static uint16_t k11_block_crc(const uint8_t body[14], int32_t record) {
    uint8_t r[4];
    uint32_t u = (uint32_t)record;
    r[0] = (uint8_t)u; r[1] = (uint8_t)(u >> 8); r[2] = (uint8_t)(u >> 16); r[3] = (uint8_t)(u >> 24);
    return C4K11Crc16(C4K11Crc16(0xFFFFu, r, 4), body, 14);
}

void C4K11BlockPack(const C4K11Block *b, int32_t record, uint8_t out[C4_K11_BLOCK_BYTES]) {
    unsigned pos = 0;
    memset(out, 0, C4_K11_BLOCK_BYTES);
    k11_put(out, &pos, C4_K11_MAGIC, 12);
    k11_put(out, &pos, b->protocol & 0x3Fu, 6);
    k11_put(out, &pos, b->flavor_dev ? 1u : 0u, 1);
    k11_put(out, &pos, b->state & 3u, 2);
    k11_put(out, &pos, b->cmd_seq, 8);
    k11_put(out, &pos, b->opcode & 0x3Fu, 6);
    k11_put(out, &pos, b->target & 7u, 3);
    k11_put(out, &pos, b->map_tag, 8);
    k11_put(out, &pos, b->payload, 64);
    k11_put(out, &pos, 0, 2); /* reserved */
    k11_put(out, &pos, k11_block_crc(out, record), 16);
}

int C4K11BlockUnpack(const uint8_t in[C4_K11_BLOCK_BYTES], int32_t record, const C4K11Caps *mine, C4K11Block *out) {
    unsigned pos = 0;
    C4K11Block b;
    if (k11_get(in, &pos, 12) != C4_K11_MAGIC) return C4_K11_BLK_MAGIC;
    b.protocol = (uint8_t)k11_get(in, &pos, 6);
    b.flavor_dev = (uint8_t)k11_get(in, &pos, 1);
    b.state = (uint8_t)k11_get(in, &pos, 2);
    b.cmd_seq = (uint8_t)k11_get(in, &pos, 8);
    b.opcode = (uint8_t)k11_get(in, &pos, 6);
    b.target = (uint8_t)k11_get(in, &pos, 3);
    b.map_tag = (uint8_t)k11_get(in, &pos, 8);
    b.payload = k11_get(in, &pos, 64);
    unsigned reserved = (unsigned)k11_get(in, &pos, 2);
    uint16_t crc = (uint16_t)k11_get(in, &pos, 16);
    if (crc != k11_block_crc(in, record)) return C4_K11_BLK_CRC; /* also catches a block bound to another record */
    if (b.protocol == 0 || b.protocol != (mine->protocol & 0x3Fu)) return C4_K11_BLK_PROTOCOL;
    if (b.flavor_dev != (mine->flavor_dev ? 1u : 0u)) return C4_K11_BLK_FLAVOR;
    if (reserved) return C4_K11_BLK_RESERVED;
    if (b.state == C4_K11_STATE_INVALID) return C4_K11_BLK_STATE;
    if (b.state != C4_K11_STATE_COMMAND) {
        /* empty and lost blocks have exactly one encoding per (record, seq, map tag) */
        if (b.opcode || b.target || b.payload) return C4_K11_BLK_CANON;
        if (b.state == C4_K11_STATE_LOST && (b.cmd_seq || b.map_tag)) return C4_K11_BLK_CANON;
    } else {
        if (b.opcode == C4_K11_OP_NONE) return C4_K11_BLK_CANON;
        if (b.opcode >= C4_K11_OP_DEV_FIRST && !mine->flavor_dev) return C4_K11_BLK_DEV_ONLY;
        if (b.opcode != C4_K11_OP_DIAG_MARKER && !C4DevOpcodeKnown(b.opcode)) return C4_K11_BLK_OPCODE;
        if (b.target != C4_K11_TARGET_PARTY) return C4_K11_BLK_TARGET;   /* every command addresses the party */
    }
    *out = b;
    return C4_K11_BLK_OK;
}

int C4K11RingStore(C4K11Slot *ring, int32_t record, const uint8_t block[C4_K11_BLOCK_BYTES]) {
    C4K11Slot *e = &ring[(uint32_t)record % C4_RING];
    if (e->used && e->record == record) return memcmp(e->block, block, C4_K11_BLOCK_BYTES) ? -1 : 1;
    e->record = record; e->used = 1;
    memcpy(e->block, block, C4_K11_BLOCK_BYTES);
    return 0;
}

bool C4K11RingGet(const C4K11Slot *ring, int32_t record, uint8_t block[C4_K11_BLOCK_BYTES]) {
    const C4K11Slot *e = &ring[(uint32_t)record % C4_RING];
    if (!e->used || e->record != record) { memset(block, 0, C4_K11_BLOCK_BYTES); return false; }
    memcpy(block, e->block, C4_K11_BLOCK_BYTES);
    return true;
}

int C4K11CodeNote(C4K11CodeSlot *ring, int32_t record, int32_t code) {
    C4K11CodeSlot *e = &ring[(uint32_t)record % C4_RING];
    if (e->used && e->record == record) return e->code == (uint8_t)code ? 1 : -1;
    e->record = record; e->used = 1; e->code = (uint8_t)code;
    return 0;
}

bool C4K11CodeGet(const C4K11CodeSlot *ring, int32_t record, int32_t *code) {
    const C4K11CodeSlot *e = &ring[(uint32_t)record % C4_RING];
    if (!e->used || e->record != record) return false;
    *code = e->code;
    return true;
}

void C4K11TxReset(C4K11Tx *tx) { memset(tx, 0, sizeof *tx); }
bool C4K11TxRequestMarker(C4K11Tx *tx, uint64_t payload) {
    if (tx->pending) return false;
    tx->pending = 1; tx->pending_payload = payload;
    return true;
}
void C4K11TxDrop(C4K11Tx *tx) { tx->pending = 0; tx->pending_payload = 0; }

void C4K11TxBlock(C4K11Tx *tx, const C4K11Caps *caps, uint8_t map_tag, int32_t record, uint8_t out[C4_K11_BLOCK_BYTES]) {
    C4K11Block b;
    memset(&b, 0, sizeof b);
    b.protocol = caps->protocol; b.flavor_dev = caps->flavor_dev; b.map_tag = map_tag;
    if (tx->pending) {
        tx->seq++; /* 8-bit, wraps; the receiver compares modulo 256 */
        b.state = C4_K11_STATE_COMMAND; b.opcode = C4_K11_OP_DIAG_MARKER;
        b.target = C4_K11_TARGET_PARTY; b.payload = tx->pending_payload;
        C4K11TxDrop(tx);
    }
    b.cmd_seq = tx->seq;
    C4K11BlockPack(&b, record, out);
}

void C4K11LostBlock(const C4K11Caps *caps, int32_t record, uint8_t out[C4_K11_BLOCK_BYTES]) {
    C4K11Block b;
    memset(&b, 0, sizeof b);
    b.protocol = caps->protocol; b.flavor_dev = caps->flavor_dev; b.state = C4_K11_STATE_LOST;
    C4K11BlockPack(&b, record, out);
}

void C4K11ApplyReset(C4K11Apply *a) { memset(a, 0, sizeof *a); }

static int k11_fail(C4K11Apply *a, int reason, int detail, int32_t record) {
    if (!a->failed) { a->failed = 1; a->fail_reason = (uint8_t)reason; a->fail_detail = (uint8_t)detail; a->fail_record = record; }
    return C4_K11_APPLY_FAILED;
}

uint8_t C4K11ResultDigest(int32_t record, const C4K11Block *cmd) {
    uint8_t m[14];
    uint32_t u = (uint32_t)record;
    m[0] = (uint8_t)u; m[1] = (uint8_t)(u >> 8); m[2] = (uint8_t)(u >> 16); m[3] = (uint8_t)(u >> 24);
    m[4] = cmd->cmd_seq; m[5] = cmd->opcode;
    for (int i = 0; i < 8; i++) m[6 + i] = (uint8_t)(cmd->payload >> (8 * i));
    uint16_t c = C4K11Crc16(0xFFFFu, m, 14);
    return (uint8_t)((c ^ (c >> 6) ^ (c >> 12)) & 0x3Fu);
}

int C4K11ApplyTick(C4K11Apply *a, const C4K11CodeSlot *codes, int32_t record, bool block_expected,
                   const uint8_t *block, const C4K11Caps *mine, uint8_t map_tag, C4K11Block *cmd_out) {
    if (a->failed) return C4_K11_APPLY_FAILED;
    int32_t own;
    if (!C4K11CodeGet(codes, record, &own)) return k11_fail(a, C4_K11_FAIL_RECORD_GAP, 0, record);
    if (C4K11CodeKind(own) == C4_REC_UNKNOWN) return k11_fail(a, C4_K11_FAIL_CODE, (int)(own & 0xFF), record);
    if (C4K11CodeKind(own) != C4_REC_TICK && C4K11CodeKind(own) != C4_REC_TICK_BLOCK)
        return k11_fail(a, C4_K11_FAIL_NOT_TICK, (int)(own & 0xFF), record);
    if (a->have_record) {
        if (record <= a->last_record) return k11_fail(a, C4_K11_FAIL_RECORD_REPLAY, 0, record);
        if ((int64_t)record - a->last_record > (int64_t)C4_RING) return k11_fail(a, C4_K11_FAIL_RECORD_GAP, 0, record);
        for (int32_t r = a->last_record + 1; r < record; r++) {
            int32_t code;
            if (!C4K11CodeGet(codes, r, &code)) return k11_fail(a, C4_K11_FAIL_RECORD_GAP, 0, r);
            int kind = C4K11CodeKind(code);
            if (kind == C4_REC_TICK || kind == C4_REC_TICK_BLOCK) return k11_fail(a, C4_K11_FAIL_TICK_SKIPPED, 0, r);
            if (kind == C4_REC_UNKNOWN) return k11_fail(a, C4_K11_FAIL_CODE, (int)(code & 0xFF), r);
            if (C4K11CodeChangesBranch(code)) { a->branch++; a->branch_record = r; }
        }
    }
    a->have_record = 1; a->last_record = record;
    if (!block_expected) return C4_K11_APPLY_NONE; /* Kit10-format record: nothing can ride on it */
    if (!block) return k11_fail(a, C4_K11_FAIL_BLOCK_MISSING, 0, record);
    C4K11Block b;
    int err = C4K11BlockUnpack(block, record, mine, &b);
    if (err != C4_K11_BLK_OK) return k11_fail(a, C4_K11_FAIL_BLOCK_INVALID, err, record);
    if (b.state == C4_K11_STATE_LOST) return k11_fail(a, C4_K11_FAIL_BLOCK_LOST, 0, record);
    if (b.state == C4_K11_STATE_EMPTY) {
        if (b.cmd_seq != a->last_seq) return k11_fail(a, C4_K11_FAIL_SEQ, b.cmd_seq, record);
        return C4_K11_APPLY_NONE;
    }
    if (b.cmd_seq != (uint8_t)(a->last_seq + 1u)) return k11_fail(a, C4_K11_FAIL_SEQ, b.cmd_seq, record);
    if (b.map_tag != map_tag) return k11_fail(a, C4_K11_FAIL_MAP, b.map_tag, record);
    a->last_seq = b.cmd_seq; a->applied++;
    a->last_digest = C4K11ResultDigest(record, &b);
    if (cmd_out) *cmd_out = b;
    return C4_K11_APPLY_MARKER; /* the only command: log it, change nothing in the world */
}

const char *C4K11FailReason(int reason) {
    switch (reason) {
    case C4_K11_FAIL_NONE: return "none";
    case C4_K11_FAIL_RECORD_REPLAY: return "record replay";
    case C4_K11_FAIL_RECORD_GAP: return "record gap";
    case C4_K11_FAIL_TICK_SKIPPED: return "tick record skipped";
    case C4_K11_FAIL_NOT_TICK: return "event or barrier consumed as a tick";
    case C4_K11_FAIL_CODE: return "record code";
    case C4_K11_FAIL_BLOCK_MISSING: return "block missing";
    case C4_K11_FAIL_BLOCK_LOST: return "block lost at host";
    case C4_K11_FAIL_BLOCK_INVALID: return "block invalid";
    case C4_K11_FAIL_SEQ: return "command sequence";
    case C4_K11_FAIL_MAP: return "map mismatch";
    default: return "unknown";
    }
}

/* ---------- Kit11 Dev commands (pure protocol and state machines) ---------- */
bool C4DevOpcodeKnown(int opcode) { return opcode >= C4_DEV_OP_REGROUP && opcode <= C4_DEV_OP_LAST; }

const char *C4DevOpcodeName(int opcode) {
    switch (opcode) {
    case C4_DEV_OP_REGROUP: return "regroup";
    case C4_DEV_OP_REVERT: return "revert";
    case C4_DEV_OP_SAVE: return "save";
    case C4_DEV_OP_TELEPORT_FLAG: return "teleport_flag";
    default: return "none";
    }
}

uint64_t C4DevPayload(uint32_t tick, uint32_t arg) { return ((uint64_t)arg << 32) | tick; }
uint32_t C4DevPayloadTick(uint64_t payload) { return (uint32_t)payload; }
uint32_t C4DevPayloadArg(uint64_t payload) { return (uint32_t)(payload >> 32); }

const char *C4DevResultText(int result) {
    if (result & C4_DEV_RES_REFUSED) return C4DevAdmitText(result & 0x7F);
    switch (result) {
    case C4_DEV_RES_OK: return "ok";
    case C4_DEV_RES_NO_ANCHOR: return "anchor player has no body";
    case C4_DEV_RES_ANCHOR_SEATED: return "anchor player is in a vehicle";
    case C4_DEV_RES_BAD_ARG: return "argument out of range on this map";
    case C4_DEV_RES_NOT_REQUESTED: return "engine ignored the request (cinematic or one pending)";
    case C4_DEV_RES_NOTHING: return "nobody to move";
    default: return "unknown";
    }
}

uint8_t C4DevDigest(int32_t record, uint8_t seq, uint8_t opcode, uint32_t tick, uint8_t result, uint32_t rng_after) {
    uint8_t m[15];
    uint32_t u = (uint32_t)record;
    m[0] = (uint8_t)u; m[1] = (uint8_t)(u >> 8); m[2] = (uint8_t)(u >> 16); m[3] = (uint8_t)(u >> 24);
    m[4] = seq; m[5] = opcode; m[6] = result;
    for (int i = 0; i < 4; i++) { m[7 + i] = (uint8_t)(tick >> (8 * i)); m[11 + i] = (uint8_t)(rng_after >> (8 * i)); }
    uint16_t c = C4K11Crc16(0xFFFFu, m, 15);
    return (uint8_t)((c ^ (c >> 6) ^ (c >> 12)) & 0x3Fu);
}

void C4DevTxReset(C4DevTx *tx) { memset(tx, 0, sizeof *tx); }

int C4DevTxRequest(C4DevTx *tx, int opcode, uint32_t arg) {
    if (!C4DevOpcodeKnown(opcode)) return C4_DEV_REQ_OPCODE;
    if (tx->state != C4_DEV_TX_IDLE) return C4_DEV_REQ_BUSY;
    tx->state = C4_DEV_TX_QUEUED; tx->opcode = (uint8_t)opcode; tx->arg = arg;
    tx->record = -1; tx->tick = 0; tx->result = 0; tx->digest = 0; tx->dropped = 0; tx->wait_ticks = 0;
    memset(tx->ack, 0, sizeof tx->ack); memset(tx->ack_seq_seen, 0, sizeof tx->ack_seq_seen);
    return C4_DEV_REQ_OK;
}

bool C4DevTxBind(C4DevTx *tx, const C4K11Caps *caps, int32_t record, uint32_t tick, C4K11Block *out) {
    if (tx->state != C4_DEV_TX_QUEUED) return false;
    tx->seq++; /* 8-bit, wraps; receivers compare modulo 256 */
    tx->state = C4_DEV_TX_BOUND; tx->record = record; tx->tick = tick;
    memset(out, 0, sizeof *out);
    out->protocol = caps->protocol; out->flavor_dev = caps->flavor_dev;
    out->state = C4_K11_STATE_COMMAND; out->cmd_seq = tx->seq; out->opcode = tx->opcode;
    out->target = C4_K11_TARGET_PARTY; out->map_tag = C4_DEV_TICK_TAG(tick);
    out->payload = C4DevPayload(tick, tx->arg);
    return true;
}

void C4DevTxUnbind(C4DevTx *tx) {
    if (tx->state != C4_DEV_TX_BOUND) return;
    tx->seq--; tx->state = C4_DEV_TX_QUEUED; tx->record = -1; tx->tick = 0;
}

void C4DevTxApplied(C4DevTx *tx, uint8_t result, uint8_t digest, const bool live[C4_MAX_PLAYERS]) {
    if (tx->state != C4_DEV_TX_BOUND) return;
    tx->state = C4_DEV_TX_WAIT; tx->result = result; tx->digest = digest; tx->wait_ticks = 0; tx->issued++;
    bool any = false;
    for (int k = 1; k < C4_MAX_PLAYERS; k++) {
        tx->ack[k] = live[k] ? C4_DEV_ACK_WAIT : C4_DEV_ACK_NONE; tx->ack_seq_seen[k] = 0;
        any = any || live[k];
    }
    if (!any) tx->state = C4_DEV_TX_IDLE;
}

void C4DevTxAckFrame(C4DevTx *tx, int peer, int32_t input_seq, uint8_t value6) {
    if (tx->state != C4_DEV_TX_WAIT || peer < 1 || peer >= C4_MAX_PLAYERS || tx->ack[peer] != C4_DEV_ACK_WAIT) return;
    uint32_t idx = (uint32_t)input_seq & 3u;
    value6 &= 0x3Fu;
    /* the digest counts only when it follows a frame that already echoed this
       sequence: both values come from one locked client state, in order */
    if (idx == 2) tx->ack_seq_seen[peer] = value6 == (tx->seq & 0x3Fu);
    else if (idx == 3 && tx->ack_seq_seen[peer])
        tx->ack[peer] = value6 == tx->digest ? C4_DEV_ACK_OK : C4_DEV_ACK_MISMATCH;
}

void C4DevTxTick(C4DevTx *tx, const bool live[C4_MAX_PLAYERS]) {
    if (tx->state == C4_DEV_TX_QUEUED) {
        if (++tx->wait_ticks > C4_DEV_QUEUE_TIMEOUT_TICKS) C4DevTxDrop(tx);
        return;
    }
    if (tx->state != C4_DEV_TX_WAIT) return;
    bool timeout = ++tx->wait_ticks > C4_DEV_ACK_TIMEOUT_TICKS, waiting = false;
    for (int k = 1; k < C4_MAX_PLAYERS; k++) {
        if (tx->ack[k] != C4_DEV_ACK_WAIT) continue;
        if (timeout || !live[k]) tx->ack[k] = C4_DEV_ACK_TIMEOUT; /* a dropped client never answers */
        else waiting = true;
    }
    if (!waiting) tx->state = C4_DEV_TX_IDLE;
}

void C4DevTxDrop(C4DevTx *tx) {
    if (tx->state != C4_DEV_TX_QUEUED) return;
    tx->state = C4_DEV_TX_IDLE; tx->dropped = 1;
}

void C4DevRxReset(C4DevRx *rx) { memset(rx, 0, sizeof *rx); }

static bool dev_same_cmd(const C4K11Block *a, const C4K11Block *b) {
    return a->protocol == b->protocol && a->flavor_dev == b->flavor_dev && a->state == b->state &&
           a->cmd_seq == b->cmd_seq && a->opcode == b->opcode && a->target == b->target &&
           a->map_tag == b->map_tag && a->payload == b->payload;
}
static void dev_rx_fail(C4DevRx *rx, int reason) {
    if (!rx->failed) { rx->failed = 1; rx->fail_reason = (uint8_t)reason; }
}

int C4DevRxStore(C4DevRx *rx, int32_t record, const C4K11Block *cmd) {
    C4DevRxSlot *free_slot = NULL;
    /* a late resend of a record this PC already consumed (the engine drops the record
       itself at its in-order admission): the command is done, nothing to retain */
    uint8_t ahead = (uint8_t)(cmd->cmd_seq - rx->last_seq);
    if (ahead == 0 || ahead > 0x80u) return 1;
    for (int i = 0; i < C4_DEV_RX_SLOTS; i++) {
        C4DevRxSlot *s = &rx->slot[i];
        if (!s->used) { if (!free_slot) free_slot = s; continue; }
        if (s->record != record) continue;
        if (dev_same_cmd(&s->cmd, cmd)) return 1;
        dev_rx_fail(rx, C4_DEV_ADMIT_STORE);
        return -1;
    }
    if (!free_slot) { dev_rx_fail(rx, C4_DEV_ADMIT_STORE); return -1; }
    free_slot->used = 1; free_slot->record = record; free_slot->cmd = *cmd;
    return 0;
}

bool C4DevRxTake(C4DevRx *rx, int32_t record, C4K11Block *out) {
    for (int i = 0; i < C4_DEV_RX_SLOTS; i++) {
        C4DevRxSlot *s = &rx->slot[i];
        if (!s->used || s->record != record) continue;
        *out = s->cmd; s->used = 0;
        return true;
    }
    return false;
}

int C4DevRxAdmit(C4DevRx *rx, const C4K11Block *cmd, uint32_t local_tick, bool phase_ok) {
    int why = C4_DEV_ADMIT_APPLY;
    if (rx->failed) return C4_DEV_ADMIT_FAILED;
    if (cmd->state != C4_K11_STATE_COMMAND || !C4DevOpcodeKnown(cmd->opcode) || cmd->target != C4_K11_TARGET_PARTY) why = C4_DEV_ADMIT_OPCODE;
    else if (cmd->cmd_seq != (uint8_t)(rx->last_seq + 1u)) why = C4_DEV_ADMIT_SEQ;
    else if (C4DevPayloadTick(cmd->payload) != local_tick || cmd->map_tag != C4_DEV_TICK_TAG(local_tick)) why = C4_DEV_ADMIT_TICK;
    else if (!phase_ok) why = C4_DEV_ADMIT_PHASE;
    if (why != C4_DEV_ADMIT_APPLY) dev_rx_fail(rx, why);
    return why;
}

uint8_t C4DevRxResult(C4DevRx *rx, const C4K11Block *cmd, int32_t record, uint8_t result, uint32_t rng_after) {
    uint8_t digest = C4DevDigest(record, cmd->cmd_seq, cmd->opcode, C4DevPayloadTick(cmd->payload), result, rng_after);
    rx->last_seq = cmd->cmd_seq;
    rx->ack_seq = cmd->cmd_seq & 0x3Fu; rx->ack_digest = digest;
    if (result & C4_DEV_RES_REFUSED) rx->refused++; else rx->applied++;
    return digest;
}

const char *C4DevAdmitText(int admit) {
    switch (admit) {
    case C4_DEV_ADMIT_APPLY: return "applied";
    case C4_DEV_ADMIT_FAILED: return "refused: an earlier refusal is latched";
    case C4_DEV_ADMIT_OPCODE: return "refused: unknown command";
    case C4_DEV_ADMIT_SEQ: return "refused: command sequence gap";
    case C4_DEV_ADMIT_TICK: return "refused: record consumed at another tick than the host created it";
    case C4_DEV_ADMIT_PHASE: return "refused: tick phase shifted earlier";
    case C4_DEV_ADMIT_STORE: return "refused: conflicting command for one record";
    default: return "refused";
    }
}

int C4DevGate(bool flavor_dev, bool transport, bool host_authorized, bool loading, bool any_live,
              bool all_proven, bool failed, int tx_state) {
    if (!flavor_dev) return C4_DEV_GATE_FLAVOR;
    if (!transport) return C4_DEV_GATE_TRANSPORT;
    if (loading) return C4_DEV_GATE_LOADING;
    if (!host_authorized) return C4_DEV_GATE_AUTHORITY;
    if (failed) return C4_DEV_GATE_FAILED;
    if (!any_live) return C4_DEV_GATE_NO_CLIENT;
    if (!all_proven) return C4_DEV_GATE_UNPROVEN;
    if (tx_state != C4_DEV_TX_IDLE) return C4_DEV_GATE_BUSY;
    return C4_DEV_GATE_OK;
}

const char *C4DevGateText(int gate) {
    switch (gate) {
    case C4_DEV_GATE_OK: return "ready";
    case C4_DEV_GATE_FLAVOR: return "Dev flavor only";
    case C4_DEV_GATE_TRANSPORT: return "needs the experimental-transport Dev build on every PC";
    case C4_DEV_GATE_AUTHORITY: return "host only";
    case C4_DEV_GATE_LOADING: return "level is loading";
    case C4_DEV_GATE_UNPROVEN: return "a client has not proven the same build yet";
    case C4_DEV_GATE_FAILED: return "transport refused a block earlier in this session";
    case C4_DEV_GATE_BUSY: return "previous command still in flight";
    case C4_DEV_GATE_NO_CLIENT: return "no client connected";
    case C4_DEV_GATE_COMMIT: return "disabled: all-peer commit/abort is not proven";
    case C4_DEV_GATE_IDLE: return "simulation is not running (menu, pause or load)";
    default: return "unavailable";
    }
}
