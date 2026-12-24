#!/usr/bin/env python3
# gen_page.py: tools/page.html (ブラウザの画面) を、 main/page_html.h (C の文字列) に変える。
#   画面を直すときは page.html を編集して、 このスクリプトを動かす:
#     python3 tools/gen_page.py tools/page.html > main/page_html.h
#   星図のひな形も同じ方法: python3 tools/gen_page.py tools/trkmap.html trkmap > main/trkmap_html.h  (第 2 引数は C の配列名。 省略すると page)
import sys
src = open(sys.argv[1], encoding="utf-8").read()
assert "??" not in src, "三文字表記 (trigraph) になるので ?? は使わない"
NAME = sys.argv[2] if len(sys.argv) > 2 else "page"
out = ["// %s_html.h: tools/gen_page.py が作った。 手で編集しない。" % NAME, "static const char %s[] =" % NAME]
for line in src.split("\n")[:-1] if src.endswith("\n") else src.split("\n"):
    esc = line.replace("\\", "\\\\").replace('"', '\\"')
    out.append('    "%s\\n"' % esc)
out[-1] += ";"
print("\n".join(out))
