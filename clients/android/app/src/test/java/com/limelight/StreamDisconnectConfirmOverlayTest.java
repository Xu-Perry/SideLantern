package com.limelight;

import android.view.KeyEvent;

import com.limelight.ui.StreamDisconnectConfirmOverlay;
import com.limelight.ui.StreamDisconnectConfirmOverlay.ConfirmCardState;
import com.limelight.ui.StreamDisconnectConfirmOverlay.OverlayKeyAction;

import org.junit.Test;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

/**
 * Pure JVM unit tests for {@link StreamDisconnectConfirmOverlay}'s state machine,
 * idempotency guards, responsive card width math, and key routing policy.
 */
public class StreamDisconnectConfirmOverlayTest {

    @Test
    public void showIsIdempotentWhileVisible() {
        ConfirmCardState state = new ConfirmCardState();
        assertFalse(state.isVisible());
        assertFalse(state.isShowingOrAnimating());
        assertEquals(ConfirmCardState.State.HIDDEN, state.getState());

        assertTrue(state.show());
        long gen1 = state.getGeneration();
        assertTrue(state.isVisible());
        assertTrue(state.isShowingOrAnimating());
        assertEquals(ConfirmCardState.State.VISIBLE, state.getState());

        assertFalse(state.show());
        assertEquals(gen1, state.getGeneration());
        assertTrue(state.isVisible());
    }

    @Test
    public void cancelAndConfirmAreMutuallyExclusiveAndIdempotent() {
        ConfirmCardState cancelState = new ConfirmCardState();
        assertFalse(cancelState.requestCancel());
        assertFalse(cancelState.requestConfirm());

        assertTrue(cancelState.show());
        assertTrue(cancelState.requestCancel());
        assertFalse(cancelState.isVisible());
        assertTrue(cancelState.isShowingOrAnimating());
        assertEquals(ConfirmCardState.State.DISMISSING, cancelState.getState());

        // Second cancel or racing confirm must be rejected.
        assertFalse(cancelState.requestCancel());
        assertFalse(cancelState.requestConfirm());

        ConfirmCardState confirmState = new ConfirmCardState();
        assertTrue(confirmState.show());
        assertTrue(confirmState.requestConfirm());
        assertFalse(confirmState.requestConfirm());
        assertFalse(confirmState.requestCancel());
        assertEquals(ConfirmCardState.State.DISMISSING, confirmState.getState());
    }

    @Test
    public void staleDismissAnimationEndDoesNotHideNewPresentation() {
        ConfirmCardState state = new ConfirmCardState();
        assertTrue(state.show());
        long gen1 = state.getGeneration();
        assertTrue(state.requestCancel());

        // Re-present before the previous exit animation completes.
        assertTrue(state.show());
        long gen2 = state.getGeneration();
        assertTrue(gen2 > gen1);
        assertTrue(state.isVisible());

        // Stale end event must be ignored.
        assertFalse(state.onDismissAnimationEnd(gen1));
        assertTrue(state.isVisible());

        // Proper dismiss cycle completes cleanly.
        assertTrue(state.requestCancel());
        assertFalse(state.onDismissAnimationEnd(gen1));
        assertTrue(state.onDismissAnimationEnd(gen2));
        assertEquals(ConfirmCardState.State.HIDDEN, state.getState());
        assertFalse(state.isShowingOrAnimating());
    }

    @Test
    public void dismissImmediatelyResetsFromAnyActiveState() {
        ConfirmCardState state = new ConfirmCardState();
        assertFalse(state.dismissImmediately());

        assertTrue(state.show());
        long gen1 = state.getGeneration();
        assertTrue(state.dismissImmediately());
        assertEquals(ConfirmCardState.State.HIDDEN, state.getState());
        assertTrue(state.getGeneration() > gen1);
        assertFalse(state.dismissImmediately());

        assertTrue(state.show());
        long gen2 = state.getGeneration();
        assertTrue(state.requestCancel());
        assertTrue(state.dismissImmediately());
        assertFalse(state.onDismissAnimationEnd(gen2));
        assertEquals(ConfirmCardState.State.HIDDEN, state.getState());
    }

    @Test
    public void computeCardWidthAdaptsAcrossNarrowPhoneLandscapeAndTablet() {
        int maxPx = 320;
        int marginPx = 24;

        // Tablet / landscape: capped at max width
        assertEquals(320, StreamDisconnectConfirmOverlay.computeCardWidthPx(840, maxPx, marginPx));
        assertEquals(320, StreamDisconnectConfirmOverlay.computeCardWidthPx(1200, maxPx, marginPx));

        // Standard phone (360dp): 360 - 48 = 312dp
        assertEquals(312, StreamDisconnectConfirmOverlay.computeCardWidthPx(360, maxPx, marginPx));

        // Compact phone (320dp): 320 - 48 = 272dp
        assertEquals(272, StreamDisconnectConfirmOverlay.computeCardWidthPx(320, maxPx, marginPx));

        // Very narrow split-screen (280dp): never overflows viewport
        assertEquals(232, StreamDisconnectConfirmOverlay.computeCardWidthPx(280, maxPx, marginPx));

        // Degenerate zero width
        assertEquals(0, StreamDisconnectConfirmOverlay.computeCardWidthPx(0, maxPx, marginPx));
    }

    @Test
    public void keyActionRoutesBackToCancelDpadToUiAndBlocksGameKeys() {
        // Hidden card passes everything through to the stream
        assertEquals(OverlayKeyAction.PASSTHROUGH_TO_STREAM,
                StreamDisconnectConfirmOverlay.resolveKeyAction(false, KeyEvent.KEYCODE_BACK, KeyEvent.ACTION_DOWN, 0));
        assertEquals(OverlayKeyAction.PASSTHROUGH_TO_STREAM,
                StreamDisconnectConfirmOverlay.resolveKeyAction(false, KeyEvent.KEYCODE_A, KeyEvent.ACTION_DOWN, 0));

        // Back / Escape / Button B dismiss only on initial ACTION_DOWN
        int[] cancelKeys = new int[]{
                KeyEvent.KEYCODE_BACK,
                KeyEvent.KEYCODE_ESCAPE,
                KeyEvent.KEYCODE_BUTTON_B
        };
        for (int key : cancelKeys) {
            assertEquals(OverlayKeyAction.DISMISS_CANCEL,
                    StreamDisconnectConfirmOverlay.resolveKeyAction(true, key, KeyEvent.ACTION_DOWN, 0));
            assertEquals(OverlayKeyAction.CONSUME_NOOP,
                    StreamDisconnectConfirmOverlay.resolveKeyAction(true, key, KeyEvent.ACTION_DOWN, 1));
            assertEquals(OverlayKeyAction.CONSUME_NOOP,
                    StreamDisconnectConfirmOverlay.resolveKeyAction(true, key, KeyEvent.ACTION_UP, 0));
        }

        // TV D-pad, confirm, tab, and volume keys pass through to UI/system
        int[] uiKeys = new int[]{
                KeyEvent.KEYCODE_DPAD_LEFT,
                KeyEvent.KEYCODE_DPAD_RIGHT,
                KeyEvent.KEYCODE_DPAD_UP,
                KeyEvent.KEYCODE_DPAD_DOWN,
                KeyEvent.KEYCODE_DPAD_CENTER,
                KeyEvent.KEYCODE_ENTER,
                KeyEvent.KEYCODE_NUMPAD_ENTER,
                KeyEvent.KEYCODE_TAB,
                KeyEvent.KEYCODE_VOLUME_UP,
                KeyEvent.KEYCODE_VOLUME_DOWN,
                KeyEvent.KEYCODE_VOLUME_MUTE
        };
        for (int key : uiKeys) {
            assertEquals(OverlayKeyAction.PASSTHROUGH_TO_UI,
                    StreamDisconnectConfirmOverlay.resolveKeyAction(true, key, KeyEvent.ACTION_DOWN, 0));
        }

        // Gameplay keys are swallowed so they cannot leak into the stream
        assertEquals(OverlayKeyAction.CONSUME_NOOP,
                StreamDisconnectConfirmOverlay.resolveKeyAction(true, KeyEvent.KEYCODE_A, KeyEvent.ACTION_DOWN, 0));
        assertEquals(OverlayKeyAction.CONSUME_NOOP,
                StreamDisconnectConfirmOverlay.resolveKeyAction(true, KeyEvent.KEYCODE_SPACE, KeyEvent.ACTION_UP, 0));
        assertEquals(OverlayKeyAction.CONSUME_NOOP,
                StreamDisconnectConfirmOverlay.resolveKeyAction(true, KeyEvent.KEYCODE_BUTTON_A, KeyEvent.ACTION_DOWN, 0));
    }
}
