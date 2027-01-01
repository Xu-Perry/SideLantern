package com.limelight.binding.input.driver;

import android.hardware.usb.UsbConstants;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbDeviceConnection;
import android.hardware.usb.UsbEndpoint;
import android.hardware.usb.UsbInterface;
import android.os.SystemClock;

import com.limelight.LimeLog;

import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Shared USB HID gamepad lifecycle base class for non-Xbox controllers
 * (DualSense, DualShock 4, Switch Pro).
 *
 * <p>Claims only the {@link UsbConstants#USB_CLASS_HID} interface carrying both
 * interrupt IN and OUT endpoints so composite audio interfaces are left undisturbed.
 */
public abstract class AbstractHidGamepadController extends AbstractController {
    protected static final int DEFAULT_INPUT_REPORT_SIZE = 64;
    protected static final int INPUT_TRANSFER_TIMEOUT_MS = 3000;
    protected static final int OUTPUT_TRANSFER_TIMEOUT_MS = 100;
    protected static final int INIT_TRANSFER_TIMEOUT_MS = 250;
    protected static final long IO_ERROR_THRESHOLD_MS = 1000;
    protected static final long START_DELAY_MS = 1000;

    protected final UsbDevice device;
    protected final UsbDeviceConnection connection;

    protected final Object outputLock = new Object();
    private final AtomicBoolean stopped = new AtomicBoolean(false);

    protected UsbInterface claimedInterface;
    protected UsbEndpoint inEndpt;
    protected UsbEndpoint outEndpt;

    private Thread inputThread;

    /**
     * Parsed controller state produced by pure static report parsers so input
     * decoding can be unit tested on the JVM without Android hardware.
     */
    public static final class InputState {
        public int buttonFlags;
        public float leftStickX;
        public float leftStickY;
        public float rightStickX;
        public float rightStickY;
        public float leftTrigger;
        public float rightTrigger;

        public void reset() {
            buttonFlags = 0;
            leftStickX = 0.0f;
            leftStickY = 0.0f;
            rightStickX = 0.0f;
            rightStickY = 0.0f;
            leftTrigger = 0.0f;
            rightTrigger = 0.0f;
        }
    }

    /**
     * Holder for a matched HID interface and its interrupt endpoints.
     */
    protected static final class HidInterfaceEndpoints {
        final UsbInterface usbInterface;
        final UsbEndpoint inEndpoint;
        final UsbEndpoint outEndpoint;

        HidInterfaceEndpoints(UsbInterface usbInterface, UsbEndpoint inEndpoint, UsbEndpoint outEndpoint) {
            this.usbInterface = usbInterface;
            this.inEndpoint = inEndpoint;
            this.outEndpoint = outEndpoint;
        }
    }

    protected AbstractHidGamepadController(UsbDevice device,
                                           UsbDeviceConnection connection,
                                           int deviceId,
                                           UsbDriverListener listener) {
        super(deviceId, listener, device.getVendorId(), device.getProductId());
        this.device = device;
        this.connection = connection;
    }

    /**
     * Finds the first {@link UsbConstants#USB_CLASS_HID} interface that exposes
     * both an interrupt IN and an interrupt OUT endpoint.
     */
    protected static HidInterfaceEndpoints findHidInterfaceEndpoints(UsbDevice device) {
        if (device == null) {
            return null;
        }

        for (int i = 0; i < device.getInterfaceCount(); i++) {
            UsbInterface iface = device.getInterface(i);
            if (iface.getInterfaceClass() != UsbConstants.USB_CLASS_HID) {
                continue;
            }

            UsbEndpoint foundIn = null;
            UsbEndpoint foundOut = null;
            for (int j = 0; j < iface.getEndpointCount(); j++) {
                UsbEndpoint endpt = iface.getEndpoint(j);
                if (endpt.getType() != UsbConstants.USB_ENDPOINT_XFER_INT) {
                    continue;
                }
                if (endpt.getDirection() == UsbConstants.USB_DIR_IN && foundIn == null) {
                    foundIn = endpt;
                }
                else if (endpt.getDirection() == UsbConstants.USB_DIR_OUT && foundOut == null) {
                    foundOut = endpt;
                }
            }

            if (foundIn != null && foundOut != null) {
                return new HidInterfaceEndpoints(iface, foundIn, foundOut);
            }
        }

        return null;
    }

    protected static boolean hasHidInterface(UsbDevice device) {
        return findHidInterfaceEndpoints(device) != null;
    }

    protected int getInputReportSize() {
        return DEFAULT_INPUT_REPORT_SIZE;
    }

    protected boolean isStopped() {
        return stopped.get();
    }

    protected void applyInputState(InputState state) {
        this.buttonFlags = state.buttonFlags;
        this.leftStickX = state.leftStickX;
        this.leftStickY = state.leftStickY;
        this.rightStickX = state.rightStickX;
        this.rightStickY = state.rightStickY;
        this.leftTrigger = state.leftTrigger;
        this.rightTrigger = state.rightTrigger;
    }

    protected int writeOutputReport(byte[] data, int timeoutMs) {
        synchronized (outputLock) {
            if (stopped.get() || outEndpt == null) {
                return -1;
            }
            return connection.bulkTransfer(outEndpt, data, data.length, timeoutMs);
        }
    }

    protected int readInputReport(byte[] buffer, int timeoutMs) {
        if (inEndpt == null) {
            return -1;
        }
        return connection.bulkTransfer(inEndpt, buffer, buffer.length, timeoutMs);
    }

    private Thread createInputThread() {
        return new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    // Delay briefly so the old kernel InputDevice tears down before we claim its slot
                    Thread.sleep(START_DELAY_MS);
                } catch (InterruptedException e) {
                    return;
                }

                if (stopped.get()) {
                    return;
                }

                notifyDeviceAdded();

                byte[] buffer = new byte[getInputReportSize()];
                InputState state = new InputState();
                int unrecognizedLogs = 0;
                int consecutiveFastErrors = 0;

                while (!Thread.currentThread().isInterrupted() && !stopped.get()) {
                    int res;
                    do {
                        long lastMillis = SystemClock.uptimeMillis();
                        res = connection.bulkTransfer(inEndpt, buffer, buffer.length, INPUT_TRANSFER_TIMEOUT_MS);

                        if (res == 0) {
                            // Benign zero-length read/timeout; retry without tearing down the controller.
                            continue;
                        }

                        if (res == -1 && SystemClock.uptimeMillis() - lastMillis < IO_ERROR_THRESHOLD_MS) {
                            consecutiveFastErrors++;
                            if (consecutiveFastErrors >= 5) {
                                if (!stopped.get()) {
                                    LimeLog.warning("Detected HID USB device I/O error after " + consecutiveFastErrors + " consecutive fast failures");
                                    stopInternal(true);
                                }
                                break;
                            }
                        }
                        else if (res > 0) {
                            consecutiveFastErrors = 0;
                        }
                    } while (res <= 0 && !Thread.currentThread().isInterrupted() && !stopped.get());

                    if (res <= 0 || stopped.get()) {
                        break;
                    }

                    if (handleRead(buffer, res, state)) {
                        applyInputState(state);
                        reportInput();
                    }
                    else if (unrecognizedLogs < 5) {
                        LimeLog.info(String.format("Ignored HID input report id=0x%02x len=%d (vid=0x%04x pid=0x%04x)",
                                buffer[0] & 0xFF, res, getVendorId(), getProductId()));
                        unrecognizedLogs++;
                    }
                }
            }
        });
    }

    @Override
    public boolean start() {
        HidInterfaceEndpoints hid = findHidInterfaceEndpoints(device);
        if (hid == null) {
            LimeLog.warning("No HID interface with interrupt IN/OUT endpoints found");
            return false;
        }

        if (!connection.claimInterface(hid.usbInterface, true)) {
            LimeLog.warning("Failed to claim HID interface: " + hid.usbInterface.getId());
            return false;
        }

        claimedInterface = hid.usbInterface;
        inEndpt = hid.inEndpoint;
        outEndpt = hid.outEndpoint;

        if (!doInit()) {
            synchronized (outputLock) {
                if (claimedInterface != null) {
                    connection.releaseInterface(claimedInterface);
                    claimedInterface = null;
                }
                inEndpt = null;
                outEndpt = null;
            }
            return false;
        }

        inputThread = createInputThread();
        inputThread.start();
        return true;
    }

    private void stopInternal(boolean fromIoError) {
        if (!stopped.compareAndSet(false, true)) {
            return;
        }

        if (!fromIoError) {
            sendStopRumble();
        }

        Thread thread = inputThread;
        inputThread = null;
        if (thread != null) {
            thread.interrupt();
        }

        synchronized (outputLock) {
            if (claimedInterface != null) {
                connection.releaseInterface(claimedInterface);
                claimedInterface = null;
            }
            inEndpt = null;
            outEndpt = null;
            connection.close();
        }

        notifyDeviceRemoved();
    }

    @Override
    public void stop() {
        stopInternal(false);
    }

    @Override
    public void rumbleTriggers(short leftTrigger, short rightTrigger) {
        // Trigger motors are not exposed over standard USB HID rumble reports on these controllers
    }

    protected abstract void sendStopRumble();

    protected abstract boolean doInit();

    protected abstract boolean handleRead(byte[] buffer, int length, InputState outState);
}
