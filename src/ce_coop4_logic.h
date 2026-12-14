#ifndef CE_COOP4_LOGIC_H
#define CE_COOP4_LOGIC_H
/* Pure helpers for the CE four-player co-op mod. No game memory access here,
   so everything in this file is covered by tests/ce_coop4_tests.c.
   Kit11 adds the authority-snapshot validation and host-menu policy below;
   they stay C-only so the C++ overlay can include this header through a C
   bridge (ce_host_menu.h) without dragging C++ types into the runtime. */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define C4_VERSION "0.7.3-beta.1"
#define C4_PROTOCOL_VERSION 1
/* Offline-tested transport experiment. Default builds retain the Kit10 wire. */
#ifndef C4_K11_TRANSPORT
#define C4_K11_TRANSPORT 0
#endif
#if C4_K11_TRANSPORT != 0 && C4_K11_TRANSPORT != 1
#error C4_K11_TRANSPORT must be 0 or 1
#endif
/* Kit11 ships exactly two flavors, each as one identical DLL for every PC.
   This is a compile-time gate, never a runtime switch: Normal omits the
   developer controls entirely, so a Dev command cannot be reached by a
   patched config or a forged packet. */
#ifndef C4_KIT11_DEV
#define C4_KIT11_DEV 0
#endif
#define C4_FLAVOR (C4_KIT11_DEV ? "dev" : "normal")

#define C4_ACTION_BYTES 0x30u   /* one player action, game and wire layouts */
#define C4_INPUT_BYTES 0x58u    /* client -> host input packet payload */
#define C4_MAX_PLAYERS 4
#define C4_RING 1024u           /* must exceed the host's 64-tick backlog limit */

/* Wire layout differs from game layout only at 0x18 (wire: int16 of game's
   signed byte 0x19; game byte 0x18 is never transmitted) and wire 0x1E (= 0).
   Mirrors 0xAB14E0 (game->wire) and 0xAB1324 / 0x56770 (wire->game). */
void C4GameToWire(const uint8_t game[C4_ACTION_BYTES], uint8_t wire[C4_ACTION_BYTES]);
void C4WireToGame(const uint8_t wire[C4_ACTION_BYTES], uint8_t game[C4_ACTION_BYTES]);

/* Client input packet fields (offsets inside the 0x58 payload). */
#define C4_PKT_SEQ 0x30u
#define C4_PKT_RECEIVED 0x34u
#define C4_PKT_FLAG_A 0x38u
#define C4_PKT_FLAG_B 0x39u
#define C4_PKT_LAST_TICK 0x3Cu
#define C4_PKT_ACK_MASK 0x40u

typedef struct {
    bool valid;
    int32_t last;      /* last tick applied by that client */
    uint64_t mask;     /* bit j: holds tick last+1+j */
} C4Ack;

/* Intersection of several clients' acks: a tick counts as acknowledged only
   if every client has it. Invalid (silent) clients acknowledge nothing. */
void C4CombineAcks(const C4Ack *acks, int count, int32_t *out_last, uint64_t *out_mask);

/* Accept a client's packet if its sequence is newer, or if the client restarted
   (a big drop to a value below C4_SEQ_RESTART_MAX). */
#define C4_SEQ_RESTART_MAX 4096
bool C4SeqIsNewer(bool have_previous, int32_t previous, int32_t incoming);

typedef struct {
    int32_t tick;
    bool used;
    uint8_t act[C4_MAX_PLAYERS - 2][C4_ACTION_BYTES]; /* players 2 and 3, wire layout */
} C4ExtEntry;

void C4RingPut(C4ExtEntry *ring, int32_t tick, const uint8_t act[C4_MAX_PLAYERS - 2][C4_ACTION_BYTES]);
/* Returns false (and zero actions) if that tick was never stored or was overwritten. */
bool C4RingGet(const C4ExtEntry *ring, int32_t tick, uint8_t act[C4_MAX_PLAYERS - 2][C4_ACTION_BYTES]);

/* Metadata recipients: every logical id 0..3 except our own. */
uint32_t C4MetadataMask(int self);

/* ---------- campaign scripts for players the scripts can't name (0.5.0) ----------
   The level scripts reach players only as player0/player1 = (list_get (players) 0/1).
   (players) walks the player table in slot order, but the engine's list_add (0xBFC144)
   PREPENDS, so the list comes out REVERSED: player0 is the highest occupied slot, i.e.
   the last player to join, and the host (slot 0) is player0 only when alone. Live a10
   run 2026-12-14 (3 players): x10 suspended player0+player1 at tick 1 (host + slot 1,
   slot 1 first), player 3 spawned at tick 2 and became player0, so the cutscene's
   unsuspend reached slot 2 and the host stayed suspended (looks, cannot move). Everyone
   past the second list entry is a "follower" of player0. */
#define C4_MAX_UNITS 16

/* Units of the players in player-table SLOT order (slot 0 = host), from the raw player
   data array (header +0x22 element size, +0x2E element count, +0x34 data offset;
   element +0 salt (0 = free), +0x64 unit). Returns how many. */
int C4PlayerUnits(const uint8_t *player_array, uint32_t units[C4_MAX_UNITS]);
/* The same units in (players) order as the scripts see it: slot order reversed, so
   units[0] is the scripts' player0 and units[1] their player1. Returns how many. */
int C4ScriptPlayerUnits(const uint8_t *player_array, uint32_t units[C4_MAX_UNITS]);
/* Player slots as they are, NOT compacted (0.6.1, Dev commands: a command names a
   slot, and a dead player must not shift everyone behind it). Count is 0 unless the
   header is the engine's own (element size 0xC20, which 0xAD2FBC hard-codes). */
int C4PlayerSlotCount(const uint8_t *player_array);
/* false: slot out of range or free. *handle = salt << 16 | slot (the datum handle
   the engine's iterator 0xBBB74C yields), *unit may be 0xFFFFFFFF (dead). */
bool C4PlayerSlot(const uint8_t *player_array, int slot, uint32_t *handle, uint32_t *unit);
/* The followers of `unit` (positions 2+) if `unit` is player0's, else 0. */
int C4Followers(const uint32_t *units, int count, uint32_t unit, uint32_t out[C4_MAX_UNITS]);
/* Seat label a follower boards with: player0's, lower-cased, cut after "rider"
   ("P-riderLF" -> "p-rider") or after the first '-' ("W-driver" -> "w-"). The
   engine's seat search (0xB065E0) is strstr over lower-cased seat labels. */
void C4FollowerSeat(const char *seat, char *out, unsigned size);

/* Starting profiles (scenario +0x348 count, +0x34C tag pointer, 0x68-byte records:
   +0x34 primary weapon tag id, +0x48 secondary weapon tag id, +0x50 four grenade
   counts; what 0xAD0174 reads). true = the profile gives no weapon and no grenade.
   a10's co-op respawn profile (index 1, "a10_coop_profile") is empty: a player who
   dies on a10 comes back unarmed even after the armory (2026-12-14 report). */
bool C4ProfileEmpty(const uint8_t *profile);
/* Respawn loadout (0.7.3). A spawn (0xAD4184 -> 0xAD0174) applied an empty profile;
   the scripts last gave a profile with a weapon at game tick armed_tick of this
   level (armed_profile, -1 = none). Returns the profile to add, or -1: none recorded,
   another level, or the world was reverted to before the scripts armed the players. */
int C4RespawnProfile(int armed_profile, int32_t armed_tick, long armed_gen, long gen, int32_t tick);

/* Client hold across a level load (0.7.3; 2026-12-14 live run). When the host ends a
   level, the client's load latch flips at once, but its own load (LoadLevelCoop) can
   start much later: on one PC about 22 s later, right after the host's first record of
   the NEW level arrived. The old world's input stage dequeued that record (tick 19728
   of a10 instead of tick 0 of a30), so the new level ran one record late and stopped
   for good at its first checkpoint barrier (code 5): "stuck in the cutscene".
   true = do not dequeue now: a client (logical > 0) whose latch flipped at old-world
   tick latch_tick (> 0) and whose world is still at or past that tick, before its own
   LoadLevelCoop ran. A world that restarted (tick < latch_tick) is never held. */
bool C4LoadHoldDequeue(bool hold, int logical, int32_t latch_tick, int32_t tick);

/* Script syntax (scenario script data, 0x14-byte nodes: +0 salt, +2 function or
   script index, +4 type, +6 flags (1 primitive, 2 script call, 4 variable),
   +8 next, +0x10 data). Scripts and globals are 92-byte records, name first. */
typedef struct {
    const uint8_t *nodes; int32_t node_count, node_stride;
    const uint8_t *scripts; int32_t script_count;
    const uint8_t *globals; int32_t global_count;
    const char *strings; int32_t strings_size; /* script string data (function names), may be NULL */
} C4ScriptView;
/* A lethal or hazard volume the scripts apply to player0/player1 only:
   kind TEST = (if (volume_test_object(s) V playerN) (damage_object E playerN)),
   kind WAKE = (sleep_until (volume_test_objects V (players))) ... (damage_object E playerN).
   kind REVERT = (if (volume_test_object(s) V playerN) (... (game_revert))), effect 0.
   covered: bit N set when the scripts damage playerN themselves (not under the
   never-true `coop` global, finding M2). */
enum { C4_LETHAL_TEST = 0, C4_LETHAL_WAKE = 1, C4_LETHAL_REVERT = 2 };
typedef struct { int16_t volume; uint8_t kind, covered; uint32_t effect; } C4LethalRule;
#define C4_MAX_LETHAL 48
/* `parent` is scratch of node_count entries. Returns the number of rules. */
int C4LethalRules(const C4ScriptView *view, int32_t *parent, C4LethalRule *out, int max);

/* ---------- Kit11 authority/identity snapshot (0.6.0) ----------
   The runtime fills a C4AuthSnapshot on the session-owning thread, validates
   it here and publishes the copy the UI reads. The render thread never chases
   raw engine pointers; validation rejects disagreement instead of guessing. */

/* validation failures as a bitmask; 0 = the snapshot may be trusted */
enum {
    C4_AUTH_F_WRAPPER = 1u << 0,  /* session wrapper pointer absent */
    C4_AUTH_F_SESSION = 1u << 1,  /* peer session absent or not assigned */
    C4_AUTH_F_SPAN    = 1u << 2,  /* channel count out of bounds / table span unreadable / channel index out of range */
    C4_AUTH_F_DUP     = 1u << 3,  /* two logical ids map to one channel */
    C4_AUTH_F_MAP     = 1u << 4,  /* forward and inverse mapping disagree */
    C4_AUTH_F_LOCAL   = 1u << 5,  /* local logical id unresolved */
    C4_AUTH_F_MASTER  = 1u << 6,  /* current master not mapped to logical 0 */
    C4_AUTH_F_ROLE    = 1u << 7,  /* engine role / load-context bytes disagree with the mapping */
    C4_AUTH_F_MIGRATE = 1u << 8,  /* host flag disagrees with logical 0 (migration) */
    C4_AUTH_F_ASSIGN  = 1u << 9,  /* slot assignment still resolving / member unmapped */
    C4_AUTH_F_LOAD    = 1u << 10, /* level load / screen transition in progress */
    C4_AUTH_F_STALE   = 1u << 11, /* generation not monotonic / contradicts the previous snapshot */
};
#define C4_AUTH_MAX_CHANNELS 64

typedef struct {
    int32_t channel;    /* forward map logical -> channel, -1 = unmapped */
    uint8_t connected;  /* channel record's connected bit */
    uint8_t inverse_ok; /* channel record's logical id reads this logical back */
} C4AuthMember;

typedef struct {
    uint32_t generation;      /* publish generation, monotonic across publishes */
    uint32_t digest;          /* digest of the identity fields (excludes generation) */
    uint8_t  flavor_dev;      /* 1 = Dev flavor */
    uint8_t  protocol;        /* C4_PROTOCOL_VERSION */
    uint8_t  wrapper_present;
    uint8_t  session_present;
    uint8_t  table_readable;  /* the whole channel table span is readable */
    uint8_t  assign_pending;  /* deferred slot assignment still in flight */
    uint8_t  loading;         /* level load / transition in progress */
    uint8_t  ctx_seen;        /* LoadLevelCoop host/client bytes have been observed */
    uint8_t  ctx_host, ctx_client;
    uint8_t  host_authorized; /* derived by the publisher: valid && local logical 0 */
    int32_t  members;         /* participating logical members */
    int32_t  local_logical;   /* -1 = unknown */
    int32_t  local_channel;
    int32_t  master_channel;  /* session master (host) channel, -1 = unknown */
    int32_t  channel_count;
    int32_t  role_byte;       /* engine role (RVA 0x1B7B4AC) */
    uint8_t  is_host_flag;    /* engine host flag (RVA 0x1B7AA78) */
    int32_t  map_gen;         /* level-load counter */
    C4AuthMember member[C4_MAX_PLAYERS];
} C4AuthSnapshot;

/* All checks the slice requires, in one bitmask: wrapper/session lifetime,
   channel count and span bounds, forward/inverse uniqueness, local logical
   resolvable, current master mapped to logical 0, role bytes consistent,
   no unresolved assignment / migration / load transition, generation monotonic.
   `prev` may be NULL (first publish or a pure re-check). */
uint32_t C4ValidateAuthSnapshot(const C4AuthSnapshot *snap, const C4AuthSnapshot *prev);
/* Derived authority: a fully valid snapshot whose local logical id is 0. */
bool C4AuthHostAuthorized(const C4AuthSnapshot *snap);
/* Digest of the identity fields; equal digests mean "same authority world". */
uint32_t C4AuthDigest(const C4AuthSnapshot *snap);
/* Bounded list of reason names for a mask; returns how many were written. */
int C4AuthReasons(uint32_t mask, const char *names[], int max);

/* ---------- host-menu policy (pure; no engine access, no side effects) ---------- */
enum {
    C4_MENU_CLOSE_NONE = 0,
    C4_MENU_CLOSE_ESCAPE,
    C4_MENU_CLOSE_FOCUS_LOST,
    C4_MENU_CLOSE_AUTHORITY_LOST,
    C4_MENU_CLOSE_TRANSITION,
    C4_MENU_CLOSE_TOGGLE, /* the toggle key closed it */
};
/* placeholder rows; the Dev ones exist only in the Dev flavor */
enum {
    C4_MENU_CMD_SPAWN = 0,
    C4_MENU_CMD_CHECKPOINT, /* Dev flavor only */
    C4_MENU_CMD_TELEPORT,   /* Dev flavor only */
    C4_MENU_CMD_NOCLIP,     /* Dev flavor only */
    C4_MENU_CMD_COUNT
};
/* refusal codes; the exact strings come from C4MenuRefusalText */
enum {
    C4_REFUSAL_NONE = 0,             /* never returned by this build */
    C4_REFUSAL_NOT_IMPLEMENTED,      /* "not implemented in this build" */
    C4_REFUSAL_AUTHORITY,            /* "authority" */
    C4_REFUSAL_MECHANISM_UNVERIFIED, /* "mechanism unverified" */
    C4_REFUSAL_DEV_ONLY,             /* "dev flavor only" */
};

typedef struct {
    bool open;
    uint32_t open_generation; /* snapshot generation when the menu opened */
    int32_t open_map_gen;     /* level-load counter when the menu opened */
} C4MenuState;

void C4MenuReset(C4MenuState *st);
/* One policy step. key_edge_* are fresh key-down edges (auto-repeat filtered
   by the caller through C4FreshKeyDown). The menu opens only on a fresh
   toggle edge while focused, host-authorized and not in a transition, and
   closes on Escape, focus loss, host loss or a level/loading transition.
   Returns the C4_MENU_CLOSE_* reason when it just closed, else _NONE. */
int C4MenuUpdate(C4MenuState *st, bool key_edge_toggle, bool key_edge_escape,
                 bool focused, bool host_authorized, bool transition,
                 uint32_t generation, int32_t map_gen);
/* placeholder visibility per flavor and the exact refusal text to display */
bool C4MenuCommandVisible(int command, bool flavor_dev);
const char *C4MenuRefusalText(int refusal);
/* The single gate every future command path must call. No command is
   implemented in this build, so it never returns C4_REFUSAL_NONE; a Dev
   command id is refused with C4_REFUSAL_DEV_ONLY even before authority is
   considered, so it stays unreachable in a Normal flavor. */
int C4MenuCommandAllowed(int command, bool flavor_dev, bool host_authorized);
/* Overlay input consumption: while the menu is open, the local window's
   keyboard/mouse messages belong to the menu; everything else passes through
   to the original procedure. Nothing anywhere in this policy (or the overlay)
   writes gameplay actions: there is deliberately no "zero the actions" path. */
bool C4MenuConsumeMessage(bool menu_open, uint32_t message);
/* WM_KEYDOWN/WM_SYSKEYDOWN auto-repeat filter: an edge is fresh only when the
   key was not already down (bit 30 of lParam clear). */
bool C4FreshKeyDown(bool previous_key_down);

/* ---------- Kit11 synchronized diagnostics transport, protocol helpers ----------
   Pure helpers. Default builds call none of these from transport hooks; the
   wire stays "tick+2actions" and no command can be issued. Explicit experimental
   builds use negotiation and EMPTY blocks only (ce_coop4_transport.inc). Evidence and the
   remaining blockers are in reports/kit11-host-menu-research/
   TRANSPORT-RESTORE-RESOLUTION.md. Nothing here has run inside MCC.

   Record code (4 raw bits at record+0x60). The engine produces:
     0            tick record                       (0x571E0)
     1,5,7,9,0xA  barrier records, written directly (0x56330 from 0xAC2830:
                  1 map change, 5 flag 0x2B23707, 7 revert, 9 map reset,
                  0xA flag 0x2B23722)
     0xC..0xF     event records via the pending-code global (0x56D31)
   0xB is popped and ignored by the client; 2,3,4,6,8 are never produced.
   Kit11 marks "tick record followed by a Kit11 block" with code 2. Events and
   barriers never carry a block and keep their Kit10 bytes. (The earlier
   proposal remapped 0 -> 1 and 0xB..0xF -> 2..6; that collides with the
   barrier codes 1 and 5 and is rejected.) */
enum { C4_REC_TICK = 0, C4_REC_BARRIER, C4_REC_EVENT, C4_REC_IGNORED, C4_REC_TICK_BLOCK, C4_REC_UNKNOWN };
#define C4_K11_CODE_TICK_BLOCK 2
#define C4_REC_CODE_MAP_CHANGE 1
#define C4_REC_CODE_REVERT 7
#define C4_REC_CODE_MAP_RESET 9
int C4K11CodeKind(int32_t wire_code);
/* true for the barriers after which the world is a different branch
   (revert, map reset, map change) */
bool C4K11CodeChangesBranch(int32_t code);
/* writer side: the code to put on the wire. A block may ride only on a tick
   record; returns false (and leaves *wire = code) for any other request. */
bool C4K11CodeToWire(int32_t code, bool with_block, int32_t *wire);
/* reader side: the code the engine must see and whether a block follows.
   false = a code no engine and no Kit11 writer produces (latch, do not guess). */
bool C4K11CodeFromWire(int32_t wire, int32_t *code, bool *has_block);

/* Wire sizes (bits, without the 8-bit message id). The id makes both totals
   byte-exact, so neither format has pad bits. */
#define C4_K11_KIT10_TICK_BITS 1344u /* stock 690 + two 327-bit actions */
#define C4_K11_BLOCK_BITS 128u
#define C4_K11_BLOCK_BYTES 16u
#define C4_K11_TICK_BLOCK_BITS (C4_K11_KIT10_TICK_BITS + C4_K11_BLOCK_BITS)

typedef struct { uint8_t protocol; uint8_t flavor_dev; uint8_t build_tag; } C4K11Caps;

/* --- client -> host capability frame: 7 bits per MSG_RAW_INPUT ---
   bit 6 = 1 (stock/Kit10 pad is 0); chunk index = seq & 3:
   0 protocol(6) | 1 flavor(1) build tag(5) | 2 last applied command seq(6) |
   3 result digest(6). */
#define C4_K11_FRAME_MARK 0x40u
#define C4_K11_PROVE_FRAMES 8
uint8_t C4K11FrameChunk(int32_t seq, const C4K11Caps *caps, uint8_t last_cmd_seq, uint8_t result_digest);
enum {
    C4_K11_PEER_UNPROVEN = 0, /* not enough consistent frames yet */
    C4_K11_PEER_PROVEN,       /* same protocol, flavor and build tag */
    C4_K11_PEER_LEGACY,       /* sent a frame without the mark: Kit10 or stock */
    C4_K11_PEER_PROTOCOL,     /* "protocol mismatch" */
    C4_K11_PEER_FLAVOR,       /* "flavor mismatch" */
    C4_K11_PEER_BUILD,        /* "build mismatch" */
};
typedef struct {
    uint8_t state, good, seen;
    uint8_t protocol, flavor_dev, build_tag;
    uint8_t last_cmd_seq, result_digest; /* 6-bit values from chunks 2 and 3 */
} C4K11Peer;
void C4K11PeerReset(C4K11Peer *p);
/* Feed one frame. The caller passes only packets its sequence filter accepted
   as newer (C4SeqIsNewer), so duplicates and reordered packets never arrive
   here; `restarted` (the sequence filter saw a restart) clears the proof.
   Returns the new state. */
int C4K11PeerFeed(C4K11Peer *p, const C4K11Caps *mine, int32_t seq, uint8_t chunk7, bool restarted);
/* Host decision: blocks are sent only while every live client is PROVEN and
   at least one client is live. *who = first live logical id that is not
   proven (or -1), *why = its peer state. */
bool C4K11AllProven(const C4K11Peer peers[C4_MAX_PLAYERS], const bool live[C4_MAX_PLAYERS], int *who, int *why);
const char *C4K11PeerReason(int state);

/* --- host -> clients block: 128 bits after Kit10's two actions ---
   magic 12 | protocol 6 | flavor 1 | state 2 | command seq 8 | opcode 6 |
   target 3 | map tag 8 | payload 64 | reserved 2 | CRC-16 16, MSB first.
   The CRC (CCITT-FALSE) covers the record number and the first 112 bits. */
#define C4_K11_MAGIC 0xB11u
enum { C4_K11_STATE_EMPTY = 0, C4_K11_STATE_COMMAND, C4_K11_STATE_LOST, C4_K11_STATE_INVALID };
/* The only opcode this protocol version defines changes no world state.
   Opcodes 32..63 are reserved for the Dev flavor. */
enum { C4_K11_OP_NONE = 0, C4_K11_OP_DIAG_MARKER = 1, C4_K11_OP_DEV_FIRST = 32 };
#define C4_K11_TARGET_PARTY 7u
typedef struct {
    uint8_t protocol, flavor_dev, state, cmd_seq, opcode, target, map_tag;
    uint64_t payload;
} C4K11Block;
enum {
    C4_K11_BLK_OK = 0, C4_K11_BLK_MAGIC, C4_K11_BLK_CRC, C4_K11_BLK_PROTOCOL, C4_K11_BLK_FLAVOR,
    C4_K11_BLK_RESERVED, C4_K11_BLK_STATE, C4_K11_BLK_CANON, C4_K11_BLK_OPCODE, C4_K11_BLK_DEV_ONLY,
    C4_K11_BLK_TARGET,
};
uint16_t C4K11Crc16(uint16_t crc, const uint8_t *p, unsigned n);
void C4K11BlockPack(const C4K11Block *b, int32_t record, uint8_t out[C4_K11_BLOCK_BYTES]);
/* Validates everything; *out is filled only for C4_K11_BLK_OK. A block whose
   sender declared LOST unpacks OK with state LOST; the caller must latch. */
int C4K11BlockUnpack(const uint8_t in[C4_K11_BLOCK_BYTES], int32_t record, const C4K11Caps *mine, C4K11Block *out);

/* --- retained per-record state (record number = REC_TICK, not the game tick) --- */
typedef struct { int32_t record; uint8_t used; uint8_t block[C4_K11_BLOCK_BYTES]; } C4K11Slot;
/* 0 stored, 1 identical duplicate (a resend), -1 same record with different
   bytes (protocol failure; the first copy is kept). */
int C4K11RingStore(C4K11Slot *ring, int32_t record, const uint8_t block[C4_K11_BLOCK_BYTES]);
bool C4K11RingGet(const C4K11Slot *ring, int32_t record, uint8_t block[C4_K11_BLOCK_BYTES]);
/* code of every record seen (writer: at serialization, reader: at decode) */
typedef struct { int32_t record; uint8_t used; uint8_t code; } C4K11CodeSlot;
int C4K11CodeNote(C4K11CodeSlot *ring, int32_t record, int32_t code); /* 0 / 1 / -1 as above */
bool C4K11CodeGet(const C4K11CodeSlot *ring, int32_t record, int32_t *code);

/* --- host: at most one pending request, bound to the next tick record --- */
typedef struct { uint8_t seq; uint8_t pending; uint64_t pending_payload; } C4K11Tx;
void C4K11TxReset(C4K11Tx *tx);
bool C4K11TxRequestMarker(C4K11Tx *tx, uint64_t payload); /* false while one is pending */
void C4K11TxDrop(C4K11Tx *tx);                            /* restore / load / proof lost */
/* Builds the block for tick record `record` (consumes the pending request). */
void C4K11TxBlock(C4K11Tx *tx, const C4K11Caps *caps, uint8_t map_tag, int32_t record, uint8_t out[C4_K11_BLOCK_BYTES]);
/* A host ring miss is never sent as "empty": it is an explicit LOST block. */
void C4K11LostBlock(const C4K11Caps *caps, int32_t record, uint8_t out[C4_K11_BLOCK_BYTES]);

/* --- every peer: apply at the point a tick record is consumed --- */
enum {
    C4_K11_FAIL_NONE = 0,
    C4_K11_FAIL_RECORD_REPLAY, /* record number did not advance */
    C4_K11_FAIL_RECORD_GAP,    /* a record between two ticks was never seen */
    C4_K11_FAIL_TICK_SKIPPED,  /* a tick record was consumed with no simulation tick */
    C4_K11_FAIL_NOT_TICK,      /* a simulation tick consumed an event or barrier record */
    C4_K11_FAIL_CODE,          /* unknown or conflicting record code */
    C4_K11_FAIL_BLOCK_MISSING, /* block expected, nothing retained for the record */
    C4_K11_FAIL_BLOCK_LOST,    /* the host declared a ring miss */
    C4_K11_FAIL_BLOCK_INVALID, /* C4K11BlockUnpack refused it (detail = C4_K11_BLK_*) */
    C4_K11_FAIL_SEQ,           /* command sequence gap or replay */
    C4_K11_FAIL_MAP,           /* command scoped to another map */
};
enum { C4_K11_APPLY_NONE = 0, C4_K11_APPLY_MARKER, C4_K11_APPLY_FAILED };
typedef struct {
    uint8_t failed, fail_reason, fail_detail; int32_t fail_record;
    uint8_t have_record; int32_t last_record; /* last tick record consumed */
    uint8_t last_seq;                         /* last command sequence applied */
    uint32_t applied;                         /* commands applied */
    uint32_t branch; int32_t branch_record;   /* restores/loads crossed, and the last barrier's record */
    uint8_t last_digest;                      /* 6-bit result digest of the last command */
} C4K11Apply;
void C4K11ApplyReset(C4K11Apply *a);
/* Call once per simulation tick with the network record that tick consumes.
   `codes` must hold every record seen so far, this one included, and this one
   must be a tick record (the stock dequeue 0x57100 does not look at the code);
   the records between the previous
   tick and this one must all be known events or barriers, and each
   branch-changing barrier among them bumps `branch` (this is what makes a
   same-tick restore visible: it is counted by its own record, not by the game
   tick going backwards). `block` is the retained block or NULL; pass
   block_expected=false for a Kit10-format record. Once failed, stays failed:
   no command is ever applied again in that session. */
int C4K11ApplyTick(C4K11Apply *a, const C4K11CodeSlot *codes, int32_t record, bool block_expected,
                   const uint8_t *block, const C4K11Caps *mine, uint8_t map_tag, C4K11Block *cmd_out);
uint8_t C4K11ResultDigest(int32_t record, const C4K11Block *cmd);
const char *C4K11FailReason(int reason);

/* ---------- Kit11 Dev commands (0.6.1; Dev flavor + experimental transport) ----------
   A host-menu command rides in the COMMAND block of exactly one tick record and
   is applied by every PC in the simulation tick that consumes that record
   (host: the tick that creates it), at one code point (the 0xAB14E0 hook, after
   the original returned, before that tick's world update).
   Contract:
     - only the Dev flavor defines opcodes 32..; a Normal build refuses them at
       decode (C4_K11_BLK_DEV_ONLY) and has no producer;
     - a command is bound only while every live client is PROVEN (same protocol,
       flavor and schema tag) and the host snapshot is authorized; a command record
       is then ALWAYS sent with its block, resends included, and stays in the
       engine's out-queue until every live client acknowledged the record;
     - the payload carries the host's game tick; a peer whose own tick differs
       when it consumes the record is out of phase and refuses (latched);
     - sequence numbers are strict (+1); a gap or replay refuses (latched);
     - every peer reports (sequence, 6-bit digest of record/tick/opcode/result/RNG)
       back in its input capability frames; the host shows it per peer.
   This candidate contract is insufficient: a refusal can happen after other
   PCs applied. Production therefore refuses COMMAND at decode, never binds it,
   and keeps every world control disabled. Helpers remain for offline research. */
enum {
    C4_DEV_OP_REGROUP = 32,       /* place every other player next to the anchor player (arg = anchor slot) */
    C4_DEV_OP_REVERT = 33,        /* native game_revert request */
    C4_DEV_OP_SAVE = 34,          /* native game_save request */
    C4_DEV_OP_TELEPORT_FLAG = 35, /* native flag teleport: arg low 16 = flag, bit 16 = whole party, bits 24.. = player slot */
    C4_DEV_OP_LAST = 35,
};
bool C4DevOpcodeKnown(int opcode);
const char *C4DevOpcodeName(int opcode);
uint64_t C4DevPayload(uint32_t tick, uint32_t arg);
uint32_t C4DevPayloadTick(uint64_t payload);
uint32_t C4DevPayloadArg(uint64_t payload);
/* every block carries the low 8 bits of the host's game tick in the map-tag field */
#define C4_DEV_TICK_TAG(tick) ((uint8_t)((uint32_t)(tick) & 0xFFu))

/* results of applying a command; the same value on every in-sync PC */
enum {
    C4_DEV_RES_OK = 0,
    C4_DEV_RES_NO_ANCHOR,      /* anchor player has no unit (dead / not spawned) */
    C4_DEV_RES_ANCHOR_SEATED,  /* anchor player is in a vehicle */
    C4_DEV_RES_BAD_ARG,        /* slot or flag index out of range on this map */
    C4_DEV_RES_NOT_REQUESTED,  /* the native save request was ignored by the engine (cinematic or already pending) */
    C4_DEV_RES_NOTHING,        /* nobody to move */
    C4_DEV_RES_REFUSED = 0x80, /* | C4_DEV_ADMIT_*: this peer refused and applied nothing */
};
const char *C4DevResultText(int result);
uint8_t C4DevDigest(int32_t record, uint8_t seq, uint8_t opcode, uint32_t tick, uint8_t result, uint32_t rng_after);

/* --- host --- */
enum { C4_DEV_TX_IDLE = 0, C4_DEV_TX_QUEUED, C4_DEV_TX_BOUND, C4_DEV_TX_WAIT };
enum { C4_DEV_ACK_NONE = 0, C4_DEV_ACK_WAIT, C4_DEV_ACK_OK, C4_DEV_ACK_MISMATCH, C4_DEV_ACK_TIMEOUT };
#define C4_DEV_ACK_TIMEOUT_TICKS 300u /* 10 s of simulation */
#define C4_DEV_QUEUE_TIMEOUT_TICKS 90u /* a queued command that cannot be bound in 3 s is dropped */
enum {
    C4_DEV_REQ_OK = 0,
    C4_DEV_REQ_BUSY,      /* the previous command is still queued or waiting for acks */
    C4_DEV_REQ_OPCODE,    /* not a Dev opcode */
};
typedef struct {
    uint8_t state;              /* C4_DEV_TX_* */
    uint8_t seq;                /* sequence of the last bound command (8-bit, wraps) */
    uint8_t opcode; uint32_t arg;
    int32_t record; uint32_t tick; /* where the last command was bound */
    uint8_t result, digest;     /* the host's own outcome */
    uint8_t dropped;            /* the last request was dropped before it was bound */
    uint8_t ack[C4_MAX_PLAYERS];      /* C4_DEV_ACK_* per logical id (0 = host, unused) */
    uint8_t ack_seq_seen[C4_MAX_PLAYERS];
    uint32_t wait_ticks;
    uint32_t issued;
} C4DevTx;
void C4DevTxReset(C4DevTx *tx);
int C4DevTxRequest(C4DevTx *tx, int opcode, uint32_t arg);
/* QUEUED -> BOUND: fills the COMMAND block for the record this tick creates */
bool C4DevTxBind(C4DevTx *tx, const C4K11Caps *caps, int32_t record, uint32_t tick, C4K11Block *out);
/* the record was not created after all: BOUND -> QUEUED, sequence given back */
void C4DevTxUnbind(C4DevTx *tx);
/* the host applied it: BOUND -> WAIT, acks armed for the live clients */
void C4DevTxApplied(C4DevTx *tx, uint8_t result, uint8_t digest, const bool live[C4_MAX_PLAYERS]);
/* one accepted capability frame from a client (the 6-bit value of chunk seq & 3) */
void C4DevTxAckFrame(C4DevTx *tx, int peer, int32_t input_seq, uint8_t value6);
/* once per host simulation tick: ack/queue timeouts, completion */
void C4DevTxTick(C4DevTx *tx, const bool live[C4_MAX_PLAYERS]);
/* a queued, not yet bound request is dropped (level load, proof lost, authority lost) */
void C4DevTxDrop(C4DevTx *tx);

/* --- every client --- */
#define C4_DEV_RX_SLOTS 8
typedef struct { int32_t record; uint8_t used; C4K11Block cmd; } C4DevRxSlot;
enum {
    C4_DEV_ADMIT_APPLY = 0,
    C4_DEV_ADMIT_FAILED,  /* an earlier refusal is latched */
    C4_DEV_ADMIT_OPCODE,
    C4_DEV_ADMIT_SEQ,     /* sequence gap or replay */
    C4_DEV_ADMIT_TICK,    /* this PC consumes the record at another game tick than the host created it */
    C4_DEV_ADMIT_PHASE,   /* an earlier record already showed a tick-phase shift */
    C4_DEV_ADMIT_STORE,   /* two different commands for one record / table full */
};
typedef struct {
    C4DevRxSlot slot[C4_DEV_RX_SLOTS];
    uint8_t last_seq;            /* last command sequence consumed */
    uint8_t failed, fail_reason; /* latched until the session changes */
    uint8_t ack_seq, ack_digest; /* 6-bit values reported in the capability frames */
    uint32_t applied, refused;
} C4DevRx;
void C4DevRxReset(C4DevRx *rx);
/* at decode: 0 stored, 1 identical resend, -1 conflict or table full (latched) */
int C4DevRxStore(C4DevRx *rx, int32_t record, const C4K11Block *cmd);
/* at consumption of `record`: true (and the slot is freed) if a command rides on it */
bool C4DevRxTake(C4DevRx *rx, int32_t record, C4K11Block *out);
/* C4_DEV_ADMIT_APPLY or the refusal; a refusal latches */
int C4DevRxAdmit(C4DevRx *rx, const C4K11Block *cmd, uint32_t local_tick, bool phase_ok);
/* records the outcome (applied or refused) for the ack frames; returns the digest */
uint8_t C4DevRxResult(C4DevRx *rx, const C4K11Block *cmd, int32_t record, uint8_t result, uint32_t rng_after);
const char *C4DevAdmitText(int admit);

/* --- menu gate: why a Dev command cannot be issued right now (0 = it can) --- */
enum {
    C4_DEV_GATE_OK = 0,
    C4_DEV_GATE_FLAVOR,     /* "Dev flavor only" */
    C4_DEV_GATE_TRANSPORT,  /* "needs the experimental-transport build on every PC" */
    C4_DEV_GATE_AUTHORITY,  /* "host only" */
    C4_DEV_GATE_LOADING,    /* "level is loading" */
    C4_DEV_GATE_UNPROVEN,   /* "a client has not proven the same build yet" */
    C4_DEV_GATE_FAILED,     /* "transport refused a block earlier in this session" */
    C4_DEV_GATE_BUSY,       /* "previous command still in flight" */
    C4_DEV_GATE_NO_CLIENT,  /* "no client connected" */
    C4_DEV_GATE_COMMIT,     /* all-peer commit/abort is not proven */
    C4_DEV_GATE_IDLE,       /* "simulation is not running (menu, pause or load)" */
};
int C4DevGate(bool flavor_dev, bool transport, bool host_authorized, bool loading, bool any_live,
              bool all_proven, bool failed, int tx_state);
const char *C4DevGateText(int gate);

#ifdef __cplusplus
}
#endif
#endif
