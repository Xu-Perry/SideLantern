package com.limelight.ui;

/**
 * Pure JVM geometry and gravity orientation math for the Mobile Stream Radial Control Hub
 * (Dual-Ring Form A). Zero Android framework dependencies so unit tests run directly on the JVM.
 */
public final class RadialControlHubMath {
    // 6 inner slots clockwise starting from top (-90 deg)
    public static final int SLOT_KEYBOARD = 0;   // -90 deg (Top)
    public static final int SLOT_GAMEPAD = 1;    // -30 deg (Top-Right)
    public static final int SLOT_DISPLAY = 2;    // +30 deg (Bottom-Right)
    public static final int SLOT_DISCONNECT = 3; // +90 deg (Bottom)
    public static final int SLOT_CONTROLS = 4;   // +150 deg (Bottom-Left)
    public static final int SLOT_MIC = 5;        // -150 deg (Top-Left)
    public static final int SLOT_COUNT = 6;

    // Nominal Dual-Ring dimensions (dp). Balanced inner disc (238dp, R=119dp, +7dp over 1297671b2)
    // with 75dp inner orbit creates exact +13.8dp top/bottom symmetry against the 32.7dp center
    // halo ring (0.275 * R) while English "Controls" (including 1.15x hover) stays inside the
    // active arc. Outer orbit 151dp preserves the 32dp rim gap.
    public static final float DEFAULT_OUTER_DIAMETER_DP = 238f;
    public static final float MIN_OUTER_DIAMETER_DP = 180f;
    public static final float DEFAULT_MARGIN_DP = 14f;
    public static final float DEADZONE_RADIUS_DP = 30f;
    public static final float MAX_REACH_RADIUS_DP = 229f;
    public static final float INNER_ORBIT_RADIUS_DP = 75f;
    public static final float CENTER_HUB_SIZE_DP = 44f;
    public static final float INNER_SLOT_WIDTH_DP = 62f;
    public static final float INNER_SLOT_HEIGHT_DP = 57f;
    public static final float OUTER_ORBIT_RADIUS_DP = 151f;
    public static final float OUTER_SATELLITE_WIDTH_DP = 60f;
    public static final float OUTER_SATELLITE_HEIGHT_DP = 55f;
    // Covers the 60x55dp satellite label bounds (30dp horizontal half-width, 27.5dp vertical)
    // plus subtle hover clearance.
    public static final float OUTER_SATELLITE_HALF_EXTENT_DP = 32f;
    public static final float OUTER_DIRECT_HIT_RADIUS_DP = 30f;
    public static final float OUTER_HIT_MAX_ANGULAR_DEG = 26f;
    public static final float MIN_USABLE_RADIAL_HEIGHT_DP = 200f;
    public static final float INNER_OUTER_BOUNDARY_RADIUS_DP = 119f;
    public static final float INNER_HALO_RING_RATIO = 0.275f;
    public static final int MAX_OUTER_SATELLITES = 8;

    // Pure JVM orientation constants matching android.content.pm.ActivityInfo.SCREEN_ORIENTATION_*
    public static final int ORIENTATION_UNSPECIFIED = -1;
    public static final int ORIENTATION_LANDSCAPE = 0;
    public static final int ORIENTATION_PORTRAIT = 1;
    public static final int ORIENTATION_REVERSE_LANDSCAPE = 8;

    // Gravity auto-rotation thresholds (normalized g-units)
    public static final double GRAVITY_STANDARD_G = 9.80665;
    public static final double GRAVITY_FLAT_Z_DEADZONE = 0.75;
    public static final double GRAVITY_DOMINANT_AXIS_THRESHOLD = 0.65;
    public static final double GRAVITY_SECONDARY_AXIS_LIMIT = 0.45;
    public static final long GRAVITY_ORIENTATION_DEBOUNCE_MS = 450L;

    /**
     * Immutable 2D float point (pure JVM replacement for PointF).
     */
    public static final class Point2F {
        public final float x;
        public final float y;

        public Point2F(float x, float y) {
            this.x = x;
            this.y = y;
        }
    }

    /**
     * Immutable 2D float rectangle (pure JVM replacement for RectF).
     */
    public static final class Rect2F {
        public final float left;
        public final float top;
        public final float right;
        public final float bottom;

        public Rect2F(float left, float top, float right, float bottom) {
            this.left = left;
            this.top = top;
            this.right = right;
            this.bottom = bottom;
        }

        public float width() {
            return right - left;
        }

        public float height() {
            return bottom - top;
        }

        public float centerX() {
            return (left + right) * 0.5f;
        }

        public float centerY() {
            return (top + bottom) * 0.5f;
        }

        public boolean isEmpty() {
            return left >= right || top >= bottom
                    || !Float.isFinite(left) || !Float.isFinite(top)
                    || !Float.isFinite(right) || !Float.isFinite(bottom);
        }
    }

    /**
     * Immutable per-side window safe-area insets (system bars + display cutout) in pixels.
     */
    public static final class Insets2F {
        public final float left;
        public final float top;
        public final float right;
        public final float bottom;

        public static final Insets2F NONE = new Insets2F(0f, 0f, 0f, 0f);

        public Insets2F(float left, float top, float right, float bottom) {
            this.left = left;
            this.top = top;
            this.right = right;
            this.bottom = bottom;
        }
    }

    /**
     * Harmonically scaled dual-ring pixel metrics matching iOS SLStreamRadialMenuView 1:1.
     */
    public static final class DualRingGeometry {
        public final float scale;
        public final float outerDiameterPx;
        public final float innerRadiusPx;
        public final float innerOrbitRadiusPx;
        public final float outerOrbitRadiusPx;
        public final float outerSatelliteHalfExtentPx;
        public final float outerReachRadiusPx;
        public final float deadzoneRadiusPx;
        public final float outerDirectHitRadiusPx;
        public final float outerMaxReachRadiusPx;
        public final float marginPx;

        DualRingGeometry(float scale,
                         float outerDiameterPx,
                         float innerRadiusPx,
                         float innerOrbitRadiusPx,
                         float outerOrbitRadiusPx,
                         float outerSatelliteHalfExtentPx,
                         float outerReachRadiusPx,
                         float deadzoneRadiusPx,
                         float outerDirectHitRadiusPx,
                         float outerMaxReachRadiusPx,
                         float marginPx) {
            this.scale = scale;
            this.outerDiameterPx = outerDiameterPx;
            this.innerRadiusPx = innerRadiusPx;
            this.innerOrbitRadiusPx = innerOrbitRadiusPx;
            this.outerOrbitRadiusPx = outerOrbitRadiusPx;
            this.outerSatelliteHalfExtentPx = outerSatelliteHalfExtentPx;
            this.outerReachRadiusPx = outerReachRadiusPx;
            this.deadzoneRadiusPx = deadzoneRadiusPx;
            this.outerDirectHitRadiusPx = outerDirectHitRadiusPx;
            this.outerMaxReachRadiusPx = outerMaxReachRadiusPx;
            this.marginPx = marginPx;
        }
    }

    private RadialControlHubMath() {
    }

    /**
     * Wraps an angle in radians into {@code [-pi, +pi)}.
     */
    public static double wrapAngleToPi(double angle) {
        double twoPi = 2.0 * Math.PI;
        double wrapped = (angle + Math.PI) % twoPi;
        if (wrapped < 0.0) {
            wrapped += twoPi;
        }
        return wrapped - Math.PI;
    }

    /**
     * Returns the nominal angle (radians, screen coords: 0 = right, -pi/2 = top, +pi/2 = bottom)
     * for one of the 6 inner slots arranged clockwise from top.
     */
    public static float innerSlotAngleRad(int slot) {
        return (float) (-Math.PI * 0.5 + slot * ((2.0 * Math.PI) / SLOT_COUNT));
    }

    /**
     * Returns whether an inner slot has an expandable outer satellite arc.
     */
    public static boolean innerSlotHasOuterArc(int slot) {
        return slot == SLOT_GAMEPAD
                || slot == SLOT_DISPLAY
                || slot == SLOT_CONTROLS
                || slot == SLOT_MIC;
    }

    /**
     * Returns the number of outer satellites belonging to an inner slot's expanded arc.
     */
    public static int outerSatelliteCountForSlot(int slot) {
        switch (slot) {
            case SLOT_GAMEPAD:
                return 3;
            case SLOT_DISPLAY:
            case SLOT_CONTROLS:
                return 4;
            case SLOT_MIC:
                return 2;
            default:
                return 0;
        }
    }

    /**
     * Returns angular spacing (radians) between adjacent outer satellites matching iOS.
     */
    public static float outerSpacingRadForCount(int count) {
        if (count >= 4) {
            return (float) Math.toRadians(28.5);
        }
        if (count == 3) {
            return (float) Math.toRadians(30.0);
        }
        return (float) Math.toRadians(32.0);
    }

    private static float clampNonNegativeFinite(float value) {
        return (Float.isFinite(value) && value > 0f) ? value : 0f;
    }

    /**
     * Computes the unobstructed radial safe rectangle inside a window by deducting ONLY real
     * per-side system-bar/cutout insets and any visible IME + keyboard dock height (matching
     * iOS {@code safeAreaLayoutGuide.layoutFrame}). Edge margin ({@link #DEFAULT_MARGIN_DP})
     * is applied once later during clamping and arc fanning, never double-charged here.
     */
    public static Rect2F computeSafeBounds(float windowWidthPx,
                                           float windowHeightPx,
                                           float density,
                                           Insets2F systemInsets,
                                           float imeHeightPx,
                                           float dockHeightPx) {
        float safeDensity = (Float.isFinite(density) && density > 0f) ? density : 1f;
        float w = clampNonNegativeFinite(windowWidthPx);
        float h = clampNonNegativeFinite(windowHeightPx);
        if (w <= 0f || h <= 0f) {
            return new Rect2F(0f, 0f, 0f, 0f);
        }

        float insetLeft = clampNonNegativeFinite(systemInsets != null ? systemInsets.left : 0f);
        float insetTop = clampNonNegativeFinite(systemInsets != null ? systemInsets.top : 0f);
        float insetRight = clampNonNegativeFinite(systemInsets != null ? systemInsets.right : 0f);
        float insetBottom = clampNonNegativeFinite(systemInsets != null ? systemInsets.bottom : 0f);

        if (insetLeft + insetRight > w) {
            float s = w / (insetLeft + insetRight);
            insetLeft *= s;
            insetRight *= s;
        }
        if (insetTop + insetBottom > h) {
            float s = h / (insetTop + insetBottom);
            insetTop *= s;
            insetBottom *= s;
        }

        float left = insetLeft;
        float top = insetTop;
        float right = w - insetRight;
        float bottom = h - insetBottom;

        float keyboardReserve = clampNonNegativeFinite(imeHeightPx) + clampNonNegativeFinite(dockHeightPx);
        if (keyboardReserve > 0f) {
            float aboveKeyboardBottom = h - keyboardReserve;
            if (aboveKeyboardBottom < bottom) {
                float minUsableBottom = Math.min(bottom, top + MIN_USABLE_RADIAL_HEIGHT_DP * safeDensity);
                bottom = Math.max(aboveKeyboardBottom, minUsableBottom);
            }
        }

        if (right < left) {
            float cx = (left + right) * 0.5f;
            left = right = cx;
        }
        if (bottom < top) {
            float cy = (top + bottom) * 0.5f;
            top = bottom = cy;
        }
        return new Rect2F(left, top, right, bottom);
    }

    /**
     * Returns whether two radial layout snapshots (safe rectangle + hub anchor) are unchanged
     * within {@code epsilonPx}, so redundant inset callbacks never interrupt in-flight animations.
     */
    public static boolean isLayoutUnchanged(Rect2F currentSafeBounds,
                                            float currentAnchorX,
                                            float currentAnchorY,
                                            Rect2F newSafeBounds,
                                            float newAnchorX,
                                            float newAnchorY,
                                            float epsilonPx) {
        if (currentSafeBounds == null || newSafeBounds == null) {
            return false;
        }
        if (!Float.isFinite(currentAnchorX) || !Float.isFinite(currentAnchorY)
                || !Float.isFinite(newAnchorX) || !Float.isFinite(newAnchorY)) {
            return false;
        }
        float eps = (Float.isFinite(epsilonPx) && epsilonPx >= 0f) ? epsilonPx : 0f;
        return Math.abs(currentSafeBounds.left - newSafeBounds.left) <= eps
                && Math.abs(currentSafeBounds.top - newSafeBounds.top) <= eps
                && Math.abs(currentSafeBounds.right - newSafeBounds.right) <= eps
                && Math.abs(currentSafeBounds.bottom - newSafeBounds.bottom) <= eps
                && Math.abs(currentAnchorX - newAnchorX) <= eps
                && Math.abs(currentAnchorY - newAnchorY) <= eps;
    }

    /**
     * Computes responsive dual-ring scale factor in {@code [0.76, 1.0]} for compact viewports.
     */
    public static float computeResponsiveScale(float boundsWidthPx, float boundsHeightPx, float density) {
        if (!Float.isFinite(boundsWidthPx) || !Float.isFinite(boundsHeightPx)
                || !Float.isFinite(density) || density <= 0f) {
            return 1.0f;
        }
        float minDimDp = Math.min(boundsWidthPx, boundsHeightPx) / density;
        if (minDimDp <= 0f) {
            return 1.0f;
        }
        float nominalReachDp = OUTER_ORBIT_RADIUS_DP + OUTER_SATELLITE_HALF_EXTENT_DP; // 176dp
        float availableReachDp = (minDimDp - DEFAULT_MARGIN_DP * 2f) * 0.5f;
        if (availableReachDp < nominalReachDp) {
            return Math.min(1.0f, Math.max(0.76f, availableReachDp / nominalReachDp));
        }
        return 1.0f;
    }

    /**
     * Computes harmonically scaled dual-ring pixel metrics matching iOS proportions at every
     * screen size ({@code scale == 1.0} on normal phones with safe short dimension >= 380dp).
     */
    public static DualRingGeometry computeDualRingGeometry(Rect2F safeBounds,
                                                           float density,
                                                           float marginPx) {
        float safeDensity = (Float.isFinite(density) && density > 0f) ? density : 1f;
        float safeMargin = (Float.isFinite(marginPx) && marginPx >= 0f)
                ? marginPx
                : DEFAULT_MARGIN_DP * safeDensity;
        float boundsW = (safeBounds != null && !safeBounds.isEmpty()) ? safeBounds.width() : 0f;
        float boundsH = (safeBounds != null && !safeBounds.isEmpty()) ? safeBounds.height() : 0f;
        float scale = (boundsW > 0f && boundsH > 0f)
                ? computeResponsiveScale(boundsW, boundsH, safeDensity)
                : 1.0f;

        float outerDiameterPx = Math.round(DEFAULT_OUTER_DIAMETER_DP * safeDensity * scale);
        float innerRadiusPx = outerDiameterPx * 0.5f;
        float innerOrbitRadiusPx = Math.round(INNER_ORBIT_RADIUS_DP * safeDensity * scale);
        float outerOrbitRadiusPx = Math.round(OUTER_ORBIT_RADIUS_DP * safeDensity * scale);
        float outerSatelliteHalfExtentPx = Math.round(OUTER_SATELLITE_HALF_EXTENT_DP * safeDensity * scale);
        float outerReachRadiusPx = outerOrbitRadiusPx + outerSatelliteHalfExtentPx;
        float deadzoneRadiusPx = DEADZONE_RADIUS_DP * safeDensity * scale;
        float outerDirectHitRadiusPx = OUTER_DIRECT_HIT_RADIUS_DP * safeDensity * scale;
        float outerMaxReachRadiusPx = Math.max(
                outerOrbitRadiusPx + 56f * safeDensity * scale,
                Math.round(MAX_REACH_RADIUS_DP * safeDensity * scale));

        return new DualRingGeometry(
                scale,
                outerDiameterPx,
                innerRadiusPx,
                innerOrbitRadiusPx,
                outerOrbitRadiusPx,
                outerSatelliteHalfExtentPx,
                outerReachRadiusPx,
                deadzoneRadiusPx,
                outerDirectHitRadiusPx,
                outerMaxReachRadiusPx,
                safeMargin);
    }

    /**
     * Clamps a single-ring wheel center inward inside {@code bounds} so the wheel never clips.
     */
    public static Point2F clampCenter(Point2F anchor, Rect2F bounds, float wheelRadius, float margin) {
        if (anchor == null) {
            anchor = new Point2F(0f, 0f);
        }
        if (bounds == null || bounds.isEmpty()) {
            return anchor;
        }
        float safeRadius = (Float.isFinite(wheelRadius) && wheelRadius > 0f) ? wheelRadius : 0f;
        float safeMargin = (Float.isFinite(margin) && margin > 0f) ? margin : 0f;
        float extent = safeRadius + safeMargin;

        float ax = Float.isFinite(anchor.x) ? anchor.x : bounds.centerX();
        float ay = Float.isFinite(anchor.y) ? anchor.y : bounds.centerY();

        float clampedX;
        if (bounds.width() <= extent * 2f) {
            clampedX = bounds.centerX();
        } else {
            float minX = bounds.left + extent;
            float maxX = bounds.right - extent;
            clampedX = Math.min(maxX, Math.max(minX, ax));
        }

        float clampedY;
        if (bounds.height() <= extent * 2f) {
            clampedY = bounds.centerY();
        } else {
            float minY = bounds.top + extent;
            float maxY = bounds.bottom - extent;
            clampedY = Math.min(maxY, Math.max(minY, ay));
        }

        return new Point2F(clampedX, clampedY);
    }

    /**
     * Clamps a dual-ring radial wheel's center inside {@code bounds} so BOTH the inner disc
     * and any expanded outer satellite arc remain inside {@code bounds}.
     */
    public static Point2F clampCenterForDualRing(Point2F anchor,
                                                 Rect2F bounds,
                                                 float innerWheelRadius,
                                                 float outerArcReach,
                                                 float margin) {
        float safeInner = (Float.isFinite(innerWheelRadius) && innerWheelRadius > 0f) ? innerWheelRadius : 0f;
        float safeOuter = (Float.isFinite(outerArcReach) && outerArcReach > 0f) ? outerArcReach : 0f;
        float effectiveRadius = Math.max(safeInner, safeOuter);
        return clampCenter(anchor, bounds, effectiveRadius, margin);
    }

    /**
     * Maps a displacement vector from wheel center to one of {@code slotCount} clockwise sectors
     * starting at top (-90 deg). Returns {@code -1} inside deadzone, beyond maxReach, or on invalid input.
     */
    public static int slotIndexForVector(float dx,
                                         float dy,
                                         float deadzoneRadius,
                                         float maxReachRadius,
                                         int slotCount) {
        if (slotCount <= 0 || !Float.isFinite(dx) || !Float.isFinite(dy)) {
            return -1;
        }
        double dist = Math.hypot(dx, dy);
        double deadzone = (Float.isFinite(deadzoneRadius) && deadzoneRadius > 0f) ? deadzoneRadius : 0.0;
        if (dist < deadzone) {
            return -1;
        }
        if (Float.isFinite(maxReachRadius) && maxReachRadius > 0f && dist > maxReachRadius) {
            return -1;
        }

        double twoPi = 2.0 * Math.PI;
        double sector = twoPi / slotCount;
        double angle = Math.atan2(dy, dx);
        // Slot 0 sits directly at top (-pi/2), increasing clockwise in screen coordinates (+y down).
        double shifted = angle + (Math.PI * 0.5) + (sector * 0.5);
        shifted = shifted % twoPi;
        if (shifted < 0.0) {
            shifted += twoPi;
        }
        int index = (int) Math.floor(shifted / sector);
        if (index < 0) {
            index = 0;
        }
        if (index >= slotCount) {
            index = index % slotCount;
        }
        return index;
    }

    private static double outerArcMaxBoundaryViolation(double centerAngleRad,
                                                       double deltaRad,
                                                       int count,
                                                       double spacingRad,
                                                       float wheelCenterX,
                                                       float wheelCenterY,
                                                       double outerRadius,
                                                       double minX,
                                                       double maxX,
                                                       double minY,
                                                       double maxY) {
        double maxViolation = 0.0;
        double halfCountOffset = 0.5 * (count - 1);
        for (int i = 0; i < count; i++) {
            double angle = centerAngleRad + deltaRad + (i - halfCountOffset) * spacingRad;
            double px = wheelCenterX + outerRadius * Math.cos(angle);
            double py = wheelCenterY + outerRadius * Math.sin(angle);
            if (px < minX) {
                maxViolation = Math.max(maxViolation, minX - px);
            }
            if (px > maxX) {
                maxViolation = Math.max(maxViolation, px - maxX);
            }
            if (py < minY) {
                maxViolation = Math.max(maxViolation, minY - py);
            }
            if (py > maxY) {
                maxViolation = Math.max(maxViolation, py - maxY);
            }
        }
        return maxViolation;
    }

    /**
     * Computes angles (radians, screen coords: 0 = right, -pi/2 = top, +pi/2 = bottom) for {@code count}
     * outer satellite buttons fanned around {@code centerAngleRad}, shifting angularly away from
     * edges of {@code safeBounds} when needed so no satellite clips off-screen.
     *
     * @return number of angles written into {@code outAngles} (0 if invalid input).
     */
    public static int outerSlotAngles(float centerAngleRad,
                                      int count,
                                      float spacingRad,
                                      Point2F wheelCenter,
                                      float outerRadius,
                                      float satelliteHalfExtent,
                                      Rect2F safeBounds,
                                      float margin,
                                      float[] outAngles) {
        if (outAngles == null || outAngles.length < count
                || count <= 0 || count > MAX_OUTER_SATELLITES
                || !Float.isFinite(centerAngleRad) || !Float.isFinite(spacingRad) || spacingRad <= 0f) {
            return 0;
        }

        double bestDelta = 0.0;
        boolean hasBounds = safeBounds != null && !safeBounds.isEmpty()
                && wheelCenter != null
                && Float.isFinite(wheelCenter.x) && Float.isFinite(wheelCenter.y)
                && Float.isFinite(outerRadius) && outerRadius > 0f;

        if (hasBounds) {
            double safeHalf = (Float.isFinite(satelliteHalfExtent) && satelliteHalfExtent > 0f) ? satelliteHalfExtent : 0.0;
            double safeMargin = (Float.isFinite(margin) && margin > 0f) ? margin : 0.0;
            double inset = safeHalf + safeMargin;

            double minX = safeBounds.left + inset;
            double maxX = safeBounds.right - inset;
            if (minX > maxX) {
                minX = maxX = safeBounds.centerX();
            }
            double minY = safeBounds.top + inset;
            double maxY = safeBounds.bottom - inset;
            if (minY > maxY) {
                minY = maxY = safeBounds.centerY();
            }

            double bestViolation = outerArcMaxBoundaryViolation(
                    centerAngleRad, 0.0, count, spacingRad,
                    wheelCenter.x, wheelCenter.y, outerRadius,
                    minX, maxX, minY, maxY);

            if (bestViolation > 0.01) {
                // Search smallest angular shift (up to +/-90 deg in 2-deg steps) keeping all satellites inside safeBounds.
                final double stepRad = 2.0 * Math.PI / 180.0;
                for (int step = 1; step <= 45; step++) {
                    double[] candidates = new double[]{step * stepRad, -step * stepRad};
                    boolean foundFit = false;
                    for (int c = 0; c < 2; c++) {
                        double cand = candidates[c];
                        double v = outerArcMaxBoundaryViolation(
                                centerAngleRad, cand, count, spacingRad,
                                wheelCenter.x, wheelCenter.y, outerRadius,
                                minX, maxX, minY, maxY);
                        if (v < bestViolation - 0.001) {
                            bestViolation = v;
                            bestDelta = cand;
                        }
                        if (v <= 0.01) {
                            bestDelta = cand;
                            foundFit = true;
                            break;
                        }
                    }
                    if (foundFit) {
                        break;
                    }
                }
            }
        }

        double halfCountOffset = 0.5 * (count - 1);
        for (int i = 0; i < count; i++) {
            double angle = centerAngleRad + bestDelta + (i - halfCountOffset) * spacingRad;
            outAngles[i] = (float) angle;
        }
        return count;
    }

    /**
     * Hit-tests a pointer location against the static mathematical target centers of outer
     * satellites on the outer orbit ({@code wheelCenter + outerRadius * (cos(angle), sin(angle))}).
     *
     * <p>Always computes target centers from {@code outerAngles} rather than animated view
     * coordinates so satellites springing out from an inner slot cannot trigger spurious
     * mid-animation hits over the inner wheel.
     *
     * @return zero-based satellite index in {@code [0, count - 1]}, or {@code -1} when no
     *         satellite target center lies within {@code directHitRadiusPx}.
     */
    public static int directOuterSatelliteIndexForPoint(Point2F point,
                                                        Point2F wheelCenter,
                                                        float[] outerAngles,
                                                        int count,
                                                        float outerRadius,
                                                        float directHitRadiusPx) {
        if (point == null || wheelCenter == null || outerAngles == null
                || count <= 0
                || !Float.isFinite(point.x) || !Float.isFinite(point.y)
                || !Float.isFinite(wheelCenter.x) || !Float.isFinite(wheelCenter.y)
                || !Float.isFinite(outerRadius) || outerRadius <= 0f
                || !Float.isFinite(directHitRadiusPx) || directHitRadiusPx <= 0f) {
            return -1;
        }
        int limit = Math.min(count, outerAngles.length);
        int closest = -1;
        float bestDist = directHitRadiusPx;
        for (int i = 0; i < limit; i++) {
            if (!Float.isFinite(outerAngles[i])) {
                continue;
            }
            float satCx = wheelCenter.x + outerRadius * (float) Math.cos(outerAngles[i]);
            float satCy = wheelCenter.y + outerRadius * (float) Math.sin(outerAngles[i]);
            float d = (float) Math.hypot(point.x - satCx, point.y - satCy);
            if (d <= bestDist) {
                bestDist = d;
                closest = i;
            }
        }
        return closest;
    }

    /**
     * Hit-tests a pointer location against an active outer satellite arc.
     *
     * @return zero-based satellite index in {@code [0, count - 1]}, or {@code -1} when outside the outer arc.
     */
    public static int outerSlotIndexForPoint(Point2F point,
                                             Point2F wheelCenter,
                                             float[] outerAngles,
                                             int count,
                                             float outerRadius,
                                             float innerBoundaryRadius,
                                             float maxReachRadius,
                                             float maxAngularDistanceRad) {
        if (point == null || wheelCenter == null || outerAngles == null
                || count <= 0 || outerAngles.length < count
                || !Float.isFinite(point.x) || !Float.isFinite(point.y)
                || !Float.isFinite(wheelCenter.x) || !Float.isFinite(wheelCenter.y)) {
            return -1;
        }

        double dx = point.x - wheelCenter.x;
        double dy = point.y - wheelCenter.y;
        double dist = Math.hypot(dx, dy);

        double innerBound = (Float.isFinite(innerBoundaryRadius) && innerBoundaryRadius > 0f) ? innerBoundaryRadius : 0.0;
        if (dist < innerBound) {
            return -1;
        }
        if (Float.isFinite(maxReachRadius) && maxReachRadius > 0f && dist > maxReachRadius) {
            return -1;
        }

        double pointAngle = Math.atan2(dy, dx);
        double maxAngular = (Float.isFinite(maxAngularDistanceRad) && maxAngularDistanceRad > 0f)
                ? maxAngularDistanceRad
                : (28.0 * Math.PI / 180.0);

        int bestIndex = -1;
        double bestAbsDiff = maxAngular + 1e-6;
        for (int i = 0; i < count; i++) {
            if (!Float.isFinite(outerAngles[i])) {
                continue;
            }
            double diff = Math.abs(wrapAngleToPi(pointAngle - outerAngles[i]));
            if (diff <= maxAngular && diff < bestAbsDiff) {
                bestAbsDiff = diff;
                bestIndex = i;
            }
        }
        return bestIndex;
    }

    /**
     * Unified outer-satellite hit test shared by both tap and slide gestures.
     *
     * <p>Rejects any pointer inside {@code innerBoundaryRadius} so outer satellite targets can
     * never steal inner-wheel taps or drags on compact viewports, while checking static orbit
     * target centers first and falling back to angular sector matching out to {@code maxReachRadius}.
     */
    public static int resolveOuterSatelliteHit(Point2F point,
                                               Point2F wheelCenter,
                                               float[] outerAngles,
                                               int count,
                                               float outerRadius,
                                               float directHitRadiusPx,
                                               float innerBoundaryRadius,
                                               float maxReachRadius,
                                               float maxAngularDistanceRad) {
        if (point == null || wheelCenter == null || outerAngles == null
                || count <= 0
                || !Float.isFinite(point.x) || !Float.isFinite(point.y)
                || !Float.isFinite(wheelCenter.x) || !Float.isFinite(wheelCenter.y)) {
            return -1;
        }
        double dist = Math.hypot(point.x - wheelCenter.x, point.y - wheelCenter.y);
        double innerBound = (Float.isFinite(innerBoundaryRadius) && innerBoundaryRadius > 0f)
                ? innerBoundaryRadius : 0.0;
        if (dist < innerBound) {
            return -1;
        }
        int direct = directOuterSatelliteIndexForPoint(
                point, wheelCenter, outerAngles, count, outerRadius, directHitRadiusPx);
        if (direct >= 0) {
            return direct;
        }
        return outerSlotIndexForPoint(
                point, wheelCenter, outerAngles, count, outerRadius,
                innerBoundaryRadius, maxReachRadius, maxAngularDistanceRad);
    }

    /**
     * Computes target Android orientation from normalized Android accelerometer values (in g-units,
     * i.e. {@code rawAccel / 9.80665}, where upright portrait has {@code y ~ +1.0}, 90 deg CCW
     * landscape has {@code x ~ +1.0}, 90 deg CW reverse-landscape has {@code x ~ -1.0}, and flat
     * table/bed has {@code |z| ~ 1.0}).
     *
     * <p>Applies a flat-surface deadzone ({@code |z| > 0.75}) and hysteresis ({@code dominant > 0.65},
     * {@code secondary < 0.45}). Upside-down portrait ({@code y < -0.65}) is ignored.
     *
     * @param x       Normalized device X-axis acceleration in g-units.
     * @param y       Normalized device Y-axis acceleration in g-units.
     * @param z       Normalized device Z-axis acceleration in g-units.
     * @param current Current orientation constant returned unchanged inside deadzones.
     * @return One of {@link #ORIENTATION_PORTRAIT}, {@link #ORIENTATION_LANDSCAPE},
     *         {@link #ORIENTATION_REVERSE_LANDSCAPE}, or {@code current}.
     */
    public static int targetOrientationForAcceleration(double x, double y, double z, int current) {
        if (!Double.isFinite(x) || !Double.isFinite(y) || !Double.isFinite(z)) {
            return current;
        }

        // Flat-on-table / lying-face-up deadzone: preserve current orientation.
        if (Math.abs(z) > GRAVITY_FLAT_Z_DEADZONE) {
            return current;
        }

        // Landscape with hysteresis:
        // - 90 deg CCW (top/camera left) => Android accel +X => SCREEN_ORIENTATION_LANDSCAPE
        // - 90 deg CW  (top/camera right) => Android accel -X => SCREEN_ORIENTATION_REVERSE_LANDSCAPE
        if (Math.abs(x) > GRAVITY_DOMINANT_AXIS_THRESHOLD && Math.abs(y) < GRAVITY_SECONDARY_AXIS_LIMIT) {
            return (x > 0.0) ? ORIENTATION_LANDSCAPE : ORIENTATION_REVERSE_LANDSCAPE;
        }

        // Portrait upright with hysteresis (ignore upside-down portrait y < -0.65).
        if (y > GRAVITY_DOMINANT_AXIS_THRESHOLD && Math.abs(x) < GRAVITY_SECONDARY_AXIS_LIMIT) {
            return ORIENTATION_PORTRAIT;
        }

        return current;
    }
}
