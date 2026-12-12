# Network

Bishop OS supports IPv4 over Ethernet. The kernel has the virtio-net driver built in, and `make run` gives the
machine a QEMU user-mode network card (address 10.0.2.15, gateway 10.0.2.2, DNS 10.0.2.3).

## Boot

`init` runs `/etc/rc` with `bsh` before starting the console shell, if that file exists. The `filesystem`
package installs a default one, kept across upgrades like any other configuration file:

```sh
ip link set lo up
ip addr add 127.0.0.1/8 dev lo
for dev in /sys/class/net/*; do
	dev=${dev##*/}
	[ "$(cat /sys/class/net/$dev/type)" = 1 ] && dhcp -b "$dev"
done
```

Edit it to use static addresses, skip interfaces, or start anything else at boot. If it is still running after
30 seconds, the shell starts anyway.

## Commands

| Command | Does |
|---------|------|
| `ip link [show [IFACE]]`, `ip link set IFACE up\|down\|mtu N` | List or configure interfaces |
| `ip addr [show [IFACE]]`, `ip addr add A/N dev IFACE`, `ip addr flush dev IFACE` | Show or set the IPv4 address |
| `ip route`, `ip route add\|del default\|NET/N [via GW] [dev IFACE]` | Show or change routes |
| `dhcp [-b] [-d] [-q] IFACE` | Get an address. Alone it configures once and exits; `-d` stays to renew the lease; `-b` does the same in the background, returning as soon as the first lease is set (or after two failed tries) |
| `ping [-c N] [-i S] [-W S] [-q] HOST` | Send ICMP echo requests |
| `wget [-q] [-O FILE] [-T S] [--max-size=BYTES] [--no-check-certificate] URL` | Download over HTTP or HTTPS, following redirects. `-O -` writes to standard output; `--max-size` stops (exit 5) once the body passes that many bytes |

An interface holds one IPv4 address: `ip addr add` replaces it, `ip addr del` removes it only if it matches.

`dhcp` ignores replies offering an unusable address (zero, loopback, broadcast, multicast), drops a bad netmask,
router or DNS server, and treats leases shorter than two minutes as two minutes. It sets the address, netmask, broadcast address and default route, and writes the DNS servers to
`/etc/resolv.conf`.

## Name resolution

`getaddrinfo` looks a name up in `/etc/hosts`, then asks the servers listed in `/etc/resolv.conf` over UDP
(A records, two rounds, two seconds per server). Replies must come from the server asked, carry the query's
random id and repeat its question.

## Limits

No IPv6 yet. HTTPS is TLS 1.3 only; see [crypto.md](crypto.md).
