package com.limelight.tailscale;

import com.limelight.easytier.EasyTierProvider;
import com.limelight.network.NetworkRouter;

import org.junit.Test;

import java.io.IOException;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class TailscaleListenPortReflectionTest {

    private static final class InMemoryStorage implements NetworkRouter.BindingStorage {
        String v2Json = "";

        @Override public String readV2Json() { return v2Json; }
        @Override public void writeV2Json(String json) { v2Json = json; }
        @Override public String readLegacyTailscaleJson() { return ""; }
    }

    public static final class ModernClientStub {
        long lastPort = -1L;
        int calls = 0;

        public void setListenPort(long port) {
            this.lastPort = port;
            this.calls++;
        }
    }

    public static final class LegacyClientStub {
    }

    public static final class FailingClientStub {
        public void setListenPort(long port) throws IOException {
            throw new IOException("port rejected: " + port);
        }
    }

    @Test
    public void invokesSetListenPortLongWhenPresent() throws Exception {
        ModernClientStub stub = new ModernClientStub();
        assertTrue(TailscaleManager.invokeSetListenPortOn(stub, 41643));
        assertEquals(1, stub.calls);
        assertEquals(41643L, stub.lastPort);

        assertTrue(TailscaleManager.invokeSetListenPortOn(stub, 0));
        assertEquals(2, stub.calls);
        assertEquals(0L, stub.lastPort);
    }

    @Test
    public void returnsFalseGracefullyWhenMethodAbsentOrTargetNull() throws Exception {
        assertFalse(TailscaleManager.invokeSetListenPortOn(null, 41643));
        assertFalse(TailscaleManager.invokeSetListenPortOn(new LegacyClientStub(), 41643));
    }

    @Test
    public void unwrapsInvocationTargetExceptionCause() {
        FailingClientStub stub = new FailingClientStub();
        try {
            TailscaleManager.invokeSetListenPortOn(stub, 12345);
            fail("Expected IOException to be unwrapped and rethrown");
        } catch (IOException e) {
            assertEquals("port rejected: 12345", e.getMessage());
        } catch (Exception e) {
            fail("Expected IOException, got " + e.getClass().getName());
        }
    }

    @Test
    public void listenPortRestartDoesNotRestoreStaleOrHijackOtherProvidersLoopbackSlot() {
        assertEquals("", TailscaleManager.resolveRestartTargetIp(null));
        assertEquals("", TailscaleManager.resolveRestartTargetIp(""));
        assertEquals("", TailscaleManager.resolveRestartTargetIp("   "));
        assertEquals("100.64.0.2", TailscaleManager.resolveRestartTargetIp(" 100.64.0.2 "));

        NetworkRouter router = new NetworkRouter(new InMemoryStorage());
        // Empty savedTargetIp must never restore (even if lastActiveTargetIp had a stale value).
        assertFalse(TailscaleManager.shouldRestoreTargetAfterListenPortRestart("", router));
        assertFalse(TailscaleManager.shouldRestoreTargetAfterListenPortRestart(null, router));

        // When no provider owns the loopback slot, restoring Tailscale's live target is allowed.
        assertTrue(TailscaleManager.shouldRestoreTargetAfterListenPortRestart("100.64.0.2", router));
        assertTrue(TailscaleManager.shouldRestoreTargetAfterListenPortRestart("100.64.0.2", null));

        // When EasyTier actively owns the loopback slot, Tailscale must NOT hijack it.
        router.recordActiveTarget("HOST-ET", EasyTierProvider.PROVIDER_ID, "10.126.126.2");
        assertFalse(TailscaleManager.shouldRestoreTargetAfterListenPortRestart("100.64.0.2", router));

        // When EasyTier releases the slot and Tailscale owns it, restoring is allowed.
        router.clearActiveTargetForProvider(EasyTierProvider.PROVIDER_ID);
        router.recordActiveTarget("HOST-TS", TailscaleProvider.PROVIDER_ID, "100.64.0.2");
        assertTrue(TailscaleManager.shouldRestoreTargetAfterListenPortRestart("100.64.0.2", router));
    }
}
