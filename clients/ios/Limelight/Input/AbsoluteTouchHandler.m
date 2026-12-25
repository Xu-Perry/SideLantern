//
//  AbsoluteTouchHandler.m
//  Moonlight
//
//  Created by Cameron Gutman on 11/1/20.
//  Copyright © 2020 Moonlight Game Streaming Project. All rights reserved.
//

#import "AbsoluteTouchHandler.h"

#include <Limelight.h>

// How long the fingers must be stationary to start a right click
#define LONG_PRESS_ACTIVATION_DELAY 0.650f

// How far the finger can move before it cancels a right click
#define LONG_PRESS_ACTIVATION_DELTA 0.01f

// How long the double tap deadzone stays in effect between touch up and touch down
#define DOUBLE_TAP_DEAD_ZONE_DELAY 0.250f

// How far the finger can move before it can override the double tap deadzone
#define DOUBLE_TAP_DEAD_ZONE_DELTA 0.025f

@implementation AbsoluteTouchHandler {
    __weak StreamView* view;
    
    NSTimer* longPressTimer;
    UITouch* lastTouchDown;
    CGPoint lastTouchDownLocation;
    UITouch* lastTouchUp;
    CGPoint lastTouchUpLocation;
    BOOL leftButtonDown;
    BOOL rightButtonDown;
}

- (id)initWithView:(StreamView*)view {
    self = [self init];
    self->view = view;
    return self;
}

- (void)onLongPressStart:(NSTimer*)timer {
    if (timer != longPressTimer || !leftButtonDown) return;
    longPressTimer = nil;
    // Raise the left click and start a right click
    LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_LEFT);
    LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_RIGHT);
    leftButtonDown = NO;
    rightButtonDown = YES;
}

- (void)releaseButtons {
    if (leftButtonDown) LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_LEFT);
    if (rightButtonDown) LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_RIGHT);
    leftButtonDown = rightButtonDown = NO;
}

- (void)cancelTouches {
    [longPressTimer invalidate];
    longPressTimer = nil;
    [self releaseButtons];
    lastTouchDown = lastTouchUp = nil;
}

- (NSSet<UITouch *> *)activeStreamTouchesForEvent:(UIEvent *)event {
#if !TARGET_OS_TV
    if ([view respondsToSelector:@selector(nonControlTouchesFromEvent:)]) {
        return [view nonControlTouchesFromEvent:event];
    }
#endif
    return [event allTouches];
}

- (NSSet<UITouch *> *)filteredStreamTouches:(NSSet<UITouch *> *)touches {
#if !TARGET_OS_TV
    if ([view respondsToSelector:@selector(nonControlTouchesFromSet:)]) {
        return [view nonControlTouchesFromSet:touches];
    }
#endif
    return touches;
}

- (void)touchesBegan:(NSSet *)touches withEvent:(UIEvent *)event {
    NSSet<UITouch *> *streamTouches = [self filteredStreamTouches:touches];
    if (streamTouches.count == 0) {
        return;
    }
    CGRect videoFrame = [view getVideoAreaFrame];
    NSMutableSet<UITouch *> *inVideoTouches = [NSMutableSet set];
    for (UITouch *candidate in streamTouches) {
        if (SLPointIsInsideVideoFrame([candidate locationInView:view], videoFrame)) {
            [inVideoTouches addObject:candidate];
        }
    }
    // Ignore touches that start outside the rendered video frame (e.g. top safe area
    // or bottom dark area) so they never clamp into phantom clicks on desktop edges.
    if (inVideoTouches.count == 0) {
        return;
    }
    NSSet<UITouch *> *allTouches = [self activeStreamTouchesForEvent:event];
    NSUInteger activeInVideoCount = 0;
    for (UITouch *candidate in allTouches) {
        if (candidate == lastTouchDown || SLPointIsInsideVideoFrame([candidate locationInView:view], videoFrame)) {
            activeInVideoCount++;
        }
    }
    // Ignore touch down events with more than one finger inside the video area
    if (activeInVideoCount > 1 || inVideoTouches.count > 1) {
        [self cancelTouches];
        return;
    }

    UITouch* touch = [inVideoTouches anyObject];
    CGPoint touchLocation = [touch locationInView:view];
    CGSize metricSize = (!CGRectIsEmpty(videoFrame) && videoFrame.size.width > 0.0 && videoFrame.size.height > 0.0)
        ? videoFrame.size
        : view.bounds.size;

    // Don't reposition for finger down events within the deadzone. This makes double-clicking easier.
    if (lastTouchUp == nil || touch.timestamp - lastTouchUp.timestamp > DOUBLE_TAP_DEAD_ZONE_DELAY ||
        sqrt(pow((touchLocation.x / metricSize.width) - (lastTouchUpLocation.x / metricSize.width), 2) +
             pow((touchLocation.y / metricSize.height) - (lastTouchUpLocation.y / metricSize.height), 2)) > DOUBLE_TAP_DEAD_ZONE_DELTA) {
        [view updateCursorLocation:touchLocation isMouse:NO];
    }

    // Press the left button down
    LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_LEFT);
    leftButtonDown = YES;

    // Start the long press timer
    longPressTimer = [NSTimer scheduledTimerWithTimeInterval:LONG_PRESS_ACTIVATION_DELAY
                                                      target:self
                                                    selector:@selector(onLongPressStart:)
                                                    userInfo:nil
                                                     repeats:NO];

    lastTouchDown = touch;
    lastTouchDownLocation = touchLocation;
}

- (void)touchesMoved:(NSSet *)touches withEvent:(UIEvent *)event {
    NSSet<UITouch *> *streamTouches = [self filteredStreamTouches:touches];
    if (streamTouches.count == 0) {
        return;
    }
    if (lastTouchDown == nil || ![streamTouches containsObject:lastTouchDown]) {
        return;
    }
    CGRect videoFrame = [view getVideoAreaFrame];
    NSSet<UITouch *> *allTouches = [self activeStreamTouchesForEvent:event];
    NSUInteger activeInVideoCount = 0;
    for (UITouch *candidate in allTouches) {
        if (candidate == lastTouchDown || SLPointIsInsideVideoFrame([candidate locationInView:view], videoFrame)) {
            activeInVideoCount++;
        }
    }
    // Ignore touch move events with more than one finger inside the video area
    if (activeInVideoCount > 1) {
        return;
    }

    UITouch* touch = lastTouchDown;
    CGPoint touchLocation = [touch locationInView:view];
    CGSize metricSize = (!CGRectIsEmpty(videoFrame) && videoFrame.size.width > 0.0 && videoFrame.size.height > 0.0)
        ? videoFrame.size
        : view.bounds.size;

    if (sqrt(pow((touchLocation.x / metricSize.width) - (lastTouchDownLocation.x / metricSize.width), 2) +
             pow((touchLocation.y / metricSize.height) - (lastTouchDownLocation.y / metricSize.height), 2)) > LONG_PRESS_ACTIVATION_DELTA) {
        // Moved too far since touch down. Cancel the long press timer.
        [longPressTimer invalidate];
        longPressTimer = nil;
    }

    [view updateCursorLocation:touchLocation isMouse:NO];
}

- (void)touchesEnded:(NSSet *)touches withEvent:(UIEvent *)event {
    NSSet<UITouch *> *streamTouches = [self filteredStreamTouches:touches];
    if (streamTouches.count == 0) {
        return;
    }
    if (lastTouchDown == nil || ![streamTouches containsObject:lastTouchDown]) {
        return;
    }
    // Cancel the long press timer
    [longPressTimer invalidate];
    longPressTimer = nil;

    [self releaseButtons];
    UITouch *endedTouch = lastTouchDown;
    lastTouchDown = nil;

    // Remember this last touch for touch-down deadzoning when lifted inside the video frame
    CGPoint endedLocation = [endedTouch locationInView:view];
    if (SLPointIsInsideVideoFrame(endedLocation, [view getVideoAreaFrame])) {
        lastTouchUp = endedTouch;
        lastTouchUpLocation = endedLocation;
    } else {
        lastTouchUp = nil;
    }
}

- (void)touchesCancelled:(NSSet *)touches withEvent:(UIEvent *)event {
    [self cancelTouches];
}

@end
