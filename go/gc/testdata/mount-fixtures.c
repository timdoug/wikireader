/* Mount the Go source fixtures from the SD card without copying them to RAM. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/loop.h>
#include <net/if.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <unistd.h>

static int start_loopback(void)
{
	struct ifreq request = {.ifr_name = "lo"};
	int socket_fd = socket(AF_INET, SOCK_DGRAM, 0);
	int result;

	if (socket_fd < 0)
		return errno == EAFNOSUPPORT ? 0 : -1;
	result = ioctl(socket_fd, SIOCGIFFLAGS, &request);
	if (result == 0 && !(request.ifr_flags & IFF_UP)) {
		request.ifr_flags |= IFF_UP;
		result = ioctl(socket_fd, SIOCSIFFLAGS, &request);
	}
	close(socket_fd);
	return result;
}

int main(int argc, char **argv)
{
	struct loop_config config = {0};
	char path[64];
	int control, device, image, number;

	if (argc != 3)
		return 2;
	image = open(argv[1], O_RDONLY);
	control = open("/dev/loop-control", O_RDWR);
	if (image < 0 || control < 0) {
		perror("open fixtures or loop control");
		return 1;
	}
	number = ioctl(control, LOOP_CTL_GET_FREE);
	if (number < 0) {
		perror("get free loop device");
		return 1;
	}
	snprintf(path, sizeof path, "/dev/loop%d", number);
	device = open(path, O_RDONLY);
	if (device < 0) {
		perror("open loop device");
		return 1;
	}
	config.fd = image;
	config.info.lo_flags = LO_FLAGS_READ_ONLY | LO_FLAGS_AUTOCLEAR;
	if (ioctl(device, LOOP_CONFIGURE, &config) < 0) {
		perror("configure loop device");
		return 1;
	}
	/* Keep ext4 reads out of the FAT image file's page cache when supported. */
	(void)ioctl(device, LOOP_SET_DIRECT_IO, 1UL);
	if (mount(path, argv[2], "ext4", MS_RDONLY | MS_NOATIME, NULL) < 0) {
		perror("mount fixtures");
		return 1;
	}
	if (start_loopback() < 0) {
		perror("start loopback");
		return 1;
	}
	return 0;
}
