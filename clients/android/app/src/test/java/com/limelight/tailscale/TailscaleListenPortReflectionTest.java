package com.limelight.tailscale;

import org.junit.Test;

import java.io.IOException;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class TailscaleListenPortReflectionTest {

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
}
