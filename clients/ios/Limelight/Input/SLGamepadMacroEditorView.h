//
//  SLGamepadMacroEditorView.h
//  Moonlight
//

#import <UIKit/UIKit.h>
#import "VirtualGamepadLayout.h"

#if !TARGET_OS_TV

NS_ASSUME_NONNULL_BEGIN

@interface SLGamepadMacroEditorView : UIView

@property (nonatomic, copy, nullable) void (^onSave)(VirtualGamepadMacroButton *macro);
@property (nonatomic, copy, nullable) void (^onCancel)(void);

- (instancetype)initWithMacro:(nullable VirtualGamepadMacroButton *)macro
                     swapABXY:(BOOL)swapABXY
                defaultCenter:(CGPoint)defaultCenter;

@end

NS_ASSUME_NONNULL_END

#endif
