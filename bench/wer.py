"""Word error rate of t4lk-bench output against FLEURS references: wer.py ref.tsv output.txt"""
import re, sys, os
norm = lambda t: re.sub(r"[^\wäöüß' ]", " ", t.lower().replace("-", " ")).split()
ref = {l.split("\t")[1]: l.split("\t")[2] for l in open(sys.argv[1])}
lines = open(sys.argv[2], errors="replace").read().split("\n")
errors = words = 0
for i, l in enumerate(lines):
    m = re.match(r"(\S+\.wav): ", l)
    if not m: continue
    a, b = norm(ref[os.path.basename(m[1])]), norm(lines[i + 1])
    d = list(range(len(b) + 1))
    for x in range(1, len(a) + 1):
        p, d[0] = d[0], x
        for y in range(1, len(b) + 1):
            p, d[y] = d[y], min(d[y] + 1, d[y - 1] + 1, p + (a[x - 1] != b[y - 1]))
    errors += d[-1]; words += len(a)
print(f"{errors}/{words} = {100 * errors / words:.1f} % word errors")
