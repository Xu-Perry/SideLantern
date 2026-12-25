package com.limelight.ui;

import java.util.HashSet;
import java.util.Objects;
import java.util.Set;

/**
 * Pure JVM layout geometry and touch hit-testing helper for mobile portrait streaming.
 *
 * <p>Implements the cross-platform Top-Anchor Portrait Mode rules:
 * <ul>
 *   <li>Active only when NOT Android TV / Leanback ({@code !isTv}), the container is portrait
 *       ({@code containerHeight > containerWidth}), and the video aspect ratio is strictly wider
 *       than the container aspect ratio ({@code videoWidth / videoHeight > containerWidth / containerHeight}).</li>
 *   <li>Anchors the exact aspect-fit video frame to {@code width = containerWidth},
 *       {@code height = round(containerWidth * videoHeight / videoWidth)}, and
 *       {@code top = topSafeInset}, clamped so {@code top + height <= containerHeight}.</li>
 *   <li>Exposes the remaining area below the video ({@code [top + height .. containerHeight]})
 *       as the bottom dark trackpad area.</li>
 *   <li>Non-matching cases (landscape, portrait virtual displays with {@code videoAspect <= containerAspect},
 *       and Android TV) preserve centered aspect-fit geometry.</li>
 * </ul>
 *
 * <p>Zero Android framework dependencies so unit tests run directly on the JVM.
 */
public final class PortraitStreamLayout {

    /**
     * Immutable integer rectangle in parent container pixel coordinates.
     */
    public static final class RectI {
        public final int left;
        public final int top;
        public final int width;
        public final int height;

        public RectI(int left, int top, int width, int height) {
            this.left = left;
            this.top = top;
            this.width = Math.max(0, width);
            this.height = Math.max(0, height);
        }

        public int right() {
            return left + width;
        }

        public int bottom() {
            return top + height;
        }

        public boolean isEmpty() {
            return width <= 0 || height <= 0;
        }

        /**
         * Inclusive containment check so exact edges map cleanly to normalized {@code 0.0 / 1.0}.
         */
        public boolean contains(float x, float y) {
            if (isEmpty() || !Float.isFinite(x) || !Float.isFinite(y)) {
                return false;
            }
            return x >= left && x <= right() && y >= top && y <= bottom();
        }

        @Override
        public boolean equals(Object o) {
            if (this == o) return true;
            if (!(o instanceof RectI)) return false;
            RectI rectI = (RectI) o;
            return left == rectI.left
                    && top == rectI.top
                    && width == rectI.width
                    && height == rectI.height;
        }

        @Override
        public int hashCode() {
            return Objects.hash(left, top, width, height);
        }

        @Override
        public String toString() {
            return "RectI{left=" + left + ", top=" + top
                    + ", width=" + width + ", height=" + height + "}";
        }
    }

    /**
     * Immutable computed stream layout result for a given container, video size, and safe inset.
     */
    public static final class Result {
        public static final Result EMPTY = new Result(
                false,
                new RectI(0, 0, 0, 0),
                new RectI(0, 0, 0, 0),
                0,
                0,
                0,
                0,
                0);

        public final boolean topAnchored;
        public final RectI videoFrame;
        public final RectI bottomDarkArea;
        public final int topSafeInset;
        public final int containerWidth;
        public final int containerHeight;
        public final int videoWidth;
        public final int videoHeight;

        Result(boolean topAnchored,
               RectI videoFrame,
               RectI bottomDarkArea,
               int topSafeInset,
               int containerWidth,
               int containerHeight,
               int videoWidth,
               int videoHeight) {
            this.topAnchored = topAnchored;
            this.videoFrame = videoFrame;
            this.bottomDarkArea = bottomDarkArea;
            this.topSafeInset = topSafeInset;
            this.containerWidth = containerWidth;
            this.containerHeight = containerHeight;
            this.videoWidth = videoWidth;
            this.videoHeight = videoHeight;
        }

        /**
         * Returns whether a point in parent container coordinates lies inside the rendered video frame.
         */
        public boolean isPointInVideoFrame(float x, float y) {
            return videoFrame.contains(x, y);
        }

        /**
         * Returns whether a point in parent container coordinates lies inside the bottom dark area.
         */
        public boolean isPointInBottomDarkArea(float x, float y) {
            if (!topAnchored || bottomDarkArea.isEmpty() || !Float.isFinite(x) || !Float.isFinite(y)) {
                return false;
            }
            return x >= bottomDarkArea.left
                    && x <= bottomDarkArea.right()
                    && y > videoFrame.bottom()
                    && y <= bottomDarkArea.bottom();
        }

        /**
         * Returns whether a point in parent container coordinates is accepted by Trackpad /
         * Relative Touch mode.
         *
         * <p>In Top-Anchor Portrait Mode, both the video frame and the bottom dark area are
         * accepted while the top safe-area inset is excluded. In centered mode, the full
         * container bounds are accepted to preserve existing trackpad behavior.
         */
        public boolean isPointInTrackpadArea(float x, float y) {
            if (!Float.isFinite(x) || !Float.isFinite(y)
                    || containerWidth <= 0 || containerHeight <= 0) {
                return false;
            }
            if (topAnchored) {
                return isPointInVideoFrame(x, y) || isPointInBottomDarkArea(x, y);
            }
            return x >= 0f && x <= containerWidth && y >= 0f && y <= containerHeight;
        }

        /**
         * Maps a parent container coordinate strictly within the rendered video frame into
         * normalized {@code [0.0, 1.0]} video coordinates. Returns {@code null} when the point
         * falls outside the video frame (e.g., top safe inset or bottom dark area).
         */
        public float[] mapTouchToNormalizedVideo(float x, float y) {
            return mapPointToNormalizedVideo(videoFrame, x, y);
        }

        @Override
        public boolean equals(Object o) {
            if (this == o) return true;
            if (!(o instanceof Result)) return false;
            Result result = (Result) o;
            return topAnchored == result.topAnchored
                    && topSafeInset == result.topSafeInset
                    && containerWidth == result.containerWidth
                    && containerHeight == result.containerHeight
                    && videoWidth == result.videoWidth
                    && videoHeight == result.videoHeight
                    && videoFrame.equals(result.videoFrame)
                    && bottomDarkArea.equals(result.bottomDarkArea);
        }

        @Override
        public int hashCode() {
            return Objects.hash(
                    topAnchored,
                    videoFrame,
                    bottomDarkArea,
                    topSafeInset,
                    containerWidth,
                    containerHeight,
                    videoWidth,
                    videoHeight);
        }

        @Override
        public String toString() {
            return "Result{topAnchored=" + topAnchored
                    + ", videoFrame=" + videoFrame
                    + ", bottomDarkArea=" + bottomDarkArea
                    + ", topSafeInset=" + topSafeInset
                    + ", container=" + containerWidth + "x" + containerHeight
                    + ", video=" + videoWidth + "x" + videoHeight + "}";
        }
    }

    private PortraitStreamLayout() {
    }

    /**
     * Returns whether Top-Anchor Portrait Mode should activate for the given dimensions and device type.
     * Uses exact integer cross-multiplication to avoid floating-point rounding drift.
     */
    public static boolean shouldTopAnchor(int containerWidth,
                                          int containerHeight,
                                          int videoWidth,
                                          int videoHeight,
                                          boolean isTv) {
        if (isTv || containerWidth <= 0 || containerHeight <= 0
                || videoWidth <= 0 || videoHeight <= 0) {
            return false;
        }
        if (containerHeight <= containerWidth) {
            return false;
        }
        return ((long) videoWidth * (long) containerHeight)
                > ((long) containerWidth * (long) videoHeight);
    }

    /**
     * Computes the video frame and bottom dark area geometry in container pixel coordinates.
     *
     * @param containerWidth  Width of the stream container view in pixels.
     * @param containerHeight Height of the stream container view in pixels.
     * @param videoWidth      Source video stream width in pixels.
     * @param videoHeight     Source video stream height in pixels.
     * @param topSafeInset    Top safe-area inset (max of status bar and display cutout) in pixels.
     * @param isTv            True on Android TV / Leanback devices (always preserves centered mode).
     * @return Immutable layout result describing rendered frame, dark area, and mode.
     */
    public static Result compute(int containerWidth,
                                 int containerHeight,
                                 int videoWidth,
                                 int videoHeight,
                                 int topSafeInset,
                                 boolean isTv) {
        if (containerWidth <= 0 || containerHeight <= 0
                || videoWidth <= 0 || videoHeight <= 0) {
            return Result.EMPTY;
        }

        int safeTop = Math.max(0, topSafeInset);
        if (shouldTopAnchor(containerWidth, containerHeight, videoWidth, videoHeight, isTv)) {
            int renderedWidth = containerWidth;
            int renderedHeight = (int) Math.round(
                    (double) containerWidth * ((double) videoHeight / (double) videoWidth));
            if (renderedHeight < 1) {
                renderedHeight = 1;
            }
            if (renderedHeight > containerHeight) {
                renderedHeight = containerHeight;
            }

            int topY = safeTop;
            // Overflow-safe check: renderedHeight is clamped to [1, containerHeight]
            if (topY > containerHeight - renderedHeight) {
                topY = Math.max(0, containerHeight - renderedHeight);
            }

            RectI videoFrame = new RectI(0, topY, renderedWidth, renderedHeight);
            int darkTop = videoFrame.bottom();
            int darkHeight = Math.max(0, containerHeight - darkTop);
            RectI bottomDarkArea = new RectI(0, darkTop, containerWidth, darkHeight);
            return new Result(
                    true,
                    videoFrame,
                    bottomDarkArea,
                    safeTop,
                    containerWidth,
                    containerHeight,
                    videoWidth,
                    videoHeight);
        }

        // Centered aspect-fit fallback for landscape, portrait virtual displays, and Android TV.
        int renderedWidth;
        int renderedHeight;
        if ((long) containerWidth * (long) videoHeight
                > (long) containerHeight * (long) videoWidth) {
            renderedHeight = containerHeight;
            renderedWidth = (int) Math.round(
                    (double) containerHeight * ((double) videoWidth / (double) videoHeight));
        } else {
            renderedWidth = containerWidth;
            renderedHeight = (int) Math.round(
                    (double) containerWidth * ((double) videoHeight / (double) videoWidth));
        }
        renderedWidth = Math.max(1, Math.min(containerWidth, renderedWidth));
        renderedHeight = Math.max(1, Math.min(containerHeight, renderedHeight));

        int left = (containerWidth - renderedWidth) / 2;
        int top = (containerHeight - renderedHeight) / 2;
        RectI videoFrame = new RectI(left, top, renderedWidth, renderedHeight);
        RectI bottomDarkArea = new RectI(0, containerHeight, containerWidth, 0);
        return new Result(
                false,
                videoFrame,
                bottomDarkArea,
                safeTop,
                containerWidth,
                containerHeight,
                videoWidth,
                videoHeight);
    }

    /**
     * Maps {@code (x, y)} strictly inside {@code videoFrame} to normalized {@code [0.0, 1.0]}
     * coordinates. Returns {@code null} if the point lies outside {@code videoFrame}.
     */
    public static float[] mapPointToNormalizedVideo(RectI videoFrame, float x, float y) {
        if (videoFrame == null || !videoFrame.contains(x, y)) {
            return null;
        }
        float normX = (x - videoFrame.left) / (float) videoFrame.width;
        float normY = (y - videoFrame.top) / (float) videoFrame.height;
        return new float[] { normX, normY };
    }

    /**
     * Returns whether {@code (localX, localY)} lies inclusively within a local video rectangle
     * {@code [0..width] x [0..height]}.
     */
    public static boolean isPointInLocalVideoBounds(float localX,
                                                    float localY,
                                                    float width,
                                                    float height) {
        if (width <= 0f || height <= 0f
                || !Float.isFinite(localX) || !Float.isFinite(localY)
                || !Float.isFinite(width) || !Float.isFinite(height)) {
            return false;
        }
        return localX >= 0f && localX <= width && localY >= 0f && localY <= height;
    }

    /**
     * Pure JVM tracker for active pointer IDs that originated inside the video frame
     * (used by pen/stylus events and stylus fallback so unpaired moves/ups/hovers outside
     * the video frame never emit phantom clamped inputs).
     */
    public static final class ActivePointerTracker {
        private final Set<Integer> trackedIds = new HashSet<>();

        /**
         * Tracks {@code pointerId} on DOWN when inside the video bounds.
         *
         * @return true if the pointer started inside bounds and is now tracked.
         */
        public boolean onDown(int pointerId, boolean inBounds) {
            if (!inBounds) {
                trackedIds.remove(pointerId);
                return false;
            }
            trackedIds.add(pointerId);
            return true;
        }

        /**
         * Returns whether {@code pointerId} is currently tracked from an in-bounds DOWN.
         */
        public boolean isTracked(int pointerId) {
            return trackedIds.contains(pointerId);
        }

        /**
         * Removes {@code pointerId} on UP/POINTER_UP.
         *
         * @return true if the pointer was tracked and should emit its UP event.
         */
        public boolean onUp(int pointerId) {
            return trackedIds.remove(pointerId);
        }

        /**
         * Clears all tracked pointers on CANCEL.
         *
         * @return true if at least one tracked pointer was active.
         */
        public boolean onCancel() {
            boolean hadActive = !trackedIds.isEmpty();
            trackedIds.clear();
            return hadActive;
        }

        public boolean isEmpty() {
            return trackedIds.isEmpty();
        }

        public void clear() {
            trackedIds.clear();
        }
    }

    /**
     * Routing decision returned by {@link PenEventRouter}.
     */
    public enum PenRoute {
        SEND_PEN,
        SWALLOW,
        FALLBACK
    }

    /**
     * Pure JVM router for stylus/pen events that distinguishes:
     * <ul>
     *   <li>active pen pointers (started inside video bounds and accepted by the host),</li>
     *   <li>explicitly ignored out-of-video pen pointers (started in top safe inset or bottom dark area), and</li>
     *   <li>untracked pointers (e.g., hosts returning {@code LI_ERR_UNSUPPORTED} so stylus fallback owns them).</li>
     * </ul>
     *
     * <p>This ensures {@code LI_ERR_UNSUPPORTED} hosts never have {@code MOVE}, {@code UP}, or
     * {@code CANCEL} swallowed after stylus fallback receives the initial {@code DOWN}.
     */
    public static final class PenEventRouter {
        private final Set<Integer> activePenIds = new HashSet<>();
        private final Set<Integer> ignoredPenIds = new HashSet<>();

        public PenRoute routeDown(int pointerId, boolean inBounds) {
            if (!inBounds) {
                activePenIds.remove(pointerId);
                ignoredPenIds.add(pointerId);
                return PenRoute.SWALLOW;
            }
            ignoredPenIds.remove(pointerId);
            return PenRoute.SEND_PEN;
        }

        public void onDownSendResult(int pointerId, boolean supported) {
            if (supported) {
                ignoredPenIds.remove(pointerId);
                activePenIds.add(pointerId);
            } else {
                activePenIds.remove(pointerId);
                ignoredPenIds.remove(pointerId);
            }
        }

        public PenRoute routeMove(int pointerId) {
            if (activePenIds.contains(pointerId)) {
                return PenRoute.SEND_PEN;
            }
            if (ignoredPenIds.contains(pointerId)) {
                return PenRoute.SWALLOW;
            }
            return PenRoute.FALLBACK;
        }

        public PenRoute routeUp(int pointerId) {
            if (activePenIds.remove(pointerId)) {
                return PenRoute.SEND_PEN;
            }
            if (ignoredPenIds.remove(pointerId)) {
                return PenRoute.SWALLOW;
            }
            return PenRoute.FALLBACK;
        }

        public PenRoute routeCancel(boolean topAnchored, boolean fallbackHasActive) {
            boolean hadActivePen = !activePenIds.isEmpty();
            activePenIds.clear();
            ignoredPenIds.clear();
            if (hadActivePen) {
                return PenRoute.SEND_PEN;
            }
            if (fallbackHasActive) {
                return PenRoute.FALLBACK;
            }
            return topAnchored ? PenRoute.SWALLOW : PenRoute.SEND_PEN;
        }

        public PenRoute routeHover(boolean inBounds) {
            return inBounds ? PenRoute.SEND_PEN : PenRoute.SWALLOW;
        }

        public boolean hasActivePen() {
            return !activePenIds.isEmpty();
        }

        public boolean isIgnored(int pointerId) {
            return ignoredPenIds.contains(pointerId);
        }

        public void clear() {
            activePenIds.clear();
            ignoredPenIds.clear();
        }
    }

    /**
     * Decision returned by {@link FingerPointerFilter#onEvent}.
     */
    public static final class FingerEventDecision {
        public static final FingerEventDecision DROP = new FingerEventDecision(true, -1, 0);

        public final boolean consume;
        public final int actionMasked;
        public final int activePointerCount;

        FingerEventDecision(boolean consume, int actionMasked, int activePointerCount) {
            this.consume = consume;
            this.actionMasked = actionMasked;
            this.activePointerCount = activePointerCount;
        }
    }

    /**
     * Pure JVM pre-filter for Touchscreen/Absolute finger pointers that keeps out-of-video
     * pointers (e.g. a thumb resting in the bottom dark area or top safe inset) out of
     * {@code StreamTouchGestureStateMachine} while preserving full lifecycle completion
     * for pointers that originated inside the video frame.
     *
     * <p>Action constants mirror {@code android.view.MotionEvent.ACTION_*} so JVM tests
     * run without Android stubs.
     */
    public static final class FingerPointerFilter {
        public static final int ACTION_DOWN = 0;
        public static final int ACTION_UP = 1;
        public static final int ACTION_MOVE = 2;
        public static final int ACTION_CANCEL = 3;
        public static final int ACTION_POINTER_DOWN = 5;
        public static final int ACTION_POINTER_UP = 6;

        private final Set<Integer> ignoredIds = new HashSet<>();

        /**
         * Filters and rewrites a finger event before it enters the gesture state machine.
         *
         * @param actionMasked          Masked motion event action.
         * @param actionPointerId       Pointer ID for DOWN/UP actions.
         * @param actionPointerInBounds Whether the action pointer lies inside the video frame.
         * @param rawPointerCount       Total pointer count in the raw motion event.
         * @param ignoredCountInEvent   Count of pointers in the raw event currently ignored.
         * @return Decision indicating whether to drop or dispatch with rewritten action/count.
         */
        public FingerEventDecision onEvent(int actionMasked,
                                           int actionPointerId,
                                           boolean actionPointerInBounds,
                                           int rawPointerCount,
                                           int ignoredCountInEvent) {
            if (actionMasked == ACTION_CANCEL) {
                ignoredIds.clear();
                return new FingerEventDecision(false, ACTION_CANCEL, Math.max(0, rawPointerCount));
            }

            if (actionMasked == ACTION_DOWN || actionMasked == ACTION_POINTER_DOWN) {
                if (!actionPointerInBounds) {
                    ignoredIds.add(actionPointerId);
                    return FingerEventDecision.DROP;
                }
                boolean removedStale = ignoredIds.remove(actionPointerId);
                int effectiveIgnored = removedStale ? Math.max(0, ignoredCountInEvent - 1) : ignoredCountInEvent;
                int activeCount = Math.max(1, rawPointerCount - effectiveIgnored);
                int effectiveAction = (activeCount == 1) ? ACTION_DOWN : ACTION_POINTER_DOWN;
                return new FingerEventDecision(false, effectiveAction, activeCount);
            }

            if (actionMasked == ACTION_UP || actionMasked == ACTION_POINTER_UP) {
                boolean wasIgnored = ignoredIds.remove(actionPointerId);
                if (actionMasked == ACTION_UP) {
                    ignoredIds.clear();
                }
                if (wasIgnored) {
                    return FingerEventDecision.DROP;
                }
                int activeBeforeLift = Math.max(1, rawPointerCount - ignoredCountInEvent);
                int effectiveAction = (activeBeforeLift == 1) ? ACTION_UP : ACTION_POINTER_UP;
                return new FingerEventDecision(false, effectiveAction, activeBeforeLift);
            }

            if (actionMasked == ACTION_MOVE) {
                int activeCount = rawPointerCount - ignoredCountInEvent;
                if (activeCount <= 0) {
                    return FingerEventDecision.DROP;
                }
                return new FingerEventDecision(false, ACTION_MOVE, activeCount);
            }

            return new FingerEventDecision(false, actionMasked, Math.max(0, rawPointerCount - ignoredCountInEvent));
        }

        public boolean isIgnored(int pointerId) {
            return ignoredIds.contains(pointerId);
        }

        public boolean hasIgnored() {
            return !ignoredIds.isEmpty();
        }

        public void clear() {
            ignoredIds.clear();
        }
    }
}
