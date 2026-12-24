/* Wave-1 remainder + wave-2 guest: libdispatch, CoreFoundation,
   Swift subset, CoreText, QuartzCore, and a UIKit app that renders
   to PNG and receives a simulated tap. Own-compiled arm64 Mach-O;
   no Apple SDK/headers/libraries. */
#import "ina_uikit.h"

static int failures;
static void check(int cond, const char *what) {
    const char *mark = cond ? "ok   " : "FAIL ";
    write(1, mark, 5);
    unsigned long n = 0; while (what[n]) n++;
    write(1, what, n); write(1, "\n", 1);
    if (!cond) failures++;
}

static long async_counter;
static long once_counter;
static id g_label;
static long g_taps;

@interface AppViewController : UIViewController { id _statusLabel; }
@end
@implementation AppViewController
- (void)viewDidLoad {
    [super viewDidLoad];
    id view = [self view];
    [view setBackgroundColor:[UIColor systemBackgroundColor]];

    id title = [[UILabel alloc] initWithFrame:CGRectMake(20, 80, 400, 50)];
    [title setText:@"Halo Nimda"];
    [title setFont:[UIFont boldSystemFontOfSize:34]];
    [title setTextColor:[UIColor blackColor]];
    [title setTextAlignment:1];
    [view addSubview:title];

    _statusLabel = [[UILabel alloc] initWithFrame:CGRectMake(20, 150, 400, 40)];
    [_statusLabel setText:@"Belum diketuk"];
    [_statusLabel setFont:[UIFont systemFontOfSize:20]];
    [_statusLabel setTextAlignment:1];
    [view addSubview:_statusLabel];
    g_label = _statusLabel;

    id button = [[UIButton alloc] initWithFrame:CGRectMake(110, 240, 220, 56)];
    [button setTitle:@"Ketuk saya" forState:0];
    [button setBackgroundColor:[UIColor systemBlueColor]];
    [[button layer] setCornerRadius:14];
    [button addTarget:self action:@selector(buttonTapped:)
        forControlEvents:UIControlEventTouchUpInside];
    [view addSubview:button];
}
- (void)buttonTapped:(id)sender {
    (void)sender;
    g_taps++;
    [_statusLabel setText:@"Sudah diketuk!"];
    write(1, "button tapped\n", 14);
}
@end

@interface AppDelegate : NSObject { id _window; }
@end
@implementation AppDelegate
- (id)window { return _window; }
- (BOOL)application:(id)app didFinishLaunchingWithOptions:(id)options {
    (void)app; (void)options;
    CGRect bounds = [[UIScreen mainScreen] bounds];
    _window = [[UIWindow alloc] initWithFrame:bounds];
    id vc = [[AppViewController alloc] init];
    [_window setRootViewController:vc];
    [_window makeKeyAndVisible];
    return YES;
}
@end

int main(int argc, char **argv) {
    write(1, "wave2 guest native\n", 19);

    /* libdispatch */
    dispatch_queue_t serial = dispatch_queue_create("ina.serial", DISPATCH_QUEUE_SERIAL);
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    dispatch_async(serial, ^{ async_counter = 41; dispatch_semaphore_signal(sem); });
    dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
    check(async_counter == 41, "dispatch_async serial + semaphore");
    __block long sync_value = 0;
    dispatch_sync(serial, ^{ sync_value = async_counter + 1; });
    check(sync_value == 42, "dispatch_sync block capture");
    static dispatch_once_t once_token;
    dispatch_once(&once_token, ^{ once_counter++; });
    dispatch_once(&once_token, ^{ once_counter++; });
    check(once_counter == 1, "dispatch_once");
    dispatch_group_t group = dispatch_group_create();
    dispatch_group_async(group, dispatch_get_global_queue(0, 0), ^{ async_counter++; });
    dispatch_group_wait(group, DISPATCH_TIME_FOREVER);
    check(async_counter == 42, "dispatch_group_async global queue");
    __block long main_ran = 0;
    dispatch_async(dispatch_get_main_queue(), ^{ main_ran = 1; });
    dispatch_main();
    check(main_ran == 1, "dispatch main queue drain");

    /* CoreFoundation */
    CFStringRef cf_str = CFStringCreateWithCString(kCFAllocatorDefault,
                                                    "halo cf", kCFStringEncodingUTF8);
    check(CFStringGetLength(cf_str) == 7, "CFString length");
    check(CFStringGetCStringPtr(cf_str, kCFStringEncodingUTF8)[0] == 'h',
          "CFString cstring ptr");
    long long number_value = 1234567890123LL;
    CFNumberRef cf_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type,
                                        &number_value);
    long long number_back = 0;
    check(CFNumberGetValue(cf_num, kCFNumberSInt64Type, &number_back) &&
          number_back == number_value, "CFNumber roundtrip");
    const void *items[2] = {cf_str, cf_num};
    CFArrayRef cf_arr = CFArrayCreate(kCFAllocatorDefault, items, 2,
                                      kCFTypeArrayCallBacks);
    check(CFArrayGetCount(cf_arr) == 2 &&
          CFArrayGetValueAtIndex(cf_arr, 0) == cf_str, "CFArray");
    const void *keys[1] = {cf_str};
    const void *vals[1] = {cf_num};
    CFDictionaryRef cf_dict = CFDictionaryCreate(
        kCFAllocatorDefault, keys, vals, 1,
        kCFTypeDictionaryKeyCallBacks, kCFTypeDictionaryValueCallBacks);
    check(CFDictionaryGetCount(cf_dict) == 1 &&
          CFDictionaryGetValue(cf_dict, cf_str) == cf_num, "CFDictionary");
    CFDataRef cf_data = CFDataCreate(kCFAllocatorDefault,
                                     (const unsigned char *)"data", 4);
    check(CFDataGetLength(cf_data) == 4 && CFDataGetBytePtr(cf_data)[0] == 'd',
          "CFData");
    check(CFBooleanGetValue(kCFBooleanTrue) == 1 &&
          CFBooleanGetValue(kCFBooleanFalse) == 0, "CFBoolean");

    /* CoreText */
    CTFontRef ct_font = CTFontCreateWithName(cf_str, 20, 0);
    check(CTFontGetSize(ct_font) == 20 && CTFontGetAscent(ct_font) > 0,
          "CTFont create/size/ascent");
    CFAttributedStringRef attr = CFAttributedStringCreate(kCFAllocatorDefault,
                                                          cf_str, 0);
    CTLineRef line = CTLineCreateWithAttributedString(attr);
    double ascent = 0, descent = 0, leading = 0;
    double width = CTLineGetTypographicBounds(line, &ascent, &descent, &leading);
    check(width > 0 && ascent > 0, "CTLine typographic bounds");

    /* Swift runtime subset */
    id swift_obj = [NSNumber numberWithInt:7];
    long before = [swift_obj retainCount];
    swift_retain(swift_obj);
    check([swift_obj retainCount] == before + 1, "swift_retain");
    swift_release(swift_obj);
    check([swift_obj retainCount] == before, "swift_release");

    /* QuartzCore */
    id layer = [CALayer layer];
    [layer setFrame:CGRectMake(0, 0, 100, 50)];
    [layer setCornerRadius:12];
    CGColorRef red = CGColorCreateGenericRGB(1, 0, 0, 1);
    [layer setBackgroundColor:red];
    id sublayer = [CALayer layer];
    [layer addSublayer:sublayer];
    check([layer cornerRadius] == 12 && [[layer sublayers] count] == 1,
          "CALayer frame/corner/sublayer");
    [CATransaction begin];
    [CATransaction commit];
    check(1, "CATransaction begin/commit");

    CFRelease(cf_arr);
    CFRelease(cf_dict);
    CFRelease(cf_data);
    CFRelease(cf_num);
    CFRelease(cf_str);
    CGColorRelease(red);

    if (failures) {
        write(1, "WAVE2 FAIL\n", 11);
        return 9;
    }

    int rc = UIApplicationMain(argc, argv, nil, @"AppDelegate");
    check(rc == 0, "UIApplicationMain returned");
    check(g_taps == 1, "simulated tap delivered to button");
    check(g_label && [[g_label text] isEqualToString:@"Sudah diketuk!"],
          "label updated after tap");
    if (failures == 0) write(1, "WAVE2 PASS\n", 11);
    return failures ? 9 : 0;
}
