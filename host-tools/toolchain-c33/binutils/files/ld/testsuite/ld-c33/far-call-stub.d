#name: C33 short calls out of range reach their targets through stubs
#source: far-call-stub.s
#source: far-call-stub-far.s
#ld:
#objdump: -d

.*:     file format elf32-c33linux


Disassembly of section .text:

0+10054 <_start-0x6>:
 +10054:	08 c0 +	  ext +0x8
 +10056:	00 c0 +	  ext +0x0
 +10058:	08 1e +	  jp +0x8 .*\(0x00410068\) <far>

0+1005a <_start>:
 +1005a:	ff df +	  ext +0x1fff
 +1005c:	fc 1c +	  call +0xfc .*\(0x00010054\)
 +1005e:	ff df +	  ext +0x1fff
 +10060:	fa 1e +	  jp +0xfa .*\(0x00010054\)
#...
 +410062:	f0 df +	  ext +0x1ff0
 +410064:	ff df +	  ext +0x1fff
 +410066:	fa 1e +	  jp +0xfa .*\(0x0001005A\) <_start>

0+410068 <far>:
 +410068:	ff df +	  ext +0x1fff
 +41006a:	fc 1c +	  call +0xfc .*\(0x00410062\)
 +41006c:	40 06 +	  ret .*
