/* Clean-room declarations of the public HealthKit + StoreKit API
   surface our runtime implements (src/health_store.c). Written by
   us; no Apple headers. Ivar layouts are NOT promised here: do not
   subclass these classes expecting host ivar offsets, and do not
   access ivars directly.
 *
 * Honest subset limits (see src/health_store.c):
 * - HealthKit authorization is local in-process bookkeeping: no
 *   system prompt, no OS permission, no sensor. Requested share
 *   types are recorded as authorized; read-only types keep
 *   reporting HKAuthorizationStatusNotDetermined, mirroring the
 *   real API's read-privacy behaviour.
 * - HKQuantitySamples live in a process-wide in-memory list only.
 *   Nothing persists across runs and no other app/device data
 *   exists; step count is whatever the guest itself saved (or 0).
 * - This runtime has no NSDate/NSSet/NSPredicate/NSDecimalNumber/
 *   NSLocale/NSUUID yet: dates are opaque `id` values stored as
 *   given, type collections are NSArray (not NSSet), query
 *   predicates are stored but never evaluated (fetch filters by
 *   sample type + limit only), SKProduct price is NSNumber, and
 *   HKSample UUID is an NSString.
 * - StoreKit has NO store: there is no App Store, account, receipt
 *   or payment backend. +[SKPaymentQueue canMakePayments] is NO and
 *   every payment is rejected as a failed transaction with
 *   SKErrorDomain/SKErrorPaymentNotAllowed. Products come only
 *   from the local INA_STORE_PRODUCTS_JSON environment variable
 *   (a JSON array of {"productIdentifier","localizedTitle",
 *   "localizedDescription","price"} objects); with it unset the
 *   catalog is empty and every requested identifier is invalid.
 * - All completion handlers and delegate callbacks run
 *   synchronously, on the calling thread, before the method that
 *   took them returns. */
#ifndef INA_HEALTH_STORE_H
#define INA_HEALTH_STORE_H
#import "ina_foundation.h"

/* ================= HealthKit ================= */

typedef enum {
    HKAuthorizationStatusNotDetermined = 0,
    HKAuthorizationStatusSharingDenied = 1,
    HKAuthorizationStatusSharingAuthorized = 2
} HKAuthorizationStatus;

typedef enum {
    HKAuthorizationRequestStatusUnknown = 0,
    HKAuthorizationRequestStatusShouldRequest = 1,
    HKAuthorizationRequestStatusUnnecessary = 2
} HKAuthorizationRequestStatus;

/* HKErrorDomain codes this subset produces (public values). */
typedef enum {
    HKErrorNoError = 0,
    HKErrorHealthDataUnavailable = 1,
    HKErrorHealthDataRestricted = 2,
    HKErrorInvalidArgument = 3,
    HKErrorAuthorizationDenied = 4,
    HKErrorAuthorizationNotDetermined = 5,
    HKErrorDatabaseInaccessible = 6,
    HKErrorUserCanceled = 7
} HKErrorCode;

typedef enum {
    HKStatisticsOptionNone = 0,
    HKStatisticsOptionDiscreteAverage = (1 << 0),
    HKStatisticsOptionDiscreteMin = (1 << 1),
    HKStatisticsOptionDiscreteMax = (1 << 2),
    HKStatisticsOptionCumulativeSum = (1 << 3),
    HKStatisticsOptionDiscreteMostRecent = (1 << 4)
} HKStatisticsOptions;

/* HKSampleQuery limit meaning "no limit" (public value). */
enum { HKObjectQueryNoLimit = 0 };

extern NSString *HKErrorDomain;
extern NSString *HKQuantityTypeIdentifierStepCount;
extern NSString *HKQuantityTypeIdentifierHeartRate;
extern NSString *HKQuantityTypeIdentifierDistanceWalkingRunning;
extern NSString *HKQuantityTypeIdentifierActiveEnergyBurned;
extern NSString *HKQuantityTypeIdentifierBodyMass;
extern NSString *HKQuantityTypeIdentifierHeight;

@class HKQuantityType, HKQuantity, HKUnit, HKSample, HKQuery;

/* ---------------- HKObjectType ---------------- */
@interface HKObjectType : NSObject
/* nil for a nil/empty identifier. */
+ (id)quantityTypeForIdentifier:(NSString *)identifier;
+ (id)categoryTypeForIdentifier:(NSString *)identifier;
- (NSString *)identifier;
@end

@interface HKQuantityType : HKObjectType
/* The only unit this subset knows per type is "count" for step
   count; other types report nil (no unit table). */
- (BOOL)isCompatibleWithUnit:(HKUnit *)unit;
@end

@interface HKCategoryType : HKObjectType
@end

/* ---------------- HKUnit / HKQuantity ---------------- */
/* Units are compared by unitString only; there is no conversion
   table. "count" is the one built-in unit. */
@interface HKUnit : NSObject
+ (id)countUnit;
+ (id)unitFromString:(NSString *)string; /* nil when empty */
- (NSString *)unitString;
@end

@interface HKQuantity : NSObject
+ (id)quantityWithUnit:(HKUnit *)unit doubleValue:(double)value;
- (id)initWithUnit:(HKUnit *)unit doubleValue:(double)value;
/* The stored value when unit matches (same unitString), else 0:
   no unit conversion exists in this subset. */
- (double)doubleValueForUnit:(HKUnit *)unit;
- (BOOL)isCompatibleWithUnit:(HKUnit *)unit;
@end

/* ---------------- HKSample / HKQuantitySample ---------------- */
@interface HKSample : NSObject
- (HKQuantityType *)sampleType;
- (id)startDate; /* opaque stored value, may be nil */
- (id)endDate;   /* opaque stored value, may be nil */
- (NSString *)UUID; /* local identifier string; no NSUUID here */
- (NSDictionary *)metadata;      /* always nil in this subset */
- (id)sourceRevision;            /* always nil */
- (id)device;                    /* always nil */
@end

@interface HKQuantitySample : HKSample
/* nil when type or quantity is nil. Dates are stored as given. */
+ (id)quantitySampleWithType:(HKQuantityType *)type
                    quantity:(HKQuantity *)quantity
                   startDate:(id)startDate
                     endDate:(id)endDate;
- (id)initWithType:(HKQuantityType *)type
          quantity:(HKQuantity *)quantity
         startDate:(id)startDate
           endDate:(id)endDate;
- (HKQuantityType *)quantityType;
- (HKQuantity *)quantity;
@end

/* ---------------- queries ---------------- */
@interface HKQuery : NSObject
- (id)predicate; /* stored, never evaluated */
@end

@interface HKSampleQuery : HKQuery
/* predicate and sortDescriptors are stored but never evaluated:
   fetch returns saved samples of sampleType in save order, capped
   at limit (HKObjectQueryNoLimit = all). */
- (id)initWithSampleType:(HKQuantityType *)sampleType
               predicate:(id)predicate
                   limit:(NSUInteger)limit
         sortDescriptors:(NSArray *)sortDescriptors
          resultsHandler:(void (^)(HKSampleQuery *query,
                                   NSArray *results,
                                   NSError *error))handler;
- (HKQuantityType *)sampleType;
- (NSUInteger)limit;
@end

@interface HKStatistics : NSObject
- (HKQuantityType *)quantityType;
- (HKQuantity *)sumQuantity;        /* nil unless requested+present */
- (HKQuantity *)averageQuantity;    /* nil unless requested+present */
- (HKQuantity *)minimumQuantity;    /* nil unless requested+present */
- (HKQuantity *)maximumQuantity;    /* nil unless requested+present */
- (HKQuantity *)mostRecentQuantity; /* nil unless requested+present */
- (id)startDate; /* always nil in this subset */
- (id)endDate;   /* always nil */
- (NSArray *)sources; /* always empty */
@end

@interface HKStatisticsQuery : HKQuery
/* Aggregates the in-memory samples of quantityType; predicate is
   stored but never evaluated. */
- (id)initWithQuantityType:(HKQuantityType *)quantityType
    quantitySamplePredicate:(id)predicate
                    options:(HKStatisticsOptions)options
          completionHandler:(void (^)(HKStatisticsQuery *query,
                                      HKStatistics *result,
                                      NSError *error))handler;
- (HKQuantityType *)quantityType;
- (HKStatisticsOptions)options;
@end

/* ---------------- HKHealthStore ---------------- */
/* State (authorization + samples) is process-wide, like the real
   system store: every HKHealthStore instance sees the same data. */
@interface HKHealthStore : NSObject
/* YES: the local in-memory store exists. It holds only what the
   guest saved this run; there is no sensor or system data. */
+ (BOOL)isHealthDataAvailable;
/* typesToShare/typesToRead are NSArray of HKObjectType (or
   NSString identifiers) here, not NSSet. Local bookkeeping only:
   requested share types become SharingAuthorized, no prompt is
   shown. Completion runs synchronously with (YES, nil), or
   (NO, HKErrorInvalidArgument) when both collections are empty. */
- (void)requestAuthorizationToShareTypes:(NSArray *)typesToShare
                               readTypes:(NSArray *)typesToRead
                              completion:(void (^)(BOOL success,
                                                   NSError *error))handler;
- (HKAuthorizationStatus)authorizationStatusForType:(HKObjectType *)type;
- (void)getRequestStatusForAuthorizationToShareTypes:(NSArray *)typesToShare
                                           readTypes:(NSArray *)typesToRead
                                          completion:(void (^)(
                                              HKAuthorizationRequestStatus status,
                                              NSError *error))handler;
/* Saves into the in-memory list. Fails with
   HKErrorAuthorizationNotDetermined when the sample's type was
   never requested for sharing, HKErrorInvalidArgument for a
   non-HKQuantitySample. Completion: (BOOL, NSError *). */
- (void)saveObject:(HKSample *)object
    withCompletion:(void (^)(BOOL success, NSError *error))handler;
- (void)saveObjects:(NSArray *)objects
     withCompletion:(void (^)(BOOL success, NSError *error))handler;
/* Removes the exact saved sample (by UUID); (NO, error) when it
   was never saved here. */
- (void)deleteObject:(HKSample *)object
      withCompletion:(void (^)(BOOL success, NSError *error))handler;
/* Runs HKSampleQuery/HKStatisticsQuery synchronously and calls
   their handler before returning. Other query classes complete
   with HKErrorInvalidArgument when they carry a handler we know. */
- (void)executeQuery:(HKQuery *)query;
/* No-op: queries already ran synchronously. */
- (void)stopQuery:(HKQuery *)query;
@end

/* ================= StoreKit ================= */

typedef enum {
    SKErrorUnknown = 0,
    SKErrorClientInvalid = 1,
    SKErrorPaymentCancelled = 2,
    SKErrorPaymentInvalid = 3,
    SKErrorPaymentNotAllowed = 4,
    SKErrorStoreProductNotAvailable = 5
} SKErrorCode;

typedef enum {
    SKPaymentTransactionStatePurchasing = 0,
    SKPaymentTransactionStatePurchased = 1,
    SKPaymentTransactionStateFailed = 2,
    SKPaymentTransactionStateRestored = 3,
    SKPaymentTransactionStateDeferred = 4
} SKPaymentTransactionState;

extern NSString *SKErrorDomain;

@class SKProduct, SKPayment, SKPaymentQueue, SKProductsRequest,
    SKProductsResponse, SKRequest;

/* ---------------- SKProduct ---------------- */
/* Only the local catalog (INA_STORE_PRODUCTS_JSON) creates these. */
@interface SKProduct : NSObject
- (NSString *)productIdentifier;
- (NSString *)localizedTitle;
- (NSString *)localizedDescription;
- (NSNumber *)price; /* NSNumber here; no NSDecimalNumber yet */
- (id)priceLocale;   /* always nil: no NSLocale in this runtime */
- (BOOL)isDownloadable; /* always NO */
- (NSArray *)downloadContentLengths; /* always empty */
- (NSString *)subscriptionGroupIdentifier; /* always nil */
- (id)introductoryPrice; /* always nil */
- (NSArray *)discounts;  /* always empty */
@end

/* ---------------- SKRequest / products request ---------------- */
@interface SKRequest : NSObject
- (id)delegate;             /* stored, not retained */
- (void)setDelegate:(id)delegate;
- (void)start;
- (void)cancel;
@end

@interface SKProductsResponse : NSObject
- (NSArray *)products;                    /* of SKProduct */
- (NSArray *)invalidProductIdentifiers;   /* of NSString */
@end

@interface SKProductsRequest : SKRequest
/* productIdentifiers is NSArray of NSString here, not NSSet.
   -start answers synchronously from the local catalog in
   INA_STORE_PRODUCTS_JSON: known identifiers come back as
   SKProduct, the rest as invalidProductIdentifiers. Malformed
   catalog JSON fails via request:didFailWithError:. */
- (id)initWithProductIdentifiers:(NSArray *)productIdentifiers;
@end

/* Delegate callbacks this subset sends (all optional, all
   synchronous). Declared as a plain interface, not a protocol,
   because this runtime has no protocol objects yet. */
@interface NSObject (INAStoreKitDelegate)
- (void)productsRequest:(SKProductsRequest *)request
     didReceiveResponse:(SKProductsResponse *)response;
- (void)requestDidFinish:(SKRequest *)request;
- (void)request:(SKRequest *)request didFailWithError:(NSError *)error;
- (void)paymentQueue:(SKPaymentQueue *)queue
    updatedTransactions:(NSArray *)transactions;
- (void)paymentQueue:(SKPaymentQueue *)queue
    restoreCompletedTransactionsFailedWithError:(NSError *)error;
- (void)paymentQueueRestoreCompletedTransactionsFinished:
    (SKPaymentQueue *)queue;
@end

/* ---------------- SKPayment ---------------- */
@interface SKPayment : NSObject
+ (id)paymentWithProduct:(SKProduct *)product;
- (id)initWithProduct:(SKProduct *)product;
- (NSString *)productIdentifier;
- (NSInteger)quantity;
- (NSString *)applicationUsername; /* nil unless set on mutable */
- (NSData *)requestData;           /* always nil */
- (BOOL)simulatesAskToBuyInSandbox;
@end

@interface SKMutablePayment : SKPayment
- (void)setQuantity:(NSInteger)quantity;
- (void)setApplicationUsername:(NSString *)username;
- (void)setSimulatesAskToBuyInSandbox:(BOOL)simulates;
@end

/* ---------------- SKPaymentTransaction ---------------- */
@interface SKPaymentTransaction : NSObject
- (SKPaymentTransactionState)transactionState;
- (SKPayment *)payment;
- (NSError *)error; /* set on the failed transactions we produce */
- (NSString *)transactionIdentifier; /* always nil: no store */
- (id)transactionDate;               /* always nil */
- (SKPaymentTransaction *)originalTransaction; /* always nil */
- (NSArray *)downloads;              /* always empty */
@end

/* ---------------- SKPaymentQueue ---------------- */
@interface SKPaymentQueue : NSObject
+ (id)defaultQueue;
/* Always NO: there is no App Store or payment backend here. */
+ (BOOL)canMakePayments;
- (void)addTransactionObserver:(id)observer;    /* not retained */
- (void)removeTransactionObserver:(id)observer;
/* Rejects honestly and synchronously: the payment becomes a
   SKPaymentTransactionStateFailed transaction with
   SKErrorPaymentNotAllowed, observers get
   paymentQueue:updatedTransactions:, and the transaction stays
   in -transactions until finishTransaction:. Nothing is charged
   and no product is ever granted. */
- (void)addPayment:(SKPayment *)payment;
- (NSArray *)transactions; /* unfinished (failed) transactions */
- (void)finishTransaction:(SKPaymentTransaction *)transaction;
/* Fails honestly via
   paymentQueue:restoreCompletedTransactionsFailedWithError:
   (SKErrorPaymentNotAllowed); there are no purchases to restore. */
- (void)restoreCompletedTransactions;
- (void)restoreCompletedTransactionsWithApplicationUsername:
    (NSString *)username;
@end

/* Host probes. Payments are never possible in this subset; the
   counts reflect the process-wide in-memory health store and the
   last local product catalog read (0 before any request). Step
   count total sums saved HKQuantityTypeIdentifierStepCount
   samples (0 when the guest saved none). */
int ina_store_can_make_payments(void); /* always 0 */
long ina_store_product_count(void);
long ina_health_sample_count(void);
double ina_health_step_count_total(void);

#endif
