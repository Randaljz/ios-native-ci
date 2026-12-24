#!/usr/bin/env python3
"""Generate src/catalog_c_objc_table.inc from the official catalog reports.

Inputs (official missing sources): /tmp/catalog-{local,util,emu,media}/*/report.json
Selection: C/other + ObjC class + ObjC runtime symbols missing in >=2 distinct
apps (bundle ids), not already provided by src/*.c, excluding Swift runtime
(_swift_*, Swift lane), app/third-party-specific symbols (Realm/RLM), OpenGL
(gl*, no GL context in this runtime) and layout-unsafe host forwards
(Darwin struct layouts that differ from the host: statfs, glob, posix_spawn
attr, pthread attr/condattr, rusage) and privilege calls (setuid & friends).

Buckets emitted:
  - ObjC classes: host class defs (generic safe methods + special sets in
    catalog_c_objc.c), superclass from SUPER below (fallback NSObject).
  - String constants: NSString-layout storage, value = constant name unless
    a well-known public value is in KNOWN_VALUE. Identity/equality are
    consistent inside the process either way.
  - Numeric/struct/pointer constants with their usual public values.
  - Host forwards: guest name minus leading underscore resolved lazily via
    dlopen/dlsym in catalog_c_objc.c (libc/libm/libz/libcrypto/libssl/
    libsqlite3/libxml2/libstdc++ on Linux; BoringSSL/libz/sqlite on Android
    where present). Probed on the generating host; the .inc is committed.
  - HANDLED: symbols implemented by hand in catalog_c_objc.c (name -> C fn).

Regenerate: python3 scripts/gen-catalog-c-objc.py
No Apple code; names/values are the public API surface.
"""
import ctypes
import ctypes.util
import glob
import json
import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
REPORT_GLOBS = ["/tmp/catalog-local/*/report.json", "/tmp/catalog-util/*/report.json",
                "/tmp/catalog-emu/*/report.json", "/tmp/catalog-media/*/report.json"]


def categorize(name):
    if "7SwiftUI" in name or "SwiftUI" in name:
        return "SwiftUI"
    if name.startswith(("_$s", "$s", "_$S", "$S")):
        return "Swift"
    if "_OBJC_CLASS_$_" in name or "_OBJC_METACLASS_$_" in name:
        return "ObjC class"
    if name.startswith("__Z"):
        return "C++"
    if "_objc_" in name or name.startswith("__objc"):
        return "ObjC runtime"
    return "C/other"


# ---- symbols implemented by hand in src/catalog_c_objc.c: guest -> C name ----
HANDLED = {}
def _h(names, fn=None):
    for n in names.split():
        HANDLED[n] = fn or ("ina_cc_" + re.sub(r"[^A-Za-z0-9]", "_", n.lstrip("_")))

# ObjC runtime
_h("""_objc_opt_isKindOfClass _objc_opt_respondsToSelector _objc_opt_new
_objc_retainAutoreleaseReturnValue _objc_unsafeClaimAutoreleasedReturnValue
_objc_retainBlock _objc_storeWeak _objc_loadWeakRetained _objc_initWeak
_objc_destroyWeak _objc_copyWeak _objc_moveWeak
_objc_setProperty_nonatomic_copy _objc_setProperty_atomic_copy
_objc_begin_catch _objc_end_catch _objc_exception_rethrow _objc_terminate
_objc_allocateClassPair _objc_registerClassPair _objc_retain_x10""")
# ObjC introspection
_h("""_class_addMethod _class_replaceMethod _class_copyIvarList
_class_copyMethodList _class_copyProtocolList _class_getClassMethod
_class_getInstanceSize _class_getMethodImplementation _class_getProperty
_class_getSuperclass _ivar_getTypeEncoding _method_getImplementation
_method_getName _method_getTypeEncoding _method_setImplementation
_object_getIvar _object_setClass _protocol_copyMethodDescriptionList
_protocol_copyProtocolList _property_getAttributes _imp_implementationWithBlock""")
# NS/UI C functions
_h("""_NSGetSizeAndAlignment _NSGetUncaughtExceptionHandler _NSLogv
_NSSearchPathForDirectoriesInDomains _NSStringFromProtocol
_NSStringFromSelector _NSUnionRange __NSDictionaryOfVariableBindings
_UIAccessibilityIsReduceMotionEnabled _UIAccessibilityIsReduceTransparencyEnabled
_UIAccessibilityIsVoiceOverRunning _UIGraphicsBeginImageContext _UIGraphicsGetCurrentContext _UIRectFill""")
# CF
_h("""_CFAllocatorGetDefault _CFArrayAppendValue _CFArrayCreateMutable
_CFAttributedStringReplaceString _CFBooleanGetTypeID _CFBundleCopyBundleURL
_CFBundleGetMainBundle _CFDataGetBytes _CFDataGetTypeID _CFDataSetLength
_CFDictionaryAddValue _CFDictionaryCreateMutable _CFDictionaryGetValueIfPresent
_CFDictionarySetValue _CFGetTypeID _CFHTTPMessageCopyRequestURL
_CFNetServiceCancel _CFNetServiceCreate _CFNetServiceCreateCopy
_CFNetServiceCreateTXTDataWithDictionary _CFNetServiceGetName
_CFNetServiceGetTargetHost _CFNetServiceGetType _CFNetServiceRegisterWithOptions
_CFNetServiceResolveWithTimeout _CFNetServiceScheduleWithRunLoop
_CFNetServiceSetClient _CFNetServiceSetTXTData _CFNetServiceUnscheduleFromRunLoop
_CFNumberGetType _CFNumberGetTypeID _CFNumberIsFloatType
_CFPreferencesCopyAppValue _CFPreferencesCopyKeyList _CFPreferencesSetAppValue
_CFPreferencesSetMultiple _CFPropertyListCreateDeepCopy
_CFReadStreamScheduleWithRunLoop _CFReadStreamUnscheduleFromRunLoop
_CFRunLoopAddObserver _CFRunLoopAddSource _CFRunLoopAddTimer
_CFRunLoopGetCurrent _CFRunLoopGetMain _CFRunLoopObserverCreateWithHandler
_CFRunLoopRemoveObserver _CFRunLoopRunInMode _CFRunLoopSourceInvalidate
_CFRunLoopTimerCreateWithHandler _CFRunLoopTimerInvalidate
_CFSocketCreateRunLoopSource _CFSocketCreateWithNative _CFSocketGetSocketFlags
_CFSocketSetSocketFlags _CFStringConvertEncodingToIANACharSetName
_CFStringConvertIANACharSetNameToEncoding
_CFStringConvertNSStringEncodingToEncoding _CFStringCreateCopy
_CFStringCreateWithCStringNoCopy _CFStringGetBytes
_CFStringGetMaximumSizeForEncoding _CFStringGetTypeID _CFURLCopyFileSystemPath
_CFURLCopyPath _CFURLCopyQueryString _CFURLCreateFromFileSystemRepresentation
_CFURLCreateStringByAddingPercentEscapes
_CFURLCreateStringByReplacingPercentEscapesUsingEncoding _CFUUIDCreate
_CFUUIDCreateFromUUIDBytes _CFUUIDCreateString _CFWriteStreamClose
_CFWriteStreamOpen _CFWriteStreamWrite""")
# CG / CA
_h("""_CGAffineTransformMakeRotation _CGAffineTransformMakeScale
_CGAffineTransformMakeTranslation _CGAffineTransformScale _CGAffineTransformTranslate _CGColorCreate
_CGColorCreateCopyByMatchingToColorSpace _CGColorCreateCopyWithAlpha
_CGColorGetAlpha _CGColorSpaceCreateDeviceGray _CGColorSpaceCreateWithName
_CGColorSpaceGetModel _CGColorSpaceRelease _CGContextAddArc
_CGContextAddArcToPoint _CGContextAddEllipseInRect _CGContextAddLineToPoint
_CGContextAddRect _CGContextBeginTransparencyLayer _CGContextClearRect
_CGContextClip _CGContextClipToMask _CGContextClipToRect _CGContextClosePath
_CGContextDrawImage _CGContextDrawLinearGradient
_CGContextDrawPath _CGContextEndTransparencyLayer _CGContextFillPath
_CGContextMoveToPoint _CGContextRestoreGState _CGContextSaveGState
_CGContextScaleCTM _CGContextSetAllowsAntialiasing
_CGContextSetAllowsFontSubpixelPositioning
_CGContextSetAllowsFontSubpixelQuantization _CGContextSetAlpha
_CGContextSetBlendMode _CGContextSetInterpolationQuality _CGContextSetLineCap
_CGContextSetLineJoin _CGContextSetShouldAntialias _CGContextSetShouldSmoothFonts
_CGContextSetShouldSubpixelPositionFonts _CGContextSetShouldSubpixelQuantizeFonts
_CGContextStrokeEllipseInRect _CGContextStrokeRect _CGContextTranslateCTM
_CGDataProviderCreateWithCFData _CGDataProviderCreateWithFilename
_CGDataProviderRelease _CGFontCopyGlyphNameForGlyph _CGFontCopyPostScriptName
_CGFontCreateWithDataProvider _CGFontRelease _CGGradientCreateWithColors
_CGGradientRelease _CGImageCreate _CGImageGetBitmapInfo
_CGImageSourceCreateWithURL _CGPathCloseSubpath _CGPathCreateMutable
_CGPathCreateWithRect _CGPathRelease _CGPointApplyAffineTransform
_CGRectApplyAffineTransform _CGRectContainsRect _CGRectIntegral _CGRectIsInfinite
_CGRectIsNull _CGRectStandardize _CATransform3DConcat
_CATransform3DGetAffineTransform _CATransform3DMakeRotation
_CATransform3DMakeScale _CATransform3DTranslate""")
# CoreText
_h("""_CTFontCollectionCreateWithFontDescriptors _CTFontCopyFamilyName
_CTFontCopyPostScriptName _CTFontCreateCopyWithAttributes
_CTFontCreateCopyWithSymbolicTraits _CTFontCreateForString
_CTFontCreateWithFontDescriptor _CTFontCreateWithGraphicsFont
_CTFontDescriptorCopyAttribute _CTFontDescriptorCreateWithAttributes
_CTFontDrawGlyphs _CTFontGetAdvancesForGlyphs _CTFontGetBoundingRectsForGlyphs
_CTFontGetGlyphWithName _CTFontGetGlyphsForCharacters _CTFontGetSymbolicTraits
_CTFontGetUnderlineThickness _CTFontManagerCreateFontDescriptorsFromURL
_CTFontManagerRegisterFontsForURL _CTFontManagerRegisterGraphicsFont
_CTLineGetGlyphRuns _CTParagraphStyleCreate _CTRunGetAttributes
_CTRunGetGlyphCount _CTRunGetGlyphs _CTRunGetPositions _CTRunGetStatus
_CTRunGetStringIndices _CTTypesetterCreateLine""")
# CM / CV / IOSurface
_h("""_CMAudioFormatDescriptionCreate _CMBlockBufferCopyDataBytes
_CMBlockBufferCreateWithMemoryBlock _CMBlockBufferGetDataLength
_CMClockGetHostTimeClock _CMFormatDescriptionGetExtension _CMSampleBufferCreate
_CMSampleBufferCreateReady _CMSampleBufferCreateReadyWithImageBuffer
_CMSampleBufferGetDataBuffer _CMSampleBufferGetDecodeTimeStamp
_CMSampleBufferGetFormatDescription _CMSampleBufferGetImageBuffer
_CMSampleBufferGetPresentationTimeStamp _CMSampleBufferGetSampleAttachmentsArray
_CMSampleBufferGetTotalSampleSize _CMTimeAdd _CMTimeConvertScale
_CMTimeGetSeconds _CMTimeMake _CMTimeMakeWithSeconds _CMTimeRangeMake
_CMTimebaseCreateWithSourceClock _CMTimebaseGetTime _CMTimebaseSetRate
_CMTimebaseSetTime _CMVideoFormatDescriptionCreate
_CMVideoFormatDescriptionCreateForImageBuffer
_CMVideoFormatDescriptionGetH264ParameterSetAtIndex _CVBufferCopyAttachments
_CVBufferRemoveAttachment _CVBufferSetAttachment
_CVColorPrimariesGetStringForIntegerCodePoint
_CVImageBufferCreateColorSpaceFromAttachments _CVOpenGLESTextureCacheCreate
_CVOpenGLESTextureCacheCreateTextureFromImage _CVOpenGLESTextureCacheFlush
_CVOpenGLESTextureGetName _CVPixelBufferCreate _CVPixelBufferGetBaseAddress
_CVPixelBufferGetBaseAddressOfPlane _CVPixelBufferGetBytesPerRow
_CVPixelBufferGetBytesPerRowOfPlane _CVPixelBufferGetHeight
_CVPixelBufferGetHeightOfPlane _CVPixelBufferGetPixelFormatType
_CVPixelBufferGetPlaneCount _CVPixelBufferGetWidth _CVPixelBufferGetWidthOfPlane
_CVPixelBufferIsPlanar _CVPixelBufferLockBaseAddress _CVPixelBufferPoolCreate
_CVPixelBufferPoolCreatePixelBuffer _CVPixelBufferPoolRelease
_CVPixelBufferRelease _CVPixelBufferRetain _CVPixelBufferUnlockBaseAddress
_CVTransferFunctionGetStringForIntegerCodePoint
_CVYCbCrMatrixGetStringForIntegerCodePoint _IOSurfaceCreate _IOSurfaceGetHeight
_IOSurfaceGetWidth""")
# dispatch extras
_h("""_dispatch_barrier_sync _dispatch_block_cancel _dispatch_block_create
_dispatch_block_wait _dispatch_data_apply _dispatch_data_create
_dispatch_data_get_size _dispatch_get_specific _dispatch_group_notify
_dispatch_queue_attr_make_with_qos_class _dispatch_queue_set_specific
_dispatch_read _dispatch_resume _dispatch_set_target_queue
_dispatch_source_cancel _dispatch_source_create
_dispatch_source_set_cancel_handler _dispatch_source_set_event_handler
_dispatch_source_set_timer _dispatch_source_testcancel _dispatch_walltime
_dispatch_write""")
# mach / vm / task / os / notify / dyld
_h("""_mach_absolute_time _mach_error_string _mach_host_self _mach_msg
_mach_msg_server _mach_thread_self _mach_timebase_info _mach_wait_until
_vm_allocate _vm_deallocate _vm_read_overwrite _vm_remap _task_info
_task_set_exception_ports _task_swap_exception_ports _task_threads
_task_identity_token_get_task_port _thread_get_state _thread_info
_thread_resume _thread_suspend _host_statistics _os_log_create
_os_proc_available_memory _notify_get_state _notify_register_dispatch
__dyld_register_func_for_remove_image _getsectbynamefromheader
_getsectbynamefromheader_64 _NXGetArchInfoFromCpuType _NXGetLocalArchInfo
_csops _issetugid _open_dprotected_np _fsetattrlist
_pthread_cond_timedwait_relative_np _pthread_from_mach_thread_np
_pthread_get_stackaddr_np _pthread_get_stacksize_np _pthread_mach_thread_np
_SCNetworkReachabilitySetDispatchQueue _SCError _DNSServiceNATPortMappingCreate
_DNSServiceProcessResult _DNSServiceRefDeallocate _DNSServiceRefSockFD""")
# Security / SSL / UTType
_h("""_SecCertificateCopySubjectSummary _SecIdentityCopyCertificate
_SecPKCS12Import _SecTrustCopyPublicKey _SecTrustEvaluate
_SecTrustGetCertificateAtIndex _SecTrustGetCertificateCount
_SecTrustSetVerifyDate _SSLClose _SSLCopyPeerTrust _SSLCreateContext
_SSLGetBufferedReadSize _SSLHandshake _SSLRead _SSLSetALPNProtocols
_SSLSetCertificate _SSLSetConnection _SSLSetEnabledCiphers _SSLSetIOFuncs
_SSLSetPeerDomainName _SSLSetPeerID _SSLSetProtocolVersionMax
_SSLSetProtocolVersionMin _SSLSetSessionOption _SSLWrite
_UTTypeConformsTo _UTTypeCopyPreferredTagWithClass
_UTTypeCreatePreferredIdentifierForTag""")
# Audio / VT (honest errors, no audio/video codec in this runtime)
_h("""_AudioComponentFindNext _AudioComponentInstanceDispose
_AudioComponentInstanceNew _AudioConverterDispose _AudioConverterFillComplexBuffer
_AudioConverterGetProperty _AudioConverterGetPropertyInfo _AudioConverterNew
_AudioConverterReset _AudioConverterSetProperty _AudioFormatGetProperty
_AudioFormatGetPropertyInfo _AudioOutputUnitStart _AudioOutputUnitStop
_AudioQueuePause _AudioQueueStart _AudioServicesPlaySystemSound
_AudioUnitGetProperty _AudioUnitInitialize _AudioUnitRender
_AudioUnitSetProperty _AudioUnitUninitialize _VTCompressionSessionCompleteFrames
_VTCompressionSessionCreate _VTCompressionSessionEncodeFrame
_VTCompressionSessionGetPixelBufferPool _VTCompressionSessionPrepareToEncodeFrames
_VTCopySupportedPropertyDictionaryForEncoder _VTDecompressionSessionCreate
_VTDecompressionSessionDecodeFrame _VTDecompressionSessionInvalidate
_VTDecompressionSessionWaitForAsynchronousFrames _VTIsHardwareDecodeSupported
_VTSessionCopyProperty _VTSessionSetProperty""")
# CommonCrypto via host OpenSSL EVP
_h("""_CC_MD5 _CC_MD5_Final _CC_MD5_Init _CC_MD5_Update _CCCrypt
_CCCryptorCreateWithMode _CCCryptorRelease _CCCryptorUpdate _CCHmac
_CCHmacFinal _CCHmacInit _CCHmacUpdate _OSAtomicAdd32""")
# Darwin libc bits with no host equivalent
_h("""_strlcpy _strnstr _memset_s __availability_version_check
___sincos_stret ___sincosf_stret _atexit _uname _getpwuid _getpwnam
_getpwuid_r _getgrgid _sigprocmask _getxattr _setxattr _tcgetattr
_tcsetattr _sigaltstack ___strlcpy_chk ___fpclassifyd""")
HANDLED["_select$DARWIN_EXTSN"] = "ina_cc_select_darwin"
HANDLED["_fdopen$DARWIN_EXTSN"] = "ina_cc_fdopen_darwin"

# ---- superclass map for generated classes (public hierarchy) ----
SUPER = {
    "AVAssetWriterInput": "NSObject", "AVAudioPCMBuffer": "NSObject",
    "AVCaptureDeviceInput": "NSObject", "AVCaptureVideoDataOutput": "NSObject",
    "AVCaptureVideoPreviewLayer": "CALayer", "AVMetadataItem": "NSObject",
    "AVMutableMetadataItem": "AVMetadataItem", "AVPlayerLayer": "CALayer",
    "AVRoutePickerView": "UIView", "AVSampleBufferDisplayLayer": "CALayer",
    "AVURLAsset": "NSObject", "CAAnimation": "NSObject",
    "CAAnimationGroup": "CAAnimation", "CAEAGLLayer": "CALayer",
    "CAGradientLayer": "CALayer", "CAKeyframeAnimation": "CAAnimation",
    "CAMetalLayer": "CALayer", "CAShapeLayer": "CALayer",
    "CIFilter": "NSObject", "CKFetchRecordZoneChangesOperation": "NSObject",
    "CKQueryOperation": "NSObject", "CKSubscription": "NSObject",
    "GCControllerButtonInput": "NSObject", "GCControllerDirectionPad": "NSObject",
    "MPVolumeView": "UIView", "MTKView": "UIView", "NSConstantArray": "NSArray",
    "NSConstantDictionary": "NSDictionary",
    "NSConstantDoubleNumber": "NSNumber", "NSConstantIntegerNumber": "NSNumber",
    "NSDecimalNumber": "NSNumber", "NSFormatter": "NSObject",
    "NSInputStream": "NSStream", "NSMutableCharacterSet": "NSCharacterSet",
    "NSMutableIndexSet": "NSIndexSet", "NSNumberFormatter": "NSFormatter",
    "NSOutputStream": "NSStream", "NSParagraphStyle": "NSObject",
    "NSMutableParagraphStyle": "NSParagraphStyle", "NSProxy": None,
    "NSRecursiveLock": "NSObject", "NSRelativeDateTimeFormatter": "NSFormatter",
    "NSTextAttachment": "NSObject", "NSTextStorage": "NSObject",
    "NSURLSessionUploadTask": "NSURLSessionTask", "NSUnitInformationStorage": "NSUnit",
    "NSUnitLength": "NSUnit", "PDFView": "UIView",
    "PHPickerViewController": "UIViewController",
    "SFAuthenticationSession": "NSObject", "SFSafariViewController": "UIViewController",
    "UIBarButtonItemGroup": "NSObject", "UIColorPickerViewController": "UIViewController",
    "UIDatePicker": "UIControl", "UIGestureRecognizer": "NSObject",
    "UILongPressGestureRecognizer": "UIGestureRecognizer",
    "UIPinchGestureRecognizer": "UIGestureRecognizer",
    "UIRotationGestureRecognizer": "UIGestureRecognizer",
    "UIScreenEdgePanGestureRecognizer": "UIGestureRecognizer",
    "UIInputView": "UIView", "UIPageControl": "UIControl",
    "UIPageViewController": "UIViewController", "UIPickerView": "UIView",
    "UIPointerInteraction": "NSObject", "UIPresentationController": "NSObject",
    "UIScrollView": "UIView", "UISearchBar": "UIView",
    "UISegmentedControl": "UIControl", "UISelectionFeedbackGenerator": "NSObject",
    "UISlider": "UIControl", "UISplitViewController": "UIViewController",
    "UIStepper": "UIControl", "UISwitch": "UIControl", "UITabBar": "UIView",
    "UITabBarItem": "NSObject", "UITableViewRowAction": "NSObject",
    "UIToolbar": "UIView", "UIToolbarAppearance": "NSObject",
    "WKUserContentController": "NSObject",
}
# classes with a dedicated method set in catalog_c_objc.c: name -> prefix
SPECIAL = {
    "NSUUID": "uuid", "NSLocale": "locale", "NSValue": "value",
    "NSNumberFormatter": "numfmt", "NSDecimalNumber": "decimal",
    "NSIndexSet": "indexset", "NSMutableIndexSet": "indexset",
    "NSRecursiveLock": "reclock", "NSCondition": "condition",
    "NSURLComponents": "urlcomp", "NSURLQueryItem": "queryitem",
    "NSKeyedArchiver": "archiver", "NSKeyedUnarchiver": "unarchiver",
    "NSAssertionHandler": "asserthandler", "NSInputStream": "instream",
    "NSOutputStream": "outstream", "NSXMLParser": "xmlparser",
    "NSUserActivity": "useractivity", "NSURLCredential": "credential",
    "NSInvocation": "invocation", "NSMethodSignature": "methodsig",
    "NSConstantArray": "constarray", "NSConstantDictionary": "constdict",
    "NSConstantIntegerNumber": "constint", "NSConstantDoubleNumber": "constdouble",
    "NSItemProvider": "itemprovider",
}

KNOWN_VALUE = {
    "UIApplicationOpenSettingsURLString": "app-settings:",
    "AVMediaTypeVideo": "vide", "AVMediaTypeAudio": "soun",
    "AVFileTypeMPEG4": "mp4 ", "AVVideoCodecTypeH264": "avc1",
    "GCInputButtonA": "Button A", "GCInputButtonB": "Button B",
    "GCInputButtonX": "Button X", "GCInputButtonY": "Button Y",
    "GCInputButtonHome": "Button Home", "GCInputButtonMenu": "Button Menu",
    "GCInputButtonOptions": "Button Options", "GCInputButtonShare": "Button Share",
    "GCInputDirectionPad": "Direction Pad",
    "GCInputLeftShoulder": "Left Shoulder", "GCInputRightShoulder": "Right Shoulder",
    "GCInputLeftTrigger": "Left Trigger", "GCInputRightTrigger": "Right Trigger",
    "GCInputLeftThumbstick": "Left Thumbstick",
    "GCInputRightThumbstick": "Right Thumbstick",
    "GCInputLeftThumbstickButton": "Left Thumbstick Button",
    "GCInputRightThumbstickButton": "Right Thumbstick Button",
}

# numeric / struct / pointer constants: name -> (C type, initializer)
NUMERIC = {
    "_NSFoundationVersionNumber": ("double", "1854.0"),
    "_NSURLSessionTransferSizeUnknown": ("long long", "-1"),
    "_UIBackgroundTaskInvalid": ("unsigned long", "~0UL"),
    "_UIViewNoIntrinsicMetric": ("double", "-1.0"),
    "_UITableViewAutomaticDimension": ("double", "-1.0"),
    "_UIWindowLevelNormal": ("double", "0.0"),
    "_UIWindowLevelAlert": ("double", "2000.0"),
    "_UIFontWeightBlack": ("double", "0.62"), "_UIFontWeightHeavy": ("double", "0.56"),
    "_UIFontWeightBold": ("double", "0.40"), "_UIFontWeightSemibold": ("double", "0.30"),
    "_UIFontWeightMedium": ("double", "0.23"), "_UIFontWeightRegular": ("double", "0.0"),
    "_UIAccessibilityTraitButton": ("unsigned long long", "1ULL << 0"),
    "_UIAccessibilityTraitStaticText": ("unsigned long long", "1ULL << 6"),
    "_UIAccessibilityTraitHeader": ("unsigned long long", "1ULL << 16"),
    "_kCFAbsoluteTimeIntervalSince1970": ("double", "978307200.0"),
    "_vm_page_size": ("unsigned long", "16384"),
    "___mb_cur_max": ("int", "4"),
}
STRUCT_CONST = {
    "_CGRectZero": ("InaCCRect", "{{0,0},{0,0}}"),
    "_CGRectNull": ("InaCCRect", "{{INFINITY,INFINITY},{0,0}}"),
    "_CGPointZero": ("InaCCPoint", "{0,0}"),
    "_CGSizeZero": ("InaCCSize", "{0,0}"),
    "_UILayoutFittingCompressedSize": ("InaCCSize", "{0,0}"),
    "_UIEdgeInsetsZero": ("InaCCInsets", "{0,0,0,0}"),
    "_NSDirectionalEdgeInsetsZero": ("InaCCInsets", "{0,0,0,0}"),
    "_CGAffineTransformIdentity": ("InaCCAffine", "{1,0,0,1,0,0}"),
    "_CATransform3DIdentity": ("InaCCTransform3D",
                               "{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}"),
    "_kCMTimeZero": ("InaCCTime", "{0,1,1,0}"),
    "_kCMTimeInvalid": ("InaCCTime", "{0,0,0,0}"),
    "_kCMTimeIndefinite": ("InaCCTime", "{0,0,2,0}"),
}
# pointer slots filled by the constructor in catalog_c_objc.c
POINTER_SLOT = {
    "___kCFBooleanTrue": "kCFBooleanTrue", "___kCFBooleanFalse": "kCFBooleanFalse",
    "_kCFNull": "kCFNull", "_kCFAllocatorSystemDefault": "null",
    "_kSecRandomDefault": "null", "___stdinp": "stdin", "_environ": "environ",
    "__dispatch_main_q": "dispatch_main_q",
    "__dispatch_queue_attr_concurrent": "dispatch_attr_concurrent",
    "__dispatch_source_type_timer": "dispatch_source_timer",
    "__dispatch_source_type_read": "dispatch_source_read",
    "_OBJC_EHTYPE_$_NSException": "ehtype_nsexception",
    "___NSArray0__struct": "nsarray0", "___NSArray0__": "nsarray0",
    "___NSDictionary0__struct": "nsdict0", "___NSDictionary0__": "nsdict0",
}
DATA_BLOB = {"_kCFCopyStringDictionaryKeyCallBacks": 64, "_NDR_record": 32,
             "_in6addr_any": 16, "_in6addr_loopback": 16}
# GCKeyCode: USB HID usage codes (public), letters/digits exact, rest unique
GCKEY = {"KeyA": 4, "KeyC": 6, "KeyD": 7, "KeyE": 8, "KeyF": 9, "KeyK": 14,
         "KeyL": 15, "KeyO": 18, "KeyQ": 20, "KeyR": 21, "KeyS": 22, "KeyU": 24,
         "KeyV": 25, "KeyW": 26, "KeyX": 27, "One": 30, "ReturnOrEnter": 40,
         "Escape": 41, "DeleteOrBackspace": 42, "Tab": 43, "Spacebar": 44,
         "Hyphen": 45, "EqualSign": 46, "OpenBracket": 47, "CloseBracket": 48,
         "Semicolon": 51, "GraveAccentAndTilde": 53, "CapsLock": 57, "F1": 58,
         "F2": 59, "F5": 62, "F10": 67, "RightArrow": 79, "LeftArrow": 80,
         "DownArrow": 81, "UpArrow": 82, "Slash": 56, "LeftShift": 225,
         "RightShift": 229}

EXCLUDE_PREFIX = ("_swift_", "_gl", "_RLM")
EXCLUDE = {"_OBJC_CLASS_$_RealmSwiftObject", "_OBJC_METACLASS_$_RealmSwiftObject"}
# host forwards that are unsafe / layout-mismatched / privilege-related
FORWARD_EXCLUDE = {
    "_fstatat", "_fstatfs", "_statfs", "_getrusage", "_glob", "_globfree",
    "_posix_spawnattr_init", "_posix_spawnattr_destroy", "_posix_spawnattr_setflags",
    "_posix_spawn_file_actions_init", "_posix_spawn_file_actions_destroy",
    "_posix_spawn_file_actions_adddup2", "_posix_spawnp",
    "_pthread_attr_setdetachstate", "_pthread_attr_setschedparam",
    "_pthread_attr_setstack", "_pthread_condattr_init",
    "_setuid", "_setgid", "_setgroups", "_chroot", "_ptrace",
    "_environ", "_in6addr_any", "_in6addr_loopback",
}
FORWARD_MAP = {"___tolower": "tolower", "___toupper": "toupper",
               "___strlcpy_chk": "__strcpy_chk"}


def load_todo():
    apps = {}
    for pat in REPORT_GLOBS:
        for f in sorted(glob.glob(pat)):
            d = json.load(open(f))
            names = [n for n in d["missing_names"]
                     if categorize(n) in ("C/other", "ObjC class", "ObjC runtime")]
            apps.setdefault(d["app"]["bundle_id"], set()).update(names)
    counts = {}
    for s in apps.values():
        for n in s:
            counts[n] = counts.get(n, 0) + 1
    ge2 = {n: c for n, c in counts.items() if c >= 2}
    existing = set()
    for f in glob.glob(os.path.join(ROOT, "src/*.c")):
        if os.path.basename(f) == "catalog_c_objc.c":
            continue
        t = open(f, errors="ignore").read()
        existing.update(re.findall(r'"(_[A-Za-z0-9_$]+)"', t))
        for m in re.findall(r"CLS_SYM\((\w+)\)", t):
            existing.add(f"_OBJC_CLASS_$_{m}")
            existing.add(f"_OBJC_METACLASS_$_{m}")
    todo = {n: c for n, c in ge2.items() if n not in existing}
    return len(apps), ge2, todo


_HOST_LIBS = None


def host_forwardable(name):
    global _HOST_LIBS
    if _HOST_LIBS is None:
        _HOST_LIBS = []
        for lib in ("c", "m", "z", "crypto", "ssl", "sqlite3", "xml2", "stdc++"):
            p = ctypes.util.find_library(lib)
            if p:
                try:
                    _HOST_LIBS.append(ctypes.CDLL(p))
                except OSError:
                    pass
        _HOST_LIBS.append(ctypes.CDLL(None))
    host = FORWARD_MAP.get(name, name[1:] if name.startswith("_") else name)
    return host if any(hasattr(lib, host) for lib in _HOST_LIBS) else None


def main():
    napps, ge2, todo = load_todo()
    classes, metaclass_only, handled, constants, forwards, skipped = {}, [], [], [], [], []
    for name in sorted(todo):
        if name in EXCLUDE or name.startswith(EXCLUDE_PREFIX):
            skipped.append(name)
            continue
        m = re.match(r"^_OBJC_(META)?CLASS_\$_(.+)$", name)
        if m:
            classes.setdefault(m.group(2), set()).add("meta" if m.group(1) else "class")
            continue
        if name in HANDLED:
            handled.append(name)
            continue
        if name in NUMERIC or name in STRUCT_CONST or name in POINTER_SLOT or name in DATA_BLOB:
            constants.append(name)
            continue
        if name.startswith("_GCKeyCode"):
            constants.append(name)
            continue
        if re.match(r"^_((NS|UI|AV|MP|CK|GC|CT|CH|AS)[A-Z]|k[A-Z])", name):
            constants.append(name)  # string constant (functions are in HANDLED)
            continue
        if name not in FORWARD_EXCLUDE:
            host = host_forwardable(name)
            if host:
                forwards.append((name, host))
                continue
        skipped.append(name)

    # classes that already exist on main but lack a metaclass symbol: the
    # constructor fills those slots from ina_class_named()->isa.
    existing_classes = set()
    for f in glob.glob(os.path.join(ROOT, "src/*.c")):
        if os.path.basename(f) == "catalog_c_objc.c":
            continue
        t = open(f, errors="ignore").read()
        existing_classes.update(re.findall(r"ina_register_host_class\(&ina_def_(\w+)", t))
    new_classes = {c: v for c, v in classes.items() if c not in existing_classes}
    metaclass_only = sorted(c for c in classes if c in existing_classes)

    out = []
    out.append("/* Generated by scripts/gen-catalog-c-objc.py -- do not edit.")
    out.append(f"   Catalog: {napps} apps, union C/ObjC >=2 apps = {len(ge2)}, "
               f"todo after main = {len(todo)}.")
    out.append(f"   This table: {len(new_classes)} new classes "
               f"({sum(len(v) for v in new_classes.values())} class/meta symbols), "
               f"{len(metaclass_only)} metaclass-only, {len(handled)} hand-implemented,")
    out.append(f"   {len(constants)} constants, {len(forwards)} host forwards; "
               f"skipped {len(skipped)} (Swift/gl/Realm/layout-unsafe). */")
    out.append("")
    # classes
    for cls in sorted(new_classes):
        super_name = SUPER.get(cls, "NSObject")
        super_expr = f'"{super_name}"' if super_name else "NULL"
        prefix = SPECIAL.get(cls)
        methods = f"ina_cc_{prefix}_methods" if prefix else "ina_cc_generic_methods"
        cmethods = f"ina_cc_{prefix}_class_methods" if prefix else "ina_cc_generic_class_methods"
        out.append(f"static InaHostClassDef ina_cc_def_{cls} = {{")
        out.append(f"    .methods = {{sizeof({methods}) / sizeof({methods}[0]), {methods}}},")
        out.append(f"    .class_methods = {{sizeof({cmethods}) / sizeof({cmethods}[0]), {cmethods}}},")
        out.append(f'    .name = "{cls}", .super_name = {super_expr}, .instance_size = 512,')
        out.append("};")
    out.append("static InaHostClassDef *const ina_cc_class_defs[] = {")
    for cls in sorted(new_classes):
        out.append(f"    &ina_cc_def_{cls},")
    out.append("};")
    out.append("")
    # constants
    for name in constants:
        ident = "ina_cc_const_" + re.sub(r"[^A-Za-z0-9]", "_", name)
        if name in NUMERIC:
            typ, val = NUMERIC[name]
            out.append(f"static {typ} {ident} = {val};")
        elif name in STRUCT_CONST:
            typ, val = STRUCT_CONST[name]
            out.append(f"static {typ} {ident} = {val};")
        elif name in POINTER_SLOT:
            out.append(f"static void *{ident}; /* filled: {POINTER_SLOT[name]} */")
        elif name in DATA_BLOB:
            init = "{0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1}" if name == "_in6addr_loopback" else "{0}"
            out.append(f"static unsigned char {ident}[{DATA_BLOB[name]}] = {init};")
        elif name.startswith("_GCKeyCode"):
            code = GCKEY.get(name[len("_GCKeyCode"):], 0)
            out.append(f"static long {ident} = {code};")
        else:
            bare = name.lstrip("_")
            value = KNOWN_VALUE.get(bare, bare)
            out.append(f'static InaCCConstString {ident} = {{NULL, 0, "{value}", {len(value)}, 0}};')
            out.append(f"static void *{ident}_slot = &{ident};")
    out.append("")
    # forwards
    out.append("static struct InaCCFwd ina_cc_fwds[] = {")
    for name, host in forwards:
        out.append(f'    {{"{host}", NULL, 0}}, /* {name} */')
    out.append("};")
    out.append(f"#define INA_CC_NFWD {len(forwards)}")
    out.append("")
    # symbol table
    out.append("struct InaSym ina_catalog_c_objc_symbols[] = {")
    for cls in sorted(new_classes):
        out.append(f'    {{"_OBJC_CLASS_$_{cls}", &ina_cc_def_{cls}.cls}},')
        out.append(f'    {{"_OBJC_METACLASS_$_{cls}", &ina_cc_def_{cls}.meta}},')
    for cls in metaclass_only:
        out.append(f'    {{"_OBJC_METACLASS_$_{cls}", NULL}}, /* filled from registry */')
    for name in handled:
        out.append(f'    {{"{name}", (void *){HANDLED[name]}}},')
    for name in constants:
        ident = "ina_cc_const_" + re.sub(r"[^A-Za-z0-9]", "_", name)
        is_string = (name not in NUMERIC and name not in STRUCT_CONST
                     and name not in POINTER_SLOT and name not in DATA_BLOB
                     and not name.startswith("_GCKeyCode"))
        addr = ident if name in DATA_BLOB else f"&{ident}_slot" if is_string else f"&{ident}"
        out.append(f'    {{"{name}", {addr}}},')
    for i, (name, host) in enumerate(forwards):
        out.append(f'    {{"{name}", &ina_cc_stub_{i}}},')
    out.append("    {NULL, NULL},")
    out.append("};")
    out.append("const int ina_catalog_c_objc_symbol_count =")
    out.append("    (int)(sizeof(ina_catalog_c_objc_symbols) / sizeof(ina_catalog_c_objc_symbols[0])) - 1;")
    out.append("")
    # constructor fill lists
    out.append("static const char *const ina_cc_metaclass_only[] = {")
    for cls in metaclass_only:
        out.append(f'    "{cls}",')
    out.append("};")
    out.append("static struct { void **slot; const char *what; } ina_cc_pointer_slots[] = {")
    for name in constants:
        if name in POINTER_SLOT:
            ident = "ina_cc_const_" + re.sub(r"[^A-Za-z0-9]", "_", name)
            out.append(f'    {{&{ident}, "{POINTER_SLOT[name]}"}},')
    out.append("};")
    out.append("static InaCCConstString *const ina_cc_string_consts[] = {")
    for name in constants:
        if (name not in NUMERIC and name not in STRUCT_CONST and name not in POINTER_SLOT
                and name not in DATA_BLOB and not name.startswith("_GCKeyCode")):
            ident = "ina_cc_const_" + re.sub(r"[^A-Za-z0-9]", "_", name)
            out.append(f"    &{ident},")
    out.append("};")
    text = "\n".join(out) + "\n"
    path = os.path.join(ROOT, "src/catalog_c_objc_table.inc")
    with open(path, "w") as f:
        f.write(text)
    total = (sum(len(v) for v in new_classes.values()) + len(metaclass_only)
             + len(handled) + len(constants) + len(forwards))
    print(f"apps={napps} ge2={len(ge2)} todo={len(todo)} implemented={total} "
          f"(classes {len(new_classes)}/{sum(len(v) for v in new_classes.values())} syms, "
          f"meta-only {len(metaclass_only)}, handled {len(handled)}, "
          f"constants {len(constants)}, forwards {len(forwards)}), skipped {len(skipped)}")
    print("skipped:", " ".join(sorted(skipped)))


if __name__ == "__main__":
    main()
