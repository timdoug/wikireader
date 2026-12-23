#!/bin/sh
# Create the network of the C33 Linux machine on the board, as root: the TAP
# interface c33tap0 of the NetworkManager connection c33, with DHCP, router
# advertisements, and address translation for IPv4 and IPv6 to the network of
# the board. "nmcli con up c33" starts it and "nmcli con down c33" stops it.
#
# NetworkManager shares an IPv6 connection only with a prefix delegated by the
# router, and home routers often delegate none. The guest gets an address from
# a private prefix here instead, and the dispatcher script translates it.
set -eu

prefix=fd0c:33c3:3000

nmcli con show c33 >/dev/null 2>&1 ||
	nmcli con add type tun ifname c33tap0 con-name c33 mode tap \
		autoconnect no
nmcli con mod c33 ipv4.method shared ipv4.addresses 10.42.33.1/24 \
	ipv6.method manual ipv6.addresses $prefix::1/64

cat >/etc/NetworkManager/dnsmasq-shared.d/c33.conf <<END
# Router advertisements for the C33 Linux machine.
interface=c33tap0
enable-ra
dhcp-range=$prefix::,ra-only
END

cat >/etc/NetworkManager/dispatcher.d/50-c33 <<END
#!/bin/sh
# IPv6 forwarding and address translation for the connection c33.
[ "\$CONNECTION_ID" = c33 ] || exit 0
nft delete table ip6 c33 2>/dev/null
case \$2 in
up)
	sysctl -q net.ipv6.conf.all.forwarding=1
	nft -f - <<RULES
table ip6 c33 {
	chain postrouting {
		type nat hook postrouting priority srcnat;
		ip6 saddr $prefix::/64 ip6 daddr != $prefix::/64 masquerade
	}
	chain forward {
		type filter hook forward priority filter;
		oifname "c33tap0" ct state established,related accept
		oifname "c33tap0" drop
	}
}
RULES
	;;
down)
	sysctl -q net.ipv6.conf.all.forwarding=0
	;;
esac
exit 0
END
chmod 755 /etc/NetworkManager/dispatcher.d/50-c33
