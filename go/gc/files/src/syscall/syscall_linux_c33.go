// Copyright 2022 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file.

//go:build linux && c33

package syscall

import "unsafe"

const (
	SYS_FCNTL       = SYS_FCNTL64
	_SYS_setgroups  = SYS_SETGROUPS
	_SYS_clone3     = 435
	_SYS_faccessat2 = 439
	_SYS_fchmodat2  = 452
)

//sys	epollPwait(epfd int, events []EpollEvent, msec int, mask uintptr, size uintptr) (n int, err error) = SYS_EPOLL_PWAIT
//sys	Fchown(fd int, uid int, gid int) (err error)
//sys	Ftruncate(fd int, length int64) (err error) = SYS_FTRUNCATE64
//sysnb	Getegid() (egid int)
//sysnb	Geteuid() (euid int)
//sysnb	Getgid() (gid int)
//sysnb	Getuid() (uid int)
//sys	Listen(s int, n int) (err error)
//sys	pread(fd int, p []byte, offset int64) (n int, err error) = SYS_PREAD64
//sys	pwrite(fd int, p []byte, offset int64) (n int, err error) = SYS_PWRITE64
//sys	renameat2(olddirfd int, oldpath string, newdirfd int, newpath string, flags uint) (err error)
//sys	sendfile(outfd int, infd int, offset *int64, count int) (written int, err error) = SYS_SENDFILE64
//sys	Setfsgid(gid int) (err error)
//sys	Setfsuid(uid int) (err error)
//sys	Shutdown(fd int, how int) (err error)
//sys	Splice(rfd int, roff *int64, wfd int, woff *int64, len int, flags int) (n int, err error)
//sys	statx(dirfd int, path string, flags int, mask int, stat *statx_t) (err error)

// makedev makes C dev_t from major and minor numbers the glibc way:
// 0xMMMM_MMMM 0xmmmm_mmmm -> 0xMMMM_Mmmm_mmmM_MMmm
func makedev(major uint32, minor uint32) uint64 {
	majorH := uint64(major >> 12)
	majorL := uint64(major & 0xfff)
	minorH := uint64(minor >> 8)
	minorL := uint64(minor & 0xff)
	return (majorH << 44) | (minorH << 20) | (majorL << 8) | minorL
}

func timespecFromStatxTimestamp(x statxTimestamp) Timespec {
	return Timespec{
		Sec:  x.Sec,
		Nsec: int64(x.Nsec),
	}
}

func fstatat(dirfd int, path string, stat *Stat_t, flags int) (err error) {
	var r statx_t
	// Do it the glibc way, add AT_NO_AUTOMOUNT.
	if err = statx(dirfd, path, _AT_NO_AUTOMOUNT|flags, _STATX_BASIC_STATS, &r); err != nil {
		return err
	}

	stat.Dev = makedev(r.Dev_major, r.Dev_minor)
	stat.Ino = r.Ino
	stat.Mode = uint32(r.Mode)
	stat.Nlink = r.Nlink
	stat.Uid = r.Uid
	stat.Gid = r.Gid
	stat.Rdev = makedev(r.Rdev_major, r.Rdev_minor)
	// hope we don't get to process files so large to overflow these size
	// fields...
	stat.Size = int64(r.Size)
	stat.Blksize = int32(r.Blksize)
	stat.Blocks = int64(r.Blocks)
	stat.Atim = timespecFromStatxTimestamp(r.Atime)
	stat.Mtim = timespecFromStatxTimestamp(r.Mtime)
	stat.Ctim = timespecFromStatxTimestamp(r.Ctime)

	return nil
}

func Fstatat(fd int, path string, stat *Stat_t, flags int) (err error) {
	return fstatat(fd, path, stat, flags)
}

func Fstat(fd int, stat *Stat_t) (err error) {
	return fstatat(fd, "", stat, _AT_EMPTY_PATH)
}

func Stat(path string, stat *Stat_t) (err error) {
	return fstatat(_AT_FDCWD, path, stat, 0)
}

func Lchown(path string, uid int, gid int) (err error) {
	return Fchownat(_AT_FDCWD, path, uid, gid, _AT_SYMLINK_NOFOLLOW)
}

func Lstat(path string, stat *Stat_t) (err error) {
	return fstatat(_AT_FDCWD, path, stat, _AT_SYMLINK_NOFOLLOW)
}

//sys	SyncFileRange(fd int, off int64, n int64, flags int) (err error)
//sys	Truncate(path string, length int64) (err error) = SYS_TRUNCATE64
//sys	accept4(s int, rsa *RawSockaddrAny, addrlen *_Socklen, flags int) (fd int, err error)
//sys	bind(s int, addr unsafe.Pointer, addrlen _Socklen) (err error)
//sys	connect(s int, addr unsafe.Pointer, addrlen _Socklen) (err error)
//sysnb	getgroups(n int, list *_Gid_t) (nn int, err error)
//sys	getsockopt(s int, level int, name int, val unsafe.Pointer, vallen *_Socklen) (err error)
//sys	setsockopt(s int, level int, name int, val unsafe.Pointer, vallen uintptr) (err error)
//sysnb	socket(domain int, typ int, proto int) (fd int, err error)
//sysnb	socketpair(domain int, typ int, proto int, fd *[2]int32) (err error)
//sysnb	getpeername(fd int, rsa *RawSockaddrAny, addrlen *_Socklen) (err error)
//sysnb	getsockname(fd int, rsa *RawSockaddrAny, addrlen *_Socklen) (err error)
//sys	recvfrom(fd int, p []byte, flags int, from *RawSockaddrAny, fromlen *_Socklen) (n int, err error)
//sys	sendto(s int, buf []byte, flags int, to unsafe.Pointer, addrlen _Socklen) (err error)
//sys	recvmsg(s int, msg *Msghdr, flags int) (n int, err error)
//sys	sendmsg(s int, msg *Msghdr, flags int) (n int, err error)
//sys	mmap2(addr uintptr, length uintptr, prot int, flags int, fd int, pageOffset uintptr) (xaddr uintptr, err error)

//sys	pselect(nfd int, r *FdSet, w *FdSet, e *FdSet, timeout *Timespec, sigmask uintptr) (n int, err error) = SYS_PSELECT6_TIME64

func Select(nfd int, r *FdSet, w *FdSet, e *FdSet, timeout *Timeval) (n int, err error) {
	if timeout == nil {
		return pselect(nfd, r, w, e, nil, 0)
	}
	if timeout.Sec < 0 || timeout.Usec < 0 {
		return 0, EINVAL
	}
	const maxSeconds = 1<<63 - 1
	sec, usec := timeout.Sec, timeout.Usec
	ts := Timespec{Sec: maxSeconds, Nsec: 999999999}
	if usec/1000000 <= maxSeconds-sec {
		ts = Timespec{Sec: sec + usec/1000000, Nsec: usec % 1000000 * 1000}
	}
	return pselect(nfd, r, w, e, &ts, 0)
}

//sysnb	clockGettime(clockid int, ts *Timespec) (err error) = SYS_CLOCK_GETTIME64
//sysnb	clockSettime(clockid int, ts *Timespec) (err error) = SYS_CLOCK_SETTIME64
//sys	clockNanosleep(clockid int, flags int, ts *Timespec, left *Timespec) (err error) = SYS_CLOCK_NANOSLEEP_TIME64
//sys	clockAdjtime(clockid int, buf *Timex) (state int, err error) = SYS_CLOCK_ADJTIME64
//sysnb	getrusage(who int, usage *kernelRusage) (err error)
//sys	waitid(idtype int, id int, info *childSiginfo, options int, usage *kernelRusage) (err error)

func setTimespec(sec, nsec int64) Timespec {
	return Timespec{Sec: sec, Nsec: nsec}
}

func setTimeval(sec, usec int64) Timeval {
	return Timeval{Sec: sec, Usec: usec}
}

func futimesat(dirfd int, path string, tv *[2]Timeval) (err error) {
	if tv == nil {
		return utimensat(dirfd, path, nil, 0)
	}

	var ts [2]Timespec
	for i, t := range tv {
		if t.Usec < 0 || t.Usec >= 1000000 {
			return EINVAL
		}
		ts[i] = Timespec{Sec: t.Sec, Nsec: t.Usec * 1000}
	}
	return utimensat(dirfd, path, &ts, 0)
}

func Time(t *Time_t) (Time_t, error) {
	var tv Timeval
	err := Gettimeofday(&tv)
	if err != nil {
		return 0, err
	}
	if t != nil {
		*t = Time_t(tv.Sec)
	}
	return Time_t(tv.Sec), nil
}

func Utime(path string, buf *Utimbuf) error {
	if buf == nil {
		return Utimes(path, nil)
	}
	tv := []Timeval{
		{Sec: buf.Actime},
		{Sec: buf.Modtime},
	}
	return Utimes(path, tv)
}

func utimes(path string, tv *[2]Timeval) (err error) {
	return futimesat(_AT_FDCWD, path, tv)
}

func (r *PtraceRegs) PC() uint64 { return uint64(r.Pc) }

func (r *PtraceRegs) SetPC(pc uint64) { r.Pc = uint32(pc) }

func (iov *Iovec) SetLen(length int) {
	iov.Len = uint32(length)
}

func (msghdr *Msghdr) SetControllen(length int) {
	msghdr.Controllen = uint32(length)
}

func (cmsg *Cmsghdr) SetLen(length int) {
	cmsg.Len = uint32(length)
}

func InotifyInit() (fd int, err error) {
	return InotifyInit1(0)
}

//sys	ppoll(fds *pollFd, nfds int, timeout *Timespec, sigmask uintptr, sigsetsize uintptr) (n int, err error) = SYS_PPOLL_TIME64

func Pause() error {
	_, err := ppoll(nil, 0, nil, 0, 0)
	return err
}

func Seek(fd int, offset int64, whence int) (int64, error) {
	var result int64
	_, _, err := Syscall6(SYS_LLSEEK, uintptr(fd), uintptr(uint64(offset)>>32),
		uintptr(uint32(offset)), uintptr(unsafe.Pointer(&result)), uintptr(whence), 0)
	if err != 0 {
		return -1, err
	}
	return result, nil
}

func Fstatfs(fd int, buf *Statfs_t) error {
	_, _, err := Syscall(SYS_FSTATFS64, uintptr(fd), unsafe.Sizeof(*buf), uintptr(unsafe.Pointer(buf)))
	if err != 0 {
		return err
	}
	return nil
}

func Statfs(path string, buf *Statfs_t) error {
	p, err := BytePtrFromString(path)
	if err != nil {
		return err
	}
	_, _, errno := Syscall(SYS_STATFS64, uintptr(unsafe.Pointer(p)), unsafe.Sizeof(*buf), uintptr(unsafe.Pointer(buf)))
	if errno != 0 {
		return errno
	}
	return nil
}

func mmap(addr uintptr, length uintptr, prot int, flags int, fd int, offset int64) (uintptr, error) {
	page := uintptr(offset / 4096)
	if offset < 0 || offset != int64(page)*4096 {
		return 0, EINVAL
	}
	return mmap2(addr, length, prot, flags, fd, page)
}

func EpollWait(epfd int, events []EpollEvent, msec int) (int, error) {
	return epollPwait(epfd, events, msec, 0, 0)
}

func Renameat(olddirfd int, oldpath string, newdirfd int, newpath string) error {
	return renameat2(olddirfd, oldpath, newdirfd, newpath, 0)
}

func Gettimeofday(tv *Timeval) error {
	var ts Timespec
	if err := clockGettime(0, &ts); err != nil {
		return err
	}
	if tv != nil {
		*tv = Timeval{Sec: ts.Sec, Usec: ts.Nsec / 1000}
	}
	return nil
}

func Settimeofday(tv *Timeval) error {
	if tv == nil || tv.Usec < 0 || tv.Usec >= 1000000 {
		return EINVAL
	}
	return clockSettime(0, &Timespec{Sec: tv.Sec, Nsec: tv.Usec * 1000})
}

func Nanosleep(time *Timespec, leftover *Timespec) error {
	return clockNanosleep(1, 0, time, leftover)
}

func Adjtimex(buf *Timex) (state int, err error) {
	return clockAdjtime(0, buf)
}

// waitid and getrusage still return 32-bit timevals on 32-bit Linux.
type kernelRusage struct {
	userSec, userUsec, sysSec, sysUsec int32
	maxrss, ixrss, idrss, isrss        int32
	minflt, majflt, nswap              int32
	inblock, oublock, msgsnd, msgrcv   int32
	nsignals, nvcsw, nivcsw            int32
}

func (r *kernelRusage) export(usage *Rusage) {
	*usage = Rusage{
		Utime:  Timeval{Sec: int64(r.userSec), Usec: int64(r.userUsec)},
		Stime:  Timeval{Sec: int64(r.sysSec), Usec: int64(r.sysUsec)},
		Maxrss: r.maxrss, Ixrss: r.ixrss, Idrss: r.idrss, Isrss: r.isrss,
		Minflt: r.minflt, Majflt: r.majflt, Nswap: r.nswap,
		Inblock: r.inblock, Oublock: r.oublock, Msgsnd: r.msgsnd, Msgrcv: r.msgrcv,
		Nsignals: r.nsignals, Nvcsw: r.nvcsw, Nivcsw: r.nivcsw,
	}
}

func Getrusage(who int, usage *Rusage) error {
	if usage == nil {
		return EFAULT
	}
	var r kernelRusage
	if err := getrusage(who, &r); err != nil {
		return err
	}
	r.export(usage)
	return nil
}

type childSiginfo struct {
	signo, errno, code, pid, uid, status int32
	_                                    [104]byte
}

func wait4(pid int, wstatus *_C_int, options int, usage *Rusage) (int, error) {
	const (
		pAll  = 0
		pPid  = 1
		pPgid = 2
	)
	idtype, id := pPid, pid
	switch {
	case pid == -1:
		idtype, id = pAll, 0
	case pid == 0:
		idtype, id = pPgid, 0
	case pid < -1:
		idtype, id = pPgid, -pid
	}
	var info childSiginfo
	var r kernelRusage
	if err := waitid(idtype, id, &info, options|WEXITED, &r); err != nil {
		return -1, err
	}
	if usage != nil && info.pid != 0 {
		r.export(usage)
	}

	var status int32
	switch info.code {
	case 1: // CLD_EXITED
		status = info.status << 8
	case 2: // CLD_KILLED
		status = info.status
	case 3: // CLD_DUMPED
		status = info.status | 0x80
	case 4, 5: // CLD_TRAPPED, CLD_STOPPED
		status = info.status<<8 | 0x7f
	case 6: // CLD_CONTINUED
		status = 0xffff
	}
	*wstatus = _C_int(status)
	return int(info.pid), nil
}
