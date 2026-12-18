import re, sys
path = sys.argv[1]
cur = None; cfgs = {}
for l in open(path):
    l = l.strip()
    if l.startswith('###') and cfgs: break
    m = re.match(r'CFG(\d) len', l)
    if m: cur = int(m.group(1)); continue
    if cur is not None and re.fullmatch(r'[0-9a-f]+', l): cfgs[cur] = bytes.fromhex(l)
def le(b): return int.from_bytes(b, 'little')
for ci, b in sorted(cfgs.items()):
    print(f"=== config index {ci}: bConfigurationValue={b[5]} nIfaces={b[4]} total={len(b)}")
    o = 0; cls = None
    while o < len(b):
        L, t = b[o], b[o+1]
        if L < 2: break
        if t == 0x0b: print(f"  IAD first={b[o+2]} count={b[o+3]} class={b[o+4]}/{b[o+5]}/{b[o+6]}")
        if t == 4:
            ifn, alt = b[o+2], b[o+3]; cls = (b[o+5], b[o+6], b[o+7])
            if alt == 0: print(f"  IF{ifn} class={cls} eps={b[o+4]} iInterface={b[o+8]}")
        if t == 0x24 and cls and cls[0] == 14 and cls[1] == 1:
            st = b[o+2]
            if st == 1: print(f"    VC_HEADER bcdUVC={b[o+4]:x}.{b[o+3]:02x}")
            elif st == 2: print(f"    INPUT_TERMINAL id={b[o+3]} type=0x{le(b[o+4:o+6]):04x} ctrlSize={b[o+14]} controls=0x{le(b[o+15:o+15+b[o+14]]):x}")
            elif st == 3: print(f"    OUTPUT_TERMINAL id={b[o+3]} type=0x{le(b[o+4:o+6]):04x} src={b[o+7]}")
            elif st == 5:
                n = b[o+7]; print(f"    PROCESSING_UNIT id={b[o+3]} src={b[o+4]} ctrlSize={n} controls=0x{le(b[o+8:o+8+n]):x}")
            elif st == 6:
                g = b[o+4:o+20]
                guid = '%08x-%04x-%04x-%s-%s' % (le(g[0:4]), le(g[4:6]), le(g[6:8]), g[8:10].hex(), g[10:].hex())
                p = b[o+21]; cs = b[o+22+p]; bm = b[o+23+p:o+23+p+cs]
                print(f"    EXTENSION_UNIT id={b[o+3]} guid={guid} numCtrls={b[o+20]} sources={list(b[o+22:o+22+p])} ctrlSize={cs} bmControls=0x{le(bm):x}")
            else: print(f"    VC subtype {st} len={L}")
        o += L
