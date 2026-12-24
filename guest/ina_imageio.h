/* Clean-room declarations: ImageIO (CGImageSource/Destination),
   CGImage basics, UIImage subset, Security keychain subset
   (SecItem generic password) and SystemConfiguration reachability
   subset. Public API surface only, written by us; no Apple headers.
   Implementations: src/imageio.c, src/security.c. */
#ifndef INA_IMAGEIO_H
#define INA_IMAGEIO_H
#import "ina_foundation.h"
#import "ina_dispatch.h"

/* ---------------- CoreGraphics image ---------------- */
typedef const void *CGImageRef;
typedef const void *CGColorSpaceRef;
enum {
    kCGImageAlphaNone = 0,
    kCGImageAlphaPremultipliedLast = 1,
    kCGImageAlphaPremultipliedFirst = 2,
    kCGImageAlphaLast = 3,
    kCGImageAlphaFirst = 4,
    kCGImageAlphaNoneSkipLast = 5,
    kCGImageAlphaNoneSkipFirst = 6,
    kCGImageAlphaOnly = 7
};
unsigned long CGImageGetWidth(CGImageRef image);
unsigned long CGImageGetHeight(CGImageRef image);
unsigned long CGImageGetBitsPerComponent(CGImageRef image);
unsigned long CGImageGetBitsPerPixel(CGImageRef image);
unsigned long CGImageGetBytesPerRow(CGImageRef image);
unsigned CGImageGetAlphaInfo(CGImageRef image);
CGColorSpaceRef CGImageGetColorSpace(CGImageRef image);
CGImageRef CGImageRetain(CGImageRef image);
void CGImageRelease(CGImageRef image);
CGImageRef CGImageCreateWithImageInRect(CGImageRef image, CGRect rect);

/* ---------------- ImageIO ---------------- */
typedef const void *CGImageSourceRef;
typedef const void *CGImageDestinationRef;

/* UTType identifiers (MobileCoreServices) */
extern CFStringRef kUTTypePNG;
extern CFStringRef kUTTypeJPEG;
extern CFStringRef kUTTypeImage;
/* CGImage properties */
extern CFStringRef kCGImagePropertyPixelWidth;
extern CFStringRef kCGImagePropertyPixelHeight;
extern CFStringRef kCGImagePropertyOrientation;
extern CFStringRef kCGImagePropertyColorModel;
extern CFStringRef kCGImagePropertyDepth;
extern CFStringRef kCGImagePropertyHasAlpha;
extern CFStringRef kCGImageSourceTypeIdentifierHint;

CGImageSourceRef CGImageSourceCreateWithData(CFAllocatorRef alloc,
                                             CFDataRef data,
                                             CFDictionaryRef options);
unsigned long CGImageSourceGetCount(CGImageSourceRef source);
CFStringRef CGImageSourceGetType(CGImageSourceRef source);
CGImageRef CGImageSourceCreateImageAtIndex(CGImageSourceRef source,
                                           unsigned long index,
                                           CFDictionaryRef options);
CFDictionaryRef CGImageSourceCopyPropertiesAtIndex(CGImageSourceRef source,
                                                   unsigned long index,
                                                   CFDictionaryRef options);
CGImageSourceRef CGImageSourceRetain(CGImageSourceRef source);
void CGImageSourceRelease(CGImageSourceRef source);

/* Destination writes into an NSMutableData (appended on finalize).
   Only PNG encoding is implemented; JPEG returns NO from finalize. */
CGImageDestinationRef CGImageDestinationCreateWithData(void *data,
                                                       CFStringRef type,
                                                       unsigned long count,
                                                       CFDictionaryRef options);
void CGImageDestinationAddImage(CGImageDestinationRef dest, CGImageRef image,
                                CFDictionaryRef properties);
unsigned char CGImageDestinationFinalize(CGImageDestinationRef dest);
CGImageDestinationRef CGImageDestinationRetain(CGImageDestinationRef dest);
void CGImageDestinationRelease(CGImageDestinationRef dest);

/* ---------------- UIImage subset ---------------- */
enum {
    UIImageOrientationUp = 0,
    UIImageOrientationDown = 1,
    UIImageOrientationLeft = 2,
    UIImageOrientationRight = 3
};
/* If ina_uikit.h was included first it already declares UIImage;
   then this is a category adding the data-decoding methods.
   (Include ina_uikit.h before this header when using both.) */
#ifdef INA_UIKIT_H
@interface UIImage (InaImageIO)
#else
@interface UIImage : NSObject {
    void *_cgImage;
    double _scale;
}
+ (id)imageWithCGImage:(CGImageRef)cgImage;
- (id)initWithCGImage:(CGImageRef)cgImage;
- (CGImageRef)CGImage;
- (CGSize)size;
- (double)scale;
#endif
+ (id)imageWithData:(id)data;
+ (id)imageWithData:(id)data scale:(double)scale;
- (id)initWithData:(id)data;
- (id)initWithData:(id)data scale:(double)scale;
- (long)imageOrientation;
@end
/* PNG only; JPEGRepresentation returns nil (no JPEG encoder yet). */
id UIImagePNGRepresentation(id image);
id UIImageJPEGRepresentation(id image, double compressionQuality);

/* ---------------- Security: keychain subset ---------------- */
typedef int OSStatus;
enum {
    errSecSuccess = 0,
    errSecUnimplemented = -4,
    errSecIO = -36,
    errSecParam = -50,
    errSecAllocate = -108,
    errSecUserCanceled = -128,
    errSecNotAvailable = -25291,
    errSecAuthFailed = -25293,
    errSecDuplicateItem = -25299,
    errSecItemNotFound = -25300,
    errSecInteractionNotAllowed = -25308,
    errSecDecode = -26275
};
extern CFStringRef kSecClass;
extern CFStringRef kSecClassGenericPassword;
extern CFStringRef kSecClassInternetPassword;
extern CFStringRef kSecAttrService;
extern CFStringRef kSecAttrAccount;
extern CFStringRef kSecAttrGeneric;
extern CFStringRef kSecAttrLabel;
extern CFStringRef kSecAttrAccessGroup;
extern CFStringRef kSecAttrAccessible;
extern CFStringRef kSecAttrAccessibleWhenUnlocked;
extern CFStringRef kSecAttrAccessibleAfterFirstUnlock;
extern CFStringRef kSecAttrAccessibleAlways;
extern CFStringRef kSecAttrSynchronizable;
extern CFStringRef kSecValueData;
extern CFStringRef kSecReturnData;
extern CFStringRef kSecReturnAttributes;
extern CFStringRef kSecReturnRef;
extern CFStringRef kSecMatchLimit;
extern CFStringRef kSecMatchLimitOne;
extern CFStringRef kSecMatchLimitAll;
extern CFStringRef kSecUseDataProtectionKeychain;

/* Generic-password items only, stored locally (see src/security.c).
   Query/attribute dictionaries may be CFDictionary or NSDictionary;
   keys may be the kSec* constants or NSStrings with the same values. */
OSStatus SecItemAdd(CFDictionaryRef attributes, CFTypeRef *result);
OSStatus SecItemCopyMatching(CFDictionaryRef query, CFTypeRef *result);
OSStatus SecItemUpdate(CFDictionaryRef query,
                       CFDictionaryRef attributesToUpdate);
OSStatus SecItemDelete(CFDictionaryRef query);
CFStringRef SecCopyErrorMessageString(OSStatus status, void *reserved);
OSStatus SecRandomCopyBytes(const void *rnd, unsigned long count, void *bytes);

/* ---------------- SystemConfiguration: reachability ---------------- */
typedef const void *SCNetworkReachabilityRef;
typedef unsigned SCNetworkReachabilityFlags;
enum {
    kSCNetworkReachabilityFlagsTransientConnection = 1u << 0,
    kSCNetworkReachabilityFlagsReachable = 1u << 1,
    kSCNetworkReachabilityFlagsConnectionRequired = 1u << 2,
    kSCNetworkReachabilityFlagsConnectionOnTraffic = 1u << 3,
    kSCNetworkReachabilityFlagsInterventionRequired = 1u << 4,
    kSCNetworkReachabilityFlagsIsLocalAddress = 1u << 16,
    kSCNetworkReachabilityFlagsIsDirect = 1u << 17,
    kSCNetworkReachabilityFlagsIsWWAN = 1u << 18
};
SCNetworkReachabilityRef SCNetworkReachabilityCreateWithName(
    CFAllocatorRef alloc, const char *name);
SCNetworkReachabilityRef SCNetworkReachabilityCreateWithAddress(
    CFAllocatorRef alloc, const void *address /* struct sockaddr * */);
unsigned char SCNetworkReachabilityGetFlags(SCNetworkReachabilityRef target,
                                            SCNetworkReachabilityFlags *flags);
/* Callback/run-loop scheduling is not implemented: these return NO. */
unsigned char SCNetworkReachabilitySetCallback(SCNetworkReachabilityRef target,
                                               void *callback, void *context);
unsigned char SCNetworkReachabilityScheduleWithRunLoop(
    SCNetworkReachabilityRef target, void *runLoop, CFStringRef runLoopMode);
unsigned char SCNetworkReachabilityUnscheduleFromRunLoop(
    SCNetworkReachabilityRef target, void *runLoop, CFStringRef runLoopMode);
SCNetworkReachabilityRef SCNetworkReachabilityRetain(
    SCNetworkReachabilityRef target);
void SCNetworkReachabilityRelease(SCNetworkReachabilityRef target);

#endif
