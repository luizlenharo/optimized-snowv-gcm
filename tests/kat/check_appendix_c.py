#!/usr/bin/env python3
"""Checks tests/vectors/snowv_appendix_c.txt against the paper's text.

    check_appendix_c.py KAT SNOWV_TXT VECTORS

Reads Appendix C of SNOWV_TXT (pdftotext -layout of the ePrint 2018/1143 PDF)
with its own parser, independent of the script that generated the file, and
compares byte by byte with what the kat reader loads (`KAT --dump`). It also
checks the "init z[i]" comment lines against "Initialization phase".
Exits 0 if everything matches; 1 otherwise.
"""
import re
import subprocess
import sys

HEXTOK = re.compile(r'^[0-9a-f]{2}$')


def parse_paper(path):
    text = open(path, encoding='utf-8').read().replace('\f', '\n')
    lines = text.split('\n')
    try:
        i0 = next(i for i, l in enumerate(lines) if re.match(r'^C\s+Test Vectors', l))
        i1 = next(i for i, l in enumerate(lines) if 'Listing 3:' in l)
    except StopIteration:
        sys.exit('check_appendix_c: Appendix C not found in ' + path)
    vecs, cur, label = [], None, None
    for l in lines[i0:i1]:
        m = re.match(r'^== (SNOW-V|SNOW-V-GCM) test vectors #(\d+):\s*$', l)
        if m:
            cur = {'kind': m.group(1), 'n': int(m.group(2)), 'f': {}}
            vecs.append(cur)
            label = None
            continue
        if cur is None:
            continue
        if '=' in l:
            lab, rest = l.split('=', 1)
            label = ' '.join(lab.split())
            if label in cur['f']:
                sys.exit(f'check_appendix_c: repeated label {label!r} in vector {cur["n"]}')
            cur['f'][label] = []
            toks = rest.split()
        else:
            toks = l.split()
        if toks and all(HEXTOK.match(t) for t in toks):
            if label is None:
                sys.exit(f'check_appendix_c: hex without label: {l!r}')
            cur['f'][label].append(bytes(int(t, 16) for t in toks))
    return vecs


def expected(vecs):
    out = []
    for v in vecs:
        f = {k: b''.join(rows) for k, rows in v['f'].items()}
        if v['kind'] == 'SNOW-V':
            out.append(('keystream', f'SNOW-V vector {v["n"]} (Listing 2)',
                        [('key', f['key']), ('iv', f['iv']),
                         ('ks', f['Keystream phase, z'])],
                        v['f']['Initialization phase, z']))
        else:
            out.append(('aead', f'SNOW-V-GCM vector {v["n"]} (Listing 3)',
                        [('key', f['key']), ('iv', f['iv']), ('aad', f['aad']),
                         ('pt', f['plain']), ('ct', f['cipher']), ('tag', f['auth']),
                         ('h', f['key H']), ('mask', f['endpad'])],
                        None))
    return out


def parse_dump(text):
    recs = []
    for l in text.splitlines():
        if l.startswith('rec '):
            _, typ, name = l.split(' ', 2)
            recs.append((typ, name, []))
        else:
            field, _, hx = l.partition(' ')
            recs[-1][2].append((field, bytes.fromhex(hx)))
    return recs


def parse_init_comments(path):
    groups, cur = [], []
    for l in open(path, encoding='utf-8'):
        m = re.match(r'^#\s+init z\[\s*(\d+)\]\s*=\s*(.*)$', l)
        if m:
            if int(m.group(1)) != len(cur):
                sys.exit(f'check_appendix_c: init z out of order: {l!r}')
            cur.append(bytes.fromhex(m.group(2)))
        elif re.match(r'^type\s*=\s*keystream', l):
            groups.append(cur)
            cur = []
    return groups


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    kat, paper, vecfile = sys.argv[1:]
    want = expected(parse_paper(paper))
    kinds = [w[0] for w in want]
    if kinds != ['keystream'] * 3 + ['aead'] * 6:
        sys.exit(f'check_appendix_c: expected 3 SNOW-V + 6 SNOW-V-GCM in the paper, found {kinds}')

    r = subprocess.run([kat, '--dump', '--file', vecfile], capture_output=True, text=True)
    if r.returncode != 0:
        sys.stderr.write(r.stderr)
        sys.exit('check_appendix_c: kat --dump failed')
    got = parse_dump(r.stdout)

    bad, nbytes = 0, 0
    if len(got) != len(want):
        print(f'number of records: file {len(got)}, paper {len(want)}')
        bad += 1
    for (wt, wn, wf, _), (gt, gn, gf) in zip(want, got):
        if (wt, wn) != (gt, gn):
            print(f'record: file ({gt}, {gn!r}), paper ({wt}, {wn!r})')
            bad += 1
            continue
        if [k for k, _ in gf] != [k for k, _ in wf]:
            print(f'{wn}: fields {[k for k, _ in gf]} != {[k for k, _ in wf]}')
            bad += 1
            continue
        for (k, wb), (_, gb) in zip(wf, gf):
            nbytes += len(wb)
            if wb != gb:
                print(f'{wn}: field {k} differs\n  file  {gb.hex()}\n  paper {wb.hex()}')
                bad += 1

    inits = parse_init_comments(vecfile)
    winits = [w[3] for w in want if w[0] == 'keystream']
    if len(inits) != len(winits):
        print(f'init z blocks: file {len(inits)}, paper {len(winits)}')
        bad += 1
    for i, (g, w) in enumerate(zip(inits, winits)):
        nbytes += sum(len(x) for x in w)
        if g != w:
            print(f'SNOW-V vector {i + 1}: init z comments differ from the paper')
            bad += 1

    if bad:
        print(f'check_appendix_c: {bad} mismatch(es)')
        return 1
    print(f'check_appendix_c: {len(got)} records, {nbytes} bytes checked against {paper}: OK')
    return 0


if __name__ == '__main__':
    sys.exit(main())
