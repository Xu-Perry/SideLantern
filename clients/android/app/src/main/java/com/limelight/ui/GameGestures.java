package com.limelight.ui;

public interface GameGestures {
    void toggleKeyboard();

    /**
     * Request opening the in-stream settings sidebar from a physical gamepad shortcut combo.
     */
    default void openSidebarFromGamepad() {}

    /**
     * Request opening or closing the Android TV on-screen keyboard from a physical gamepad combo.
     */
    default void toggleTvKeyboardFromGamepad() {}
}
