/* Clean-room declarations of the public CoreLocation / MapKit API
   surface our runtime implements (src/locmap.c). Written by us; no
   Apple headers. Ivar layouts mirror src/locmap.c so guest subclasses
   get correct offsets; do not access ivars directly.
 *
 * Honest limits of this subset:
 * - There is no GPS and no map-tile provider. The device location is
 *   whatever the operator configured: $INA_LOCATION="lat,lon[,alt,
 *   hAcc[,vAcc[,speed[,course]]]]" or the same text (or key=value
 *   lines) in the file named by $INA_LOCATION_FILE. With neither set
 *   there is no location: updates fail with CLErrorLocationUnknown
 *   and MKMapView shows its placeholder centred on 0,0.
 * - There is no authorization prompt UI. $INA_LOCATION_AUTHORIZATION
 *   (notDetermined|restricted|denied|whenInUse|always, or 0-4) is the
 *   operator's pre-recorded choice; without it, requesting
 *   authorization grants the requested level when a location source
 *   is configured and denies when none is. Delegate callbacks are
 *   delivered synchronously on the calling thread.
 * - Updates are one-shot reads of the configured source on
 *   -startUpdatingLocation / -requestLocation (re-read each time, so
 *   editing the file is picked up); there is no periodic stream,
 *   heading, region monitoring, geocoding, directions, overlays, or
 *   annotation views/callouts.
 * - MKMapView renders a labelled placeholder (centre, span, pins
 *   projected linearly) through ordinary UILabel subviews. It never
 *   pretends to have tiles, and mapViewDidFinishLoadingMap: is not
 *   called.
 * - This runtime has no NSDate class yet: CLLocation -timestamp
 *   returns whatever object was passed to the initializer, or nil
 *   for locations from the configured source. */
#ifndef INA_LOCMAP_H
#define INA_LOCMAP_H
#import "ina_foundation.h"
#import "ina_uikit.h"

@class CLLocation, CLLocationManager, MKMapView, MKUserLocation;
@class NSDate; /* not implemented in this runtime; see note above */

/* ---------------- CoreLocation types ---------------- */
typedef double CLLocationDegrees;
typedef double CLLocationDistance;   /* metres */
typedef double CLLocationAccuracy;   /* metres; negative = invalid */
typedef double CLLocationSpeed;      /* m/s; negative = invalid */
typedef double CLLocationDirection;  /* degrees from true north */

typedef struct {
    CLLocationDegrees latitude;
    CLLocationDegrees longitude;
} CLLocationCoordinate2D;

static inline CLLocationCoordinate2D
CLLocationCoordinate2DMake(CLLocationDegrees latitude,
                           CLLocationDegrees longitude) {
    CLLocationCoordinate2D c;
    c.latitude = latitude;
    c.longitude = longitude;
    return c;
}
/* latitude in [-90,90], longitude in [-180,180], both finite */
BOOL CLLocationCoordinate2DIsValid(CLLocationCoordinate2D coordinate);

typedef enum {
    kCLAuthorizationStatusNotDetermined = 0,
    kCLAuthorizationStatusRestricted = 1,
    kCLAuthorizationStatusDenied = 2,
    kCLAuthorizationStatusAuthorizedAlways = 3,
    kCLAuthorizationStatusAuthorizedWhenInUse = 4,
    kCLAuthorizationStatusAuthorized = 3 /* legacy alias of Always */
} CLAuthorizationStatus;

typedef enum {
    kCLErrorLocationUnknown = 0,
    kCLErrorDenied = 1,
    kCLErrorNetwork = 2,
    kCLErrorHeadingFailure = 3,
    kCLErrorRegionMonitoringDenied = 4,
    kCLErrorRegionMonitoringFailure = 5,
    kCLErrorRegionMonitoringSetupDelayed = 6,
    kCLErrorRegionMonitoringResponseDelayed = 7,
    kCLErrorGeocodeFoundNoResult = 8,
    kCLErrorGeocodeFoundPartialResult = 9,
    kCLErrorGeocodeCanceled = 10,
    kCLErrorDeferredFailed = 11,
    kCLErrorDeferredNotUpdatingLocation = 12,
    kCLErrorDeferredAccuracyTooLow = 13,
    kCLErrorDeferredDistanceFiltered = 14,
    kCLErrorDeferredCanceled = 15,
    kCLErrorRangingUnavailable = 16,
    kCLErrorRangingFailure = 17,
    kCLErrorPromptDeclined = 18
} CLError;

extern NSString *kCLErrorDomain;

extern const CLLocationAccuracy kCLLocationAccuracyBestForNavigation;
extern const CLLocationAccuracy kCLLocationAccuracyBest;
extern const CLLocationAccuracy kCLLocationAccuracyNearestTenMeters;
extern const CLLocationAccuracy kCLLocationAccuracyHundredMeters;
extern const CLLocationAccuracy kCLLocationAccuracyKilometer;
extern const CLLocationAccuracy kCLLocationAccuracyThreeKilometers;
extern const CLLocationDistance kCLDistanceFilterNone;

typedef enum {
    CLActivityTypeOther = 1,
    CLActivityTypeAutomotiveNavigation = 2,
    CLActivityTypeFitness = 3,
    CLActivityTypeOtherNavigation = 4,
    CLActivityTypeAirborne = 5
} CLActivityType;

/* ---------------- CLLocation ---------------- */
@interface CLLocation : NSObject {
    CLLocationCoordinate2D _coordinate;
    double _altitude;
    double _horizontalAccuracy;
    double _verticalAccuracy;
    double _speed;
    double _course;
    id _timestamp;
}
- (id)initWithLatitude:(CLLocationDegrees)latitude
             longitude:(CLLocationDegrees)longitude;
- (id)initWithCoordinate:(CLLocationCoordinate2D)coordinate
                altitude:(CLLocationDistance)altitude
      horizontalAccuracy:(CLLocationAccuracy)hAccuracy
        verticalAccuracy:(CLLocationAccuracy)vAccuracy
               timestamp:(NSDate *)timestamp;
- (id)initWithCoordinate:(CLLocationCoordinate2D)coordinate
                altitude:(CLLocationDistance)altitude
      horizontalAccuracy:(CLLocationAccuracy)hAccuracy
        verticalAccuracy:(CLLocationAccuracy)vAccuracy
                  course:(CLLocationDirection)course
                   speed:(CLLocationSpeed)speed
               timestamp:(NSDate *)timestamp;
- (CLLocationCoordinate2D)coordinate;
- (CLLocationDistance)altitude;
- (CLLocationAccuracy)horizontalAccuracy; /* negative = invalid fix */
- (CLLocationAccuracy)verticalAccuracy;
- (CLLocationSpeed)speed;                 /* negative = invalid */
- (CLLocationDirection)course;            /* negative = invalid */
- (NSDate *)timestamp;                    /* may be nil; see header */
- (CLLocationDistance)distanceFromLocation:(CLLocation *)location;
- (id)copyWithZone:(void *)zone;
- (id)copy;
@property (nonatomic, readonly) CLLocationCoordinate2D coordinate;
@property (nonatomic, readonly) CLLocationDistance altitude;
@property (nonatomic, readonly) CLLocationAccuracy horizontalAccuracy;
@property (nonatomic, readonly) CLLocationAccuracy verticalAccuracy;
@property (nonatomic, readonly) CLLocationSpeed speed;
@property (nonatomic, readonly) CLLocationDirection course;
@property (nonatomic, readonly) NSDate *timestamp;
@end

/* ---------------- CLLocationManager ---------------- */
@protocol CLLocationManagerDelegate
@optional
- (void)locationManager:(CLLocationManager *)manager
     didUpdateLocations:(NSArray *)locations; /* of CLLocation */
- (void)locationManager:(CLLocationManager *)manager
       didFailWithError:(NSError *)error;     /* kCLErrorDomain */
- (void)locationManagerDidChangeAuthorization:(CLLocationManager *)manager;
- (void)locationManager:(CLLocationManager *)manager
    didChangeAuthorizationStatus:(CLAuthorizationStatus)status;
@end

@interface CLLocationManager : NSObject {
    id _delegate;                 /* assign, not retained */
    double _desiredAccuracy;
    double _distanceFilter;
    id _location;                 /* last CLLocation or nil */
    long _activityType;
    int _pausesLocationUpdatesAutomatically;
    int _allowsBackgroundLocationUpdates;
    int _updating;
    int _pad;
}
+ (BOOL)locationServicesEnabled; /* YES only if a source is configured */
+ (CLAuthorizationStatus)authorizationStatus;
+ (BOOL)headingAvailable;        /* always NO in this subset */
- (id)delegate;
- (void)setDelegate:(id)delegate;
- (CLAuthorizationStatus)authorizationStatus;
- (CLLocation *)location;        /* last delivered fix, or nil */
- (CLLocationAccuracy)desiredAccuracy;
- (void)setDesiredAccuracy:(CLLocationAccuracy)accuracy;
- (CLLocationDistance)distanceFilter;
- (void)setDistanceFilter:(CLLocationDistance)filter;
- (CLActivityType)activityType;
- (void)setActivityType:(CLActivityType)type;
- (BOOL)pausesLocationUpdatesAutomatically;
- (void)setPausesLocationUpdatesAutomatically:(BOOL)pauses;
- (BOOL)allowsBackgroundLocationUpdates; /* stored only; no background */
- (void)setAllowsBackgroundLocationUpdates:(BOOL)allows;
- (void)requestWhenInUseAuthorization;
- (void)requestAlwaysAuthorization;
/* One synchronous read of the configured source per call; see header.
   startUpdatingLocation also delivers once immediately (or fails). */
- (void)startUpdatingLocation;
- (void)stopUpdatingLocation;
- (void)requestLocation;
@property (nonatomic, assign) id delegate;
@property (nonatomic, readonly) CLAuthorizationStatus authorizationStatus;
@property (nonatomic, readonly) CLLocation *location;
@property (nonatomic) CLLocationAccuracy desiredAccuracy;
@property (nonatomic) CLLocationDistance distanceFilter;
@property (nonatomic) CLActivityType activityType;
@property (nonatomic) BOOL pausesLocationUpdatesAutomatically;
@property (nonatomic) BOOL allowsBackgroundLocationUpdates;
@end

/* ---------------- MapKit types ---------------- */
typedef struct {
    CLLocationDegrees latitudeDelta;
    CLLocationDegrees longitudeDelta;
} MKCoordinateSpan;

typedef struct {
    CLLocationCoordinate2D center;
    MKCoordinateSpan span;
} MKCoordinateRegion;

static inline MKCoordinateSpan
MKCoordinateSpanMake(CLLocationDegrees latitudeDelta,
                     CLLocationDegrees longitudeDelta) {
    MKCoordinateSpan s;
    s.latitudeDelta = latitudeDelta;
    s.longitudeDelta = longitudeDelta;
    return s;
}
static inline MKCoordinateRegion
MKCoordinateRegionMake(CLLocationCoordinate2D center, MKCoordinateSpan span) {
    MKCoordinateRegion r;
    r.center = center;
    r.span = span;
    return r;
}
/* Real span math: latitudeDelta from metres on a spherical earth,
   longitudeDelta scaled by 1/cos(latitude). */
MKCoordinateRegion MKCoordinateRegionMakeWithDistance(
    CLLocationCoordinate2D centerCoordinate,
    CLLocationDistance latitudinalMeters,
    CLLocationDistance longitudinalMeters);

typedef enum {
    MKMapTypeStandard = 0,
    MKMapTypeSatellite = 1,
    MKMapTypeHybrid = 2,
    MKMapTypeSatelliteFlyover = 3,
    MKMapTypeHybridFlyover = 4,
    MKMapTypeMutedStandard = 5
} MKMapType;

@protocol MKAnnotation
- (CLLocationCoordinate2D)coordinate;
@optional
- (NSString *)title;
- (NSString *)subtitle;
@end

@interface MKPointAnnotation : NSObject {
    CLLocationCoordinate2D _coordinate;
    id _title;    /* NSString, copied */
    id _subtitle; /* NSString, copied */
}
- (CLLocationCoordinate2D)coordinate;
- (void)setCoordinate:(CLLocationCoordinate2D)coordinate;
- (NSString *)title;
- (void)setTitle:(NSString *)title;
- (NSString *)subtitle;
- (void)setSubtitle:(NSString *)subtitle;
@property (nonatomic) CLLocationCoordinate2D coordinate;
@property (nonatomic, copy) NSString *title;
@property (nonatomic, copy) NSString *subtitle;
@end

/* The configured source location as an annotation; -location is nil
   when no source is configured (coordinate is then 0,0). */
@interface MKUserLocation : NSObject {
    id _location; /* CLLocation or nil */
}
- (CLLocation *)location;
- (CLLocationCoordinate2D)coordinate;
- (NSString *)title;
- (NSString *)subtitle;
@property (nonatomic, readonly) CLLocation *location;
@property (nonatomic, readonly) CLLocationCoordinate2D coordinate;
@property (nonatomic, readonly) NSString *title;
@property (nonatomic, readonly) NSString *subtitle;
@end

@protocol MKMapViewDelegate
@optional
- (void)mapView:(MKMapView *)mapView regionDidChangeAnimated:(BOOL)animated;
/* mapViewDidFinishLoadingMap: is never called: no tiles ever load. */
@end

@interface MKMapView : UIView {
    /* UIView ivars are inherited; these follow them, mirroring
       src/locmap.c InaMKMapView field for field. */
    MKCoordinateRegion _region;
    long _mapType;
    id _delegate;          /* assign, not retained */
    void *_annotations;    /* retained MKAnnotation objects */
    long _annotationCount, _annotationCap;
    id _userLocation;      /* MKUserLocation, created lazily */
    id _titleLabel;        /* placeholder UILabel subviews */
    id _detailLabel;
    void *_pinLabels;
    long _pinCount, _pinCap;
    int _showsUserLocation;
    int _placeholderReady;
    int _zoomEnabled;
    int _scrollEnabled;
    int _rotateEnabled;
    int _pitchEnabled;
    int _showsCompass;
    int _showsScale;
}
- (id)initWithFrame:(CGRect)frame;
- (MKCoordinateRegion)region;
- (void)setRegion:(MKCoordinateRegion)region;
- (void)setRegion:(MKCoordinateRegion)region animated:(BOOL)animated;
- (CLLocationCoordinate2D)centerCoordinate;
- (void)setCenterCoordinate:(CLLocationCoordinate2D)coordinate;
- (void)setCenterCoordinate:(CLLocationCoordinate2D)coordinate
                   animated:(BOOL)animated;
- (MKMapType)mapType;      /* stored; placeholder either way */
- (void)setMapType:(MKMapType)type;
- (id)delegate;
- (void)setDelegate:(id)delegate;
- (NSArray *)annotations;  /* copy, without the user location */
- (void)addAnnotation:(id)annotation;
- (void)addAnnotations:(NSArray *)annotations;
- (void)removeAnnotation:(id)annotation;
- (void)removeAnnotations:(NSArray *)annotations;
- (BOOL)showsUserLocation;
- (void)setShowsUserLocation:(BOOL)shows;
- (MKUserLocation *)userLocation;
- (BOOL)isZoomEnabled;
- (void)setZoomEnabled:(BOOL)enabled;
- (BOOL)isScrollEnabled;
- (void)setScrollEnabled:(BOOL)enabled;
- (BOOL)isRotateEnabled;
- (void)setRotateEnabled:(BOOL)enabled;
- (BOOL)isPitchEnabled;
- (void)setPitchEnabled:(BOOL)enabled;
- (BOOL)showsCompass;
- (void)setShowsCompass:(BOOL)shows;
- (BOOL)showsScale;
- (void)setShowsScale:(BOOL)shows;
/* Linear (equirectangular) projection over the current region.
   The view argument is honoured only for nil/self; other views are
   treated as self. Points outside the region project outside the
   bounds, as in MapKit. */
- (CGPoint)convertCoordinate:(CLLocationCoordinate2D)coordinate
             toPointToView:(UIView *)view;
- (CLLocationCoordinate2D)convertPoint:(CGPoint)point
                  toCoordinateFromView:(UIView *)view;
- (MKCoordinateRegion)regionThatFits:(MKCoordinateRegion)region;
@property (nonatomic) MKCoordinateRegion region;
@property (nonatomic) CLLocationCoordinate2D centerCoordinate;
@property (nonatomic) MKMapType mapType;
@property (nonatomic, assign) id delegate;
@property (nonatomic, readonly) NSArray *annotations;
@property (nonatomic) BOOL showsUserLocation;
@property (nonatomic, readonly) MKUserLocation *userLocation;
@property (nonatomic, getter=isZoomEnabled) BOOL zoomEnabled;
@property (nonatomic, getter=isScrollEnabled) BOOL scrollEnabled;
@property (nonatomic, getter=isRotateEnabled) BOOL rotateEnabled;
@property (nonatomic, getter=isPitchEnabled) BOOL pitchEnabled;
@property (nonatomic) BOOL showsCompass;
@property (nonatomic) BOOL showsScale;
@end

/* Host source probe: 1 when $INA_LOCATION / $INA_LOCATION_FILE yields
   a valid coordinate right now, else 0. The description names the
   source actually used ("INA_LOCATION", the file path, or "none")
   and is never NULL. */
int ina_locmap_location_available(void);
const char *ina_locmap_source_description(void);

#endif
