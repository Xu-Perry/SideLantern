package com.limelight.utils;

import com.limelight.easytier.EasyTierState;
import com.limelight.tailscale.TailscaleState;

import org.junit.Test;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

public class DiagnosticsLogMeshSummaryTest {

    @Test
    public void tailscaleSummaryIncludesListenPortsAndPerPeerRoutingDetailsWithoutSecrets() {
        TailscaleState.Peer offlinePeer = new TailscaleState.Peer(
                "ts-offline-id",
                "offline-node",
                "offline-node.tailnet.ts.net",
                "100.64.0.7",
                "android",
                false,
                false,
                TailscaleState.MODE_IDLE,
                "",
                47989,
                false,
                "ts-unique-offline");
        TailscaleState.Peer directPeer = new TailscaleState.Peer(
                "ts-direct-id",
                "desktop-sl-server",
                "desktop-sl-server.tailnet.ts.net",
                "100.64.0.5",
                "linux",
                true,
                true,
                TailscaleState.MODE_DIRECT,
                "",
                47990,
                true,
                "ts-unique-direct");
        TailscaleState.Peer relayPeer = new TailscaleState.Peer(
                "ts-relay-id",
                "laptop",
                "laptop.tailnet.ts.net",
                "100.64.0.6",
                "macOS",
                true,
                false,
                TailscaleState.MODE_RELAY,
                "sin",
                47989,
                false,
                "ts-unique-relay");

        TailscaleState state = new TailscaleState(
                TailscaleState.PHASE_RUNNING,
                "100.64.0.12",
                "pixel-sl-android.tailnet.ts.net",
                "pixel-sl-android",
                "https://login.tailscale.com/a/tsAuthKeySecretXYZ",
                "100.64.0.5",
                47990,
                TailscaleState.MODE_RELAY,
                "sin",
                "networkSecret=tsErrorSecret999\r\nsl-et://v1/tsInviteTokenABC Authorization: Bearer tsBearerToken123",
                Arrays.asList(offlinePeer, directPeer, relayPeer),
                41643,
                0,
                true);

        String raw = DiagnosticsLogExporter.formatNetworkMeshSummary(
                true,
                "tailscale",
                true,
                true,
                state,
                false,
                false,
                null,
                null);
        String output = DiagnosticsLogExporter.redactLogText(raw);

        assertTrue(output.contains("=== Network / Mesh Summary ==="));
        assertTrue(output.contains("NetworkRouter: activeProviderId=tailscale"));
        assertTrue(output.contains("Tailscale: enabled=true, phase=running, ip=100.64.0.12, "
                + "connectionMode=relay, relay=sin, peers=3 (online=2), "
                + "customListenPort=41643, listenPort=0, listenPortFallback=true"));
        assertTrue(output.contains("EasyTier: not initialized"));
        assertTrue(output.contains("Tailscale Peers: total=3, online=2, shown=3, max=32, onlineFirst=true"));

        assertTrue(output.contains("Tailscale Peer[1]: hostname=desktop-sl-server, "
                + "dnsName=desktop-sl-server.tailnet.ts.net, ip=100.64.0.5, online=true, "
                + "basePort=47990, discoveredBasePort=true, connectionMode=direct, "
                + "direct=true, relay=false, relayRegion=none, sideLantern=true, os=linux"));
        assertTrue(output.contains("Tailscale Peer[2]: hostname=laptop, "
                + "dnsName=laptop.tailnet.ts.net, ip=100.64.0.6, online=true, "
                + "basePort=47989, discoveredBasePort=false, connectionMode=relay, "
                + "direct=false, relay=true, relayRegion=sin, sideLantern=false, os=macOS"));
        assertTrue(output.contains("Tailscale Peer[3]: hostname=offline-node, "
                + "dnsName=offline-node.tailnet.ts.net, ip=100.64.0.7, online=false"));

        int directIdx = output.indexOf("Tailscale Peer[1]: hostname=desktop-sl-server");
        int relayIdx = output.indexOf("Tailscale Peer[2]: hostname=laptop");
        int offlineIdx = output.indexOf("Tailscale Peer[3]: hostname=offline-node");
        assertTrue("Online peers must be ordered before offline peers",
                directIdx >= 0 && relayIdx > directIdx && offlineIdx > relayIdx);

        assertTrue(output.contains("error=networkSecret=[REDACTED]"));
        assertTrue(output.contains("sl-et://v1/[REDACTED]"));
        assertTrue(output.contains("Authorization: Bearer [REDACTED]"));
        assertFalse("Error line breaks must be flattened",
                output.contains("\nAuthorization: Bearer"));

        String[] forbiddenSecrets = new String[]{
                "tsErrorSecret999",
                "tsInviteTokenABC",
                "tsBearerToken123",
                "tsAuthKeySecretXYZ",
                "ts-direct-id",
                "ts-unique-direct",
                "ts-relay-id",
                "ts-unique-relay"
        };
        for (String secret : forbiddenSecrets) {
            assertFalse("Diagnostics summary must not leak: " + secret, output.contains(secret));
        }
        assertEquals(output, DiagnosticsLogExporter.redactLogText(output));
    }

    @Test
    public void easyTierSummaryIncludesListenPortsAndPerPeerRoutingDetailsWithoutSecrets() {
        EasyTierState.Peer offlinePeer = new EasyTierState.Peer(
                "et-offline-id",
                "",
                "10.126.126.9",
                "",
                false,
                false,
                47989,
                false,
                "et-unique-offline",
                EasyTierState.MODE_IDLE,
                "",
                "",
                0);
        EasyTierState.Peer directPeer = new EasyTierState.Peer(
                "et-direct-id",
                "desktop-sl-desktop",
                "10.126.126.1",
                "windows",
                true,
                true,
                47990,
                true,
                "et-unique-direct",
                EasyTierState.MODE_DIRECT,
                "ipv4",
                "",
                12);
        EasyTierState.Peer relayPeer = new EasyTierState.Peer(
                "et-relay-id",
                "relay-peer",
                "10.126.126.2",
                "macOS",
                true,
                false,
                47989,
                false,
                "et-unique-relay",
                EasyTierState.MODE_RELAY,
                "ipv6",
                "hk-relay",
                55);

        EasyTierState state = new EasyTierState(
                EasyTierState.Phase.RUNNING,
                true,
                "10.126.126.20",
                EasyTierState.DEFAULT_CIDR,
                "pixel-sl-android",
                EasyTierState.MODE_DIRECT,
                "ipv4",
                "",
                "10.126.126.1",
                47990,
                "networkSecret=etErrorSecret777 sl-et://v1/etInviteTokenABC Authorization: Bearer etBearerToken123",
                Arrays.asList(offlinePeer, directPeer, relayPeer),
                12345,
                11013,
                true);
        List<String> customNodes = Arrays.asList(
                "tcp://user:secretPass@node.example.com:11010/path?networkSecret=leakSecret",
                "udp://[240e:1234::1]:11010",
                "");

        String raw = DiagnosticsLogExporter.formatNetworkMeshSummary(
                true,
                "easytier",
                false,
                false,
                null,
                true,
                true,
                state,
                customNodes);
        String output = DiagnosticsLogExporter.redactLogText(raw);

        assertTrue(output.contains("NetworkRouter: activeProviderId=easytier"));
        assertTrue(output.contains("Tailscale: not initialized"));
        assertTrue(output.contains("EasyTier: enabled=true, phase=running, signalingConnected=true, "
                + "ip=10.126.126.20, connectionMode=direct, peers=3 (online=2), "
                + "nodes=node.example.com:11010, [240e:1234::1]:11010, "
                + "customListenPort=12345, listenPort=11013, listenPortFallback=true"));
        assertTrue(output.contains("EasyTier Peers: total=3, online=2, shown=3, max=32, onlineFirst=true"));

        assertTrue(output.contains("EasyTier Peer[1]: hostname=desktop-sl-desktop, "
                + "ip=10.126.126.1, online=true, basePort=47990, discoveredBasePort=true, "
                + "connectionMode=direct, direct=true, relay=false, directIpFamily=ipv4, "
                + "relayRegion=none, rttMs=12, sideLantern=true, os=windows"));
        assertTrue(output.contains("EasyTier Peer[2]: hostname=relay-peer, "
                + "ip=10.126.126.2, online=true, basePort=47989, discoveredBasePort=false, "
                + "connectionMode=relay, direct=false, relay=true, directIpFamily=ipv6, "
                + "relayRegion=hk-relay, rttMs=55, sideLantern=false, os=macOS"));
        assertTrue(output.contains("EasyTier Peer[3]: hostname=10.126.126.9, "
                + "ip=10.126.126.9, online=false"));
        assertTrue(output.contains("directIpFamily=none, relayRegion=none, rttMs=0, sideLantern=false, os=unknown"));

        int directIdx = output.indexOf("EasyTier Peer[1]: hostname=desktop-sl-desktop");
        int relayIdx = output.indexOf("EasyTier Peer[2]: hostname=relay-peer");
        int offlineIdx = output.indexOf("EasyTier Peer[3]: hostname=10.126.126.9");
        assertTrue("Online peers must be ordered before offline peers",
                directIdx >= 0 && relayIdx > directIdx && offlineIdx > relayIdx);

        String[] forbiddenSecrets = new String[]{
                "etErrorSecret777",
                "etInviteTokenABC",
                "etBearerToken123",
                "secretPass",
                "leakSecret",
                "et-direct-id",
                "et-unique-direct",
                "et-relay-id",
                "et-unique-relay"
        };
        for (String secret : forbiddenSecrets) {
            assertFalse("Diagnostics summary must not leak: " + secret, output.contains(secret));
        }
        assertTrue(output.contains("networkSecret=[REDACTED]"));
        assertTrue(output.contains("sl-et://v1/[REDACTED]"));
        assertTrue(output.contains("Authorization: Bearer [REDACTED]"));
        assertEquals(output, DiagnosticsLogExporter.redactLogText(output));
    }

    @Test
    public void peerLinesAreBoundedTo32WithOnlinePeersFirst() {
        int totalPerProvider = 40;
        int onlinePerProvider = 20;
        List<TailscaleState.Peer> tailscalePeers = new ArrayList<>();
        List<EasyTierState.Peer> easyTierPeers = new ArrayList<>();
        for (int i = 0; i < totalPerProvider - onlinePerProvider; i++) {
            tailscalePeers.add(new TailscaleState.Peer(
                    "ts-off-" + i,
                    "ts-offline-" + i,
                    "",
                    "100.64.1." + i,
                    "linux",
                    false,
                    false,
                    TailscaleState.MODE_IDLE,
                    "",
                    47989,
                    false,
                    ""));
            easyTierPeers.add(new EasyTierState.Peer(
                    "et-off-" + i,
                    "et-offline-" + i,
                    "10.126.1." + i,
                    "linux",
                    false,
                    false,
                    47989,
                    false,
                    "",
                    EasyTierState.MODE_IDLE,
                    "",
                    "",
                    0));
        }
        for (int i = 0; i < onlinePerProvider; i++) {
            tailscalePeers.add(new TailscaleState.Peer(
                    "ts-on-" + i,
                    "ts-online-" + i,
                    "",
                    "100.64.2." + i,
                    "linux",
                    true,
                    i == 0,
                    TailscaleState.MODE_DIRECT,
                    "",
                    47989,
                    false,
                    ""));
            easyTierPeers.add(new EasyTierState.Peer(
                    "et-on-" + i,
                    "et-online-" + i,
                    "10.126.2." + i,
                    "windows",
                    true,
                    i == 0,
                    47989,
                    false,
                    "",
                    EasyTierState.MODE_DIRECT,
                    "ipv4",
                    "",
                    5));
        }

        TailscaleState tailscaleState = new TailscaleState(
                TailscaleState.PHASE_RUNNING,
                "100.64.0.12",
                "",
                "pixel-sl-android",
                "",
                "",
                47989,
                "",
                "",
                "",
                tailscalePeers,
                0,
                41643,
                false);
        EasyTierState easyTierState = new EasyTierState(
                EasyTierState.Phase.RUNNING,
                true,
                "10.126.126.20",
                EasyTierState.DEFAULT_CIDR,
                "pixel-sl-android",
                EasyTierState.MODE_DIRECT,
                "ipv4",
                "",
                "",
                0,
                "",
                easyTierPeers,
                0,
                11013,
                false);

        String output = DiagnosticsLogExporter.redactLogText(DiagnosticsLogExporter.formatNetworkMeshSummary(
                true,
                "tailscale",
                true,
                true,
                tailscaleState,
                true,
                true,
                easyTierState,
                Collections.emptyList()));

        assertTrue(output.contains("Tailscale: enabled=true, phase=running, ip=100.64.0.12, "
                + "connectionMode=idle, relay=none, peers=40 (online=20), "
                + "customListenPort=0, listenPort=41643, listenPortFallback=false"));
        assertTrue(output.contains("Tailscale Peers: total=40, online=20, shown=32, max=32, "
                + "onlineFirst=true, truncated=true"));
        assertEquals(32, countOccurrences(output, "Tailscale Peer["));
        assertTrue(output.contains("Tailscale Peer[1]: hostname=ts-online-0"));
        assertTrue(output.contains("Tailscale Peer[20]: hostname=ts-online-19"));
        assertTrue(output.contains("Tailscale Peer[21]: hostname=ts-offline-0"));
        assertTrue(output.contains("Tailscale Peer[32]: hostname=ts-offline-11"));
        assertFalse(output.contains("ts-offline-12"));
        assertFalse(output.contains("ts-offline-19"));

        assertTrue(output.contains("EasyTier: enabled=true, phase=running, signalingConnected=true, "
                + "ip=10.126.126.20, connectionMode=direct, peers=40 (online=20), nodes=none, "
                + "customListenPort=0, listenPort=11013, listenPortFallback=false"));
        assertTrue(output.contains("EasyTier Peers: total=40, online=20, shown=32, max=32, "
                + "onlineFirst=true, truncated=true"));
        assertEquals(32, countOccurrences(output, "EasyTier Peer["));
        assertTrue(output.contains("EasyTier Peer[1]: hostname=et-online-0"));
        assertTrue(output.contains("EasyTier Peer[20]: hostname=et-online-19"));
        assertTrue(output.contains("EasyTier Peer[21]: hostname=et-offline-0"));
        assertTrue(output.contains("EasyTier Peer[32]: hostname=et-offline-11"));
        assertFalse(output.contains("et-offline-12"));
        assertFalse(output.contains("et-offline-19"));
    }

    @Test
    public void meshSummaryHandlesUninitializedManagersEmptyStatesAndFallbackPlaceholders() {
        String uninitialized = DiagnosticsLogExporter.formatNetworkMeshSummary(
                false,
                null,
                false,
                false,
                null,
                false,
                false,
                null,
                null);
        assertEquals("=== Network / Mesh Summary ===\n"
                + "NetworkRouter: not initialized\n"
                + "Tailscale: not initialized\n"
                + "EasyTier: not initialized\n"
                + "\n", uninitialized);

        TailscaleState emptyTailscaleState = new TailscaleState(
                TailscaleState.PHASE_STOPPED,
                "",
                "",
                "",
                "",
                "",
                TailscaleState.DEFAULT_BASE_PORT,
                "",
                "",
                "",
                Collections.singletonList(new TailscaleState.Peer(
                        "", "", "", "", "", false, false)),
                0,
                0,
                false);
        EasyTierState emptyEasyTierState = new EasyTierState(
                EasyTierState.Phase.STOPPED,
                false,
                "",
                "",
                "",
                EasyTierState.MODE_IDLE,
                "",
                "",
                "",
                0,
                "",
                Collections.singletonList(new EasyTierState.Peer(
                        "", "", "", "", false, false, 0, false, "", "", "", "", 0)),
                0,
                0,
                false);

        String initializedWithEmptyPeers = DiagnosticsLogExporter.formatNetworkMeshSummary(
                true,
                "   ",
                true,
                false,
                emptyTailscaleState,
                true,
                false,
                emptyEasyTierState,
                null);
        assertTrue(initializedWithEmptyPeers.contains("NetworkRouter: activeProviderId=none"));
        assertTrue(initializedWithEmptyPeers.contains("Tailscale: enabled=false, phase=stopped, "
                + "ip=none, connectionMode=idle, relay=none, peers=1 (online=0), "
                + "customListenPort=0, listenPort=0, listenPortFallback=false"));
        assertTrue(initializedWithEmptyPeers.contains("Tailscale Peer[1]: hostname=unknown, "
                + "dnsName=none, ip=none, online=false, basePort=47989, discoveredBasePort=false, "
                + "connectionMode=idle, direct=false, relay=false, relayRegion=none, "
                + "sideLantern=false, os=unknown"));
        assertTrue(initializedWithEmptyPeers.contains("EasyTier: enabled=false, phase=stopped, "
                + "signalingConnected=false, ip=none, connectionMode=idle, peers=1 (online=0), "
                + "nodes=none, customListenPort=0, listenPort=0, listenPortFallback=false"));
        assertTrue(initializedWithEmptyPeers.contains("EasyTier Peer[1]: hostname=unknown, "
                + "ip=none, online=false, basePort=47989, discoveredBasePort=false, "
                + "connectionMode=idle, direct=false, relay=false, directIpFamily=none, "
                + "relayRegion=none, rttMs=0, sideLantern=false, os=unknown"));

        String nullStates = DiagnosticsLogExporter.formatNetworkMeshSummary(
                true,
                "none",
                true,
                false,
                null,
                true,
                false,
                null,
                null);
        assertTrue(nullStates.contains("Tailscale: enabled=false, phase=unknown, ip=none, "
                + "connectionMode=idle, relay=none, peers=0 (online=0), "
                + "customListenPort=0, listenPort=0, listenPortFallback=false"));
        assertTrue(nullStates.contains("Tailscale Peers: total=0, online=0, shown=0, max=32, onlineFirst=true"));
        assertTrue(nullStates.contains("EasyTier: enabled=false, phase=unknown, signalingConnected=false, "
                + "ip=none, connectionMode=idle, peers=0 (online=0), nodes=none, "
                + "customListenPort=0, listenPort=0, listenPortFallback=false"));
        assertTrue(nullStates.contains("EasyTier Peers: total=0, online=0, shown=0, max=32, onlineFirst=true"));
    }

    private static int countOccurrences(String haystack, String needle) {
        int count = 0;
        int index = 0;
        while ((index = haystack.indexOf(needle, index)) >= 0) {
            count++;
            index += needle.length();
        }
        return count;
    }
}
