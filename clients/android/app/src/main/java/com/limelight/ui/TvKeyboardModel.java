package com.limelight.ui;

import com.limelight.binding.input.KeyboardShortcut;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * Pure JVM-testable layout, navigation, and input-dispatch model for the Android TV
 * lightweight on-screen keyboard overlay.
 *
 * <p>Design goals:
 * <ul>
 *   <li>Two compact 5-row pages (Alpha + Symbols/PC Function keys) with aligned total row weights.</li>
 *   <li>Single-press Shift (auto-clears after one letter) and Caps Lock cycle.</li>
 *   <li>Wrap-around horizontal navigation and proportional-X vertical navigation without drift.</li>
 *   <li>Stale-press guard using {@code downTime <= openedAtMs} so holding {@code Select+X} to open
 *       never triggers an accidental Backspace or immediate close.</li>
 * </ul>
 */
public final class TvKeyboardModel {

    public enum Page {
        ALPHA,
        SYMBOLS
    }

    public enum DockPosition {
        BOTTOM,
        TOP
    }

    public enum ShiftState {
        OFF,
        ONCE,
        CAPS_LOCK
    }

    public enum KeyType {
        CHAR,
        VIRTUAL_KEY,
        SHIFT,
        TOGGLE_PAGE,
        TOGGLE_DOCK_POSITION,
        SYSTEM_IME,
        CLOSE
    }

    public enum ActionType {
        NONE,
        SEND_TEXT,
        SEND_VIRTUAL_KEY,
        STATE_CHANGED,
        SWITCH_TO_SYSTEM_IME,
        CLOSE
    }

    public static final int VK_BACK = 0x08;
    public static final int VK_TAB = 0x09;
    public static final int VK_RETURN = 0x0D;
    public static final int VK_ESCAPE = 0x1B;
    public static final int VK_SPACE = 0x20;
    public static final int VK_END = 0x23;
    public static final int VK_HOME = 0x24;
    public static final int VK_LEFT = 0x25;
    public static final int VK_UP = 0x26;
    public static final int VK_RIGHT = 0x27;
    public static final int VK_DOWN = 0x28;
    public static final int VK_DELETE = 0x2E;
    public static final int VK_SHIFT = KeyboardShortcut.VK_SHIFT;
    public static final int VK_WIN = KeyboardShortcut.VK_WIN;
    public static final int VK_F4 = 0x73;
    public static final int VK_F11 = 0x7A;
    public static final int VK_OEM_PLUS = 0xBB;  // '='
    public static final int VK_OEM_MINUS = 0xBD; // '-'

    public static final int DEFAULT_ALPHA_ROW = 2;
    public static final int DEFAULT_ALPHA_COL = 4; // 'g' — centered for minimum travel distance

    public static final int LT_DIR_UP = 1;
    public static final int LT_DIR_DOWN = 2;
    public static final int LT_DIR_LEFT = 3;
    public static final int LT_DIR_RIGHT = 4;

    public static final int LT_FACE_A = 1;
    public static final int LT_FACE_B = 2;
    public static final int LT_FACE_X = 3;
    public static final int LT_FACE_Y = 4;

    /**
     * Resolves LT + D-pad shortcut to Win32 VK_1..VK_4 (Up=1, Down=2, Left=3, Right=4).
     */
    public static int resolveLtDirectionDigitVk(int dir) {
        switch (dir) {
            case LT_DIR_UP:
                return '1';
            case LT_DIR_DOWN:
                return '2';
            case LT_DIR_LEFT:
                return '3';
            case LT_DIR_RIGHT:
                return '4';
            default:
                return 0;
        }
    }

    /**
     * Resolves LT + Face button shortcut to Win32 VK_5..VK_8 (A=5, B=6, X=7, Y=8).
     */
    public static int resolveLtFaceDigitVk(int faceButton) {
        switch (faceButton) {
            case LT_FACE_A:
                return '5';
            case LT_FACE_B:
                return '6';
            case LT_FACE_X:
                return '7';
            case LT_FACE_Y:
                return '8';
            default:
                return 0;
        }
    }

    /**
     * Returns the LT shortcut hint suffix shown on row-0 digit keys while LT is held.
     */
    public static String getLtOverlayLabelForKeyId(String keyId) {
        if (keyId == null) {
            return null;
        }
        switch (keyId) {
            case "char:1": return "1 ↑";
            case "char:2": return "2 ↓";
            case "char:3": return "3 ←";
            case "char:4": return "4 →";
            case "char:5": return "5 A";
            case "char:6": return "6 B";
            case "char:7": return "7 X";
            case "char:8": return "8 Y";
            case "char:-": return "- L1";
            case "char:=": return "= R1";
            default: return null;
        }
    }

    public static final class KeySpec {
        public final String id;
        public final String label;
        public final String shiftLabel;
        public final KeyType type;
        public final String text;
        public final String shiftText;
        public final int vk;
        public final int modifiers;
        public final float weight;
        public final boolean accentStyle;
        public final boolean functionStyle;

        private KeySpec(String id,
                        String label,
                        String shiftLabel,
                        KeyType type,
                        String text,
                        String shiftText,
                        int vk,
                        int modifiers,
                        float weight,
                        boolean accentStyle,
                        boolean functionStyle) {
            this.id = id;
            this.label = label;
            this.shiftLabel = shiftLabel;
            this.type = type;
            this.text = text;
            this.shiftText = shiftText;
            this.vk = vk;
            this.modifiers = modifiers;
            this.weight = weight;
            this.accentStyle = accentStyle;
            this.functionStyle = functionStyle;
        }

        public static KeySpec letter(String lower) {
            String upper = lower.toUpperCase(java.util.Locale.ROOT);
            int vk = upper.charAt(0); // Win32 VK_A (0x41) .. VK_Z (0x5A)
            return new KeySpec("char:" + lower, lower, upper, KeyType.CHAR,
                    lower, upper, vk, 0, 1.0f, false, false);
        }

        public static KeySpec digit(char d) {
            String s = String.valueOf(d);
            // Win32 VK_0 (0x30) .. VK_9 (0x39) so digits select host IME candidates & work in games/lockscreen
            return new KeySpec("char:" + s, s, s, KeyType.CHAR,
                    s, s, (int) d, 0, 1.0f, false, false);
        }

        public static KeySpec literal(String value) {
            return new KeySpec("char:" + value, value, value, KeyType.CHAR,
                    value, value, 0, 0, 1.0f, false, false);
        }

        public static KeySpec literalWithVk(String value, int vk) {
            return new KeySpec("char:" + value, value, value, KeyType.CHAR,
                    value, value, vk, 0, 1.0f, false, false);
        }

        public static KeySpec vk(String id, String label, int vk, int modifiers, float weight,
                                 boolean accentStyle, boolean functionStyle) {
            return new KeySpec(id, label, label, KeyType.VIRTUAL_KEY,
                    null, null, vk, modifiers, weight, accentStyle, functionStyle);
        }

        public static KeySpec control(String id, String label, KeyType type, float weight) {
            return new KeySpec(id, label, label, type, null, null, 0, 0, weight, false, true);
        }

        public String getDisplayLabel(ShiftState shiftState) {
            if (type == KeyType.SHIFT) {
                if (shiftState == ShiftState.CAPS_LOCK) {
                    return "⇪";
                }
                return "⇧";
            }
            if (shiftState != ShiftState.OFF && shiftLabel != null) {
                return shiftLabel;
            }
            return label;
        }
    }

    public static final class ActivationResult {
        public final ActionType actionType;
        public final String text;
        public final int vk;
        public final int modifiers;
        public final boolean layoutStateChanged;

        private ActivationResult(ActionType actionType, String text, int vk, int modifiers,
                                 boolean layoutStateChanged) {
            this.actionType = actionType;
            this.text = text;
            this.vk = vk;
            this.modifiers = modifiers;
            this.layoutStateChanged = layoutStateChanged;
        }

        public static ActivationResult sendText(String text, boolean layoutStateChanged) {
            return new ActivationResult(ActionType.SEND_TEXT, text, 0, 0, layoutStateChanged);
        }

        public static ActivationResult sendVirtualKey(int vk, int modifiers) {
            return new ActivationResult(ActionType.SEND_VIRTUAL_KEY, null, vk, modifiers, false);
        }

        public static ActivationResult sendVirtualKey(int vk, int modifiers, boolean layoutStateChanged) {
            return new ActivationResult(ActionType.SEND_VIRTUAL_KEY, null, vk, modifiers, layoutStateChanged);
        }

        public static ActivationResult stateChanged() {
            return new ActivationResult(ActionType.STATE_CHANGED, null, 0, 0, true);
        }

        public static ActivationResult switchToSystemIme() {
            return new ActivationResult(ActionType.SWITCH_TO_SYSTEM_IME, null, 0, 0, false);
        }

        public static ActivationResult close() {
            return new ActivationResult(ActionType.CLOSE, null, 0, 0, false);
        }

        public static ActivationResult none() {
            return new ActivationResult(ActionType.NONE, null, 0, 0, false);
        }
    }

    private boolean macOsHost;
    private Page currentPage = Page.ALPHA;
    private DockPosition dockPosition = DockPosition.BOTTOM;
    private ShiftState shiftState = ShiftState.OFF;
    private int focusRow = DEFAULT_ALPHA_ROW;
    private int focusCol = DEFAULT_ALPHA_COL;
    private float preferredNormalizedX = 0.5f;

    private List<List<KeySpec>> alphaRows;
    private List<List<KeySpec>> symbolRows;

    public TvKeyboardModel(boolean macOsHost) {
        this.macOsHost = macOsHost;
        this.alphaRows = buildAlphaRows(macOsHost);
        this.symbolRows = buildSymbolRows(macOsHost);
        resetForOpen();
    }

    public void setMacOsHost(boolean macOsHost) {
        if (this.macOsHost != macOsHost) {
            this.macOsHost = macOsHost;
            this.alphaRows = buildAlphaRows(macOsHost);
            this.symbolRows = buildSymbolRows(macOsHost);
            clampFocus();
        }
    }

    public boolean isMacOsHost() {
        return macOsHost;
    }

    /**
     * Returns the Win32 VK code used to toggle the host input method (Shift on Windows, Ctrl+Space on macOS).
     */
    public int getHostImeToggleVk() {
        return macOsHost ? VK_SPACE : VK_SHIFT;
    }

    /**
     * Returns the modifier mask paired with {@link #getHostImeToggleVk()}.
     */
    public int getHostImeToggleModifiers() {
        return macOsHost ? KeyboardShortcut.MOD_CTRL : 0;
    }

    /**
     * Finds the {@code [row, col]} coordinates of a key by ID on the active page, or {@code null}.
     */
    public int[] findKeyCoordsById(String keyId) {
        if (keyId == null) {
            return null;
        }
        List<List<KeySpec>> rows = getCurrentRows();
        for (int r = 0; r < rows.size(); r++) {
            List<KeySpec> row = rows.get(r);
            for (int c = 0; c < row.size(); c++) {
                if (keyId.equals(row.get(c).id)) {
                    return new int[]{r, c};
                }
            }
        }
        return null;
    }

    public void resetForOpen() {
        currentPage = Page.ALPHA;
        dockPosition = DockPosition.BOTTOM;
        shiftState = ShiftState.OFF;
        focusRow = DEFAULT_ALPHA_ROW;
        focusCol = DEFAULT_ALPHA_COL;
        clampFocus();
        preferredNormalizedX = computeKeyCenterX(getCurrentRows().get(focusRow), focusCol);
    }

    /**
     * Advances the {@code Select + X} 3-state cycle while the keyboard is open:
     * {@code BOTTOM -> TOP} (returns {@code false}, keep open) and
     * {@code TOP -> CLOSE} (returns {@code true}, caller should dismiss).
     */
    public boolean advanceSelectXCycle() {
        if (dockPosition == DockPosition.BOTTOM) {
            dockPosition = DockPosition.TOP;
            return false;
        }
        return true;
    }

    public Page getCurrentPage() {
        return currentPage;
    }

    public DockPosition getDockPosition() {
        return dockPosition;
    }

    public void setDockPosition(DockPosition position) {
        if (position != null) {
            this.dockPosition = position;
        }
    }

    public void toggleDockPosition() {
        dockPosition = (dockPosition == DockPosition.BOTTOM)
                ? DockPosition.TOP
                : DockPosition.BOTTOM;
    }

    public ShiftState getShiftState() {
        return shiftState;
    }

    public int getFocusRow() {
        return focusRow;
    }

    public int getFocusCol() {
        return focusCol;
    }

    public List<List<KeySpec>> getCurrentRows() {
        return currentPage == Page.ALPHA ? alphaRows : symbolRows;
    }

    public KeySpec getFocusedKey() {
        List<List<KeySpec>> rows = getCurrentRows();
        if (rows.isEmpty()) {
            return null;
        }
        clampFocus();
        return rows.get(focusRow).get(focusCol);
    }

    public void setFocus(int row, int col) {
        List<List<KeySpec>> rows = getCurrentRows();
        if (rows.isEmpty()) {
            return;
        }
        focusRow = Math.max(0, Math.min(row, rows.size() - 1));
        List<KeySpec> targetRow = rows.get(focusRow);
        focusCol = Math.max(0, Math.min(col, targetRow.size() - 1));
        preferredNormalizedX = computeKeyCenterX(targetRow, focusCol);
    }

    public void moveLeft() {
        List<KeySpec> row = getCurrentRows().get(focusRow);
        focusCol = (focusCol - 1 + row.size()) % row.size();
        preferredNormalizedX = computeKeyCenterX(row, focusCol);
    }

    public void moveRight() {
        List<KeySpec> row = getCurrentRows().get(focusRow);
        focusCol = (focusCol + 1) % row.size();
        preferredNormalizedX = computeKeyCenterX(row, focusCol);
    }

    public void moveUp() {
        List<List<KeySpec>> rows = getCurrentRows();
        focusRow = (focusRow - 1 + rows.size()) % rows.size();
        focusCol = findClosestColByCenterX(rows.get(focusRow), preferredNormalizedX);
    }

    public void moveDown() {
        List<List<KeySpec>> rows = getCurrentRows();
        focusRow = (focusRow + 1) % rows.size();
        focusCol = findClosestColByCenterX(rows.get(focusRow), preferredNormalizedX);
    }

    /**
     * Cycles Shift state: OFF -> ONCE -> CAPS_LOCK -> OFF.
     */
    public void cycleShift() {
        if (shiftState == ShiftState.OFF) {
            shiftState = ShiftState.ONCE;
        } else if (shiftState == ShiftState.ONCE) {
            shiftState = ShiftState.CAPS_LOCK;
        } else {
            shiftState = ShiftState.OFF;
        }
    }

    public void togglePage() {
        currentPage = (currentPage == Page.ALPHA) ? Page.SYMBOLS : Page.ALPHA;
        List<List<KeySpec>> rows = getCurrentRows();
        focusRow = Math.max(0, Math.min(focusRow, rows.size() - 1));
        focusCol = findClosestColByCenterX(rows.get(focusRow), preferredNormalizedX);
    }

    public ActivationResult activateFocusedKey() {
        return activateKey(getFocusedKey());
    }

    public ActivationResult activateKey(KeySpec key) {
        if (key == null) {
            return ActivationResult.none();
        }
        switch (key.type) {
            case CHAR: {
                boolean shifted = shiftState != ShiftState.OFF;
                boolean shiftChanged = false;
                if (shiftState == ShiftState.ONCE) {
                    shiftState = ShiftState.OFF;
                    shiftChanged = true;
                }
                if (key.vk != 0) {
                    boolean isLetter = key.shiftText != null && !key.shiftText.equals(key.text);
                    int mods = (shifted && isLetter) ? KeyboardShortcut.MOD_SHIFT : 0;
                    return ActivationResult.sendVirtualKey(key.vk, mods, shiftChanged);
                }
                String out = shifted && key.shiftText != null ? key.shiftText : key.text;
                return ActivationResult.sendText(out, shiftChanged);
            }
            case VIRTUAL_KEY:
                return ActivationResult.sendVirtualKey(key.vk, key.modifiers);
            case SHIFT:
                cycleShift();
                return ActivationResult.stateChanged();
            case TOGGLE_PAGE:
                togglePage();
                return ActivationResult.stateChanged();
            case TOGGLE_DOCK_POSITION:
                toggleDockPosition();
                return ActivationResult.stateChanged();
            case SYSTEM_IME:
                return ActivationResult.switchToSystemIme();
            case CLOSE:
                return ActivationResult.close();
            default:
                return ActivationResult.none();
        }
    }

    /**
     * Guards against keys that were already pressed down before the overlay opened
     * (for example, holding {@code Select+X} to open the keyboard must not fire an
     * immediate Backspace or re-close on repeat/release).
     */
    public static boolean shouldIgnoreStalePress(long eventDownTimeMs, long overlayOpenedAtMs) {
        return overlayOpenedAtMs > 0L && eventDownTimeMs > 0L && eventDownTimeMs <= overlayOpenedAtMs;
    }

    private void clampFocus() {
        List<List<KeySpec>> rows = getCurrentRows();
        if (rows.isEmpty()) {
            focusRow = 0;
            focusCol = 0;
            return;
        }
        focusRow = Math.max(0, Math.min(focusRow, rows.size() - 1));
        List<KeySpec> row = rows.get(focusRow);
        focusCol = Math.max(0, Math.min(focusCol, row.size() - 1));
    }

    static float computeKeyCenterX(List<KeySpec> row, int col) {
        if (row == null || row.isEmpty()) {
            return 0.5f;
        }
        float total = 0f;
        for (KeySpec spec : row) {
            total += spec.weight;
        }
        if (total <= 0f) {
            return 0.5f;
        }
        float acc = 0f;
        int clampedCol = Math.max(0, Math.min(col, row.size() - 1));
        for (int i = 0; i < clampedCol; i++) {
            acc += row.get(i).weight;
        }
        float center = acc + row.get(clampedCol).weight * 0.5f;
        return center / total;
    }

    static int findClosestColByCenterX(List<KeySpec> row, float targetNormalizedX) {
        if (row == null || row.isEmpty()) {
            return 0;
        }
        int bestCol = 0;
        float bestDist = Float.MAX_VALUE;
        for (int i = 0; i < row.size(); i++) {
            float center = computeKeyCenterX(row, i);
            float dist = Math.abs(center - targetNormalizedX);
            if (dist < bestDist) {
                bestDist = dist;
                bestCol = i;
            }
        }
        return bestCol;
    }

    private static List<List<KeySpec>> buildAlphaRows(boolean macOs) {
        List<List<KeySpec>> rows = new ArrayList<>(5);

        // Row 0: Digits (VK_0..9 for IME candidate selection & games) + '-' (VK_OEM_MINUS for IME page-up) + Backspace (total 12.5)
        List<KeySpec> r0 = new ArrayList<>(12);
        for (char c = '1'; c <= '9'; c++) {
            r0.add(KeySpec.digit(c));
        }
        r0.add(KeySpec.digit('0'));
        r0.add(KeySpec.literalWithVk("-", VK_OEM_MINUS));
        r0.add(KeySpec.vk("vk:backspace", "⌫", VK_BACK, 0, 1.5f, false, true));
        rows.add(Collections.unmodifiableList(r0));

        // Row 1: q-p + '_' + Tab (total weight 12.5)
        List<KeySpec> r1 = new ArrayList<>(12);
        for (String ch : new String[]{"q", "w", "e", "r", "t", "y", "u", "i", "o", "p"}) {
            r1.add(KeySpec.letter(ch));
        }
        r1.add(KeySpec.literal("_"));
        r1.add(KeySpec.vk("vk:tab", "Tab", VK_TAB, 0, 1.5f, false, true));
        rows.add(Collections.unmodifiableList(r1));

        // Row 2: a-l + '@' + '.' + Enter (total weight 12.5)
        List<KeySpec> r2 = new ArrayList<>(12);
        for (String ch : new String[]{"a", "s", "d", "f", "g", "h", "j", "k", "l"}) {
            r2.add(KeySpec.letter(ch));
        }
        r2.add(KeySpec.literal("@"));
        r2.add(KeySpec.literal("."));
        r2.add(KeySpec.vk("vk:enter", "↵", VK_RETURN, 0, 1.5f, true, true));
        rows.add(Collections.unmodifiableList(r2));

        // Row 3: Shift + z-m + ',' + '/' + ':' + Esc (total weight 12.5)
        List<KeySpec> r3 = new ArrayList<>(12);
        r3.add(KeySpec.control("ctrl:shift", "⇧", KeyType.SHIFT, 1.5f));
        for (String ch : new String[]{"z", "x", "c", "v", "b", "n", "m"}) {
            r3.add(KeySpec.letter(ch));
        }
        r3.add(KeySpec.literal(","));
        r3.add(KeySpec.literal("/"));
        r3.add(KeySpec.literal(":"));
        r3.add(KeySpec.vk("vk:esc", "Esc", VK_ESCAPE, 0, 1.0f, false, true));
        rows.add(Collections.unmodifiableList(r3));

        // Row 4: Symbols + Host IME Toggle + Space + Left + Right + Dock Top/Bottom + System IME + Close (total weight 12.5)
        List<KeySpec> r4 = new ArrayList<>(8);
        r4.add(KeySpec.control("ctrl:page", "#+=", KeyType.TOGGLE_PAGE, 1.5f));
        r4.add(KeySpec.vk("vk:ime_toggle", "中/EN",
                macOs ? VK_SPACE : VK_SHIFT,
                macOs ? KeyboardShortcut.MOD_CTRL : 0,
                1.4f, false, true));
        r4.add(KeySpec.vk("vk:space", "Space", VK_SPACE, 0, 2.8f, false, true));
        r4.add(KeySpec.vk("vk:left", "←", VK_LEFT, 0, 0.9f, false, true));
        r4.add(KeySpec.vk("vk:right", "→", VK_RIGHT, 0, 0.9f, false, true));
        r4.add(KeySpec.control("ctrl:dock", "↑ Top", KeyType.TOGGLE_DOCK_POSITION, 1.6f));
        r4.add(KeySpec.control("ctrl:ime", "IME", KeyType.SYSTEM_IME, 1.9f));
        r4.add(KeySpec.control("ctrl:close", "Close", KeyType.CLOSE, 1.5f));
        rows.add(Collections.unmodifiableList(r4));

        return Collections.unmodifiableList(rows);
    }

    private static List<List<KeySpec>> buildSymbolRows(boolean macOs) {
        List<List<KeySpec>> rows = new ArrayList<>(5);
        int primaryMod = macOs ? KeyboardShortcut.MOD_WIN : KeyboardShortcut.MOD_CTRL;

        // Row 0: ! @ # $ % ^ & * ( ) = (VK_OEM_PLUS for IME page-down) + Backspace (total weight 12.5)
        List<KeySpec> r0 = new ArrayList<>(12);
        for (String ch : new String[]{"!", "@", "#", "$", "%", "^", "&", "*", "(", ")"}) {
            r0.add(KeySpec.literal(ch));
        }
        r0.add(KeySpec.literalWithVk("=", VK_OEM_PLUS));
        r0.add(KeySpec.vk("vk:backspace", "⌫", VK_BACK, 0, 1.5f, false, true));
        rows.add(Collections.unmodifiableList(r0));

        // Row 1: + ~ ` [ ] { } \ | ; ' + Tab (total weight 12.5)
        List<KeySpec> r1 = new ArrayList<>(12);
        for (String ch : new String[]{"+", "~", "`", "[", "]", "{", "}", "\\", "|", ";", "'"}) {
            r1.add(KeySpec.literal(ch));
        }
        r1.add(KeySpec.vk("vk:tab", "Tab", VK_TAB, 0, 1.5f, false, true));
        rows.add(Collections.unmodifiableList(r1));

        // Row 2: " < > ? , . / : _ - Del + Enter (total weight 12.5)
        List<KeySpec> r2 = new ArrayList<>(12);
        for (String ch : new String[]{"\"", "<", ">", "?", ",", ".", "/", ":", "_", "-"}) {
            r2.add(KeySpec.literal(ch));
        }
        r2.add(KeySpec.vk("vk:del", "Del", VK_DELETE, 0, 1.0f, false, true));
        r2.add(KeySpec.vk("vk:enter", "↵", VK_RETURN, 0, 1.5f, true, true));
        rows.add(Collections.unmodifiableList(r2));

        // Row 3: Arrows + Home/End + Win/Cmd + Select All/Copy/Paste + Desktop + Esc (total weight 12.5)
        List<KeySpec> r3 = new ArrayList<>(12);
        r3.add(KeySpec.vk("vk:up", "↑", VK_UP, 0, 1.0f, false, true));
        r3.add(KeySpec.vk("vk:down", "↓", VK_DOWN, 0, 1.0f, false, true));
        r3.add(KeySpec.vk("vk:left", "←", VK_LEFT, 0, 1.0f, false, true));
        r3.add(KeySpec.vk("vk:right", "→", VK_RIGHT, 0, 1.0f, false, true));
        r3.add(KeySpec.vk("vk:home", "Home", VK_HOME, 0, 1.0f, false, true));
        r3.add(KeySpec.vk("vk:end", "End", VK_END, 0, 1.0f, false, true));
        r3.add(KeySpec.vk("vk:win", macOs ? "⌘" : "Win", VK_WIN, 0, 1.0f, false, true));
        r3.add(KeySpec.vk("vk:select_all", macOs ? "⌘A" : "Ctrl+A", 'A', primaryMod, 1.0f, false, true));
        r3.add(KeySpec.vk("vk:copy", macOs ? "⌘C" : "Ctrl+C", 'C', primaryMod, 1.0f, false, true));
        r3.add(KeySpec.vk("vk:paste", macOs ? "⌘V" : "Ctrl+V", 'V', primaryMod, 1.0f, false, true));
        if (macOs) {
            r3.add(KeySpec.vk("vk:desktop", "F11", VK_F11, 0, 1.0f, false, true));
        } else {
            r3.add(KeySpec.vk("vk:desktop", "Win+D", 'D', KeyboardShortcut.MOD_WIN, 1.0f, false, true));
        }
        r3.add(KeySpec.vk("vk:esc", "Esc", VK_ESCAPE, 0, 1.5f, false, true));
        rows.add(Collections.unmodifiableList(r3));

        // Row 4: ABC + Space + Switch Window + Close Window + Dock Top/Bottom + System IME + Close (total weight 12.5)
        List<KeySpec> r4 = new ArrayList<>(7);
        r4.add(KeySpec.control("ctrl:page", "ABC", KeyType.TOGGLE_PAGE, 1.6f));
        r4.add(KeySpec.vk("vk:space", "Space", VK_SPACE, 0, 2.9f, false, true));
        if (macOs) {
            r4.add(KeySpec.vk("vk:switch_app", "⌘Tab", VK_TAB, KeyboardShortcut.MOD_WIN, 1.5f, false, true));
            r4.add(KeySpec.vk("vk:close_app", "⌘Q", 'Q', KeyboardShortcut.MOD_WIN, 1.5f, false, true));
        } else {
            r4.add(KeySpec.vk("vk:switch_app", "Alt+Tab", VK_TAB, KeyboardShortcut.MOD_ALT, 1.5f, false, true));
            r4.add(KeySpec.vk("vk:close_app", "Alt+F4", VK_F4, KeyboardShortcut.MOD_ALT, 1.5f, false, true));
        }
        r4.add(KeySpec.control("ctrl:dock", "↑ Top", KeyType.TOGGLE_DOCK_POSITION, 1.6f));
        r4.add(KeySpec.control("ctrl:ime", "IME", KeyType.SYSTEM_IME, 1.9f));
        r4.add(KeySpec.control("ctrl:close", "Close", KeyType.CLOSE, 1.5f));
        rows.add(Collections.unmodifiableList(r4));

        return Collections.unmodifiableList(rows);
    }
}
