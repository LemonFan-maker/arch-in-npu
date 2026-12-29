package com.archinnpu.manager.core.root

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import com.archinnpu.manager.core.model.PortForwardRule
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import java.net.Inet4Address
import java.net.NetworkInterface

class NetworkManager(
    private val context: Context,
    private val shell: ShellExecutor
) {
    private var callback: ConnectivityManager.NetworkCallback? = null
    private var debounceJob: Job? = null

    suspend fun setupNatAndForwards(forwards: List<PortForwardRule>): Result<String> {
        val fwdCmds = buildString {
            appendLine("iptables -t nat -N ARCHNPU_DNAT 2>/dev/null || iptables -t nat -F ARCHNPU_DNAT")
            appendLine("iptables -t nat -C PREROUTING -j ARCHNPU_DNAT 2>/dev/null || iptables -t nat -I PREROUTING -j ARCHNPU_DNAT")
            appendLine("iptables -N ARCHNPU_FWD 2>/dev/null || iptables -F ARCHNPU_FWD")
            appendLine("iptables -C FORWARD -j ARCHNPU_FWD 2>/dev/null || iptables -I FORWARD -j ARCHNPU_FWD")
            forwards.filter { it.enabled && it.hostPort in 1024..65535 && it.guestPort in 1..65535 }
                .forEach { r ->
                    val proto = if (r.proto.lowercase() == "udp") "udp" else "tcp"
                    appendLine(
                        "iptables -t nat -A ARCHNPU_DNAT -p $proto --dport ${r.hostPort} -j DNAT --to-destination 172.29.0.2:${r.guestPort}"
                    )
                    appendLine(
                        "iptables -A ARCHNPU_FWD -p $proto -d 172.29.0.2 --dport ${r.guestPort} -j ACCEPT"
                    )
                }
        }
        val script = """
NETIF=mvpu0
HOST_IP=172.29.0.1
NET_CIDR=172.29.0.0/24
i=0
while [ ${'$'}i -lt 40 ]; do
  ip link show "${'$'}NETIF" >/dev/null 2>&1 && break
  sleep 0.1
  i=${'$'}((i + 1))
done
ip link show "${'$'}NETIF" >/dev/null 2>&1 || { echo "mvpu0 not ready"; exit 1; }
if ! ip -4 addr show dev "${'$'}NETIF" | grep -q "${'$'}HOST_IP/24"; then
  ip addr flush dev "${'$'}NETIF" 2>/dev/null || true
  sysctl -w "net.ipv6.conf.${'$'}{NETIF}.disable_ipv6=1" >/dev/null 2>&1 || true
  ip addr add "${'$'}{HOST_IP}/24" dev "${'$'}NETIF"
fi
ip link set "${'$'}NETIF" up
UPLINK=""
for cand in wlan0 wlan1 ccmni4 ccmni3 ccmni2 ccmni1 ccmni0 rmnet_data0 rmnet_data1; do
  if ip route show table "${'$'}cand" 2>/dev/null | grep -q "^default "; then
    UPLINK="${'$'}cand"
    break
  fi
done
sysctl -w net.ipv4.ip_forward=1 >/dev/null 2>&1 || echo 1 > /proc/sys/net/ipv4/ip_forward
ip rule del to "${'$'}NET_CIDR" lookup main pref 100 2>/dev/null || true
ip rule add to "${'$'}NET_CIDR" lookup main pref 100
ip rule del iif "${'$'}NETIF" pref 200 2>/dev/null || true
if [ -n "${'$'}UPLINK" ]; then
  ip rule add iif "${'$'}NETIF" lookup "${'$'}UPLINK" pref 200
fi
iptables -t nat -C POSTROUTING -s "${'$'}NET_CIDR" -j MASQUERADE 2>/dev/null || iptables -t nat -I POSTROUTING -s "${'$'}NET_CIDR" -j MASQUERADE
iptables -C FORWARD -i "${'$'}NETIF" -j ACCEPT 2>/dev/null || iptables -I FORWARD -i "${'$'}NETIF" -j ACCEPT
iptables -C FORWARD -o "${'$'}NETIF" -j ACCEPT 2>/dev/null || iptables -I FORWARD -o "${'$'}NETIF" -j ACCEPT
iptables -C INPUT -i "${'$'}NETIF" -j ACCEPT 2>/dev/null || iptables -I INPUT -i "${'$'}NETIF" -j ACCEPT
$fwdCmds
echo "uplink=${'$'}{UPLINK:-none}"
        """.trimIndent()

        val res = shell.exec(script)
        return if (res.isSuccess) {
            Result.success(res.stdoutText.lines().lastOrNull { it.startsWith("uplink=") } ?: "uplink=none")
        } else {
            Result.failure(IllegalStateException(res.stderrText.ifBlank { res.stdoutText }))
        }
    }

    suspend fun cleanupRules() {
        shell.exec(
            "ip rule del to 172.29.0.0/24 lookup main pref 100 2>/dev/null || true",
            "ip rule del iif mvpu0 pref 200 2>/dev/null || true",
            "iptables -t nat -D PREROUTING -j ARCHNPU_DNAT 2>/dev/null || true",
            "iptables -t nat -F ARCHNPU_DNAT 2>/dev/null || true",
            "iptables -t nat -X ARCHNPU_DNAT 2>/dev/null || true",
            "iptables -D FORWARD -j ARCHNPU_FWD 2>/dev/null || true",
            "iptables -F ARCHNPU_FWD 2>/dev/null || true",
            "iptables -X ARCHNPU_FWD 2>/dev/null || true"
        )
    }

    fun startAutoUplinkObserver(scope: CoroutineScope, onRefresh: suspend () -> Unit) {
        stopAutoUplinkObserver()
        val cm = context.getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager ?: return
        val cb = object : ConnectivityManager.NetworkCallback() {
            private fun trigger() {
                debounceJob?.cancel()
                debounceJob = scope.launch {
                    delay(1200L)
                    onRefresh()
                }
            }

            override fun onAvailable(network: Network) = trigger()
            override fun onLost(network: Network) = trigger()
            override fun onCapabilitiesChanged(network: Network, caps: NetworkCapabilities) = trigger()
        }
        val req = NetworkRequest.Builder()
            .addCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
            .build()
        try {
            cm.registerNetworkCallback(req, cb)
            callback = cb
        } catch (_: Throwable) {
        }
    }

    fun stopAutoUplinkObserver() {
        debounceJob?.cancel()
        debounceJob = null
        val cb = callback ?: return
        callback = null
        val cm = context.getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager ?: return
        try {
            cm.unregisterNetworkCallback(cb)
        } catch (_: Throwable) {
        }
    }

    fun detectLanIpv4(): String? = runCatching {
        val ifaces = NetworkInterface.getNetworkInterfaces()?.toList().orEmpty()
        val preferred = ifaces.filter { !it.isLoopback && it.isUp && it.name.startsWith("wlan") } +
            ifaces.filter { !it.isLoopback && it.isUp && !it.name.startsWith("mvpu") && !it.name.startsWith("tun") }
        for (iface in preferred) {
            for (addr in iface.inetAddresses.toList()) {
                if (addr is Inet4Address && !addr.isLoopbackAddress) {
                    return@runCatching addr.hostAddress
                }
            }
        }
        null
    }.getOrNull()
}
