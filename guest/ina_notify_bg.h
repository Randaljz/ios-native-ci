/* Clean-room declarations of the public UserNotifications +
   BackgroundTasks API surface our runtime implements
   (src/notify_bg.c). Written by us; no Apple headers. Ivar layouts
   are NOT promised here: do not subclass these classes expecting host
   ivar offsets, and do not access ivars directly.
 *
 * Honest subset limits (see src/notify_bg.c): authorization is local
 * in-process bookkeeping (no system prompt), notification requests
 * are stored in a local pending list and are NEVER delivered (no
 * banner/sound/badge, triggers never fire, no APNs push), and
 * background tasks are only registered/recorded -- launch handlers
 * are never invoked and nothing runs in the background. All
 * completion handlers are called synchronously before the method
 * that took them returns. NSDate/NSDateComponents/NSSet are not in
 * this runtime yet, so earliestBeginDate, dateComponents and
 * notification categories are opaque `id` values stored as given. */
#ifndef INA_NOTIFY_BG_H
#define INA_NOTIFY_BG_H
#import "ina_foundation.h"

/* ---------------- UserNotifications: enums ---------------- */
typedef enum {
    UNAuthorizationOptionBadge = (1 << 0),
    UNAuthorizationOptionSound = (1 << 1),
    UNAuthorizationOptionAlert = (1 << 2),
    UNAuthorizationOptionCarPlay = (1 << 3),
    UNAuthorizationOptionCriticalAlert = (1 << 4),
    UNAuthorizationOptionProvidesAppNotificationSettings = (1 << 5),
    UNAuthorizationOptionProvisional = (1 << 6),
    UNAuthorizationOptionAnnouncement = (1 << 7),
    UNAuthorizationOptionTimeSensitive = (1 << 8)
} UNAuthorizationOptions;

typedef enum {
    UNAuthorizationStatusNotDetermined = 0,
    UNAuthorizationStatusDenied = 1,
    UNAuthorizationStatusAuthorized = 2,
    UNAuthorizationStatusProvisional = 3,
    UNAuthorizationStatusEphemeral = 4
} UNAuthorizationStatus;

typedef enum {
    UNNotificationSettingNotSupported = 0,
    UNNotificationSettingDisabled = 1,
    UNNotificationSettingEnabled = 2
} UNNotificationSetting;

typedef enum {
    UNAlertStyleNone = 0,
    UNAlertStyleBanner = 1,
    UNAlertStyleAlert = 2
} UNAlertStyle;

typedef enum {
    UNShowPreviewsSettingAlways = 0,
    UNShowPreviewsSettingWhenAuthenticated = 1,
    UNShowPreviewsSettingNever = 2
} UNShowPreviewsSetting;

typedef enum {
    UNNotificationInterruptionLevelPassive = 0,
    UNNotificationInterruptionLevelActive = 1,
    UNNotificationInterruptionLevelTimeSensitive = 2,
    UNNotificationInterruptionLevelCritical = 3
} UNNotificationInterruptionLevel;

typedef enum {
    UNNotificationActionOptionNone = 0,
    UNNotificationActionOptionAuthenticationRequired = (1 << 0),
    UNNotificationActionOptionDestructive = (1 << 1),
    UNNotificationActionOptionForeground = (1 << 2)
} UNNotificationActionOptions;

typedef enum {
    UNNotificationCategoryOptionNone = 0,
    UNNotificationCategoryOptionCustomDismissAction = (1 << 0),
    UNNotificationCategoryOptionAllowInCarPlay = (1 << 1),
    UNNotificationCategoryOptionHiddenPreviewsShowTitle = (1 << 2),
    UNNotificationCategoryOptionHiddenPreviewsShowSubtitle = (1 << 3),
    UNNotificationCategoryOptionAllowAnnouncement = (1 << 4)
} UNNotificationCategoryOptions;

/* UNErrorDomain codes this subset produces. Code 0 is our local
   "invalid argument" code; 1 is the public not-allowed code. */
enum {
    UNErrorCodeInvalidArgumentLocal = 0,
    UNErrorCodeNotificationsNotAllowed = 1
};

extern NSString *UNErrorDomain;
extern NSString *UNNotificationDismissActionIdentifier;
extern NSString *UNNotificationDefaultActionIdentifier;

@class UNNotificationSettings, UNNotificationRequest, UNNotification;

/* ---------------- UNNotificationSettings ---------------- */
/* Snapshot object; a fresh one is built for every settings query. */
@interface UNNotificationSettings : NSObject
- (UNAuthorizationStatus)authorizationStatus;
- (UNNotificationSetting)soundSetting;
- (UNNotificationSetting)badgeSetting;
- (UNNotificationSetting)alertSetting;
- (UNNotificationSetting)notificationCenterSetting;
- (UNNotificationSetting)lockScreenSetting;
- (UNNotificationSetting)carPlaySetting;
- (UNNotificationSetting)criticalAlertSetting;
- (UNNotificationSetting)announcementSetting;
- (UNNotificationSetting)timeSensitiveSetting;
- (UNAlertStyle)alertStyle;
- (UNShowPreviewsSetting)showPreviewsSetting;
@end

/* ---------------- UNNotificationSound ---------------- */
@interface UNNotificationSound : NSObject
+ (id)defaultSound;
+ (id)soundNamed:(NSString *)name;
+ (id)defaultCriticalSound;
+ (id)defaultCriticalSoundWithAudioVolume:(float)volume;
+ (id)criticalSoundNamed:(NSString *)name;
+ (id)criticalSoundNamed:(NSString *)name withAudioVolume:(float)volume;
@end

/* ---------------- UNNotificationAttachment ---------------- */
@interface UNNotificationAttachment : NSObject
/* Stored only; the file at URL is never read or copied. */
+ (id)attachmentWithIdentifier:(NSString *)identifier
                           URL:(NSURL *)url
                       options:(NSDictionary *)options
                         error:(NSError **)error;
- (NSString *)identifier;
- (NSURL *)URL;
@end

/* ---------------- UNNotificationContent ---------------- */
@interface UNNotificationContent : NSObject
- (NSString *)title;
- (NSString *)subtitle;
- (NSString *)body;
- (NSNumber *)badge;               /* nil when unset */
- (UNNotificationSound *)sound;    /* nil when unset */
- (NSDictionary *)userInfo;
- (NSArray *)attachments;
- (NSString *)categoryIdentifier;
- (NSString *)threadIdentifier;
- (NSString *)launchImageName;
- (NSString *)summaryArgument;
- (NSUInteger)summaryArgumentCount;
- (NSString *)targetContentIdentifier;
- (UNNotificationInterruptionLevel)interruptionLevel;
- (double)relevanceScore;
- (id)copyWithZone:(void *)zone;         /* immutable copy */
- (id)mutableCopyWithZone:(void *)zone;  /* UNMutableNotificationContent */
- (id)copy;
- (id)mutableCopy;
@end

@interface UNMutableNotificationContent : UNNotificationContent
- (void)setTitle:(NSString *)title;
- (void)setSubtitle:(NSString *)subtitle;
- (void)setBody:(NSString *)body;
- (void)setBadge:(NSNumber *)badge;
- (void)setSound:(UNNotificationSound *)sound;
- (void)setUserInfo:(NSDictionary *)userInfo;
- (void)setAttachments:(NSArray *)attachments;
- (void)setCategoryIdentifier:(NSString *)identifier;
- (void)setThreadIdentifier:(NSString *)identifier;
- (void)setLaunchImageName:(NSString *)name;
- (void)setSummaryArgument:(NSString *)argument;
- (void)setSummaryArgumentCount:(NSUInteger)count;
- (void)setTargetContentIdentifier:(NSString *)identifier;
- (void)setInterruptionLevel:(UNNotificationInterruptionLevel)level;
- (void)setRelevanceScore:(double)score;
@end

/* ---------------- triggers ---------------- */
/* Triggers are stored on the request and reported back; they never
   fire in this subset, so nothing is ever delivered. */
@interface UNNotificationTrigger : NSObject
- (BOOL)repeats;
@end

@interface UNTimeIntervalNotificationTrigger : UNNotificationTrigger
/* nil when timeInterval <= 0. */
+ (id)triggerWithTimeInterval:(double)timeInterval repeats:(BOOL)repeats;
- (double)timeInterval;
@end

@interface UNCalendarNotificationTrigger : UNNotificationTrigger
/* dateComponents is an opaque stored value (no NSDateComponents in
   this runtime yet); it is never evaluated. */
+ (id)triggerWithDateMatchingComponents:(id)dateComponents
                                repeats:(BOOL)repeats;
- (id)dateComponents;
@end

/* ---------------- UNNotificationRequest ---------------- */
@interface UNNotificationRequest : NSObject
/* nil when identifier is nil/empty or content is nil. The content is
   copied (immutable) at creation, as on the real API. */
+ (id)requestWithIdentifier:(NSString *)identifier
                    content:(UNNotificationContent *)content
                    trigger:(UNNotificationTrigger *)trigger;
- (NSString *)identifier;
- (UNNotificationContent *)content;
- (UNNotificationTrigger *)trigger; /* may be nil */
@end

/* ---------------- UNNotification / response ---------------- */
/* Nothing is ever delivered, so guests only see these if they build
   them via alloc/init (empty) -- delivered lists are always empty. */
@interface UNNotification : NSObject
- (id)date; /* always nil in this subset */
- (UNNotificationRequest *)request;
@end

@interface UNNotificationResponse : NSObject
- (UNNotification *)notification;
- (NSString *)actionIdentifier;
@end

/* ---------------- actions / categories ---------------- */
@interface UNNotificationAction : NSObject
+ (id)actionWithIdentifier:(NSString *)identifier
                     title:(NSString *)title
                   options:(UNNotificationActionOptions)options;
- (NSString *)identifier;
- (NSString *)title;
- (UNNotificationActionOptions)options;
@end

@interface UNNotificationCategory : NSObject
/* actions / intentIdentifiers are stored as given (arrays here;
   intentIdentifiers is opaque). */
+ (id)categoryWithIdentifier:(NSString *)identifier
                     actions:(NSArray *)actions
           intentIdentifiers:(id)intentIdentifiers
                     options:(UNNotificationCategoryOptions)options;
- (NSString *)identifier;
- (NSArray *)actions;
- (id)intentIdentifiers;
- (UNNotificationCategoryOptions)options;
@end

/* ---------------- UNUserNotificationCenter ---------------- */
@interface UNUserNotificationCenter : NSObject
+ (id)currentNotificationCenter;
/* Stored, not retained, and never called: no notification is ever
   delivered or responded to in this subset. */
- (id)delegate;
- (void)setDelegate:(id)delegate;
/* Local bookkeeping only: no system prompt is shown. Requested
   options are recorded as granted (provisional-only requests report
   UNAuthorizationStatusProvisional); an empty options mask grants
   nothing and leaves the status unchanged. Completion runs
   synchronously with (granted, nil). */
- (void)requestAuthorizationWithOptions:(UNAuthorizationOptions)options
                      completionHandler:(void (^)(BOOL granted,
                                                  NSError *error))handler;
- (void)getNotificationSettingsWithCompletionHandler:
    (void (^)(UNNotificationSettings *settings))handler;
/* Stores the request in the local pending list (same identifier
   replaces the previous pending request; at most 64 pending, the
   oldest is dropped beyond that). Fails with UNErrorDomain code 1
   when not authorized, code 0 for a nil/invalid request. The
   request is never delivered and its trigger never fires. */
- (void)addNotificationRequest:(UNNotificationRequest *)request
         withCompletionHandler:(void (^)(NSError *error))handler;
- (void)getPendingNotificationRequestsWithCompletionHandler:
    (void (^)(NSArray *requests))handler;
- (void)removePendingNotificationRequestsWithIdentifiers:(NSArray *)identifiers;
- (void)removeAllPendingNotificationRequests;
/* Always empty: nothing is ever delivered. */
- (void)getDeliveredNotificationsWithCompletionHandler:
    (void (^)(NSArray *notifications))handler;
- (void)removeDeliveredNotificationsWithIdentifiers:(NSArray *)identifiers;
- (void)removeAllDeliveredNotifications;
/* Categories are stored opaquely (an NSSet on the real API; any id
   here) and handed back unchanged. Default is an empty NSArray. */
- (void)setNotificationCategories:(id)categories;
- (void)getNotificationCategoriesWithCompletionHandler:
    (void (^)(id categories))handler;
@end

/* ---------------- BackgroundTasks: enums ---------------- */
/* BGTaskSchedulerErrorDomain codes this subset produces. */
typedef enum {
    BGTaskSchedulerErrorCodeUnavailable = 1,
    BGTaskSchedulerErrorCodeTooManyPendingTaskRequests = 2,
    BGTaskSchedulerErrorCodeNotPermitted = 3
} BGTaskSchedulerErrorCode;

extern NSString *BGTaskSchedulerErrorDomain;

@class BGTask;

/* ---------------- BGTaskRequest ---------------- */
@interface BGTaskRequest : NSObject
- (id)initWithIdentifier:(NSString *)identifier;
- (NSString *)identifier;
/* Opaque stored value (no NSDate in this runtime yet); it is never
   honoured -- no timer is ever armed. */
- (id)earliestBeginDate;
- (void)setEarliestBeginDate:(id)date;
@end

@interface BGAppRefreshTaskRequest : BGTaskRequest
@end

@interface BGProcessingTaskRequest : BGTaskRequest
- (BOOL)requiresNetworkConnectivity;
- (void)setRequiresNetworkConnectivity:(BOOL)requires;
- (BOOL)requiresExternalPower;
- (void)setRequiresExternalPower:(BOOL)requires;
@end

/* ---------------- BGTask ---------------- */
/* Only the system creates these on the real API, and here the system
   never does: launch handlers are never invoked, so a guest should
   never receive one. alloc/init yields an empty task whose
   setTaskCompletedWithSuccess: is recorded and otherwise inert. */
@interface BGTask : NSObject
- (NSString *)identifier;
- (void (^)(void))expirationHandler; /* stored, never called */
- (void)setExpirationHandler:(void (^)(void))handler;
- (void)setTaskCompletedWithSuccess:(BOOL)success;
@end

@interface BGAppRefreshTask : BGTask
@end

@interface BGProcessingTask : BGTask
@end

/* ---------------- BGTaskScheduler ---------------- */
@interface BGTaskScheduler : NSObject
+ (id)sharedScheduler;
/* Records the registration (identifier + copied launch handler;
   queue stored, ignored). Returns NO for a nil/empty identifier, a
   nil handler, a duplicate identifier, or beyond 32 registrations.
   The handler is NEVER invoked: there is no background execution
   in this runtime. */
- (BOOL)registerForTaskWithIdentifier:(NSString *)identifier
                           usingQueue:(id)queue
                        launchHandler:(void (^)(BGTask *task))handler;
/* Records the request in the local pending list (same identifier
   replaces the previous pending request; at most 32 pending).
   Returns NO with BGTaskSchedulerErrorDomain code 3 when the
   identifier was never registered (or the request is invalid) and
   code 2 when the pending list is full. YES means "recorded"
   only: the task will not run, in the background or otherwise,
   and earliestBeginDate arms no timer. */
- (BOOL)submitTaskRequest:(BGTaskRequest *)request error:(NSError **)error;
- (void)cancelTaskRequestWithIdentifier:(NSString *)identifier;
- (void)cancelAllTaskRequests;
- (void)getPendingTaskRequestsWithCompletionHandler:
    (void (^)(NSArray *taskRequests))handler;
@end

/* Host probes. Background execution is not supported, ever, in this
   subset; the counts reflect the singleton center/scheduler local
   lists (0 before they are first touched). */
int ina_notify_bg_background_execution_supported(void); /* always 0 */
long ina_notify_pending_count(void);
long ina_notify_authorization_status(void); /* UNAuthorizationStatus */
long ina_bg_registered_count(void);
long ina_bg_pending_count(void);

#endif
