package com.limelight.easytier;

import com.limelight.network.NetworkRouter;

import org.json.JSONObject;
import org.junit.Test;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class EasyTierListenPortTest {

    private static final class InMemoryBindingStorage implements NetworkRouter.BindingStorage {
        String v2Json = "";

        @Override public String readV2Json() { return v2Json; }
        @Override public void writeV2Json(String json) { v2Json = json; }
        @Override public String readLegacyTailscaleJson() { return ""; }
    }

    private static final class InMemoryConfigStore implements EasyTierManager.ConfigStore {
        final Map<String, Object> map = new HashMap<>();
        int putIntCalls = 0;

        @Override
        public boolean getBoolean(String key, boolean defaultValue) {
            Object v = map.get(key);
            return v instanceof Boolean ? (Boolean) v : defaultValue;
        }

        @Override
        public void putBoolean(String key, boolean value) {
            map.put(key, value);
        }

        @Override
        public String getString(String key, String defaultValue) {
            Object v = map.get(key);
            return v instanceof String ? (String) v : defaultValue;
        }

        @Override
        public void putString(String key, String value) {
            map.put(key, value);
        }

        @Override
        public int getInt(String key, int defaultValue) {
            Object v = map.get(key);
            return v instanceof Integer ? (Integer) v : defaultValue;
        }

        @Override
        public void putInt(String key, int value) {
            putIntCalls++;
            map.put(key, value);
        }
    }

    private static final class RecordingBackend implements EasyTierManager.NativeBackend {
        final List<String> startConfigs = new ArrayList<>();
        final List<String> events = new ArrayList<>();
        String currentStateJson = "{\"phase\":\"stopped\",\"signalingConnected\":false,\"ip\":\"\",\"peers\":[]}";

        @Override public boolean isAvailable() { return true; }
        @Override public String getLoadError() { return ""; }
        @Override public long create(String stateDir, EasyTierNative.StateListener listener) { return 7L; }
        @Override public String start(long handle, String configJson) {
            events.add("start");
            startConfigs.add(configJson);
            currentStateJson = "{"
                    + "\"phase\":\"running\",\"signalingConnected\":true,\"ip\":\"10.126.126.5\","
                    + "\"listenPort\":12345,\"listenPortFallback\":false,\"peers\":[]}";
            return null;
        }
        @Override public void stop(long handle) {
            events.add("stop");
            currentStateJson = "{\"phase\":\"stopped\",\"signalingConnected\":false,\"ip\":\"\",\"peers\":[]}";
        }
        @Override public void destroy(long handle) { events.add("destroy"); }
        @Override public String stateJson(long handle) { return currentStateJson; }
        @Override public void refreshPeers(long handle) {}
        @Override public void warmupPeers(long handle, String ipsJson) {}
        @Override public String waitForDirect(long handle, String targetIp, int timeoutMs) { return "direct"; }
        @Override public boolean probeHost(long handle, String targetIp, int basePort, int timeoutMs) { return true; }
        @Override public String selectTarget(long handle, String targetIp, int basePort) { return null; }
        @Override public void clearTarget(long handle) {}
        @Override public boolean isProxyingLoopback(long handle) { return false; }
    }

    @Test
    public void buildStartConfigJsonEmitsListenPortAndNormalizesInvalid() throws Exception {
        JSONObject defaultCfg = new JSONObject(EasyTierManager.buildStartConfigJson(
                "sl-net", "secret", Collections.singletonList("tcp://node.example.com:11010"), "pixel-sl-android"));
        assertEquals(0, defaultCfg.getInt("listenPort"));

        JSONObject customCfg = new JSONObject(EasyTierManager.buildStartConfigJson(
                "sl-net", "secret", Collections.singletonList("tcp://node.example.com:11010"), "pixel-sl-android", 11222));
        assertEquals(11222, customCfg.getInt("listenPort"));

        JSONObject invalidCfg = new JSONObject(EasyTierManager.buildStartConfigJson(
                "sl-net", "secret", Collections.singletonList("tcp://node.example.com:11010"), "pixel-sl-android", 80));
        assertEquals(0, invalidCfg.getInt("listenPort"));
    }

    @Test
    public void setCustomListenPortPersistsValidatesAndRestartsWhenEnabled() throws Exception {
        NetworkRouter router = new NetworkRouter(new InMemoryBindingStorage());
        InMemoryConfigStore store = new InMemoryConfigStore();
        RecordingBackend backend = new RecordingBackend();
        EasyTierManager mgr = new EasyTierManager(store, backend, router, "/tmp/et", "pixel-sl-android", Runnable::run);

        assertEquals(0, mgr.getCustomListenPort());
        assertEquals(0, mgr.getState().customListenPort);

        // Changing port while disabled persists and updates state without starting the engine.
        assertEquals(12345, mgr.setCustomListenPort(12345));
        assertEquals(1, store.putIntCalls);
        assertEquals(12345, mgr.getCustomListenPort());
        assertEquals(12345, mgr.getState().customListenPort);
        assertTrue(backend.events.isEmpty());

        // Setting the same port is a no-op (no redundant storage write or restart).
        assertEquals(12345, mgr.setCustomListenPort(12345));
        assertEquals(1, store.putIntCalls);
        assertTrue(backend.events.isEmpty());

        // Invalid port is rejected and leaves previous value intact.
        try {
            mgr.setCustomListenPort(1023);
            fail("Expected IllegalArgumentException for port < 1024");
        } catch (IllegalArgumentException expected) {
            assertEquals(12345, mgr.getCustomListenPort());
            assertEquals(1, store.putIntCalls);
        }

        // Enable with a node: start config receives custom port 12345.
        mgr.setCustomPeers(Collections.singletonList("tcp://node.example.com:11010"));
        assertTrue(mgr.setEnabled(true));
        assertEquals(1, backend.startConfigs.size());
        assertEquals(12345, new JSONObject(backend.startConfigs.get(0)).getInt("listenPort"));
        assertEquals(12345, mgr.getState().customListenPort);
        assertEquals(12345, mgr.getState().listenPort);
        assertFalse(mgr.getState().listenPortFallback);

        // Same port while enabled does not write or restart.
        backend.events.clear();
        assertEquals(12345, mgr.setCustomListenPort(12345));
        assertEquals(1, store.putIntCalls);
        assertTrue(backend.events.isEmpty());

        // Changing port while enabled emits RECONNECTING before stop/start and restarts with the new port.
        List<String> observed = new ArrayList<>();
        mgr.addListener(st -> observed.add(st.phase.wireValue() + ":" + st.customListenPort));
        backend.events.clear();
        assertEquals(0, mgr.setCustomListenPort(0));
        assertEquals(2, store.putIntCalls);
        assertEquals(Arrays.asList("reconnecting:0", "running:0"), observed);
        assertEquals(Arrays.asList("stop", "start"), backend.events);
        assertEquals(0, new JSONObject(backend.startConfigs.get(1)).getInt("listenPort"));
        assertEquals(0, mgr.getState().customListenPort);
    }
}
