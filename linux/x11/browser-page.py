#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Make a repeatable local discussion page for browser-bench."""

import argparse

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("comments", type=int, nargs="?", default=160)
n = parser.parse_args().comments
if n < 1:
    parser.error("Specify a positive number of comments")

print('''<!doctype html>
<html><head><meta charset="UTF-8"><title>C33 browser test</title>
<style>
 body { background: #fff; font-family: sans-serif; margin: 8px; }
 table { border-collapse: collapse; padding: 0; }
 #page { background: #f1f4fa; width: 100%; }
 td { font-family: sans-serif; font-size: 12px; padding: 2px; vertical-align: top; }
 .bar { background-color: #598ae3; color: white; font-weight: bold; padding: 4px; }
 a { color: #2b5899; text-decoration: none; }
 a:hover { text-decoration: underline; }
 .meta, .foot { color: #667; font-size: 11px; }
 .foot { background-color: #298a62; color: white; padding: 4px; }
 .item { margin: 3px 0; }
 .text p { margin-top: 6px; margin-bottom: 4px; }
 .item a.reply { font-size: 10px; text-decoration: underline; }
 .pad { padding: 0; }
</style></head>
<body>
<table id="page" align="center"><tr><td class="bar">C33 browser test &nbsp;|&nbsp; Discussion</td></tr>
<tr><td><b>A day on the desktop</b> &nbsp; <a href="#end">jump to end</a></td></tr><tr><td>''')
for i in range(n):
    print(f'''<table width="100%" class="item" border="0" cellpadding="0" cellspacing="0" id="item-{i}">
 <tr><td class="pad" width="{6+22*((i*13)%17%7)}">&nbsp;</td>
 <td><span class="meta"><a href="#item-{i//2}">reader{i%19}</a> &nbsp; {i+1} minutes ago |
 <a href="#item-{max(0,i-1)}">parent</a> | <a href="#item-{min(i+1,n-1)}">next</a></span>
 <div class="text">
 <p>Message {i+1}. This morning I opened a terminal, started a clock and moved the browser around.
 The blue background and the moving hands looked good. What happens when I cover part of the window,
 then move it back and scroll through the rest of the page?</p>
 <p>Here is <a href="#item-{(i*3)%n}">another example</a> with <i>italic text</i>,
 an ampersand &amp; a number <b>{i*i}</b>. Some words repeat for multiple lines across different
 widths so that the browser has to decide where the next line should begin.</p>
 </div><a class="reply" href="#item-{i}">reply</a></td></tr></table>''')
print('</td></tr><tr><td class="foot" id="end">End of discussion</td></tr></table></body></html>')
