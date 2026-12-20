#!/usr/bin/env python3
# gen_catalog.py: OpenNGC (NGC.csv, addendum.csv) から main/catalog_data.h を作る。
#   使い方: python3 tools/gen_catalog.py NGC.csv addendum.csv > main/catalog_data.h
#   OpenNGC: https://github.com/mattiaverga/OpenNGC (CC BY-SA 4.0, Mattia Verga ほか)
import csv, re, sys

TYPES = ["G", "GPair", "GTrpl", "GGroup", "GCl", "OCl", "Cl+N", "PN", "Neb", "HII", "RfN", "EmN", "SNR", "*Ass", "*", "**", "Nova", "DrkN", "Other", "Dup", "NonEx"]
CATS = {"M": 0, "NGC": 1, "IC": 2, "C": 3}   # Abell (4) は、 まだデータがない

def hms(s):
    h, m, x = s.split(":"); return (int(h) + int(m) / 60 + float(x) / 3600) * 15.0
def dms(s):
    sign = -1 if s.startswith("-") else 1
    d, m, x = s.lstrip("+-").split(":"); return sign * (int(d) + int(m) / 60 + float(x) / 3600)

def mag10(row):   # 等級 x10 (V 等級、 なければ B 等級)。 不明は 255
    for k in ("V-Mag", "B-Mag"):
        v = row[k].strip()
        if v:
            try: return max(0, min(250, int(round(float(v) * 10))))
            except ValueError: pass
    return 255

ent = {}   # (cat, num) -> (ra, dec, type, con, mag10)
def put(cat, num, row):
    if not row["RA"] or not row["Dec"]: return
    t = row["Type"]
    if t == "NonEx": return
    ti = TYPES.index(t) if t in TYPES else TYPES.index("Other")
    key = (CATS[cat], num)
    if key not in ent:
        ent[key] = (hms(row["RA"]), dms(row["Dec"]), ti, (row["Const"] or "---")[:3], mag10(row))

rows = []
for fn in sys.argv[1:3]:
    rows += list(csv.DictReader(open(fn), delimiter=";"))
for r in rows:
    n = r["Name"]
    m = re.fullmatch(r"(NGC|IC)(\d{4})[A-Z]?", n)
    if m: put(m.group(1), int(m.group(2)), r)
    m = re.fullmatch(r"C(\d{3})", n)
    if m: put("C", int(m.group(1)), r)
    m = re.fullmatch(r"M(\d{3})", n)
    if m and n != "M102": put("M", int(m.group(1)), r)
    if r["M"]: put("M", int(r["M"]), r)
    for c in re.findall(r"(?:^|,)C (\d{3})(?=,|$)", r["Identifiers"]): put("C", int(c), r)
# M 102 は、 一般に NGC 5866 とされる
if (0, 102) not in ent and (1, 5866) in ent: ent[(0, 102)] = ent[(1, 5866)]

out = []
out.append("// catalog_data.h: 目標指定用のカタログ (M / NGC / IC / C)。 tools/gen_catalog.py が OpenNGC から作った。 手で編集しない。")
out.append("// データ: OpenNGC (https://github.com/mattiaverga/OpenNGC)  ライセンス CC BY-SA 4.0  (c) Mattia Verga ほか")
out.append("//   このファイルは OpenNGC を加工したもの。 公開・再配布するときは、 同じ CC BY-SA 4.0 で、 出典を明記すること。")
out.append("#pragma once")
out.append("#include <stdint.h>")
out.append("typedef struct { uint16_t num; uint8_t cat; uint8_t type; float ra, dec; char con[4]; uint8_t mag; } cat_obj_t;   // mag: 等級 x10 (V、 なければ B)。 255 = 不明")
out.append("// 種類の名前 (cat_obj_t.type の添字)。 ブラウザが日本語に直す")
out.append("static const char *const CAT_TYPE_NAME[] = { " + ", ".join('"%s"' % t for t in TYPES) + " };")
out.append("// 並び: (cat, num) の昇順。 cat: 0=M 1=NGC 2=IC 3=C (4=Abell は未登録)")
out.append("static const cat_obj_t CAT_DATA[] = {")
for (c, n) in sorted(ent):
    ra, dec, ti, con, mg = ent[(c, n)]
    out.append('{%d,%d,%d,%.5ff,%.5ff,"%s",%d},' % (n, c, ti, ra, dec, con, mg))
out.append("};")
out.append("#define CAT_COUNT (sizeof CAT_DATA / sizeof CAT_DATA[0])")
print("\n".join(out))
sys.stderr.write("entries: %d (M %d, NGC %d, IC %d, C %d)\n" % (len(ent), *[sum(1 for k in ent if k[0] == i) for i in range(4)]))
