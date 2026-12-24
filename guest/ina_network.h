/* Clean-room declarations of the public NSURLSession / NSURLRequest /
   NSHTTPURLResponse API surface our runtime implements (src/network.c).
   Written by us; no Apple headers. Ivar layouts are NOT promised here:
   do not subclass these classes expecting host ivar offsets, and do not
   access ivars directly. Completion-handler API only; delegate objects
   are stored but no delegate callbacks are delivered in this subset. */
#ifndef INA_NETWORK_H
#define INA_NETWORK_H
#import "ina_foundation.h"

typedef enum {
    NSURLRequestUseProtocolCachePolicy = 0,
    NSURLRequestReloadIgnoringLocalCacheData = 1,
    NSURLRequestReturnCacheDataElseLoad = 2,
    NSURLRequestReturnCacheDataDontLoad = 3,
    NSURLRequestReloadIgnoringLocalAndRemoteCacheData = 4,
    NSURLRequestReloadRevalidatingCacheData = 5
} NSURLRequestCachePolicy;

typedef enum {
    NSHTTPCookieAcceptPolicyAlways = 0,
    NSHTTPCookieAcceptPolicyNever = 1,
    NSHTTPCookieAcceptPolicyOnlyFromMainDocumentDomain = 2
} NSHTTPCookieAcceptPolicy;

typedef enum {
    NSURLSessionTaskStateRunning = 0,
    NSURLSessionTaskStateSuspended = 1,
    NSURLSessionTaskStateCanceling = 2,
    NSURLSessionTaskStateCompleted = 3
} NSURLSessionTaskState;

/* NSURLErrorDomain codes this subset produces. */
enum {
    NSURLErrorCancelled = -999,
    NSURLErrorBadURL = -1000,
    NSURLErrorTimedOut = -1001,
    NSURLErrorUnsupportedURL = -1002,
    NSURLErrorCannotFindHost = -1003,
    NSURLErrorCannotConnectToHost = -1004,
    NSURLErrorNetworkConnectionLost = -1005,
    NSURLErrorHTTPTooManyRedirects = -1007,
    NSURLErrorBadServerResponse = -1011,
    NSURLErrorUserAuthenticationRequired = -1013,
    NSURLErrorDataLengthExceedsMaximum = -1103,
    NSURLErrorSecureConnectionFailed = -1200,
    NSURLErrorServerCertificateUntrusted = -1202
};

extern NSString *NSURLErrorDomain;
extern NSString *NSLocalizedDescriptionKey;
extern NSString *NSURLErrorFailingURLStringErrorKey;
extern NSString *NSURLErrorFailingURLErrorKey;

#define NSURLSessionTransferSizeUnknown (-1LL)
#define NSURLSessionTaskPriorityLow 0.0f
#define NSURLSessionTaskPriorityDefault 0.5f
#define NSURLSessionTaskPriorityHigh 1.0f

@class NSURLResponse;
typedef void (^NSURLSessionDataTaskCompletionHandler)(NSData *data,
                                                      NSURLResponse *response,
                                                      NSError *error);

/* ---------------- NSURLRequest / NSMutableURLRequest ---------------- */
@interface NSURLRequest : NSObject
+ (id)requestWithURL:(NSURL *)url;
+ (id)requestWithURL:(NSURL *)url
         cachePolicy:(NSURLRequestCachePolicy)cachePolicy
     timeoutInterval:(double)timeoutInterval;
- (id)initWithURL:(NSURL *)url;
- (id)initWithURL:(NSURL *)url
      cachePolicy:(NSURLRequestCachePolicy)cachePolicy
  timeoutInterval:(double)timeoutInterval;
- (NSURL *)URL;
- (NSString *)HTTPMethod;
- (NSDictionary *)allHTTPHeaderFields; /* nil when no headers are set */
- (NSString *)valueForHTTPHeaderField:(NSString *)field;
- (NSData *)HTTPBody;
- (id)HTTPBodyStream; /* always nil in this subset */
- (double)timeoutInterval;
- (NSURLRequestCachePolicy)cachePolicy;
- (BOOL)HTTPShouldHandleCookies;
- (BOOL)allowsCellularAccess;
- (id)copyWithZone:(void *)zone;
- (id)mutableCopyWithZone:(void *)zone;
- (id)copy;
- (id)mutableCopy;
@end

@interface NSMutableURLRequest : NSURLRequest
- (void)setURL:(NSURL *)url;
- (void)setHTTPMethod:(NSString *)method;
- (void)setValue:(NSString *)value forHTTPHeaderField:(NSString *)field;
- (void)addValue:(NSString *)value forHTTPHeaderField:(NSString *)field;
- (void)setAllHTTPHeaderFields:(NSDictionary *)fields;
- (void)setHTTPBody:(NSData *)body;
- (void)setTimeoutInterval:(double)timeoutInterval;
- (void)setCachePolicy:(NSURLRequestCachePolicy)cachePolicy;
- (void)setHTTPShouldHandleCookies:(BOOL)handleCookies;
- (void)setAllowsCellularAccess:(BOOL)allows;
@end

/* ---------------- NSURLResponse / NSHTTPURLResponse ---------------- */
@interface NSURLResponse : NSObject
- (id)initWithURL:(NSURL *)url
         MIMEType:(NSString *)mimeType
expectedContentLength:(long long)length
 textEncodingName:(NSString *)encoding;
- (NSURL *)URL;
- (NSString *)MIMEType;
- (long long)expectedContentLength; /* -1 when unknown */
- (NSString *)textEncodingName;
- (NSString *)suggestedFilename;
- (id)copyWithZone:(void *)zone;
- (id)copy;
@end

@interface NSHTTPURLResponse : NSURLResponse
+ (NSString *)localizedStringForStatusCode:(NSInteger)statusCode;
- (id)initWithURL:(NSURL *)url
       statusCode:(NSInteger)statusCode
      HTTPVersion:(NSString *)version
     headerFields:(NSDictionary *)fields;
- (NSInteger)statusCode;
- (NSDictionary *)allHeaderFields;
- (NSString *)valueForHTTPHeaderField:(NSString *)field;
@end

/* ---------------- NSURLSessionConfiguration ---------------- */
@interface NSURLSessionConfiguration : NSObject
+ (id)defaultSessionConfiguration;
+ (id)ephemeralSessionConfiguration;
/* Stored identifier only: transfers still run in-process, synchronously
   on resume; there is no out-of-process background transfer. */
+ (id)backgroundSessionConfigurationWithIdentifier:(NSString *)identifier;
- (NSString *)identifier;
- (double)timeoutIntervalForRequest;
- (void)setTimeoutIntervalForRequest:(double)timeout;
- (double)timeoutIntervalForResource;
- (void)setTimeoutIntervalForResource:(double)timeout;
- (NSDictionary *)HTTPAdditionalHeaders;
- (void)setHTTPAdditionalHeaders:(NSDictionary *)headers;
- (BOOL)HTTPShouldSetCookies;
- (void)setHTTPShouldSetCookies:(BOOL)shouldSet;
- (NSHTTPCookieAcceptPolicy)HTTPCookieAcceptPolicy;
- (void)setHTTPCookieAcceptPolicy:(NSHTTPCookieAcceptPolicy)policy;
- (NSURLRequestCachePolicy)requestCachePolicy;
- (void)setRequestCachePolicy:(NSURLRequestCachePolicy)policy;
- (BOOL)allowsCellularAccess;
- (void)setAllowsCellularAccess:(BOOL)allows;
- (BOOL)waitsForConnectivity;
- (void)setWaitsForConnectivity:(BOOL)waits;
- (NSInteger)HTTPMaximumConnectionsPerHost; /* -1 = system default */
- (void)setHTTPMaximumConnectionsPerHost:(NSInteger)count;
- (BOOL)isDiscretionary;
- (void)setDiscretionary:(BOOL)discretionary;
- (id)copyWithZone:(void *)zone;
- (id)copy;
@end

/* ---------------- NSURLSessionTask / NSURLSessionDataTask ---------------- */
@interface NSURLSessionTask : NSObject
- (NSUInteger)taskIdentifier;
- (NSURLSessionTaskState)state;
- (NSURLRequest *)originalRequest; /* a copy */
- (NSURLRequest *)currentRequest;  /* a copy; URL follows redirects */
- (NSURLResponse *)response;
- (NSError *)error;
- (long long)countOfBytesReceived;
- (long long)countOfBytesExpectedToReceive; /* -1 when unknown */
- (long long)countOfBytesSent;
- (long long)countOfBytesExpectedToSend;
- (NSString *)taskDescription;
- (void)setTaskDescription:(NSString *)description;
- (float)priority;
- (void)setPriority:(float)priority;
- (void)resume;
- (void)suspend;
- (void)cancel;
@end

@interface NSURLSessionDataTask : NSURLSessionTask
@end

/* ---------------- NSURLSession ---------------- */
@interface NSURLSession : NSObject
+ (id)sharedSession;
+ (id)sessionWithConfiguration:(NSURLSessionConfiguration *)configuration;
/* delegate is stored, not retained, and never called in this subset;
   delegateQueue is stored and ignored: completion handlers run on the
   thread that calls -resume (or -cancel before the task starts). */
+ (id)sessionWithConfiguration:(NSURLSessionConfiguration *)configuration
                      delegate:(id)delegate
                 delegateQueue:(id)queue;
- (NSURLSessionConfiguration *)configuration; /* a copy */
- (id)delegate;
- (id)delegateQueue;
- (NSString *)sessionDescription;
- (void)setSessionDescription:(NSString *)description;
- (NSURLSessionDataTask *)dataTaskWithURL:(NSURL *)url;
- (NSURLSessionDataTask *)dataTaskWithURL:(NSURL *)url
                       completionHandler:(NSURLSessionDataTaskCompletionHandler)handler;
- (NSURLSessionDataTask *)dataTaskWithRequest:(NSURLRequest *)request;
- (NSURLSessionDataTask *)dataTaskWithRequest:(NSURLRequest *)request
                           completionHandler:(NSURLSessionDataTaskCompletionHandler)handler;
- (void)getAllTasksWithCompletionHandler:(void (^)(NSArray *tasks))handler;
- (void)finishTasksAndInvalidate;
- (void)invalidateAndCancel;
- (void)resetWithCompletionHandler:(void (^)(void))handler;
- (void)flushWithCompletionHandler:(void (^)(void))handler;
@end

/* Host transport probe: 1 when the host libcurl was dlopen'ed and its
   entry points resolved, else 0 (data tasks then complete with an
   NSURLErrorNetworkConnectionLost error naming the load failure). */
int ina_network_curl_available(void);
const char *ina_network_curl_version(void); /* NULL when unavailable */

#endif
