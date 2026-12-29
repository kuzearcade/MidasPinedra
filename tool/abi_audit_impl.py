# Part of tool/abi_audit.sh: which functions called without a prototype take or return floats.
import os, re, sys
root = sys.argv[1]
names = set(open(sys.argv[2]).read().split())
defs = {}
pat = re.compile(r'^(?:static\s+|inline\s+|extern\s+)*([A-Za-z_][\w\s\*]*?)\b(\w+)\s*\(([^;{]*)\)\s*(\{|$)', re.M)
for d, _, fs in os.walk(root):
    for f in fs:
        if not f.endswith(('.c', '.h', '.inc.c')): continue
        try: t = open(os.path.join(d, f), errors='replace').read()
        except: continue
        for m in pat.finditer(t):
            ret, name, params = m.group(1).strip(), m.group(2), m.group(3)
            if name in names and ret not in ('return', 'else', 'if', 'while', 'for', 'switch', 'sizeof'):
                defs.setdefault(name, set()).add((ret, ' '.join(params.split())[:160], os.path.relpath(os.path.join(d, f), root)))
fl = re.compile(r'\b(f32|f64|float|double)\b')
for n in sorted(names):
    for ret, params, where in sorted(defs.get(n, ())):
        if fl.search(ret) or fl.search(params):
            print('%s | %s %s(%s) | %s' % (n, ret, n, params, where))
missing = [n for n in names if n not in defs]
print('NO DEF FOUND:', len(missing), ' '.join(sorted(missing))[:1500])
