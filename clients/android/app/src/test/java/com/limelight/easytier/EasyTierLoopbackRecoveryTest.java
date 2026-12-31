package com.limelight.easytier;

import com.limelight.network.NetworkRouter;

import org.junit.Test;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

public class EasyTierLoopbackRecoveryTest {

    private static final class InMemoryBindingStorage implements NetworkRouter.BindingStorage {
        String v2Json = "";

        @Override public String readV2Json() { return v2Json; }
        @Override public void writeV2Json(String json) { v2Json = json; }
        @Override public String readLegacyTailscaleJson() { return ""; }
    }

    private static final class InMemoryConfigStore implements EasyTierManager.ConfigStore {
        final Map<String, Object> map = new HashMap<>();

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
    }

    private static final class RecoveryBackend implements EasyTierManager.NativeBackend {
        final List<String> events = Collections.synchronizedList(new ArrayList<>());
        final AtomicInteger rebindCalls = new AtomicInteger(0);
        final AtomicInteger selectCalls = new AtomicInteger(0);
        final AtomicBoolean proxying = new AtomicBoolean(false);
        volatile String rebindResult = null;
        volatile String selectResult = null;
        volatile boolean selectActivatesProxy = true;
        volatile boolean rebindActivatesProxy = true;
        volatile Runnable onRebind = null;
        String currentStateJson = "{\"phase\":\"stopped\",\"signalingConnected\":false,\"ip\":\"\",\"peers\":[]}";

        @Override public boolean isAvailable() { return true; }
        @Override public String getLoadError() { return ""; }
        @Override public long create(String stateDir, EasyTierNative.StateListener listener) { return 9L; }
        @Override public String start(long handle, String configJson) {
            currentStateJson = "{"
                    + "\"phase\":\"running\",\"signalingConnected\":true,\"ip\":\"10.126.126.2\","
                    + "\"peers\":[{\"id\":\"p1\",\"hostname\":\"FUXI-sl-server\",\"ip\":\"10.126.126.1\","
                    + "\"online\":true,\"isSideLantern\":true,\"basePort\":47989,\"hasDiscoveredBasePort\":true,"
                    + "\"uniqueId\":\"HOST-FUXI\",\"connectionMode\":\"relay\",\"rttMs\":31}]}";
            return null;
        }
        @Override public void stop(long handle) {
            proxying.set(false);
            currentStateJson = "{\"phase\":\"stopped\",\"signalingConnected\":false,\"ip\":\"\",\"peers\":[]}";
        }
        @Override public void destroy(long handle) { proxying.set(false); }
        @Override public String stateJson(long handle) { return currentStateJson; }
        @Override public void refreshPeers(long handle) {}
        @Override public void warmupPeers(long handle, String ipsJson) {}
        @Override public String waitForDirect(long handle, String targetIp, int timeoutMs) { return "direct"; }
        @Override public boolean probeHost(long handle, String targetIp, int basePort, int timeoutMs) { return true; }
        @Override public String selectTarget(long handle, String targetIp, int basePort) {
            selectCalls.incrementAndGet();
            events.add("select:" + targetIp + ":" + basePort);
            if (selectResult == null && selectActivatesProxy) {
                proxying.set(true);
            }
            return selectResult;
        }
        @Override public String rebindLoopback(long handle, String targetIp, int basePort) {
            rebindCalls.incrementAndGet();
            events.add("rebind:" + targetIp + ":" + basePort);
            Runnable hook = onRebind;
            if (hook != null) {
                hook.run();
            }
            if (rebindResult == null && rebindActivatesProxy) {
                proxying.set(true);
            }
            return rebindResult;
        }
        @Override public void clearTarget(long handle) {
            proxying.set(false);
            events.add("clear");
        }
        @Override public boolean isProxyingLoopback(long handle) { return proxying.get(); }
    }

    private static EasyTierManager createRunningManager(RecoveryBackend backend) {
        NetworkRouter router = new NetworkRouter(new InMemoryBindingStorage());
        InMemoryConfigStore store = new InMemoryConfigStore();
        EasyTierManager mgr = new EasyTierManager(store, backend, router, "/tmp/et", "pixel-sl-android", Runnable::run);
        mgr.setCustomPeers(Collections.singletonList("tcp://node.example.com:11010"));
        assertTrue(mgr.setEnabled(true));
        assertTrue(mgr.selectTarget("10.126.126.1", 48000));
        backend.events.clear();
        backend.selectCalls.set(0);
        backend.rebindCalls.set(0);
        return mgr;
    }

    @Test
    public void rebindLoopbackWithFallbackCatchesUnsatisfiedLinkErrorAndUsesClearSelect() {
        List<String> opsLog = new ArrayList<>();
        EasyTierManager.RebindPrimitives legacyOps = new EasyTierManager.RebindPrimitives() {
            @Override public String rebind(long handle) {
                opsLog.add("rebind:" + handle);
                throw new UnsatisfiedLinkError("No implementation found for nativeRebindLoopback");
            }
            @Override public void clear(long handle) {
                opsLog.add("clear:" + handle);
            }
            @Override public String select(long handle, String targetIp, int basePort) {
                opsLog.add("select:" + handle + ":" + targetIp + ":" + basePort);
                return null;
            }
        };

        assertNull(EasyTierManager.rebindLoopbackWithFallback(legacyOps, 42L, "10.126.126.1", 48000));
        assertEquals(Arrays.asList("rebind:42", "clear:42", "select:42:10.126.126.1:48000"), opsLog);

        opsLog.clear();
        assertNull(EasyTierManager.rebindLoopbackWithFallback(legacyOps, 42L, "10.126.126.1", 0));
        assertEquals(Arrays.asList("rebind:42", "clear:42", "select:42:10.126.126.1:47989"), opsLog);

        opsLog.clear();
        assertNull(EasyTierManager.rebindLoopbackWithFallback(legacyOps, 42L, "", 48000));
        assertEquals(Arrays.asList("rebind:42", "clear:42"), opsLog);
    }

    @Test
    public void rebindLoopbackFallsBackToSelectWhenNullLeavesProxyInactive() {
        RecoveryBackend backend = new RecoveryBackend();
        EasyTierManager mgr = createRunningManager(backend);

        // Simulate Rust returning Ok(false) -> NULL while proxy is actually unbound.
        backend.proxying.set(false);
        backend.rebindActivatesProxy = false;
        backend.selectActivatesProxy = true;
        assertTrue(mgr.rebindLoopback(true));
        assertEquals(Arrays.asList("rebind:10.126.126.1:48000", "select:10.126.126.1:48000"), backend.events);
        assertTrue(backend.proxying.get());

        // If fallback selectTarget also returns an error, rebindLoopback must return false.
        backend.events.clear();
        backend.proxying.set(false);
        backend.selectResult = "bind EADDRINUSE";
        assertFalse(mgr.rebindLoopback(true));
        assertEquals(Arrays.asList("rebind:10.126.126.1:48000", "select:10.126.126.1:48000"), backend.events);
        assertFalse(backend.proxying.get());

        // If fallback selectTarget returns null but proxy is still inactive, must return false.
        backend.events.clear();
        backend.selectResult = null;
        backend.selectActivatesProxy = false;
        assertFalse(mgr.rebindLoopback(true));
        assertEquals(Arrays.asList("rebind:10.126.126.1:48000", "select:10.126.126.1:48000"), backend.events);
        assertFalse(backend.proxying.get());
    }

    @Test
    public void rebindLoopbackCooldownIsSerializedAndForceBypassesCooldown() throws Exception {
        RecoveryBackend backend = new RecoveryBackend();
        EasyTierManager mgr = createRunningManager(backend);
        backend.onRebind = () -> {
            try {
                Thread.sleep(60L);
            } catch (InterruptedException ignored) {
                Thread.currentThread().interrupt();
            }
        };

        int threads = 6;
        ExecutorService pool = Executors.newFixedThreadPool(threads);
        CountDownLatch ready = new CountDownLatch(threads);
        CountDownLatch start = new CountDownLatch(1);
        List<Future<Boolean>> futures = new ArrayList<>();
        for (int i = 0; i < threads; i++) {
            futures.add(pool.submit(() -> {
                ready.countDown();
                start.await();
                return mgr.rebindLoopback(false);
            }));
        }
        assertTrue(ready.await(2, TimeUnit.SECONDS));
        start.countDown();

        int succeeded = 0;
        for (Future<Boolean> f : futures) {
            if (f.get(5, TimeUnit.SECONDS)) {
                succeeded++;
            }
        }
        pool.shutdownNow();

        assertEquals(1, succeeded);
        assertEquals(1, backend.rebindCalls.get());

        // Immediate non-forced call is still throttled.
        assertFalse(mgr.rebindLoopback(false));
        assertEquals(1, backend.rebindCalls.get());

        // Forced call bypasses the cooldown.
        assertTrue(mgr.rebindLoopback(true));
        assertEquals(2, backend.rebindCalls.get());
    }
}
