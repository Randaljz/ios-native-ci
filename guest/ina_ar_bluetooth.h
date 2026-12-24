/* Clean-room declarations of the public ARKit + CoreBluetooth API
   surface our runtime implements (src/ar_bluetooth.c). Written by us;
   no Apple headers. Ivar layouts are NOT promised here: do not
   subclass these classes expecting host ivar offsets, and do not
   access ivars directly.
 *
 * Honest subset limits (see src/ar_bluetooth.c):
 * - ARKit: there is no camera, no visual-inertial tracking and no
 *   scene understanding. -runWithConfiguration: only records the
 *   session as running locally; -currentFrame then returns a
 *   synthesized placeholder frame whose camera transform is the
 *   identity matrix and whose trackingState is
 *   ARTrackingStateLimited / ARTrackingStateReasonInitializing,
 *   forever. No captured image, depth, mesh, plane detection or
 *   light estimate exists, and the session delegate is never sent
 *   session:didUpdateFrame:. Anchors are real local bookkeeping:
 *   anchors added with -addAnchor: are stored and reported back in
 *   frame.anchors, and the delegate does get the synchronous
 *   session:didAddAnchors: / session:didRemoveAnchors: callbacks.
 *   +isSupported returns YES so app flow that branches on it keeps
 *   going; ina_ar_tracking_supported() below is the honest probe
 *   and always returns 0.
 * - CoreBluetooth: there is no Bluetooth radio. A CBCentralManager
 *   reports CBManagerStatePoweredOn and allowedAlways authorization
 *   as local bookkeeping only (the same convention as the
 *   notification authorization in ina_notify_bg.h), so app logic
 *   that waits for poweredOn proceeds; ina_cb_radio_supported()
 *   always returns 0. Scanning is recorded (-isScanning, the
 *   requested service UUIDs) but nothing is ever discovered:
 *   centralManager:didDiscoverPeripheral:... is never called.
 *   Connecting is recorded but never completes: a CBPeripheral
 *   stays CBPeripheralStateDisconnected and neither didConnect nor
 *   didFailToConnect is ever sent. Retrieve calls return empty
 *   arrays. The one delegate callback that does fire is
 *   centralManagerDidUpdateState:, synchronously, when the delegate
 *   is set (including via -initWithDelegate:queue:).
 * - NSUUID does not exist in this runtime yet, so ARAnchor and
 *   CBPeripheral -identifier return a unique NSString
 *   ("ina-anchor-<n>" / "ina-peripheral-<n>") instead of an NSUUID.
 *   Treat it as an opaque id; do not send it NSUUID messages.
 * - Dispatch queues are opaque stored values, never used; every
 *   callback in this subset runs synchronously on the calling
 *   thread. */
#ifndef INA_AR_BLUETOOTH_H
#define INA_AR_BLUETOOTH_H
#import "ina_foundation.h"

/* ---------------- simd value types (subset) ---------------- */
/* Column-major, matching the public simd layout: columns[3] is the
   translation column of a transform. */
typedef float simd_float4 __attribute__((ext_vector_type(4)));
typedef struct {
    simd_float4 columns[4];
} simd_float4x4;
typedef struct {
    float x, y, z;
    float _pad; /* simd_float3 occupies a 16-byte slot */
} __attribute__((aligned(16))) simd_float3;

static inline simd_float4x4 ina_simd_float4x4_identity(void) {
    simd_float4x4 m;
    m.columns[0] = (simd_float4){1.0f, 0.0f, 0.0f, 0.0f};
    m.columns[1] = (simd_float4){0.0f, 1.0f, 0.0f, 0.0f};
    m.columns[2] = (simd_float4){0.0f, 0.0f, 1.0f, 0.0f};
    m.columns[3] = (simd_float4){0.0f, 0.0f, 0.0f, 1.0f};
    return m;
}

/* ================= ARKit ================= */

typedef enum {
    ARWorldAlignmentGravity = 0,
    ARWorldAlignmentGravityAndHeading = 1,
    ARWorldAlignmentCamera = 2
} ARWorldAlignment;

typedef enum {
    ARPlaneDetectionNone = 0,
    ARPlaneDetectionHorizontal = (1 << 0),
    ARPlaneDetectionVertical = (1 << 1)
} ARPlaneDetection;

typedef enum {
    AREnvironmentTexturingNone = 0,
    AREnvironmentTexturingManual = 1,
    AREnvironmentTexturingAutomatic = 2
} AREnvironmentTexturing;

typedef enum {
    ARSessionRunOptionResetTracking = (1 << 0),
    ARSessionRunOptionRemoveExistingAnchors = (1 << 1),
    ARSessionRunOptionResetSceneReconstruction = (1 << 2)
} ARSessionRunOptions;

typedef enum {
    ARTrackingStateNotAvailable = 0,
    ARTrackingStateLimited = 1,
    ARTrackingStateNormal = 2
} ARTrackingState;

typedef enum {
    ARTrackingStateReasonNone = 0,
    ARTrackingStateReasonInitializing = 1,
    ARTrackingStateReasonExcessiveMotion = 2,
    ARTrackingStateReasonInsufficientFeatures = 3,
    ARTrackingStateReasonRelocalizing = 4
} ARTrackingStateReason;

@class ARSession, ARFrame, ARAnchor, ARConfiguration;

/* ---------------- ARConfiguration ---------------- */
/* Stored settings only; nothing here configures real hardware. */
@interface ARConfiguration : NSObject
/* YES in this subset so app flow proceeds; see header note and
   ina_ar_tracking_supported() for the honest capability. */
+ (BOOL)isSupported;
- (ARWorldAlignment)worldAlignment;
- (void)setWorldAlignment:(ARWorldAlignment)alignment;
- (BOOL)providesAudioData;
- (void)setProvidesAudioData:(BOOL)provides;
- (BOOL)lightEstimationEnabled;
- (void)setLightEstimationEnabled:(BOOL)enabled;
@end

@interface ARWorldTrackingConfiguration : ARConfiguration
/* Recorded only: no planes are ever detected and no environment
   texture is ever captured. */
- (ARPlaneDetection)planeDetection;
- (void)setPlaneDetection:(ARPlaneDetection)detection;
- (AREnvironmentTexturing)environmentTexturing;
- (void)setEnvironmentTexturing:(AREnvironmentTexturing)texturing;
- (BOOL)isAutoFocusEnabled;
- (void)setAutoFocusEnabled:(BOOL)enabled;
/* Always NO: no frame semantics (person segmentation, scene depth,
   ...) exist in this subset. */
+ (BOOL)supportsFrameSemantics:(NSUInteger)semantics;
@end

/* ---------------- ARAnchor ---------------- */
@interface ARAnchor : NSObject
- (id)initWithTransform:(simd_float4x4)transform;
- (id)initWithName:(NSString *)name transform:(simd_float4x4)transform;
/* Unique NSString in this subset (no NSUUID yet); see header note. */
- (id)identifier;
- (NSString *)name;               /* nil when unnamed */
- (simd_float4x4)transform;       /* exactly as given at init */
@end

/* ---------------- ARCamera ---------------- */
/* Placeholder camera: identity transform, zero euler angles, and a
   permanently limited/initializing tracking state. There are no
   intrinsics, projection matrix or captured image in this subset. */
@interface ARCamera : NSObject
- (simd_float4x4)transform;       /* always identity */
- (simd_float3)eulerAngles;       /* always (0, 0, 0) */
- (ARTrackingState)trackingState; /* always Limited */
- (ARTrackingStateReason)trackingStateReason; /* always Initializing */
@end

/* ---------------- ARFrame ---------------- */
@interface ARFrame : NSObject
- (double)timestamp;   /* monotonic seconds at frame creation */
- (ARCamera *)camera;
- (NSArray *)anchors;  /* snapshot of the session's anchors */
- (ARSession *)session; /* nil for a frame built via alloc/init */
@end

/* ---------------- ARSession ---------------- */
@protocol ARSessionDelegate
@optional
/* Called synchronously from -addAnchor: / -removeAnchor:. */
- (void)session:(ARSession *)session didAddAnchors:(NSArray *)anchors;
- (void)session:(ARSession *)session didRemoveAnchors:(NSArray *)anchors;
/* Never called in this subset: there is no frame stream. Poll
   -currentFrame instead. Declared so delegate classes type-check. */
- (void)session:(ARSession *)session didUpdateFrame:(ARFrame *)frame;
- (void)session:(ARSession *)session didFailWithError:(NSError *)error;
- (void)sessionWasInterrupted:(ARSession *)session;
- (void)sessionInterruptionEnded:(ARSession *)session;
@end

@interface ARSession : NSObject
/* Stored, not retained. Only the anchor callbacks above ever fire. */
- (id)delegate;
- (void)setDelegate:(id)delegate;
/* Opaque stored value; callbacks run on the calling thread. */
- (id)delegateQueue;
- (void)setDelegateQueue:(id)queue;
/* The configuration last passed to a run method; nil before the
   first run. Retained by the session. */
- (ARConfiguration *)configuration;
/* Records the session as running (local bookkeeping; no camera or
   tracking starts). ARSessionRunOptionRemoveExistingAnchors clears
   the anchor list; the other options are recorded and inert. A nil
   configuration is ignored and the session does not start. */
- (void)runWithConfiguration:(ARConfiguration *)configuration;
- (void)runWithConfiguration:(ARConfiguration *)configuration
                     options:(ARSessionRunOptions)options;
/* Records the session as paused; -currentFrame is nil afterwards.
   Anchors and configuration are kept, so a later run resumes with
   them (unless RemoveExistingAnchors is passed). */
- (void)pause;
/* nil while never-run or paused. While running, a fresh placeholder
   frame per call: identity camera transform, limited tracking, and
   a snapshot of the current anchors. */
- (ARFrame *)currentFrame;
/* Local anchor bookkeeping. Adding the same anchor twice, or a nil
   anchor, is a no-op; removing an anchor that was never added is a
   no-op. The delegate callbacks fire synchronously on a change. */
- (void)addAnchor:(ARAnchor *)anchor;
- (void)removeAnchor:(ARAnchor *)anchor;
@end

/* ================= CoreBluetooth ================= */

typedef enum {
    CBManagerStateUnknown = 0,
    CBManagerStateResetting = 1,
    CBManagerStateUnsupported = 2,
    CBManagerStateUnauthorized = 3,
    CBManagerStatePoweredOff = 4,
    CBManagerStatePoweredOn = 5
} CBManagerState;

typedef enum {
    CBManagerAuthorizationNotDetermined = 0,
    CBManagerAuthorizationRestricted = 1,
    CBManagerAuthorizationDenied = 2,
    CBManagerAuthorizationAllowedAlways = 3
} CBManagerAuthorization;

typedef enum {
    CBPeripheralStateDisconnected = 0,
    CBPeripheralStateConnecting = 1,
    CBPeripheralStateConnected = 2,
    CBPeripheralStateDisconnecting = 3
} CBPeripheralState;

extern NSString *CBCentralManagerOptionShowPowerAlertKey;
extern NSString *CBCentralManagerOptionRestoreIdentifierKey;
extern NSString *CBCentralManagerScanOptionAllowDuplicatesKey;
extern NSString *CBCentralManagerScanOptionSolicitedServiceUUIDsKey;

@class CBCentralManager, CBPeripheral, CBUUID;

/* ---------------- CBUUID ---------------- */
@interface CBUUID : NSObject
/* nil for a nil/empty string or one with non-hex, non-hyphen
   characters. Stored uppercased, as -UUIDString reports it. */
+ (id)UUIDWithString:(NSString *)string;
- (NSString *)UUIDString;
- (BOOL)isEqual:(id)other;   /* by UUIDString, case-insensitively */
- (NSUInteger)hash;
@end

/* ---------------- CBPeripheral (stub) ---------------- */
/* Identity/state stub only: a peripheral built here has a unique
   identifier, no name, no services and is permanently
   disconnected. Discovery/read calls are recorded and inert; the
   delegate is never called. */
@protocol CBPeripheralDelegate
@optional
- (void)peripheral:(CBPeripheral *)peripheral
    didDiscoverServices:(NSError *)error;
- (void)peripheral:(CBPeripheral *)peripheral
    didDiscoverCharacteristicsForService:(id)service
                                   error:(NSError *)error;
- (void)peripheral:(CBPeripheral *)peripheral
    didReadRSSI:(NSNumber *)rssi
          error:(NSError *)error;
@end

@interface CBPeripheral : NSObject
/* Unique NSString in this subset (no NSUUID yet); see header note. */
- (id)identifier;
- (NSString *)name;              /* always nil in this stub */
- (CBPeripheralState)state;      /* always Disconnected */
- (id)delegate;                  /* stored, not retained, never called */
- (void)setDelegate:(id)delegate;
- (NSArray *)services;           /* always empty */
- (NSNumber *)RSSI;              /* always nil: never measured */
- (BOOL)canSendWriteWithoutResponse; /* always NO */
/* Recorded only; services stay empty and no callback fires. */
- (void)discoverServices:(NSArray *)serviceUUIDs;
- (void)discoverCharacteristics:(NSArray *)characteristicUUIDs
                     forService:(id)service;
- (void)readRSSI;
@end

/* ---------------- CBCentralManager ---------------- */
@protocol CBCentralManagerDelegate
@optional
/* The one callback that fires: synchronously when the delegate is
   set, with state already CBManagerStatePoweredOn (local
   bookkeeping; there is no radio). */
- (void)centralManagerDidUpdateState:(CBCentralManager *)central;
/* Never called in this subset: scanning discovers nothing and
   connecting never completes or fails. Declared so delegate
   classes type-check against the public surface. */
- (void)centralManager:(CBCentralManager *)central
    didDiscoverPeripheral:(CBPeripheral *)peripheral
        advertisementData:(NSDictionary *)advertisementData
                     RSSI:(NSNumber *)rssi;
- (void)centralManager:(CBCentralManager *)central
    didConnectPeripheral:(CBPeripheral *)peripheral;
- (void)centralManager:(CBCentralManager *)central
    didFailToConnectPeripheral:(CBPeripheral *)peripheral
                         error:(NSError *)error;
- (void)centralManager:(CBCentralManager *)central
    didDisconnectPeripheral:(CBPeripheral *)peripheral
                      error:(NSError *)error;
@end

@interface CBCentralManager : NSObject
/* queue is an opaque stored value (nil means the main queue on the
   real API; here callbacks run on the calling thread either way).
   Setting the delegate fires centralManagerDidUpdateState:
   synchronously before the initializer returns. */
- (id)initWithDelegate:(id)delegate queue:(id)queue;
- (id)initWithDelegate:(id)delegate
                 queue:(id)queue
               options:(NSDictionary *)options;
/* Stored, not retained. Assigning a delegate fires
   centralManagerDidUpdateState: synchronously. */
- (id)delegate;
- (void)setDelegate:(id)delegate;
/* Always CBManagerStatePoweredOn: local bookkeeping, no radio.
   See ina_cb_radio_supported(). */
- (CBManagerState)state;
/* Always CBManagerAuthorizationAllowedAlways, same convention. */
+ (CBManagerAuthorization)authorization;
- (CBManagerAuthorization)authorization;
- (BOOL)isScanning;
/* Records the scan (serviceUUIDs nil means "all services", as on
   the real API) and sets -isScanning. Nothing is ever discovered
   and didDiscoverPeripheral is never called. Scanning again while
   already scanning replaces the recorded request. */
- (void)scanForPeripheralsWithServices:(NSArray *)serviceUUIDs
                               options:(NSDictionary *)options;
- (void)stopScan;
/* Recorded only: the peripheral stays disconnected and neither
   didConnectPeripheral nor didFailToConnectPeripheral fires. */
- (void)connectPeripheral:(CBPeripheral *)peripheral
                  options:(NSDictionary *)options;
/* No-op beyond bookkeeping; the peripheral is already disconnected
   and didDisconnectPeripheral does not fire. */
- (void)cancelPeripheralConnection:(CBPeripheral *)peripheral;
/* Always empty arrays: no peripheral is known or connected. */
- (NSArray *)retrievePeripheralsWithIdentifiers:(NSArray *)identifiers;
- (NSArray *)retrieveConnectedPeripheralsWithServices:(NSArray *)serviceUUIDs;
@end

/* Host probes. Real AR tracking and a real Bluetooth radio are not
   supported, ever, in this subset; the counts are cumulative local
   bookkeeping across all sessions/managers in the process. */
int ina_ar_tracking_supported(void);     /* always 0 */
long ina_ar_running_session_count(void); /* sessions currently run */
int ina_cb_radio_supported(void);        /* always 0 */
long ina_cb_scan_count(void);            /* scans started */
long ina_cb_connect_attempt_count(void); /* connects recorded */

#endif
