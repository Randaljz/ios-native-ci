/* Clean-room declarations of the public UIKit/QuartzCore API surface
   our runtime implements. Ivar layouts mirror src/ina_ui.h so guest
   subclasses get correct offsets. Written by us; no Apple headers. */
#ifndef INA_UIKIT_H
#define INA_UIKIT_H
#import "ina_foundation.h"
#import "ina_dispatch.h"

typedef struct { double x, y; } CGPoint2;
#define CGFloat double

/* Decoded bitmap shared with ImageIO; layout mirrors src/ina_ui.h.
   pixels is RGBA8, row-major, width*height*4 bytes. */
struct InaCGImage {
    int width;
    int height;
    unsigned char *pixels; /* RGBA */
};
typedef struct InaCGImage *InaCGImageRef;

typedef enum {
    NSLayoutAttributeNotAnAttribute = 0,
    NSLayoutAttributeLeft = 1, NSLayoutAttributeRight = 2,
    NSLayoutAttributeTop = 3, NSLayoutAttributeBottom = 4,
    NSLayoutAttributeLeading = 5, NSLayoutAttributeTrailing = 6,
    NSLayoutAttributeWidth = 7, NSLayoutAttributeHeight = 8,
    NSLayoutAttributeCenterX = 9, NSLayoutAttributeCenterY = 10,
    NSLayoutAttributeLastBaseline = 11,
    NSLayoutAttributeFirstBaseline = 12,
    NSLayoutAttributeLeftMargin = 13, NSLayoutAttributeRightMargin = 14,
    NSLayoutAttributeTopMargin = 15, NSLayoutAttributeBottomMargin = 16,
    NSLayoutAttributeLeadingMargin = 17,
    NSLayoutAttributeTrailingMargin = 18
} NSLayoutAttribute;
typedef enum {
    NSLayoutRelationLessThanOrEqual = -1,
    NSLayoutRelationEqual = 0,
    NSLayoutRelationGreaterThanOrEqual = 1
} NSLayoutRelation;
typedef enum {
    UIViewContentModeScaleToFill = 0, UIViewContentModeScaleAspectFit = 1,
    UIViewContentModeScaleAspectFill = 2, UIViewContentModeRedraw = 3,
    UIViewContentModeCenter = 4, UIViewContentModeTop = 5,
    UIViewContentModeBottom = 6, UIViewContentModeLeft = 7,
    UIViewContentModeRight = 8, UIViewContentModeTopLeft = 9,
    UIViewContentModeTopRight = 10, UIViewContentModeBottomLeft = 11,
    UIViewContentModeBottomRight = 12
} UIViewContentMode;

@interface UIResponder : NSObject
- (void)touchesBegan:(id)touches withEvent:(id)event;
- (void)touchesMoved:(id)touches withEvent:(id)event;
- (void)touchesEnded:(id)touches withEvent:(id)event;
- (void)touchesCancelled:(id)touches withEvent:(id)event;
@end

/* Touch delivery objects. Coordinates are window points (440x956
   default window, origin top-left) unless converted with
   locationInView:. Phase numbering matches UITouchPhase. */
typedef enum {
    UITouchPhaseBegan = 0, UITouchPhaseMoved = 1,
    UITouchPhaseStationary = 2, UITouchPhaseEnded = 3,
    UITouchPhaseCancelled = 4
} UITouchPhase;
#ifndef INA_NSSET_INTERFACE_DECLARED
#define INA_NSSET_INTERFACE_DECLARED
@interface NSSet : NSObject {
    void *_items; long _count, _cap;
}
+ (id)set;
+ (id)setWithObject:(id)object;
+ (id)setWithObjects:(const id *)objects count:(NSUInteger)count;
- (NSUInteger)count;
- (id)anyObject;
- (id)member:(id)object;
- (BOOL)containsObject:(id)object;
- (id)allObjects;
@end
@interface NSMutableSet : NSSet
- (void)addObject:(id)object;
- (void)removeObject:(id)object;
- (void)removeAllObjects;
@end
#endif /* INA_NSSET_INTERFACE_DECLARED */
@interface UITouch : NSObject {
    long _phase;
    CGPoint _windowPoint;
    CGPoint _previousWindowPoint;
    id _view;
    id _window;
    double _timestamp;
    long _tapCount;
    long _type;
    double _force;
    long _pointerId;
}
- (long)phase;
- (double)timestamp;
- (long)tapCount;
- (long)type;
- (id)view;
- (id)window;
- (double)force;
- (double)maximumPossibleForce;
- (CGPoint)locationInView:(id)view;
- (CGPoint)previousLocationInView:(id)view;
@end
@interface UIEvent : NSObject {
    long _type;
    long _subtype;
    double _timestamp;
    id _touches;
}
- (long)type;
- (long)subtype;
- (double)timestamp;
- (id)allTouches;
- (id)touchesForView:(id)view;
- (id)touchesForWindow:(id)window;
@end

@interface UIColor : NSObject { double _r, _g, _b, _a; }
+ (id)colorWithRed:(double)r green:(double)g blue:(double)b alpha:(double)a;
+ (id)whiteColor;
+ (id)blackColor;
+ (id)clearColor;
+ (id)systemBlueColor;
+ (id)systemBackgroundColor;
+ (id)labelColor;
- (BOOL)getRed:(double *)r green:(double *)g blue:(double *)b alpha:(double *)a;
@end

@interface UIFont : NSObject { double _size; int _bold; const char *_name; }
+ (id)systemFontOfSize:(double)size;
+ (id)boldSystemFontOfSize:(double)size;
+ (id)fontWithName:(id)name size:(double)size;
- (double)pointSize;
- (id)fontName;
@end

@interface UIScreen : NSObject { CGRect _bounds; double _scale; }
+ (id)mainScreen;
- (CGRect)bounds;
- (double)scale;
@end

@interface NSLayoutConstraint : NSObject {
    id _firstItem;
    long _firstAttribute;
    long _relation;
    id _secondItem;
    long _secondAttribute;
    double _multiplier;
    double _constant;
    int _active;
    id _owner;
    double _priority;
}
+ (NSLayoutConstraint *)constraintWithItem:(id)view1 attribute:(long)attr1
             relatedBy:(long)relation toItem:(id)view2
             attribute:(long)attr2 multiplier:(double)multiplier
              constant:(double)constant;
+ (void)activateConstraints:(id)constraints;
+ (void)deactivateConstraints:(id)constraints;
- (id)firstItem;
- (long)firstAttribute;
- (long)relation;
- (id)secondItem;
- (long)secondAttribute;
- (double)multiplier;
- (double)constant;
- (void)setConstant:(double)constant;
- (BOOL)isActive;
- (void)setActive:(BOOL)active;
- (double)priority;
- (void)setPriority:(double)priority;
@property (nonatomic, getter=isActive) BOOL active;
@property (nonatomic) double constant;
@property (nonatomic) double priority;
@end

@interface NSLayoutAnchor : NSObject {
    id _view;
    long _attribute;
}
- (NSLayoutConstraint *)constraintEqualToAnchor:(NSLayoutAnchor *)anchor;
- (NSLayoutConstraint *)constraintEqualToAnchor:(NSLayoutAnchor *)anchor
                                  constant:(double)constant;
- (NSLayoutConstraint *)constraintGreaterThanOrEqualToAnchor:(NSLayoutAnchor *)anchor
                                  constant:(double)constant;
- (NSLayoutConstraint *)constraintLessThanOrEqualToAnchor:(NSLayoutAnchor *)anchor
                               constant:(double)constant;
- (NSLayoutConstraint *)constraintEqualToAnchor:(NSLayoutAnchor *)anchor
                                multiplier:(double)multiplier
                                  constant:(double)constant;
- (NSLayoutConstraint *)constraintEqualToConstant:(double)constant;
- (NSLayoutConstraint *)constraintGreaterThanOrEqualToConstant:(double)constant;
- (NSLayoutConstraint *)constraintLessThanOrEqualToConstant:(double)constant;
@end
@interface NSLayoutXAxisAnchor : NSLayoutAnchor
@end
@interface NSLayoutYAxisAnchor : NSLayoutAnchor
@end
@interface NSLayoutDimension : NSLayoutAnchor
@end

@interface CALayer : NSObject {
    CGRect _frame;
    CGRect _bounds;
    CGPoint _position;
    CGColorRef _backgroundColor;
    double _cornerRadius;
    double _opacity;
    void *_sublayers; long _subCount, _subCap;
    id _superlayer;
    id _contents;
}
+ (id)layer;
- (CGRect)frame;
- (void)setFrame:(CGRect)frame;
- (CGRect)bounds;
- (void)setBounds:(CGRect)bounds;
- (CGPoint)position;
- (void)setPosition:(CGPoint)position;
- (CGColorRef)backgroundColor;
- (void)setBackgroundColor:(CGColorRef)color;
- (double)cornerRadius;
- (void)setCornerRadius:(double)radius;
- (void)addSublayer:(id)layer;
- (id)sublayers;
- (id)superlayer;
- (void)setNeedsDisplay;
@end

@interface CATransaction : NSObject
+ (void)begin;
+ (void)commit;
+ (void)flush;
@end

@interface UIView : UIResponder {
    CGRect _frame;
    CGRect _bounds;
    id _superview;
    void *_subviews; long _subCount, _subCap;
    id _backgroundColor;
    id _layer;
    double _alpha;
    long _tag;
    int _hidden;
    int _userInteraction;
    int _clipsToBounds;
    /* appended; mirrors src/ina_ui.h InaUIView tail */
    long _contentMode;
    int _translatesAutoresizingMaskIntoConstraints;
    int _inaLayoutInit;
    id _leadingAnchor;
    id _trailingAnchor;
    id _topAnchor;
    id _bottomAnchor;
    id _widthAnchor;
    id _heightAnchor;
    id _centerXAnchor;
    id _centerYAnchor;
}
- (id)initWithFrame:(CGRect)frame;
- (CGRect)frame;
- (void)setFrame:(CGRect)frame;
- (CGRect)bounds;
- (void)setBounds:(CGRect)bounds;
- (CGPoint)center;
- (void)setCenter:(CGPoint)center;
- (id)backgroundColor;
- (void)setBackgroundColor:(id)color;
- (id)layer;
- (double)alpha;
- (void)setAlpha:(double)alpha;
- (BOOL)isHidden;
- (void)setHidden:(BOOL)hidden;
- (long)tag;
- (void)setTag:(long)tag;
- (void)addSubview:(id)view;
- (void)removeFromSuperview;
- (id)subviews;
- (id)superview;
- (id)window;
- (id)hitTest:(CGPoint)point withEvent:(id)event;
- (BOOL)pointInside:(CGPoint)point withEvent:(id)event;
- (CGPoint)convertPoint:(CGPoint)point toView:(id)view;
- (CGPoint)convertPoint:(CGPoint)point fromView:(id)view;
- (BOOL)isUserInteractionEnabled;
- (void)setUserInteractionEnabled:(BOOL)enabled;
- (void)setNeedsDisplay;
- (long)contentMode;
- (void)setContentMode:(long)mode;
- (BOOL)translatesAutoresizingMaskIntoConstraints;
- (void)setTranslatesAutoresizingMaskIntoConstraints:(BOOL)flag;
- (void)addConstraint:(id)constraint;
- (void)addConstraints:(id)constraints;
- (void)removeConstraint:(id)constraint;
- (id)constraints;
- (NSLayoutXAxisAnchor *)leadingAnchor;
- (NSLayoutXAxisAnchor *)trailingAnchor;
- (NSLayoutYAxisAnchor *)topAnchor;
- (NSLayoutYAxisAnchor *)bottomAnchor;
- (NSLayoutDimension *)widthAnchor;
- (NSLayoutDimension *)heightAnchor;
- (NSLayoutXAxisAnchor *)centerXAnchor;
- (NSLayoutYAxisAnchor *)centerYAnchor;
- (void)setNeedsLayout;
- (void)layoutIfNeeded;
- (void)layoutSubviews;
@property (nonatomic) long contentMode;
@property (nonatomic) BOOL translatesAutoresizingMaskIntoConstraints;
@property (nonatomic, readonly) NSLayoutXAxisAnchor *leadingAnchor;
@property (nonatomic, readonly) NSLayoutXAxisAnchor *trailingAnchor;
@property (nonatomic, readonly) NSLayoutYAxisAnchor *topAnchor;
@property (nonatomic, readonly) NSLayoutYAxisAnchor *bottomAnchor;
@property (nonatomic, readonly) NSLayoutDimension *widthAnchor;
@property (nonatomic, readonly) NSLayoutDimension *heightAnchor;
@property (nonatomic, readonly) NSLayoutXAxisAnchor *centerXAnchor;
@property (nonatomic, readonly) NSLayoutYAxisAnchor *centerYAnchor;
@end

@interface UILabel : UIView {
    id _text;
    id _font;
    id _textColor;
    long _alignment;
    long _numberOfLines;
}
- (id)text;
- (void)setText:(id)text;
- (id)font;
- (void)setFont:(id)font;
- (id)textColor;
- (void)setTextColor:(id)color;
- (long)textAlignment;
- (void)setTextAlignment:(long)alignment;
- (void)setNumberOfLines:(long)n;
@end

enum {
    UIControlEventTouchDown = 1 << 0,
    UIControlEventTouchDownRepeat = 1 << 1,
    UIControlEventTouchDragInside = 1 << 2,
    UIControlEventTouchDragOutside = 1 << 3,
    UIControlEventTouchDragEnter = 1 << 4,
    UIControlEventTouchDragExit = 1 << 5,
    UIControlEventTouchUpInside = 1 << 6,
    UIControlEventTouchUpOutside = 1 << 7,
    UIControlEventTouchCancel = 1 << 8,
    UIControlEventValueChanged = 1 << 12,
    UIControlEventPrimaryActionTriggered = 1 << 13,
    UIControlEventAllTouchEvents = 0x0fff,
    UIControlEventAllEvents = 0xffffffffu
};
enum {
    UIControlStateNormal = 0,
    UIControlStateHighlighted = 1 << 0,
    UIControlStateDisabled = 1 << 1,
    UIControlStateSelected = 1 << 2
};
@interface UIControl : UIView {
    id _target;
    SEL _action;
    unsigned long _events;
}
- (void)addTarget:(id)target action:(SEL)action
    forControlEvents:(unsigned long)events;
- (void)removeTarget:(id)target action:(SEL)action
    forControlEvents:(unsigned long)events;
- (void)sendActionsForControlEvents:(unsigned long)events;
- (unsigned long)state;
- (BOOL)isHighlighted;
- (void)setHighlighted:(BOOL)highlighted;
- (BOOL)isEnabled;
- (void)setEnabled:(BOOL)enabled;
- (BOOL)isSelected;
- (void)setSelected:(BOOL)selected;
- (BOOL)isTracking;
- (BOOL)isTouchInside;
@end

@interface UIButton : UIControl {
    id _title;
    id _titleColor;
    id _titleFont;
}
+ (id)buttonWithType:(long)type;
- (void)setTitle:(id)title forState:(unsigned long)state;
- (id)titleForState:(unsigned long)state;
- (id)currentTitle;
- (void)setTitleColor:(id)color forState:(unsigned long)state;
@end

@interface UIScrollView : UIView {
    CGSize _contentSize;
    CGPoint _contentOffset;
    int _scrollEnabled;
    int _bounces;
}
- (CGSize)contentSize;
- (void)setContentSize:(CGSize)size;
- (CGPoint)contentOffset;
- (void)setContentOffset:(CGPoint)offset;
- (void)setContentOffset:(CGPoint)offset animated:(BOOL)animated;
- (BOOL)isScrollEnabled;
- (void)setScrollEnabled:(BOOL)enabled;
- (BOOL)bounces;
- (void)setBounces:(BOOL)bounces;
@property (nonatomic) CGSize contentSize;
@property (nonatomic) CGPoint contentOffset;
@property (nonatomic, getter=isScrollEnabled) BOOL scrollEnabled;
@property (nonatomic) BOOL bounces;
@end

@interface UIImage : NSObject {
    InaCGImageRef _cgImage;
    double _scale;
}
+ (id)imageWithCGImage:(InaCGImageRef)cgImage;
- (id)initWithCGImage:(InaCGImageRef)cgImage;
- (InaCGImageRef)CGImage;
- (CGSize)size;
- (double)scale;
@end

@interface UIImageView : UIView {
    id _image;
}
- (id)initWithImage:(id)image;
- (id)image;
- (void)setImage:(id)image;
@property (nonatomic, retain) id image;
@end

@interface UIViewController : UIResponder {
    id _view;
    id _title;
    id _parent;
}
- (id)view;
- (void)setView:(id)view;
- (id)title;
- (void)setTitle:(id)title;
- (void)viewDidLoad;
- (void)viewWillAppear:(BOOL)animated;
- (void)viewDidAppear:(BOOL)animated;
- (void)viewWillDisappear:(BOOL)animated;
- (void)viewDidDisappear:(BOOL)animated;
- (id)parentViewController;
- (id)navigationController;
@end

@interface UINavigationController : UIViewController {
    void *_stack;
    long _stackCount, _stackCap;
    int _navigationBarHidden;
}
- (id)initWithRootViewController:(id)rootViewController;
- (void)pushViewController:(id)viewController animated:(BOOL)animated;
- (id)popViewControllerAnimated:(BOOL)animated;
- (id)popToRootViewControllerAnimated:(BOOL)animated;
- (id)topViewController;
- (id)visibleViewController;
- (id)viewControllers;
- (void)setViewControllers:(id)viewControllers;
- (void)setViewControllers:(id)viewControllers animated:(BOOL)animated;
- (BOOL)isNavigationBarHidden;
- (void)setNavigationBarHidden:(BOOL)hidden;
@property (nonatomic, readonly) id topViewController;
@property (nonatomic, readonly) id viewControllers;
@property (nonatomic, getter=isNavigationBarHidden) BOOL navigationBarHidden;
@end

@interface UIWindow : UIView {
    id _rootVC;
    int _isKey;
}
- (id)rootViewController;
- (void)setRootViewController:(id)vc;
- (void)makeKeyAndVisible;
- (BOOL)isKeyWindow;
@end

@interface UIApplication : UIResponder {
    id _delegate;
    id _keyWindow;
}
+ (id)sharedApplication;
- (id)delegate;
- (void)setDelegate:(id)delegate;
- (id)keyWindow;
@end

int UIApplicationMain(int argc, char **argv, id principalClassName,
                      id delegateClassName);

/* Host input entry points (our runtime's own API, used by the Android
   layer and by tests to inject touches; not part of UIKit).
   ina_dispatch_touch takes window points; the normalized variant
   takes fractions of the window size; the pixels variant takes host
   surface pixels plus the surface size. Phase is UITouchPhase,
   pointerId identifies one contact, timestamp is monotonic seconds
   (0 = stamp on arrival). All return 1 if consumed, 0 if ignored. */
struct InaTouchEvent {
    long long pointer_id;
    int phase;
    double x, y;
    double timestamp;
    double pressure;
};
int ina_dispatch_touch(id window, const struct InaTouchEvent *event);
int ina_dispatch_touch_normalized(id window, int phase, long long pointerId,
                                  double nx, double ny, double timestamp);
int ina_dispatch_touch_pixels(id window, int phase, long long pointerId,
                              double px, double py, double surfaceWidthPx,
                              double surfaceHeightPx, double timestamp);
int ina_dispatch_touch_cancel_all(id window);
Class NSClassFromString(id name);
id NSStringFromClass(Class cls);

#endif
