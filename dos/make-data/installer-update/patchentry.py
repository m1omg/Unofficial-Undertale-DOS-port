import marshal, sys
data = open(sys.argv[1], 'rb').read()
code = marshal.loads(data)
if len(sys.argv) == 3:                      # round trip only
    open(sys.argv[2], 'wb').write(marshal.dumps(code)); sys.exit()
subs = {"Install UNDERTALE DOS 6.24 using the player's original game data.":
            "Install UNDERTALE DOS 6.25 using the player's original game data.",
        "Installation stopped because the data differ from the verified DOS 6.24 hashes.":
            "Installation stopped because the data differ from the verified DOS data hashes (the same for 6.24 and 6.25)."}
hits = []
def fix(c):
    consts = []
    for k in c.co_consts:
        if hasattr(k, 'co_code'): k = fix(k)
        elif isinstance(k, str) and k in subs: hits.append(k); k = subs[k]
        consts.append(k)
    return c.replace(co_consts=tuple(consts))
new = fix(code)
print("replaced:", len(hits), "of", len(subs))
assert sorted(set(hits)) == sorted(subs)
open(sys.argv[2], 'wb').write(marshal.dumps(new))
