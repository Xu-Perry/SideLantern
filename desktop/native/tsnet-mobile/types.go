package tsnetmobile

import (
	"encoding/json"
	"fmt"
	"net"
	"net/netip"
	"net/url"
	"sort"
	"strings"
)

// DefaultBasePort is the standard GameStream HTTP base port.
const (
	DefaultBasePort = 47989
	MinBasePort     = 1029
	MaxBasePort     = 65514
	// DiscoveryPort is the Tailnet-only TCP port serving a SideLantern host's active basePort.
	DiscoveryPort = 47980
)

// DefaultListenPort is the unified non-official WireGuard UDP listen port for mobile clients
// (avoiding official Tailscale's 41641 and desktop's 41642).
const (
	DefaultListenPort   = 41643
	MinCustomListenPort = 1024
	MaxCustomListenPort = 65535
)

// ValidateListenPort validates an optional custom WireGuard UDP listen port.
// Passing 0 resolves to DefaultListenPort (41643); custom ports must be in [1024, 65535].
func ValidateListenPort(port int) (int, error) {
	if port == 0 {
		return DefaultListenPort, nil
	}
	if port < MinCustomListenPort || port > MaxCustomListenPort {
		return 0, fmt.Errorf("listenPort %d out of valid range [%d, %d]", port, MinCustomListenPort, MaxCustomListenPort)
	}
	return port, nil
}

// resolveListenPort probes UDP4 availability for the requested port (or DefaultListenPort when 0).
// Returns (port, false) when available, or (0, true) to fall back to an OS ephemeral port.
func resolveListenPort(requested int) (int, bool) {
	return resolveListenPortWithProbe(requested, probeUDPPortAvailable)
}

func resolveListenPortWithProbe(requested int, available func(int) bool) (int, bool) {
	target := requested
	if target == 0 {
		target = DefaultListenPort
	}
	if available == nil || !available(target) {
		return 0, true
	}
	return target, false
}

func probeUDPPortAvailable(port int) bool {
	conn, err := net.ListenPacket("udp4", fmt.Sprintf(":%d", port))
	if err != nil {
		return false
	}
	_ = conn.Close()
	return true
}

// EventListener receives JSON-encoded state snapshots whenever Tailscale or forwarder state changes.
type EventListener interface {
	OnStateChanged(stateJSON string)
}

// Peer describes a single peer in the user's Tailnet.
type Peer struct {
	ID             string `json:"id"`
	Hostname       string `json:"hostname"`
	DNSName        string `json:"dnsName"`
	IP             string `json:"ip"`
	OS             string `json:"os"`
	Online         bool   `json:"online"`
	IsSideLantern  bool   `json:"isSideLantern"`
	BasePort       int    `json:"basePort,omitempty"`
	ConnectionMode string `json:"connectionMode"`
	DirectIPFamily string `json:"directIpFamily,omitempty"`
	Relay          string `json:"relay"`
}

// State is the JSON-serialized snapshot delivered to mobile clients.
type State struct {
	Phase              string `json:"phase"`
	IP                 string `json:"ip"`
	DNSName            string `json:"dnsName"`
	Hostname           string `json:"hostname"`
	AuthURL            string `json:"authUrl"`
	TargetIP           string `json:"targetIp"`
	TargetBasePort     int    `json:"targetBasePort"`
	ConnectionMode     string `json:"connectionMode"`
	DirectIPFamily     string `json:"directIpFamily,omitempty"`
	Relay              string `json:"relay"`
	Error              string `json:"error"`
	ListenPort         int    `json:"listenPort"`
	ListenPortFallback bool   `json:"listenPortFallback"`
	Peers              []Peer `json:"peers"`
}

// MarshalJSONString serializes State into a compact JSON string with a non-null peers array.
func (s State) MarshalJSONString() string {
	copyState := s
	if copyState.Peers == nil {
		copyState.Peers = []Peer{}
	}
	b, err := json.Marshal(copyState)
	if err != nil {
		return `{"phase":"error","error":"marshal state failed","peers":[]}`
	}
	return string(b)
}

// PortSpec lists the 6 GameStream TCP and UDP ports derived from basePort.
type PortSpec struct {
	TCP []int
	UDP []int
}

// AllowedPorts computes the 6 GameStream ports for basePort.
func AllowedPorts(basePort int) (PortSpec, error) {
	if basePort < MinBasePort || basePort > MaxBasePort {
		return PortSpec{}, fmt.Errorf("basePort %d out of valid range [%d, %d]", basePort, MinBasePort, MaxBasePort)
	}
	return PortSpec{
		TCP: []int{basePort - 5, basePort, basePort + 21},
		UDP: []int{basePort + 9, basePort + 10, basePort + 11},
	}, nil
}

// IsSideLanternHostname reports whether hostname follows SideLantern's `*-sl-server` naming convention.
func IsSideLanternHostname(hostname string) bool {
	return strings.HasSuffix(strings.ToLower(strings.TrimSpace(hostname)), "-sl-server")
}

// ValidateAuthURL validates that raw is an HTTPS URL hosted on tailscale.com or a subdomain.
func ValidateAuthURL(raw string) string {
	trimmed := strings.TrimSpace(raw)
	if trimmed == "" {
		return ""
	}
	u, err := url.Parse(trimmed)
	if err != nil || !strings.EqualFold(u.Scheme, "https") {
		return ""
	}
	host := strings.ToLower(strings.TrimSuffix(u.Hostname(), "."))
	if host != "tailscale.com" && !strings.HasSuffix(host, ".tailscale.com") {
		return ""
	}
	return u.String()
}

// SortPeers orders SideLantern hosts first, then online peers, then lexicographically by hostname.
func SortPeers(peers []Peer) {
	sort.Slice(peers, func(i, j int) bool {
		if peers[i].IsSideLantern != peers[j].IsSideLantern {
			return peers[i].IsSideLantern
		}
		if peers[i].Online != peers[j].Online {
			return peers[i].Online
		}
		hi := strings.ToLower(peers[i].Hostname)
		hj := strings.ToLower(peers[j].Hostname)
		if hi != hj {
			return hi < hj
		}
		return peers[i].ID < peers[j].ID
	})
}

// SanitizeHostname normalizes a device name into a valid RFC-1123 Tailscale machine label.
func SanitizeHostname(raw string) string {
	lower := strings.ToLower(strings.TrimSpace(raw))
	var b strings.Builder
	lastHyphen := false
	for _, r := range lower {
		isAlnum := (r >= 'a' && r <= 'z') || (r >= '0' && r <= '9')
		if isAlnum {
			b.WriteRune(r)
			lastHyphen = false
		} else if !lastHyphen && b.Len() > 0 {
			b.WriteByte('-')
			lastHyphen = true
		}
		if b.Len() >= 63 {
			break
		}
	}
	cleaned := strings.Trim(b.String(), "-")
	if cleaned == "" {
		return "sidelantern-mobile"
	}
	return cleaned
}

// DirectAddrIPFamily reports the IP address family ("ipv4" or "ipv6") of a Tailscale peer's
// direct endpoint address (host:port), unmapping IPv4-mapped IPv6 addresses to "ipv4".
// Returns "" when curAddr is empty or cannot be parsed as an IP:port.
func DirectAddrIPFamily(curAddr string) string {
	ap, err := netip.ParseAddrPort(strings.TrimSpace(curAddr))
	if err != nil {
		return ""
	}
	addr := ap.Addr().Unmap()
	if addr.Is4() {
		return "ipv4"
	}
	if addr.Is6() {
		return "ipv6"
	}
	return ""
}
