/* Clean-room declarations of the basic SwiftUI + Combine subset our
   runtime implements (src/swiftui_combine.c). Written by us; no Apple
   headers, code, or binaries.
 *
 * HONEST SHAPE OF THIS SUBSET: real SwiftUI View/Text and Combine
 * subjects are Swift generic value/class types, not Objective-C
 * classes, and this runtime has no Swift metadata/protocol machinery
 * yet (see src/swift.c). So the SwiftUI side is exposed as
 * Objective-C-visible proxy classes (INASwiftUIView and subclasses)
 * that a guest builds imperatively and hands to a real-named
 * UIHostingController, which materializes them into the existing
 * UIKit view tree (Text becomes a UILabel, stacks become UIViews
 * with stacked subviews). There is no declarative diffing, no
 * @State/@Binding, no environment, no animation, and no layout
 * engine beyond crude fixed-height stacking. The Combine side keeps
 * the public class names (PassthroughSubject, CurrentValueSubject,
 * AnyCancellable) as Objective-C proxies carrying `id` values;
 * there are no operators, schedulers, backpressure/demand, or
 * Publisher/Subscriber protocols. Delivery is synchronous, on the
 * sender's thread, before send:/sink: returns.
 *
 * Ivar layouts mirror src/swiftui_combine.c so guest subclasses get
 * correct offsets; do not access ivars directly. Ownership is
 * manual: factory methods (+emptyView, +textWithString:,
 * +stackWithChildren:, +spacer, +cancellableWithCancelBlock:) and
 * sink: return +1 objects the guest must release (a sink
 * cancellable is additionally retained by its subject until cancel
 * or completion, so releasing the guest's reference alone does not
 * cancel the subscription -- call cancel, or store it and cancel
 * later, as in Combine). */
#ifndef INA_SWIFTUI_COMBINE_H
#define INA_SWIFTUI_COMBINE_H
#import "ina_uikit.h"

/* ---------------- SwiftUI proxies ---------------- */
typedef enum {
    INASwiftUIViewKindEmpty = 0,
    INASwiftUIViewKindText = 1,
    INASwiftUIViewKindVStack = 2,
    INASwiftUIViewKindHStack = 3,
    INASwiftUIViewKindSpacer = 4
} INASwiftUIViewKind;

/* Base proxy for a SwiftUI View. Modifiers mutate the proxy and
   return it (they do not produce a new value as in SwiftUI). */
@interface INASwiftUIView : NSObject {
    long _kind;
    id _text;
    void *_children;
    long _childCount, _childCap;
    double _spacing, _padding;
    id _foregroundColor;
    double _fontSize;
    id _materializedView;
}
+ (id)emptyView;
- (INASwiftUIViewKind)ina_kind;
/* Stack children (borrowed). Non-proxy children are ignored;
   at most 256 children are kept. */
- (long)ina_childCount;
- (id)ina_childAtIndex:(long)index;
- (void)ina_addChild:(INASwiftUIView *)child;
/* Modifiers (mutating, return self). padding is a uniform inset in
   points applied when the proxy is laid out; foregroundColor: and
   fontSize: apply to this proxy and, for stacks, to current
   children recursively. fontSize 0 means the default (17). */
- (id)padding:(double)points;
- (double)ina_padding;
- (id)foregroundColor:(UIColor *)color;
- (id)fontSize:(double)size;
/* Materialize into the UIKit tree: Text -> UILabel, stacks/spacer/
   empty -> UIView (stack children become subviews). The result is
   cached on the proxy and returned borrowed; later setText: on a
   Text proxy updates the cached label in place. */
- (UIView *)ina_makeUIView;
/* Set the materialized view's frame and re-stack children inside it
   (fixed 44pt rows for Text, 8pt for Spacer, equal widths in an
   HStack; no intrinsic sizing or safe-area handling). */
- (void)ina_layoutWithFrame:(CGRect)frame;
@end

/* Proxy for SwiftUI Text. The string is copied (heap NSString), so
   constant strings are safe to pass. */
@interface INASwiftUIText : INASwiftUIView
+ (id)textWithString:(NSString *)text;
- (id)initWithText:(NSString *)text;
- (NSString *)text; /* never nil; "" when unset */
- (void)setText:(NSString *)text;
@end

/* Proxies for SwiftUI VStack/HStack. spacing defaults to 8. */
@interface INASwiftUIVStack : INASwiftUIView
+ (id)stackWithChildren:(NSArray *)children;
- (id)initWithChildren:(NSArray *)children;
- (double)spacing;
- (void)setSpacing:(double)spacing;
@end

@interface INASwiftUIHStack : INASwiftUIView
+ (id)stackWithChildren:(NSArray *)children;
- (id)initWithChildren:(NSArray *)children;
- (double)spacing;
- (void)setSpacing:(double)spacing;
@end

/* Proxy for SwiftUI Spacer: an empty flexible-ish view (fixed 8pt
   in this subset's stacking). */
@interface INASwiftUISpacer : INASwiftUIView
+ (id)spacer;
@end

/* ---------------- UIHostingController ---------------- */
/* Real public class name. Hosts one INASwiftUIView proxy tree:
   viewDidLoad materializes it into the controller's view, sized to
   the view's bounds (440x956 fallback). setRootView: after the view
   has loaded swaps the hosted subtree immediately. A nil or
   non-proxy root view becomes an empty proxy. */
@interface UIHostingController : UIViewController {
    id _rootView;
    id _hostedView;
}
- (id)initWithRootView:(INASwiftUIView *)rootView;
- (INASwiftUIView *)rootView;
- (void)setRootView:(INASwiftUIView *)rootView;
/* Re-materialize/re-layout the hosted subtree in the loaded view;
   no-op before the view loads. Text edits already update the
   cached label, so this is mainly for structural changes. */
- (void)ina_refresh;
@end

/* ---------------- Combine ---------------- */
typedef enum {
    INACombineCompletionFinished = 0,
    INACombineCompletionFailure = 1
} INACombineCompletion;

typedef void (^INACombineReceiveValue)(id value);
typedef void (^INACombineReceiveCompletion)(INACombineCompletion completion,
                                            NSError *error);

/* Proxy for Combine AnyCancellable. cancel is idempotent and runs
   the cancel block (if any) exactly once; dealloc cancels, as in
   Combine. Cancelling a subject subscription removes it from the
   subject, so no further values are delivered to it. */
@interface AnyCancellable : NSObject {
    void *_cancelBlock;
    id _subject;
    unsigned long _subscriptionID;
    int _cancelled;
    int _deallocating;
    void *_mutex;
}
+ (id)cancellableWithCancelBlock:(void (^)(void))block;
- (id)initWithCancelBlock:(void (^)(void))block;
- (void)cancel;
- (BOOL)isCancelled;
/* Append self to a NSMutableArray that the guest keeps alive
   (the proxy stand-in for store(in:)); the array retains it. */
- (void)storeInArray:(NSMutableArray *)array;
@end

/* Proxy for Combine PassthroughSubject<id, NSError>: values sent
   with send: are delivered synchronously to current sink
   subscribers only (nothing is replayed). After
   sendCompletion/sendCompletionWithError: the subject is finished:
   further sends are ignored and new subscribers immediately
   receive the completion (and no value). At most 4096 concurrent
   subscribers; sink: beyond that returns an already-cancelled
   cancellable and delivers nothing. A nil receiveValue block makes
   sink: return nil. Subscriber lists are mutex-guarded and
   delivery happens outside the lock (a sink may cancel itself or
   send reentrantly; nested sends deliver depth-first), but the
   guest must keep the subject alive while other threads use it. */
@interface PassthroughSubject : NSObject {
    void *_subscriptions;
    long _subscriptionCount, _subscriptionCap;
    unsigned long _nextSubscriptionID;
    int _completed;
    long _completionKind;
    id _completionError;
    id _value;
    int _hasValue;
    void *_mutex;
}
- (void)send:(id)value;
- (void)sendCompletion; /* finished */
- (void)sendCompletionWithError:(NSError *)error; /* nil = finished */
- (AnyCancellable *)sink:(INACombineReceiveValue)receiveValue;
- (AnyCancellable *)sinkWithReceiveCompletion:
                        (INACombineReceiveCompletion)receiveCompletion
                                 receiveValue:
                                     (INACombineReceiveValue)receiveValue;
- (long)subscriberCount;
- (BOOL)isCompleted;
@end

/* Proxy for Combine CurrentValueSubject<id, NSError>: like
   PassthroughSubject, plus a current value. New subscribers
   synchronously receive the current value from inside sink:
   (unless the subject already completed, in which case they only
   receive the completion). setValue: is send:. The value may be
   nil. value is returned borrowed. */
@interface CurrentValueSubject : PassthroughSubject
- (id)initWithValue:(id)value;
- (id)value;
- (void)setValue:(id)value;
@end

/* Host probes: live subject instances and materialized SwiftUI
   proxy views created so far (monotonic for the latter). */
long ina_combine_live_subject_count(void);
long ina_swiftui_materialized_count(void);
/* Deterministic ina-swiftui-tree/1 dump of a proxy tree (borrowed
   buffer, overwritten by the next call; "" for a non-proxy). */
const char *ina_swiftui_dump_proxy_tree(id proxy);

#endif
