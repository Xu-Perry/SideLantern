//
//  RelativeTouchHandler.h
//  Moonlight
//
//  Created by Cameron Gutman on 11/1/20.
//  Copyright © 2020 Moonlight Game Streaming Project. All rights reserved.
//

#import "StreamView.h"

@class TemporaryHost;

NS_ASSUME_NONNULL_BEGIN

@interface RelativeTouchHandler : UIResponder

- (id)initWithView:(StreamView*)view;
#if !TARGET_OS_TV
- (id)initWithView:(StreamView*)view host:(nullable TemporaryHost *)host;
- (void)configureWithHost:(nullable TemporaryHost *)host;
- (void)refreshTrackpadConfiguration;
#endif
- (void)cancelTouches;

@end

NS_ASSUME_NONNULL_END
