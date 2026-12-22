# macOS: sums a Metal System Trace's GPU intervals by encoder label and channel (docs/MACOS.md, "What we learned").
# usage: metal_intervals.py EXPORT.xml [PROCESS]   (PROCESS: a name to keep, default kz2)
# EXPORT.xml: xcrun xctrace export --input X.trace --xpath '//trace-toc/run/data/table[@schema="metal-gpu-intervals"]' > EXPORT.xml
# Prints, per label and channel: total ms, ms per second of trace, count, mean and longest; then the busiest 10 ms windows' share.
import sys, re, collections, xml.etree.ElementTree as ET
path = sys.argv[1]; want = sys.argv[2] if len(sys.argv) > 2 else 'kz2'
ids = {}
def val(e):  # an element's value: itself, or the one its ref names
    if e is None: return None
    r = e.get('ref')
    if r is not None: return ids.get(r)
    v = (e.get('fmt'), e.text, e); i = e.get('id')
    if i is not None: ids[i] = v
    for c in e: val(c)  # register nested ids
    return v
rows = []; cols = None
for ev, e in ET.iterparse(path, events=('end',)):
    if e.tag == 'schema': cols = [c.findtext('mnemonic') for c in e.findall('col')]
    elif e.tag == 'row':
        d = {}
        for name, c in zip(cols, list(e)): d[name] = val(c)
        rows.append(d); e.clear()
def proc(d):
    v = d.get('process')
    if not v: return ''
    return v[0] or ''
keep = [d for d in rows if want in proc(d)]
if not keep: sys.exit('no intervals for a process named ' + want + '; processes: ' + ', '.join(sorted({proc(d) for d in rows})[:20]))
t0 = min(int(d['start'][1]) for d in keep); t1 = max(int(d['start'][1]) + int(d['duration'][1]) for d in keep); span = (t1 - t0) / 1e9
g = collections.defaultdict(list)
for d in keep:
    label = re.sub(r'\s*\(kz2 \(\d+\)\)\s*0x[0-9a-f]+$', '', (d['event-label'] or ('?',))[0] or '?')
    label = re.sub(r'0x[0-9a-f]+', '', label).strip()
    g[(label, (d['channel-name'] or ('?',))[0], (d['event-depth'] or ('?',))[0])].append(int(d['duration'][1]) / 1e6)
print('%d intervals of %s over %.2f s' % (len(keep), want, span))
print('%10s %8s %7s %8s %9s  %s' % ('total ms', 'ms/s', 'count', 'mean ms', 'longest', 'label | channel | depth'))
for k, v in sorted(g.items(), key=lambda kv: -sum(kv[1]))[:40]:
    print('%10.1f %8.1f %7d %8.3f %9.2f  %s | %s | %s' % (sum(v), sum(v) / span, len(v), sum(v) / len(v), max(v), *k))
