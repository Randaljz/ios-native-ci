/* Clean-room declarations: libdispatch + blocks + CoreFoundation +
   Swift runtime subset + CoreText basics. Written by us. */
#ifndef INA_DISPATCH_H
#define INA_DISPATCH_H

typedef struct InaQueue *dispatch_queue_t;
typedef struct InaSem *dispatch_semaphore_t;
typedef struct InaGroup *dispatch_group_t;
typedef long long dispatch_time_t;
#define DISPATCH_TIME_NOW 0LL
#define DISPATCH_TIME_FOREVER (~0LL)
#define DISPATCH_QUEUE_SERIAL ((void *)0)
#define DISPATCH_QUEUE_CONCURRENT ((void *)1)
#define DISPATCH_QUEUE_PRIORITY_DEFAULT 0L

dispatch_queue_t dispatch_queue_create(const char *label, void *attr);
dispatch_queue_t dispatch_get_main_queue(void);
dispatch_queue_t dispatch_get_global_queue(long priority, unsigned long flags);
const char *dispatch_queue_get_label(dispatch_queue_t q);
void dispatch_async(dispatch_queue_t q, void (^block)(void));
void dispatch_sync(dispatch_queue_t q, void (^block)(void));
void dispatch_async_f(dispatch_queue_t q, void *ctx, void (*fn)(void *));
void dispatch_sync_f(dispatch_queue_t q, void *ctx, void (*fn)(void *));
void dispatch_main(void);
dispatch_time_t dispatch_time(dispatch_time_t when, long long delta_ns);
void dispatch_after(dispatch_time_t when, dispatch_queue_t q, void (^block)(void));
typedef long dispatch_once_t;
void dispatch_once(dispatch_once_t *predicate, void (^block)(void));
dispatch_semaphore_t dispatch_semaphore_create(long value);
long dispatch_semaphore_wait(dispatch_semaphore_t s, dispatch_time_t timeout);
long dispatch_semaphore_signal(dispatch_semaphore_t s);
dispatch_group_t dispatch_group_create(void);
void dispatch_group_enter(dispatch_group_t g);
void dispatch_group_leave(dispatch_group_t g);
long dispatch_group_wait(dispatch_group_t g, dispatch_time_t timeout);
void dispatch_group_async(dispatch_group_t g, dispatch_queue_t q, void (^block)(void));

/* CoreFoundation core */
typedef const void *CFTypeRef;
typedef const void *CFStringRef;
typedef const void *CFNumberRef;
typedef const void *CFArrayRef;
typedef const void *CFDictionaryRef;
typedef const void *CFDataRef;
typedef const void *CFBooleanRef;
typedef const void *CFAttributedStringRef;
typedef const void *CFAllocatorRef;
typedef long CFIndex;
extern CFAllocatorRef kCFAllocatorDefault;
extern CFBooleanRef kCFBooleanTrue;
extern CFBooleanRef kCFBooleanFalse;
extern const char kCFTypeArrayCallBacks[];
extern const char kCFTypeDictionaryKeyCallBacks[];
extern const char kCFTypeDictionaryValueCallBacks[];
#define kCFStringEncodingUTF8 0x08000100u
enum { kCFNumberSInt64Type = 4, kCFNumberDoubleType = 13, kCFNumberIntType = 9 };
CFTypeRef CFRetain(CFTypeRef o);
void CFRelease(CFTypeRef o);
CFIndex CFGetRetainCount(CFTypeRef o);
unsigned char CFEqual(CFTypeRef a, CFTypeRef b);
unsigned long CFHash(CFTypeRef o);
void CFShow(CFTypeRef o);
CFStringRef CFStringCreateWithCString(CFAllocatorRef a, const char *s, unsigned enc);
CFIndex CFStringGetLength(CFStringRef s);
const char *CFStringGetCStringPtr(CFStringRef s, unsigned enc);
unsigned char CFStringGetCString(CFStringRef s, char *buf, CFIndex size, unsigned enc);
CFNumberRef CFNumberCreate(CFAllocatorRef a, int type, const void *value);
unsigned char CFNumberGetValue(CFNumberRef n, int type, void *value);
CFArrayRef CFArrayCreate(CFAllocatorRef a, const void **values, CFIndex count, const void *cb);
CFIndex CFArrayGetCount(CFArrayRef a);
const void *CFArrayGetValueAtIndex(CFArrayRef a, CFIndex i);
CFDictionaryRef CFDictionaryCreate(CFAllocatorRef a, const void **keys,
                                   const void **vals, CFIndex count,
                                   const void *kcb, const void *vcb);
CFIndex CFDictionaryGetCount(CFDictionaryRef d);
const void *CFDictionaryGetValue(CFDictionaryRef d, const void *key);
CFDataRef CFDataCreate(CFAllocatorRef a, const unsigned char *bytes, CFIndex len);
CFIndex CFDataGetLength(CFDataRef d);
const unsigned char *CFDataGetBytePtr(CFDataRef d);
unsigned char CFBooleanGetValue(CFBooleanRef b);
CFAttributedStringRef CFAttributedStringCreate(CFAllocatorRef a, CFStringRef s,
                                               CFDictionaryRef attrs);

/* Swift runtime subset */
void *swift_retain(void *obj);
void swift_release(void *obj);
void *swift_allocObject(void *metadata, unsigned long size, unsigned long align);
void swift_deallocObject(void *obj, unsigned long size, unsigned long align);

/* CoreText basics */
typedef const void *CTFontRef;
typedef const void *CTLineRef;
typedef const void *CGContextRef;
typedef const void *CGColorRef;
CTFontRef CTFontCreateWithName(CFStringRef name, double size, const void *matrix);
double CTFontGetSize(CTFontRef f);
double CTFontGetAscent(CTFontRef f);
CTLineRef CTLineCreateWithAttributedString(CFAttributedStringRef attr);
double CTLineGetTypographicBounds(CTLineRef line, double *ascent,
                                  double *descent, double *leading);
CGColorRef CGColorCreateGenericRGB(double r, double g, double b, double a);
void CGColorRelease(CGColorRef c);

#endif
