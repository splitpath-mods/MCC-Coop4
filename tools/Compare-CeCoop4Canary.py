"""Compares the CE four-player mod's desync canaries across PCs.

Each PC's mod log (%LOCALAPPDATA%\\MccCoopResearch\\CE\\Logs\\coop4-*.jsonl) holds lines like
  {"event":"canary","map":11008,"gen":2,"epoch":1,"seq":40,"tick":4500,"rng":123,
   "diff":2,"players":4,"state":"9c0e12ab"}                      (mod 0.5.1+)
  {"event":"canary","tick":450,"rng":123}                          (mod 0.4.0-0.5.0)
rng = global simulation RNG, diff = effective difficulty, state = digest of every
player's unit handle, position and velocity. If the PCs agree, every PC logs the same
values for the same moment.

A moment is (map, n-th load of that map in this log, tick, repeat index): reverts
rewind the tick, so the same tick can come again; the repeat index separates those
re-samples. The checkpoint epoch is deliberately NOT part of the key: a load screen
can flip the mod's epoch counter at a slightly different point on each PC (2026-11-17:
the VMs saw the a50 epoch bump before the tick reset, the physical PCs after), which
used to misalign every key after a level change. Older logs without those fields get
them derived from the tick going backwards.

Usage:  python -I Compare-CeCoop4Canary.py host.jsonl player2.jsonl player3.jsonl player4.jsonl
        (or one directory holding the coop4-*.jsonl files of one session)

Record phase (mod 0.6.0+ logs carry next_rec / applyq_head / applied): every PC must
use the same host tick record for the same game tick. For each sample the tool derives
  applied - tick      records consumed so far, relative to the tick
  record  - tick      the record this tick is about to use (client: applyq_head, host:
                      next_rec), relative to the tick
Both grow by one per barrier/event record and are the same on every PC of a healthy
session. A PC whose offset differs has consumed or skipped a record: its inputs are
shifted by that many ticks although rng/state can still agree while nobody moves
(2026-11-17: both VMs were +1 from the a50 load and froze at the next barrier).

Exit code: 0 = every PC logged every moment and all agree; 1 = desync found;
2 = nothing comparable; 3 = no disagreement, but a PC is missing samples (stopped
early or has gaps), so the result is incomplete; 4 = values agree but a PC is out of
record phase (takes precedence over 3).
"""
import json
import os
import sys

FIELDS = ('rng', 'diff', 'players', 'state')


def load(path):
    samples, order, version, reverts = {}, [], None, []
    loads = {}            # map -> number of loads seen
    repeats = {}          # (map, load, tick) -> how many samples so far (revert re-samples)
    last_gen, legacy_epoch, legacy_tick = None, 0, None
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            try:
                e = json.loads(line)
            except ValueError:
                continue
            ev = e.get('event')
            if ev == 'coop4_start':
                version = e.get('version')
            elif ev == 'revert_seen':
                reverts.append(e)
            if ev != 'canary':
                continue
            tick = int(e['tick'])
            if 'gen' in e or 'epoch' in e:
                m, gen = e.get('map', -1), e.get('gen', 0)
                if gen != last_gen:
                    loads[m] = loads.get(m, 0) + 1
                    last_gen = gen
                base = (m, loads[m], tick)
            else:
                if legacy_tick is not None and tick <= legacy_tick:  # samples are every 150 ticks: a repeat means a revert
                    legacy_epoch += 1
                legacy_tick = tick
                base = (-1, 1, tick)
            n = repeats[base] = repeats.get(base, 0) + 1
            key = base + (n,)
            if key in samples:
                continue
            samples[key] = {k: e[k] for k in FIELDS if k in e}
            if 'applied' in e:
                samples[key]['applied_off'] = int(e['applied']) - tick
                head, nxt = int(e.get('applyq_head', -1)), int(e.get('next_rec', -1))
                samples[key]['head'] = head
                if head >= 0:
                    samples[key]['head_off'] = head - tick
                samples[key]['next_rec'] = nxt
            order.append(key)
    return samples, order, version, reverts


def fmt(key):
    m, n, tick, rep = key
    where = 'map %s load %d' % (m, n) if m != -1 else 'session'
    again = ' (repeat %d)' % rep if rep > 1 else ''
    return '%s, tick %d%s' % (where, tick, again)


def main(argv):
    paths = []
    for a in argv:
        if os.path.isdir(a):
            paths += sorted(os.path.join(a, f) for f in os.listdir(a) if f.startswith('coop4-') and f.endswith('.jsonl'))
        else:
            paths.append(a)
    if len(paths) < 2:
        print(__doc__)
        return 2
    logs = []
    for p in paths:
        samples, order, version, reverts = load(p)
        logs.append((os.path.basename(p), samples, order, version, reverts))
        print('%s: version %s, %d samples, %d reverts seen' % (os.path.basename(p), version, len(samples), len(reverts)))
    # timeline: the longest log's order, then anything only others have
    ref = max(logs, key=lambda l: len(l[2]))
    timeline = list(ref[2])
    seen = set(timeline)
    for _, _, order, _, _ in logs:
        for k in order:
            if k not in seen:
                seen.add(k); timeline.append(k)
    position = {k: i for i, k in enumerate(timeline)}
    common = [k for k in timeline if all(k in l[1] for l in logs)]
    if not common:
        print('No moment was logged by every PC; nothing to compare (same session? same mod version on all?).')
        return 2
    # record phase: the host never has an apply queue; its record for a tick is next_rec
    for name, samples, _, _, _ in logs:
        host = all(v.get('head', -1) == -1 for v in samples.values())
        for key, v in samples.items():
            rec = v.get('next_rec', -1) if host else v.get('head', -1)
            if 'applied_off' in v and rec != -1:
                v['record_off'] = rec - key[2]
    phase = None
    for key in common:
        values = [l[1][key] for l in logs]
        for f, label in (('applied_off', 'applied - tick'), ('head_off', 'applyq_head - tick'), ('record_off', 'record - tick')):
            have = [(l[0], v[f]) for l, v in zip(logs, values) if f in v]
            if len(have) < 2 or len(set(x for _, x in have)) == 1:
                continue
            counts = {}
            for _, x in have:
                counts[x] = counts.get(x, 0) + 1
            usual = max(counts, key=lambda x: (counts[x], -abs(x)))
            if phase is None:
                phase = key
                print('PHASE SHIFT at %s: %s differs between PCs (same game tick, different host record).' % (fmt(key), label))
                for name, x in have:
                    print('  %s: %s = %d%s' % (name, label, x, '' if x == usual else '   <-- %+d record(s) against the others' % (x - usual)))
                for name, v in zip((l[0] for l in logs), values):
                    print('  %s: applied - tick = %s; applyq_head - tick = %s' %
                          (name, v.get('applied_off', 'unavailable'), v.get('head_off', 'unavailable (host or empty queue)')))
                print('  The shifted PC consumed or skipped a tick record before this sample; it applies every later')
                print('  input at a different tick until that offset changes. A barrier can then stall it. Inspect its')
                print('  level_edge / level_dequeue / phase_shift events just before this sample.')
            break
        if phase is not None:
            break
    # first disagreement, in time order
    for key in common:
        values = [l[1][key] for l in logs]
        shared = [f for f in FIELDS if all(f in v for v in values)]
        diff = [f for f in shared if len(set(v[f] for v in values)) > 1]
        if diff:
            print('DESYNC at %s: %s differ; the previous common sample was the last agreement.' % (fmt(key), ', '.join(diff)))
            for (name, *_), v in zip(logs, values):
                print('  %s: %s' % (name, ', '.join('%s=%s' % (f, v[f]) for f in shared)))
            for f in diff:
                groups = {}
                for (name, *_), v in zip(logs, values):
                    groups.setdefault(v[f], []).append(name)
                if len(groups) == 2 and len(logs) >= 3:
                    odd = min(groups.values(), key=len)
                    if len(odd) == 1:
                        print('  -> %s: the odd one out is %s' % (f, odd[0]))
            return 1
    # coverage: a PC missing moments the others logged
    incomplete = False
    for name, samples, order, _, _ in logs:
        last = max(position[k] for k in order) if order else -1
        gaps = [k for k in timeline if k not in samples and position[k] < last]
        after = [k for k in timeline if position[k] > last]
        if gaps:
            incomplete = True
            print('INCOMPLETE %s: %d samples missing inside its log, first at %s' % (name, len(gaps), fmt(gaps[0])))
        if after:
            incomplete = True
            print('INCOMPLETE %s: stopped early; last sample %s, others went on to %s' %
                  (name, fmt(order[-1]) if order else '-', fmt(timeline[-1])))
    epochs = {}
    for name, _, _, _, reverts in logs:
        epochs[name] = [(r.get('gen'), r.get('epoch'), r.get('to_tick')) for r in reverts]
    if len(set(len(v) for v in epochs.values())) > 1:
        incomplete = True
        print('NOTE revert counts differ between PCs: %s' % {k: len(v) for k, v in epochs.items()})
    if phase is not None:
        print('NO VALUE DISAGREEMENT in %d common samples, but the record phase differs from %s on (see above).' % (len(common), fmt(phase)))
        return 4
    if incomplete:
        print('NO DISAGREEMENT in %d common samples, but coverage is incomplete (see above).' % len(common))
        return 3
    print('OK: %d common samples agree (%s .. %s).' % (len(common), fmt(common[0]), fmt(common[-1])))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
