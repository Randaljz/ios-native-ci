/* Clean-room declarations of the public CoreData / WebKit API surface
   our runtime implements (src/dataweb.c). Written by us; no Apple
   headers. This is an honest subset, not the full frameworks:
 *
 * CoreData: schemaless. Entities are names; attributes are whatever
 * keys you setValue:forKey: (NSString/NSNumber/NSNull/NSData/NSURL
 * and NSArray/NSDictionary of those). NSSQLiteStoreType persists to a
 * real SQLite database through the host libsqlite3 (dlopen'ed) in one
 * table ina_managed_objects(entity, object_id, attributes-as-JSON);
 * when libsqlite3 is absent it falls back to a JSON file at
 * "<store path>.json" (logged to stderr; probe with
 * ina_coredata_sqlite_available() / -[NSPersistentStore ina_backendName];
 * INA_COREDATA_NO_SQLITE=1 forces the fallback for testing).
 * NSInMemoryStoreType works; Binary/XML stores return an error.
 * No migrations, relationships/faulting, validation, undo, or change
 * notifications. NSPredicate/NSSortDescriptor/NSSet subsets needed by
 * fetch are declared here because Foundation does not provide them yet.
 * NSManagedObject and WKWebView ivar layouts are mirrored so guest
 * subclasses get correct offsets; do not subclass the other classes
 * expecting host ivar offsets.
 *
 * WebKit: no rendering/layout engine. WKWebView records the URL and
 * the <title> parsed from the HTML. loadHTMLString:/loadData:/
 * loadFileURL: parse locally; loadRequest: with http(s) fetches the
 * body synchronously through NSURLSession (src/network.c) and parses
 * its title. evaluateJavaScript: supports a small expression subset
 * (document.title, document.URL, location.href, literals, arithmetic,
 * string concatenation/comparison, a few string methods) and reports
 * an NSError for anything else instead of pretending. Completion
 * handlers and navigation-delegate callbacks run synchronously before
 * the load/evaluate call returns. */
#ifndef INA_DATAWEB_H
#define INA_DATAWEB_H
#import "ina_foundation.h"
#import "ina_uikit.h"

@class NSURLRequest, NSManagedObjectContext, NSManagedObjectModel,
    NSPersistentStoreCoordinator, NSPersistentStore, NSEntityDescription,
    NSManagedObject, NSManagedObjectID, NSFetchRequest, NSPredicate,
    NSSortDescriptor, WKWebView, WKNavigation, WKWebViewConfiguration;

/* ---------------- NSSet / NSMutableSet (subset) ---------------- */
/* also declared in ina_uikit.h (touch delivery); guard keeps one */
#ifndef INA_NSSET_INTERFACE_DECLARED
#define INA_NSSET_INTERFACE_DECLARED
@interface NSSet : NSObject
+ (id)set;
+ (id)setWithObject:(id)object;
+ (id)setWithObjects:(const id *)objects count:(NSUInteger)count;
- (NSUInteger)count;
- (id)allObjects; /* NSArray */
- (BOOL)containsObject:(id)object;
- (id)member:(id)object;
- (id)anyObject;
@end
@interface NSMutableSet : NSSet
- (void)addObject:(id)object;
- (void)removeObject:(id)object;
- (void)removeAllObjects;
@end
#endif /* INA_NSSET_INTERFACE_DECLARED */

/* ---------------- NSPredicate (subset) ----------------
   Grammar: clause (AND|OR clause)* where a clause is
   "key OP value", OP one of ==, =, !=, <>, >, <, >=, <=, CONTAINS,
   BEGINSWITH, ENDSWITH, LIKE (only % wildcards), IN; value is %@, %d,
   %ld, %f, a 'quoted string', a number, true/false, or nil.
   Keys may be dotted key paths into dictionaries/managed objects. */
@interface NSPredicate : NSObject
+ (id)predicateWithFormat:(NSString *)format, ...;
+ (id)predicateWithValue:(BOOL)value;
- (BOOL)evaluateWithObject:(id)object;
- (NSString *)predicateFormat;
@end

/* ---------------- NSSortDescriptor (subset) ---------------- */
@interface NSSortDescriptor : NSObject
+ (id)sortDescriptorWithKey:(NSString *)key ascending:(BOOL)ascending;
- (id)initWithKey:(NSString *)key ascending:(BOOL)ascending;
- (NSString *)key;
- (BOOL)ascending;
@end

/* ---------------- CoreData ---------------- */
extern NSString *NSSQLiteStoreType;
extern NSString *NSInMemoryStoreType;
extern NSString *NSBinaryStoreType;
extern NSString *NSXMLStoreType;
extern NSString *NSCocoaErrorDomain;

typedef enum {
    NSConfinementConcurrencyType = 0,
    NSPrivateQueueConcurrencyType = 1,
    NSMainQueueConcurrencyType = 2
} NSManagedObjectContextConcurrencyType;

typedef enum {
    NSManagedObjectResultType = 0,
    NSManagedObjectIDResultType = 1,
    NSDictionaryResultType = 2,
    NSCountResultType = 4
} NSFetchRequestResultType;

@interface NSEntityDescription : NSObject
+ (id)entityForName:(NSString *)entityName
    inManagedObjectContext:(NSManagedObjectContext *)context;
/* Creates the object (of the entity's managedObjectClassName when that
   class exists), inserts it into the context, and returns it. Unknown
   entity names are created on the fly in this schemaless subset. */
+ (id)insertNewObjectForEntityForName:(NSString *)entityName
             inManagedObjectContext:(NSManagedObjectContext *)context;
- (id)initWithName:(NSString *)name; /* subset convenience */
- (NSString *)name;
- (void)setName:(NSString *)name;
- (NSString *)managedObjectClassName;
- (void)setManagedObjectClassName:(NSString *)className;
@end

@interface NSManagedObjectModel : NSObject
+ (id)mergedModelFromBundles:(NSArray *)bundles; /* empty model */
- (id)initWithContentsOfURL:(NSURL *)url; /* URL stored, not parsed */
- (NSArray *)entities;
- (void)setEntities:(NSArray *)entities;
- (NSDictionary *)entitiesByName;
@end

@interface NSPersistentStore : NSObject
- (NSString *)type;
- (NSURL *)URL;
- (NSString *)configurationName;
- (NSPersistentStoreCoordinator *)persistentStoreCoordinator;
/* Extension (not Apple API): @"sqlite", @"json-fallback", or
   @"in-memory" -- what actually backs this store. */
- (NSString *)ina_backendName;
@end

@interface NSPersistentStoreCoordinator : NSObject
- (id)initWithManagedObjectModel:(NSManagedObjectModel *)model;
- (NSManagedObjectModel *)managedObjectModel;
- (NSArray *)persistentStores;
/* NSSQLiteStoreType and NSInMemoryStoreType only. A nil URL uses
   $INA_COREDATA_PATH or /tmp/ina-coredata/default.sqlite. */
- (NSPersistentStore *)addPersistentStoreWithType:(NSString *)storeType
                                    configuration:(NSString *)configuration
                                              URL:(NSURL *)storeURL
                                          options:(NSDictionary *)options
                                            error:(NSError **)error;
@end

@interface NSManagedObjectID : NSObject
- (NSEntityDescription *)entity;
- (BOOL)isTemporaryID;
- (NSURL *)URIRepresentation;
@end

/* Ivars mirror src/dataweb.c InaManagedObject; guest subclasses are
   supported (their ivars follow these). */
@interface NSManagedObject : NSObject {
    id _entity;
    id _managedObjectContext;
    void *_oid;
    void *_values;
    long _valueCount, _valueCap;
    void *_changedKeys;
    long _changedCount, _changedCap;
    int _inserted, _updated, _deleted;
    id _objectID;
}
- (id)initWithEntity:(NSEntityDescription *)entity
    insertIntoManagedObjectContext:(NSManagedObjectContext *)context;
- (NSEntityDescription *)entity;
- (NSManagedObjectContext *)managedObjectContext;
- (NSManagedObjectID *)objectID;
- (id)valueForKey:(NSString *)key;
- (void)setValue:(id)value forKey:(NSString *)key; /* nil removes */
- (id)primitiveValueForKey:(NSString *)key;
- (void)setPrimitiveValue:(id)value forKey:(NSString *)key;
- (BOOL)isInserted;
- (BOOL)isUpdated;
- (BOOL)isDeleted;
- (NSDictionary *)changedValues;
@end

@interface NSFetchRequest : NSObject
+ (id)fetchRequestWithEntityName:(NSString *)entityName;
- (id)initWithEntityName:(NSString *)entityName;
- (NSString *)entityName;
- (void)setEntityName:(NSString *)entityName;
- (NSEntityDescription *)entity;
- (void)setEntity:(NSEntityDescription *)entity;
- (NSPredicate *)predicate;
- (void)setPredicate:(NSPredicate *)predicate;
- (NSArray *)sortDescriptors;
- (void)setSortDescriptors:(NSArray *)sortDescriptors;
- (NSUInteger)fetchLimit;  /* 0 = no limit */
- (void)setFetchLimit:(NSUInteger)limit;
- (NSUInteger)fetchOffset;
- (void)setFetchOffset:(NSUInteger)offset;
- (NSUInteger)fetchBatchSize; /* stored, ignored */
- (void)setFetchBatchSize:(NSUInteger)size;
- (NSFetchRequestResultType)resultType;
- (void)setResultType:(NSFetchRequestResultType)type;
- (BOOL)returnsObjectsAsFaults; /* stored; objects are never faults */
- (void)setReturnsObjectsAsFaults:(BOOL)flag;
@end

@interface NSManagedObjectContext : NSObject
- (id)initWithConcurrencyType:(NSManagedObjectContextConcurrencyType)type;
- (NSManagedObjectContextConcurrencyType)concurrencyType;
- (NSPersistentStoreCoordinator *)persistentStoreCoordinator;
- (void)setPersistentStoreCoordinator:(NSPersistentStoreCoordinator *)psc;
- (NSString *)name;
- (void)setName:(NSString *)name;
- (BOOL)automaticallyMergesChangesFromParent; /* stored only */
- (void)setAutomaticallyMergesChangesFromParent:(BOOL)flag;
- (void)insertObject:(NSManagedObject *)object;
- (void)deleteObject:(NSManagedObject *)object;
- (NSSet *)registeredObjects;
- (NSSet *)insertedObjects;
- (NSSet *)updatedObjects;
- (NSSet *)deletedObjects;
- (BOOL)hasChanges;
/* Writes inserted/updated/deleted objects to the first persistent
   store (SQLite writes run in one transaction). Fetch merges all
   stores, de-duplicated by object ID, plus unsaved inserted objects. */
- (BOOL)save:(NSError **)error;
- (void)rollback; /* discards inserts; reloads updates from the store */
- (void)reset;
- (NSArray *)executeFetchRequest:(NSFetchRequest *)request
                           error:(NSError **)error;
- (NSArray *)fetchRequest:(NSFetchRequest *)request error:(NSError **)error;
- (NSUInteger)countForFetchRequest:(NSFetchRequest *)request
                             error:(NSError **)error;
- (NSManagedObject *)objectWithID:(NSManagedObjectID *)objectID;
- (NSManagedObject *)existingObjectWithID:(NSManagedObjectID *)objectID
                                    error:(NSError **)error;
/* No queues in this subset: both run the block synchronously now. */
- (void)performBlock:(void (^)(void))block;
- (void)performBlockAndWait:(void (^)(void))block;
@end

@interface NSPersistentContainer : NSObject
- (id)initWithName:(NSString *)name;
- (id)initWithName:(NSString *)name
    managedObjectModel:(NSManagedObjectModel *)model;
- (NSString *)name;
- (NSManagedObjectModel *)managedObjectModel;
- (NSPersistentStoreCoordinator *)persistentStoreCoordinator;
- (NSManagedObjectContext *)viewContext;
- (NSManagedObjectContext *)newBackgroundContext;
/* Adds an NSSQLiteStoreType store at $INA_COREDATA_DIR/<name>.sqlite
   (default /tmp/ina-coredata/) when none exists, then calls the
   handler synchronously once per store. */
- (void)loadPersistentStoresWithCompletionHandler:
    (void (^)(NSPersistentStore *store, NSError *error))handler;
@end

/* Host libsqlite3 probe: 1 when dlopen'ed and entry points resolved,
   else 0 (SQLite stores then use the JSON fallback). */
int ina_coredata_sqlite_available(void);
const char *ina_coredata_sqlite_version(void); /* NULL when unavailable */

/* ---------------- WebKit ---------------- */
extern NSString *WKErrorDomain;
enum {
    WKErrorUnknown = 1,
    WKErrorWebContentProcessTerminated = 2,
    WKErrorWebViewInvalidated = 3,
    WKErrorJavaScriptExceptionOccurred = 4,
    WKErrorJavaScriptResultTypeIsUnsupported = 5,
    WKErrorContentRuleListStoreCompileFailed = 6,
    WKErrorContentRuleListStoreLookUpFailed = 7,
    WKErrorContentRuleListStoreRemoveFailed = 8,
    WKErrorContentRuleListStoreVersionMismatch = 9,
    WKErrorAttributedStringContentFailedToLoad = 10,
    WKErrorAttributedStringContentLoadTimedOut = 11
};

@interface WKPreferences : NSObject
- (BOOL)javaScriptEnabled;
- (void)setJavaScriptEnabled:(BOOL)enabled;
- (BOOL)javaScriptCanOpenWindowsAutomatically;
- (void)setJavaScriptCanOpenWindowsAutomatically:(BOOL)flag;
@end

@interface WKWebsiteDataStore : NSObject
+ (id)defaultDataStore;
+ (id)nonPersistentDataStore;
- (BOOL)isPersistent;
@end

@interface WKWebViewConfiguration : NSObject
- (WKPreferences *)preferences;
- (void)setPreferences:(WKPreferences *)preferences;
- (WKWebsiteDataStore *)websiteDataStore;
- (void)setWebsiteDataStore:(WKWebsiteDataStore *)store;
@end

@interface WKNavigation : NSObject
@end

@protocol WKNavigationDelegate
@optional
- (void)webView:(WKWebView *)webView
    didStartProvisionalNavigation:(WKNavigation *)navigation;
- (void)webView:(WKWebView *)webView
    didFinishNavigation:(WKNavigation *)navigation;
- (void)webView:(WKWebView *)webView
    didFailProvisionalNavigation:(WKNavigation *)navigation
                       withError:(NSError *)error;
@end

/* Ivars mirror src/dataweb.c InaWKWebView (after UIView's ivars). */
@interface WKWebView : UIView {
    id _configuration;
    id _URL;
    id _title;
    id _html;
    id _navigationDelegate;
    id _UIDelegate;
    id _scrollView;
    id _customUserAgent;
    void *_history;
    long _historyCount, _historyCap, _historyIndex;
    double _estimatedProgress;
    int _loading;
    int _allowsBackForwardNavigationGestures;
}
- (id)initWithFrame:(CGRect)frame
      configuration:(WKWebViewConfiguration *)configuration;
- (WKWebViewConfiguration *)configuration;
- (NSURL *)URL;
- (NSString *)title; /* parsed <title>, nil when absent */
- (BOOL)isLoading;   /* loads are synchronous: NO once they return */
- (double)estimatedProgress; /* 0 before load, 1 after success */
- (BOOL)canGoBack;
- (BOOL)canGoForward;
- (id)navigationDelegate;
- (void)setNavigationDelegate:(id)delegate;
- (id)UIDelegate;
- (void)setUIDelegate:(id)delegate;
- (UIScrollView *)scrollView;
- (NSString *)customUserAgent;
- (void)setCustomUserAgent:(NSString *)userAgent;
- (BOOL)allowsBackForwardNavigationGestures;
- (void)setAllowsBackForwardNavigationGestures:(BOOL)flag;
/* All loads record URL + parsed title and push a history entry.
   loadRequest: http(s) fetches synchronously via NSURLSession;
   file:/data:/about:blank are handled locally; other schemes fail
   through the navigation delegate. Nothing is rendered. */
- (WKNavigation *)loadRequest:(NSURLRequest *)request;
- (WKNavigation *)loadHTMLString:(NSString *)string baseURL:(NSURL *)baseURL;
- (WKNavigation *)loadData:(NSData *)data
                  MIMEType:(NSString *)mimeType
     characterEncodingName:(NSString *)encodingName
                   baseURL:(NSURL *)baseURL;
- (WKNavigation *)loadFileURL:(NSURL *)url
    allowingReadAccessToURL:(NSURL *)readAccessURL;
- (WKNavigation *)reload;
- (WKNavigation *)goBack;
- (WKNavigation *)goForward;
- (void)stopLoading;
/* Expression subset (see file header); unsupported JavaScript calls
   the handler with (nil, WKErrorJavaScriptExceptionOccurred) rather
   than guessing. Handler runs synchronously. */
- (void)evaluateJavaScript:(NSString *)javaScriptString
         completionHandler:(void (^)(id result, NSError *error))handler;
@end

#endif
