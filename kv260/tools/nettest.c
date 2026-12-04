/*
 * nettest: bring eth0 up on slirp's network, add the default route, and
 * fetch a URL path from a host over HTTP/1.0, printing the response.
 *
 *   nettest HOST PORT PATH
 *
 * The KV260 image lacks network tools so far; nettest checks the virtio
 * network device and the kernel's IPv4 stack without them. The address is slirp's
 * first DHCP lease, 10.0.2.15, and the gateway is its host, 10.0.2.2.
 */
#include <arpa/inet.h>
#include <net/if.h>
#include <net/route.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static void set_addr(struct sockaddr *sa, const char *ip)
{
	struct sockaddr_in *in = (struct sockaddr_in *)sa;

	memset(in, 0, sizeof *in);
	in->sin_family = AF_INET;
	inet_pton(AF_INET, ip, &in->sin_addr);
}

static int configure(void)
{
	struct ifreq ifr;
	struct rtentry rt;
	int s = socket(AF_INET, SOCK_DGRAM, 0);

	if (s < 0) {
		perror("socket");
		return -1;
	}
	memset(&ifr, 0, sizeof ifr);
	strcpy(ifr.ifr_name, "eth0");
	set_addr(&ifr.ifr_addr, "10.0.2.15");
	if (ioctl(s, SIOCSIFADDR, &ifr)) {
		perror("SIOCSIFADDR");
		return -1;
	}
	set_addr(&ifr.ifr_netmask, "255.255.255.0");
	if (ioctl(s, SIOCSIFNETMASK, &ifr)) {
		perror("SIOCSIFNETMASK");
		return -1;
	}
	if (ioctl(s, SIOCGIFFLAGS, &ifr)) {
		perror("SIOCGIFFLAGS");
		return -1;
	}
	ifr.ifr_flags |= IFF_UP | IFF_RUNNING;
	if (ioctl(s, SIOCSIFFLAGS, &ifr)) {
		perror("SIOCSIFFLAGS");
		return -1;
	}
	memset(&rt, 0, sizeof rt);
	set_addr(&rt.rt_dst, "0.0.0.0");
	set_addr(&rt.rt_genmask, "0.0.0.0");
	set_addr(&rt.rt_gateway, "10.0.2.2");
	rt.rt_flags = RTF_UP | RTF_GATEWAY;
	if (ioctl(s, SIOCADDRT, &rt)) {
		perror("SIOCADDRT");
		return -1;
	}
	close(s);
	printf("nettest: eth0 10.0.2.15/24, gateway 10.0.2.2\n");
	return 0;
}

int main(int argc, char **argv)
{
	struct sockaddr_in to;
	struct timespec t0, t1;
	char request[256], buf[4096];
	long total = 0;
	ssize_t n;
	int s;

	if (argc != 4) {
		fprintf(stderr, "usage: nettest HOST PORT PATH\n");
		return 2;
	}
	if (configure())
		return 1;
	s = socket(AF_INET, SOCK_STREAM, 0);
	memset(&to, 0, sizeof to);
	to.sin_family = AF_INET;
	to.sin_port = htons((unsigned short)atoi(argv[2]));
	inet_pton(AF_INET, argv[1], &to.sin_addr);
	clock_gettime(CLOCK_MONOTONIC, &t0);
	if (connect(s, (struct sockaddr *)&to, sizeof to)) {
		perror("connect");
		return 1;
	}
	snprintf(request, sizeof request,
		 "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: c33-nettest\r\n\r\n",
		 argv[3], argv[1]);
	if (write(s, request, strlen(request)) < 0) {
		perror("write");
		return 1;
	}
	while ((n = read(s, buf, sizeof buf)) > 0) {
		if (total < 2048)
			fwrite(buf, 1, (size_t)(total + n > 2048 ? 2048 - total : n),
			       stdout);
		total += n;
	}
	clock_gettime(CLOCK_MONOTONIC, &t1);
	close(s);
	printf("\nnettest: %ld bytes in %.3f s\n", total,
	       (double)(t1.tv_sec - t0.tv_sec) +
		       (double)(t1.tv_nsec - t0.tv_nsec) / 1e9);
	return n < 0;
}
