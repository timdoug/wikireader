#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Make a repeatable local page for browser-bench."""

import argparse


def layout(n):
    """Exercise line breaks next to floats and across changes in style."""
    print('''<!doctype html>
<html lang="en"><head><meta charset="utf-8"><title>C33 line breaks</title>
<style>
 body { background: white; color: #23193a; font: 15px sans-serif; margin: 5px; }
 p { margin: 3px; }
 .side { float: left; margin: 4px; padding: 3px; width: 131px; background: #2946d3; color: white; }
 .right { float: right; width: 19%; background: #edbb72; color: black; }
 span { white-space: nowrap; }
 b { font-size: 22px; }
 i { font-size: 12px; }
 td { vertical-align: top; }
</style></head><body>''')
    for i in range(n):
        if i % 9 == 0:
            print('<div class="side">Wide <b>letters</b> next to a narrow margin.</div>')
        if i % 7 == 1:
            print('<div class="side right">Right column<br>after a break</div>')
        if i % 12 == 3:
            print('<table><tr><td width="33%">Date</td><td>Notes from the '
                  '<i>morning</i> and afternoon tests.</td></tr></table>')
        align = ("justify", "center", "left", "right")[i % 4]
        print(f'''<p style="text-align: {align}; text-indent: {i % 5 * 4}px">{i}.
The <i>small print</i> and <b>big letters</b> share this line.
When the window narrows, the text wraps around both floats.
Some words have op&shy;tion&shy;al hy&shy;phens.
<br>Keep <span>these words together</span> across changes in width.</p>''')
    print("</body></html>")


def words(n):
    """Compare plain text with words that need the general HTML parser."""
    print('''<!doctype html>
<html lang="en"><head><meta charset="utf-8"><title>C33 &amp; words</title>
<style>
 body { background: #fff; font: 15px sans-serif; margin: 6px; }
 .tag { color: #276398; }
 pre { margin: 4px; background: #eee; }
 .hidden { display: none; }
</style></head><body>''')
    for i in range(n):
        print(f'''<p>{i}. Read<b>bold</b>then<i>italic</i> and <!-- split -->plain text.
<span CLASS="tag" id="note-{i}">A&lt;B</span> 1<2<3 x&lt;y &amp; z.
Join a&nbsp;pair or split at a&#32;space, zero&#8203;width or op&shy;tion.
Unicode café Ελληνικά 日本語 and hyphen-separated—words.
<span class=hidden>invisible</span>End of line.<br>Next line.</p>
<pre>  before\tand&#9;after   &amp;   &#60;
   preserved spaces {i}</pre>''')
    print("</body></html>")


def gallery_png():
    import struct
    import zlib

    def chunk(tag, data):
        crc = zlib.crc32(tag + data)
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    # Each row uses a Sub filter and a short repeating delta, keeping
    # the inline PNG small while exercising all three RGB565 channels.
    header = struct.pack(">IIBBBBB", 93, 79, 8, 2, 0, 0, 0)
    rows = b"".join(bytes((1, 7, y * 3, 245)) + bytes((2, 0, 254)) * 92
                    for y in range(79))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def gallery(n):
    """Exercise repeated, scaled and clipped RGB images with uneven colors."""
    import base64

    uri = "data:image/png;base64," + base64.b64encode(gallery_png()).decode("ascii")
    print('''<!doctype html><html><head><meta charset="utf-8">
<title>C33 pictures</title>
<style>body { margin: 6px; background: white; font: 14px sans-serif; }
p { margin: 3px; } img { margin: 2px; }</style></head><body>''')
    for i in range(n):
        print(f"<p>Palette {i+1}. Cool to warm<br>")
        for width, height in ((93, 79), (142, 92), (73, 67), (93, 79), (142, 92)):
            print(f'<img src="{uri}" width="{width}" height="{height}" alt="gradient">')
        print("</p>")
    print("</body></html>")


parser = argparse.ArgumentParser(description=__doc__)
kind = parser.add_mutually_exclusive_group()
kind.add_argument("--layout", action="store_true", help="emit paragraphs with floats and soft hyphens")
kind.add_argument("--words", action="store_true", help="exercise HTML text runs and entities")
kind.add_argument("--gallery", action="store_true", help="repeat and scale an inline RGB image")
kind.add_argument("--gallery-png", action="store_true", help="write the gallery's PNG file to stdout")
parser.add_argument("comments", type=int, nargs="?", default=160, help="number of comments or paragraphs")
args = parser.parse_args()
n = args.comments
if n < 1:
    parser.error("Specify a positive number of comments or paragraphs")
if args.layout:
    layout(n)
    raise SystemExit
if args.words:
    words(n)
    raise SystemExit
if args.gallery:
    gallery(n)
    raise SystemExit
if args.gallery_png:
    import sys

    sys.stdout.buffer.write(gallery_png())
    raise SystemExit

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
