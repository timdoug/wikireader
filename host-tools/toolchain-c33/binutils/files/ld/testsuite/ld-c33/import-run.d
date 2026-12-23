#name: C33 Linux ELF groups imported addresses after the relative prefix
#source: import-run.s
#ld: -shared --hash-style=gnu -Tdata=0x2000
#readelf: -rW

Relocation section '.rela.dyn' at offset 0x[0-9a-f]+ contains 9 entries:
 Offset +Info +Type .*
00002004 +00000022 R_C33_RELATIVE +2014
00002010 +00000022 R_C33_RELATIVE +2024
00002000 +[0-9a-f]+01 R_C33_32 +00000000 +zulu \+ 8
0000200c +[0-9a-f]+01 R_C33_32 +00000000 +zulu \+ 4
00002020 +[0-9a-f]+01 R_C33_32 +00000000 +zulu \+ 0
00002014 +[0-9a-f]+01 R_C33_32 +00000000 +bravo \+ 0
0000201c +[0-9a-f]+01 R_C33_32 +00000000 +bravo \+ 18
00002008 +[0-9a-f]+01 R_C33_32 +00000000 +alpha \+ c
00002018 +[0-9a-f]+01 R_C33_32 +00000000 +alpha - 4
