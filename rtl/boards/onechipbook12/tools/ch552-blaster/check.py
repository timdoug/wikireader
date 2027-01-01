#!/usr/bin/env python3
"""Check the flashed firmware over USB (needs pyusb and libusb).

Detach the cable from any target first: the last check drives the output pins.
"""
import sys
import time

import usb.core

def find(): return usb.core.find(idVendor=0x09fb,idProduct=0x6001)
e=time.time()+10
while (d:=find()) is None and time.time()<e: time.sleep(.1)
if d is None: sys.exit('FAIL: 09fb:6001 not present')
bad=0
def ok(name,c,info=''):
    global bad; bad+=not c; print('PASS' if c else 'FAIL',name,info)
def rd(t=.3,stop=None):
    out=b'';e=time.time()+t
    while time.time()<e and (stop is None or len(out)<stop):
        try: out+=bytes(d.read(0x81,64,50))[2:]
        except usb.core.USBTimeoutError: pass
    return out
def reset(v=0): d.ctrl_transfer(0x40,0,v,0)
def w(b,t=300): return d.write(2,bytes(b),t)
reset(); rd(.1)
w([0x40]); r=rd(stop=1); ok('pin read',len(r)==1,r.hex())
# flow control: write without reading until the dongle stalls, then drain
sent=0
try:
    for _ in range(40): w([0x40]*64); sent+=64
    stalled=False
except usb.core.USBTimeoutError: stalled=True
got=rd(1); ok('flow control',stalled and len(got)>=sent,'sent %d, replies %d, stalled %s'%(sent,len(got),stalled))
reset(); rd(.1)
# the stream stays in step afterwards
w([0x40]*50); ok('in step after stall',len(rd())==50)
# purge
w([0x40]*64); time.sleep(.05); reset(0); n=len(rd()); ok('reset drops replies',n==0,n)
w([0x40]*64); time.sleep(.05); reset(1); n=len(rd()); ok('purge drops replies',n==0,n)
# reset in the middle of a shift: header for 40 bytes, 5 sent
w([0xC0|40]+[0]*5); time.sleep(.02); reset(0); rd(.1); w([0x40]*7); n=len(rd()); ok('reset leaves shift mode',n==7,n)
# data straight after a reset survives
c=0
for _ in range(200):
    reset(0); w([0x40]*20); c+=len(rd(.2,20))==20
ok('data after reset kept',c==200,'%d/200'%c)
# configuration resets the data toggles
c=0
for i in range(20):
    w([0x40]*(1+i%3)); rd(.05,1+i%3); d.set_configuration(); w([0x40]*5); c+=len(rd(.3,5))==5
ok('first packet after set_configuration',c==20,'%d/20'%c)
# an empty packet
w([]); w([0x40]*3); ok('empty packet',len(rd(stop=3))==3)
# latency
res=[]
for ms in (2,50):
    d.ctrl_transfer(0x40,9,ms,0); b=list(d.ctrl_transfer(0xC0,10,0,0,1)); n=0;e=time.time()+1
    while time.time()<e:
        try: n+=len(d.read(0x81,64,200))==2
        except usb.core.USBTimeoutError: pass
    res.append((ms,b,n))
ok('latency timer',res[0][1]==[2] and res[1][1]==[50] and res[1][2]<30<res[0][2],res)
d.ctrl_transfer(0x40,9,2,0)
# bulk throughput with one packet outstanding, the ocb-epcs pattern
t=time.time();N=1000;c=0
w([0x2c])
for _ in range(N): w([0xC0|62]+[0]*62); c+=len(rd(1,62))
t=time.time()-t; ok('62-byte shift reads',c==62*N,'%d bytes, %.0f KB/s'%(c,c/t/1024)); w([0x0a])
print('FAILED' if bad else 'ALL PASS'); sys.exit(bad)
