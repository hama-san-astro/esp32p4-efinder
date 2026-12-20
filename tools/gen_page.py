#!/usr/bin/env python3
# gen_page.py: tools/page.html (ブラウザの画面) を、 main/page_html.h (C の文字列) に変える。
#   画面を直すときは page.html を編集して、 このスクリプトを動かす:
#     python3 tools/gen_page.py tools/page.html > main/page_html.h
import sys
src = open(sys.argv[1], encoding="utf-8").read()
assert "??" not in src, "三文字表記 (trigraph) になるので ?? は使わない"
out = ["// page_html.h: tools/gen_page.py が tools/page.html から作った。 手で編集しない。", "static const char page[] ="]
for line in src.split("\n")[:-1] if src.endswith("\n") else src.split("\n"):
    esc = line.replace("\\", "\\\\").replace('"', '\\"')
    out.append('    "%s\\n"' % esc)
out[-1] += ";"
print("\n".join(out))
