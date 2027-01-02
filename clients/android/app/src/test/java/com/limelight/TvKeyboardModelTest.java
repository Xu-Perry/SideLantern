package com.limelight;

import com.limelight.binding.input.KeyboardShortcut;
import com.limelight.ui.TvKeyboardModel;
import com.limelight.ui.TvKeyboardModel.ActionType;
import com.limelight.ui.TvKeyboardModel.ActivationResult;
import com.limelight.ui.TvKeyboardModel.DockPosition;
import com.limelight.ui.TvKeyboardModel.KeySpec;
import com.limelight.ui.TvKeyboardModel.KeyType;
import com.limelight.ui.TvKeyboardModel.Page;
import com.limelight.ui.TvKeyboardModel.ShiftState;

import org.junit.Test;

import java.util.HashSet;
import java.util.List;
import java.util.Set;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertTrue;

public class TvKeyboardModelTest {

    @Test
    public void everyRowHasAlignedTotalWeightOnBothPagesAndPlatforms() {
        for (boolean macOs : new boolean[]{false, true}) {
            TvKeyboardModel model = new TvKeyboardModel(macOs);
            assertAlignedWeights(model.getCurrentRows(), 12.5f);
            model.togglePage();
            assertEquals(Page.SYMBOLS, model.getCurrentPage());
            assertAlignedWeights(model.getCurrentRows(), 12.5f);
        }
    }

    @Test
    public void alphaPageContainsEssentialAccountAndSignInKeys() {
        TvKeyboardModel model = new TvKeyboardModel(false);
        Set<String> chars = new HashSet<>();
        Set<String> ids = new HashSet<>();
        for (List<KeySpec> row : model.getCurrentRows()) {
            for (KeySpec spec : row) {
                ids.add(spec.id);
                if (spec.type == KeyType.CHAR && spec.text != null) {
                    chars.add(spec.text);
                }
            }
        }
        for (char c = 'a'; c <= 'z'; c++) {
            assertTrue("Missing letter " + c, chars.contains(String.valueOf(c)));
        }
        for (char d = '0'; d <= '9'; d++) {
            assertTrue("Missing digit " + d, chars.contains(String.valueOf(d)));
        }
        for (String sym : new String[]{"@", ".", "_", "-", ",", "/", ":"}) {
            assertTrue("Missing account symbol " + sym, chars.contains(sym));
        }
        assertTrue(ids.contains("vk:backspace"));
        assertTrue(ids.contains("vk:tab"));
        assertTrue(ids.contains("vk:enter"));
        assertTrue(ids.contains("vk:esc"));
        assertTrue(ids.contains("vk:space"));
        assertTrue(ids.contains("ctrl:shift"));
        assertTrue(ids.contains("ctrl:page"));
        assertTrue(ids.contains("vk:ime_toggle"));
        assertTrue(ids.contains("ctrl:dock"));
        assertTrue(ids.contains("ctrl:ime"));
        assertTrue(ids.contains("ctrl:close"));
    }

    @Test
    public void hostImeToggleAdaptsToWindowsAndMacOs() {
        TvKeyboardModel winModel = new TvKeyboardModel(false);
        assertEquals(TvKeyboardModel.VK_SHIFT, winModel.getHostImeToggleVk());
        assertEquals(0, winModel.getHostImeToggleModifiers());
        KeySpec winIme = findById(winModel.getCurrentRows(), "vk:ime_toggle");
        assertNotNull(winIme);
        ActivationResult winRes = winModel.activateKey(winIme);
        assertEquals(ActionType.SEND_VIRTUAL_KEY, winRes.actionType);
        assertEquals(winModel.getHostImeToggleVk(), winRes.vk);
        assertEquals(winModel.getHostImeToggleModifiers(), winRes.modifiers);

        TvKeyboardModel macModel = new TvKeyboardModel(true);
        assertEquals(TvKeyboardModel.VK_SPACE, macModel.getHostImeToggleVk());
        assertEquals(KeyboardShortcut.MOD_CTRL, macModel.getHostImeToggleModifiers());
        KeySpec macIme = findById(macModel.getCurrentRows(), "vk:ime_toggle");
        assertNotNull(macIme);
        ActivationResult macRes = macModel.activateKey(macIme);
        assertEquals(ActionType.SEND_VIRTUAL_KEY, macRes.actionType);
        assertEquals(macModel.getHostImeToggleVk(), macRes.vk);
        assertEquals(macModel.getHostImeToggleModifiers(), macRes.modifiers);
    }

    @Test
    public void keyCoordLookupFindsImeToggleAndDockKeys() {
        TvKeyboardModel model = new TvKeyboardModel(false);
        int[] imeCoords = model.findKeyCoordsById("vk:ime_toggle");
        assertNotNull(imeCoords);
        assertEquals(4, imeCoords[0]);
        assertNotNull(model.findKeyCoordsById("ctrl:dock"));

        model.togglePage();
        assertEquals(null, model.findKeyCoordsById("vk:ime_toggle"));
        assertNotNull(model.findKeyCoordsById("ctrl:dock"));
    }

    @Test
    public void ltDigitShortcutsMapDpadTo1Through4AndAbxyTo5Through8() {
        assertEquals('1', TvKeyboardModel.resolveLtDirectionDigitVk(TvKeyboardModel.LT_DIR_UP));
        assertEquals('2', TvKeyboardModel.resolveLtDirectionDigitVk(TvKeyboardModel.LT_DIR_DOWN));
        assertEquals('3', TvKeyboardModel.resolveLtDirectionDigitVk(TvKeyboardModel.LT_DIR_LEFT));
        assertEquals('4', TvKeyboardModel.resolveLtDirectionDigitVk(TvKeyboardModel.LT_DIR_RIGHT));

        assertEquals('5', TvKeyboardModel.resolveLtFaceDigitVk(TvKeyboardModel.LT_FACE_A));
        assertEquals('6', TvKeyboardModel.resolveLtFaceDigitVk(TvKeyboardModel.LT_FACE_B));
        assertEquals('7', TvKeyboardModel.resolveLtFaceDigitVk(TvKeyboardModel.LT_FACE_X));
        assertEquals('8', TvKeyboardModel.resolveLtFaceDigitVk(TvKeyboardModel.LT_FACE_Y));

        assertEquals("1 ↑", TvKeyboardModel.getLtOverlayLabelForKeyId("char:1"));
        assertEquals("4 →", TvKeyboardModel.getLtOverlayLabelForKeyId("char:4"));
        assertEquals("5 A", TvKeyboardModel.getLtOverlayLabelForKeyId("char:5"));
        assertEquals("8 Y", TvKeyboardModel.getLtOverlayLabelForKeyId("char:8"));
        assertEquals("- L1", TvKeyboardModel.getLtOverlayLabelForKeyId("char:-"));
    }

    @Test
    public void symbolPageAdaptsHostPlatformShortcuts() {
        TvKeyboardModel winModel = new TvKeyboardModel(false);
        winModel.togglePage();
        KeySpec winCopy = findById(winModel.getCurrentRows(), "vk:copy");
        KeySpec winSwitch = findById(winModel.getCurrentRows(), "vk:switch_app");
        KeySpec winCloseApp = findById(winModel.getCurrentRows(), "vk:close_app");
        assertNotNull(winCopy);
        assertEquals(KeyboardShortcut.MOD_CTRL, winCopy.modifiers);
        assertEquals("Ctrl+C", winCopy.label);
        assertNotNull(winSwitch);
        assertEquals(KeyboardShortcut.MOD_ALT, winSwitch.modifiers);
        assertNotNull(winCloseApp);
        assertEquals(TvKeyboardModel.VK_F4, winCloseApp.vk);
        assertEquals(KeyboardShortcut.MOD_ALT, winCloseApp.modifiers);

        TvKeyboardModel macModel = new TvKeyboardModel(true);
        macModel.togglePage();
        KeySpec macCopy = findById(macModel.getCurrentRows(), "vk:copy");
        KeySpec macSwitch = findById(macModel.getCurrentRows(), "vk:switch_app");
        KeySpec macCloseApp = findById(macModel.getCurrentRows(), "vk:close_app");
        assertNotNull(macCopy);
        assertEquals(KeyboardShortcut.MOD_WIN, macCopy.modifiers);
        assertEquals("⌘C", macCopy.label);
        assertNotNull(macSwitch);
        assertEquals(KeyboardShortcut.MOD_WIN, macSwitch.modifiers);
        assertNotNull(macCloseApp);
        assertEquals('Q', macCloseApp.vk);
        assertEquals(KeyboardShortcut.MOD_WIN, macCloseApp.modifiers);
    }

    @Test
    public void horizontalNavigationWrapsAroundRowEdges() {
        TvKeyboardModel model = new TvKeyboardModel(false);
        model.setFocus(1, 0); // 'q'
        assertEquals("q", model.getFocusedKey().text);

        model.moveLeft();
        assertEquals("vk:tab", model.getFocusedKey().id);

        model.moveRight();
        assertEquals("q", model.getFocusedKey().text);
    }

    @Test
    public void verticalNavigationWrapsAndPreservesHorizontalColumnAcrossWideRow() {
        TvKeyboardModel model = new TvKeyboardModel(false);
        // Start near the right end of row 0 (digit '0', col 9)
        model.setFocus(0, 9);
        assertEquals("0", model.getFocusedKey().text);

        // Wrap up from row 0 to bottom row 4 (only 6 keys) -> lands near right side (IME/Close)
        model.moveUp();
        assertEquals(4, model.getFocusRow());
        assertTrue(model.getFocusCol() >= 3);

        // Wrap back down to row 0 -> preferred X keeps focus on '0' (col 9) without drifting left
        model.moveDown();
        assertEquals(0, model.getFocusRow());
        assertEquals(9, model.getFocusCol());
        assertEquals("0", model.getFocusedKey().text);
    }

    @Test
    public void shiftCyclesOnceCapsOffAndLettersEmitHardwareVkForHostIme() {
        TvKeyboardModel model = new TvKeyboardModel(false);
        model.setFocus(2, 0); // 'a'

        ActivationResult lower = model.activateFocusedKey();
        assertEquals(ActionType.SEND_VIRTUAL_KEY, lower.actionType);
        assertEquals('A', lower.vk);
        assertEquals(0, lower.modifiers);
        assertFalse(lower.layoutStateChanged);

        // OFF -> ONCE
        model.cycleShift();
        assertEquals(ShiftState.ONCE, model.getShiftState());
        ActivationResult upperOnce = model.activateFocusedKey();
        assertEquals(ActionType.SEND_VIRTUAL_KEY, upperOnce.actionType);
        assertEquals('A', upperOnce.vk);
        assertEquals(KeyboardShortcut.MOD_SHIFT, upperOnce.modifiers);
        assertTrue(upperOnce.layoutStateChanged);
        assertEquals(ShiftState.OFF, model.getShiftState());

        // Next character returns to lowercase (no Shift modifier)
        ActivationResult backLower = model.activateFocusedKey();
        assertEquals(ActionType.SEND_VIRTUAL_KEY, backLower.actionType);
        assertEquals('A', backLower.vk);
        assertEquals(0, backLower.modifiers);

        // OFF -> ONCE -> CAPS_LOCK
        model.cycleShift();
        model.cycleShift();
        assertEquals(ShiftState.CAPS_LOCK, model.getShiftState());
        ActivationResult caps1 = model.activateFocusedKey();
        ActivationResult caps2 = model.activateFocusedKey();
        assertEquals(ActionType.SEND_VIRTUAL_KEY, caps1.actionType);
        assertEquals('A', caps1.vk);
        assertEquals(KeyboardShortcut.MOD_SHIFT, caps1.modifiers);
        assertEquals(ActionType.SEND_VIRTUAL_KEY, caps2.actionType);
        assertEquals('A', caps2.vk);
        assertEquals(KeyboardShortcut.MOD_SHIFT, caps2.modifiers);
        assertFalse(caps1.layoutStateChanged);
        assertEquals(ShiftState.CAPS_LOCK, model.getShiftState());

        // Digits emit VK_0..VK_9 without Shift so host IME candidate selection works even under CAPS
        KeySpec digit1 = findById(model.getCurrentRows(), "char:1");
        assertNotNull(digit1);
        ActivationResult digitRes = model.activateKey(digit1);
        assertEquals(ActionType.SEND_VIRTUAL_KEY, digitRes.actionType);
        assertEquals('1', digitRes.vk);
        assertEquals(0, digitRes.modifiers);

        // Account punctuation stays UTF-8 text so host Chinese IME never turns '@' / '.' into full-width
        KeySpec atKey = findById(model.getCurrentRows(), "char:@");
        assertNotNull(atKey);
        ActivationResult atRes = model.activateKey(atKey);
        assertEquals(ActionType.SEND_TEXT, atRes.actionType);
        assertEquals("@", atRes.text);

        // CAPS_LOCK -> OFF
        model.cycleShift();
        assertEquals(ShiftState.OFF, model.getShiftState());
    }

    @Test
    public void controlKeysAndResetForOpenBehaveAsExpected() {
        TvKeyboardModel model = new TvKeyboardModel(false);
        KeySpec imeKey = findById(model.getCurrentRows(), "ctrl:ime");
        KeySpec closeKey = findById(model.getCurrentRows(), "ctrl:close");
        KeySpec pageKey = findById(model.getCurrentRows(), "ctrl:page");
        KeySpec enterKey = findById(model.getCurrentRows(), "vk:enter");

        assertEquals(ActionType.SWITCH_TO_SYSTEM_IME, model.activateKey(imeKey).actionType);
        assertEquals(ActionType.CLOSE, model.activateKey(closeKey).actionType);

        ActivationResult enterRes = model.activateKey(enterKey);
        assertEquals(ActionType.SEND_VIRTUAL_KEY, enterRes.actionType);
        assertEquals(TvKeyboardModel.VK_RETURN, enterRes.vk);
        assertEquals(0, enterRes.modifiers);

        ActivationResult pageRes = model.activateKey(pageKey);
        assertEquals(ActionType.STATE_CHANGED, pageRes.actionType);
        assertEquals(Page.SYMBOLS, model.getCurrentPage());

        model.cycleShift();
        model.resetForOpen();
        assertEquals(Page.ALPHA, model.getCurrentPage());
        assertEquals(ShiftState.OFF, model.getShiftState());
        assertEquals(TvKeyboardModel.DEFAULT_ALPHA_ROW, model.getFocusRow());
        assertEquals(TvKeyboardModel.DEFAULT_ALPHA_COL, model.getFocusCol());
    }

    @Test
    public void dockPositionTogglesAndSelectXCyclesBottomTopClose() {
        TvKeyboardModel model = new TvKeyboardModel(false);
        assertEquals(DockPosition.BOTTOM, model.getDockPosition());

        // Select+X cycle: BOTTOM -> TOP (keep open), then TOP -> CLOSE (returns true)
        assertFalse(model.advanceSelectXCycle());
        assertEquals(DockPosition.TOP, model.getDockPosition());
        assertTrue(model.advanceSelectXCycle());

        // Reopening resets dock position back to BOTTOM so the next Select+X cycle starts fresh.
        model.resetForOpen();
        assertEquals(DockPosition.BOTTOM, model.getDockPosition());

        // On-screen dock button works on both Alpha and Symbols pages.
        KeySpec alphaDock = findById(model.getCurrentRows(), "ctrl:dock");
        assertNotNull(alphaDock);
        ActivationResult toTop = model.activateKey(alphaDock);
        assertEquals(ActionType.STATE_CHANGED, toTop.actionType);
        assertEquals(DockPosition.TOP, model.getDockPosition());

        model.togglePage();
        KeySpec symbolDock = findById(model.getCurrentRows(), "ctrl:dock");
        assertNotNull(symbolDock);
        ActivationResult toBottom = model.activateKey(symbolDock);
        assertEquals(ActionType.STATE_CHANGED, toBottom.actionType);
        assertEquals(DockPosition.BOTTOM, model.getDockPosition());
    }

    @Test
    public void stalePressGuardBlocksKeysPressedBeforeOverlayOpened() {
        long openedAt = 5_000L;
        assertTrue(TvKeyboardModel.shouldIgnoreStalePress(4_950L, openedAt));
        assertTrue(TvKeyboardModel.shouldIgnoreStalePress(5_000L, openedAt));
        assertFalse(TvKeyboardModel.shouldIgnoreStalePress(5_001L, openedAt));
        assertFalse(TvKeyboardModel.shouldIgnoreStalePress(0L, openedAt));
        assertFalse(TvKeyboardModel.shouldIgnoreStalePress(5_000L, 0L));
    }

    private static void assertAlignedWeights(List<List<KeySpec>> rows, float expectedWeight) {
        assertEquals(5, rows.size());
        for (int r = 0; r < rows.size(); r++) {
            float sum = 0f;
            for (KeySpec spec : rows.get(r)) {
                sum += spec.weight;
            }
            assertEquals("Row " + r + " weight mismatch", expectedWeight, sum, 0.001f);
        }
    }

    private static KeySpec findById(List<List<KeySpec>> rows, String id) {
        for (List<KeySpec> row : rows) {
            for (KeySpec spec : row) {
                if (id.equals(spec.id)) {
                    return spec;
                }
            }
        }
        return null;
    }
}
