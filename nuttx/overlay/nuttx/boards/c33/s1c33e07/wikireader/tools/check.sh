set +e
mkdir /tmp/x
mkdir /tmp/x/sub
mkdir /tmp/out
cp /sd/data.txt /tmp/x/d
echo hello > /tmp/x/h
echo deep > /tmp/x/sub/deep
echo T:create
tar cf /tmp/a.tar /tmp/x
tar tf /tmp/a.tar | sort
echo T:chdir
tar cf /tmp/b.tar -C /tmp x
tar tf /tmp/b.tar | sort
echo T:pipe
tar c -C /tmp x/h | tar t
echo T:gzip
tar czf /tmp/c.tgz -C /tmp x
tar tzf /tmp/c.tgz | sort
echo T:gzip-detect
tar tf /tmp/c.tgz | sort
echo T:gzip-detect-pipe
cat /tmp/c.tgz | tar t | sort
echo T:self
cp /tmp/x/h /tmp/out/h
tar cf /tmp/out/self.tar -C /tmp/out .
tar tf /tmp/out/self.tar | sort
rm /tmp/out/self.tar
echo T:extract
tar xf /tmp/c.tgz -C /tmp/out
cat /tmp/out/x/d | md5sum
cat /tmp/out/x/sub/deep
echo T:host-archive
tar xf /sd/ref.tar -C /tmp/out
cat /tmp/out/ref/data | md5sum
echo T:archive
tar cf /tmp/h.tar -C /tmp x/h
base64 /tmp/h.tar
echo T:sha3sum
sha3sum -a 256 /sd/data.txt
sha3sum -b -a 224 /sd/data.txt
echo T:diff
diff /tmp/x/h /tmp/x/sub/deep
diff /sd/data.txt /sd/other.txt
echo T:find
find /tmp/x -type f | sort
echo T:du
du -a /tmp/x | wc -l
echo T:cp
cp /tmp/x/h /tmp/x/sub/deep
cat /tmp/x/sub/deep
echo T:ef
toybox test /sd/data.txt -ef /sd/other.txt
echo $?
toybox test /tmp/x/h -ef /tmp/x/h
echo $?
echo T:cpio
cd /tmp
echo x/h | cpio -o -H newc -F /tmp/h.cpio
cd /
cpio -t -F /tmp/h.cpio
echo T:status
false
echo $?
true
echo $?
tar cf /tmp/none.tar /tmp/none
echo $?
echo T:bc
bc -l /sd/check.bc < /dev/null
echo T:warm-up
ls -l /sd
tar tf /tmp/c.tgz
grep -c line /sd/data.txt
awk '{s+=$1} END {print s}' /sd/data.txt
sort /sd/data.txt | uniq -c | tail -1
sed 's/line/row/' /sd/data.txt | head -1
head -50 /sd/data.txt | xargs echo | wc -c
find /tmp/x -type f -exec wc -c {} +
echo 1+1 | bc -l
usleep 300000
echo T:heap-before
free
echo T:repeat
ls -l /sd
tar tf /tmp/c.tgz
grep -c line /sd/data.txt
awk '{s+=$1} END {print s}' /sd/data.txt
sort /sd/data.txt | uniq -c | tail -1
sed 's/line/row/' /sd/data.txt | head -1
head -50 /sd/data.txt | xargs echo | wc -c
find /tmp/x -type f -exec wc -c {} +
echo 1+1 | bc -l
usleep 300000
echo T:heap-after
free
echo T:end
