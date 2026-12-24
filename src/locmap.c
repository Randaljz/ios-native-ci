/* Clean-room CoreLocation + MapKit subset: CLLocation,
   CLLocationManager, MKPointAnnotation, MKUserLocation, MKMapView.
   Written from the public API surface; behaviour is ours. No Apple
   code, headers, or binaries.
 *
 * There is no GPS and no map-tile provider in this runtime, and this
 * file does not pretend otherwise:
 * - The device location is operator-configured: $INA_LOCATION=
 *   "lat,lon[,alt,hAcc[,vAcc[,speed[,course]]]]" (comma, semicolon,
 *   or whitespace separated), or the same text -- or key=value lines
 *   (latitude/longitude/altitude/horizontalAccuracy/
 *   verticalAccuracy/speed/course) -- in $INA_LOCATION_FILE.
 *   INA_LOCATION wins when set, even when invalid (then there is no
 *   location; the file is not silently substituted). The source is
 *   re-read on every update request, so editing the file is picked
 *   up. Accuracy/speed/course the operator did not supply stay -1
 *   (invalid), never invented.
 * - There is no authorization prompt. $INA_LOCATION_AUTHORIZATION
 *   (notDetermined|restricted|denied|whenInUse|always, or 0-4) is a
 *   pre-recorded operator choice and always wins. Without it, an
 *   authorization request grants the requested level when a valid
 *   location source is configured and denies when none is.
 * - Updates are one synchronous read per -startUpdatingLocation /
 *   -requestLocation, delivered to the delegate on the calling
 *   thread. No periodic stream, heading, region monitoring,
 *   geocoding, or background updates.
 * - MKMapView renders a labelled placeholder through ordinary
 *   UILabel subviews (the existing renderer only draws labels,
 *   buttons, images, and background colours, and this file may not
 *   change it): centre/span text plus annotation pins projected
 *   linearly (equirectangular) over the region. No tiles, overlays,
 *   annotation views, callouts, gestures, or directions, and
 *   mapViewDidFinishLoadingMap: is never called.
 * - No NSDate class exists in this runtime yet, so CLLocation
 *   -timestamp returns the object passed to the initializer, or nil
 *   for locations from the configured source. */
#define _GNU_SOURCE
#include "ina_ui.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

extern InaHostClassDef ina_def_NSString, ina_def_UIView, ina_def_UILabel,
    ina_def_UIColor, ina_def_UIFont;
extern InaHostClassDef ina_def_CLLocation, ina_def_CLLocationManager,
    ina_def_MKPointAnnotation, ina_def_MKUserLocation, ina_def_MKMapView;

/* ---------------- object layouts (mirror guest/ina_locmap.h) -------- */
typedef struct { double latitude, longitude; } InaCoord;
typedef struct { double latitude_delta, longitude_delta; } InaSpan;
typedef struct { InaCoord center; InaSpan span; } InaRegion;

typedef struct {
    void *isa;
    InaCoord coordinate;
    double altitude, horizontal_accuracy, vertical_accuracy;
    double speed, course;
    void *timestamp; /* stored as passed; may be NULL */
} InaCLLocation;

typedef struct {
    void *isa;
    void *delegate; /* assign, not retained */
    double desired_accuracy;
    double distance_filter;
    void *location; /* retained CLLocation or NULL */
    long activity_type;
    int pauses_automatically;
    int allows_background;
    int updating;
    int pad;
} InaCLManager;

typedef struct {
    void *isa;
    InaCoord coordinate;
    void *title;    /* copied NSString or NULL */
    void *subtitle; /* copied NSString or NULL */
} InaMKPointAnnotation;

typedef struct {
    void *isa;
    void *location; /* retained CLLocation or NULL */
} InaMKUserLocation;

typedef struct {
    InaUIView view;
    InaRegion region;
    long map_type;
    void *delegate; /* assign, not retained */
    void **annotations;
    long annotation_count, annotation_cap;
    void *user_location;
    void *title_label;
    void *detail_label;
    void **pin_labels;
    long pin_count, pin_cap;
    int shows_user_location;
    int placeholder_ready;
    int zoom_enabled;
    int scroll_enabled;
    int rotate_enabled;
    int pitch_enabled;
    int shows_compass;
    int shows_scale;
} InaMKMapView;

/* CLAuthorizationStatus / CLError values (public API numbering) */
enum {
    INA_AUTH_NOT_DETERMINED = 0, INA_AUTH_RESTRICTED = 1,
    INA_AUTH_DENIED = 2, INA_AUTH_ALWAYS = 3, INA_AUTH_WHEN_IN_USE = 4
};
enum { INA_CLERR_LOCATION_UNKNOWN = 0, INA_CLERR_DENIED = 1 };

const double kCLLocationAccuracyBestForNavigation = -2.0;
const double kCLLocationAccuracyBest = -1.0;
const double kCLLocationAccuracyNearestTenMeters = 10.0;
const double kCLLocationAccuracyHundredMeters = 100.0;
const double kCLLocationAccuracyKilometer = 1000.0;
const double kCLLocationAccuracyThreeKilometers = 3000.0;
const double kCLDistanceFilterNone = -1.0;

/* ---------------- retain/release (header-magic aware, as network.c) -- */
#define INA_OBJ_MAGIC 0x696e614f626a21L
struct InaConstString {
    void *isa; long flags; const char *utf8; long len; long cap;
};
static struct InaConstString const_cl_error_domain = {
    &ina_def_NSString.cls, 1, "kCLErrorDomain", 14, 0 };
void *kCLErrorDomain = &const_cl_error_domain;

static int obj_has_header(void *obj) {
    if (!obj || obj == &const_cl_error_domain) return 0;
    return !((uintptr_t)obj & 7) && (uintptr_t)obj >= 0x10000 && (uintptr_t)obj < ((uintptr_t)1 << 48) && ((long *)obj)[-1] == INA_OBJ_MAGIC;
}
static void *retain_obj(void *obj) {
    if (obj_has_header(obj)) ina_set_refcount(obj, ina_refcount(obj) + 1);
    return obj;
}
static void release_obj(void *obj) {
    if (!obj_has_header(obj)) return;
    long n = ina_refcount(obj) - 1;
    ina_set_refcount(obj, n);
    if (n <= 0) {
        InaIMP dealloc = (InaIMP)ina_lookup_imp(*(void **)obj, "dealloc");
        if (dealloc) dealloc(obj, (void *)"dealloc");
        free(((char *)obj) - 16);
    }
}
static void set_obj(void **slot, void *obj) {
    retain_obj(obj);
    release_obj(*slot);
    *slot = obj;
}
static void *new_str(const char *utf8) {
    return ina_nsstring_new(utf8 ? utf8 : "", -1);
}
static int is_string_obj(void *obj) {
    return obj && ina_is_kind_of(obj, &ina_def_NSString.cls);
}
static void *copy_str_obj(void *str) {
    return is_string_obj(str) ? new_str(ina_nsstring_utf8(str)) : NULL;
}
static void *make_error(long code, const char *description) {
    void *key = new_str("NSLocalizedDescriptionKey");
    void *val = new_str(description);
    void *info = ina_nsdictionary_new(&key, &val, 1);
    release_obj(key);
    release_obj(val);
    InaClass *cls = ina_class_named("NSError");
    if (!cls) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(cls->isa,
                                        "errorWithDomain:code:userInfo:");
    if (!imp) return NULL;
    return ((void *(*)(void *, void *, void *, long, void *))imp)(
        cls, (void *)"errorWithDomain:code:userInfo:",
        kCLErrorDomain, code, info);
}
/* delegate callback helpers: optional methods, absent = no call */
static void delegate_call2(void *delegate, const char *sel,
                           void *a, void *b) {
    if (!delegate) return;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)delegate, sel);
    if (imp)
        ((void (*)(void *, void *, void *, void *))imp)(
            delegate, (void *)sel, a, b);
}
static long array_count(void *array) {
    if (!array) return 0;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)array, "count");
    return imp ? (long)(uintptr_t)imp(array, (void *)"count") : 0;
}
static void *array_at(void *array, long index) {
    return ina_msg1(array, "objectAtIndex:", (void *)(uintptr_t)index);
}

/* ---------------- coordinate math (real, spherical earth) ------------ */
static int coord_is_valid(InaCoord c) {
    return isfinite(c.latitude) && isfinite(c.longitude) &&
           c.latitude >= -90.0 && c.latitude <= 90.0 &&
           c.longitude >= -180.0 && c.longitude <= 180.0;
}
int CLLocationCoordinate2DIsValid(InaCoord coordinate) {
    return coord_is_valid(coordinate);
}
InaCoord CLLocationCoordinate2DMake(double latitude, double longitude) {
    return (InaCoord){latitude, longitude};
}
static double wrap_longitude(double lon) {
    while (lon >= 180.0) lon -= 360.0;
    while (lon < -180.0) lon += 360.0;
    return lon;
}
static double clamp_double(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
/* Great-circle distance in metres (haversine, mean earth radius). */
static double haversine_m(InaCoord a, InaCoord b) {
    const double earth_r = 6371008.8;
    const double deg = M_PI / 180.0;
    double dlat = (b.latitude - a.latitude) * deg;
    double dlon = (b.longitude - a.longitude) * deg;
    double s1 = sin(dlat / 2), s2 = sin(dlon / 2);
    double h = s1 * s1 + cos(a.latitude * deg) * cos(b.latitude * deg) *
               s2 * s2;
    if (h > 1.0) h = 1.0;
    return 2.0 * earth_r * asin(sqrt(h));
}
InaRegion MKCoordinateRegionMakeWithDistance(InaCoord center,
                                             double latitudinal_m,
                                             double longitudinal_m) {
    const double metres_per_degree = M_PI * 6371008.8 / 180.0;
    double cos_lat = cos(center.latitude * M_PI / 180.0);
    if (fabs(cos_lat) < 1e-6) cos_lat = cos_lat < 0 ? -1e-6 : 1e-6;
    InaRegion r;
    r.center = center;
    r.span.latitude_delta = fabs(latitudinal_m) / metres_per_degree;
    r.span.longitude_delta =
        fabs(longitudinal_m) / (metres_per_degree * fabs(cos_lat));
    return r;
}
InaRegion MKCoordinateRegionMake(InaCoord center, InaSpan span) {
    return (InaRegion){center, span};
}
InaSpan MKCoordinateSpanMake(double latitude_delta, double longitude_delta) {
    return (InaSpan){latitude_delta, longitude_delta};
}

/* ---------------- configured location source ------------------------- */
typedef struct {
    int valid;
    InaCoord coordinate;
    double altitude, horizontal_accuracy, vertical_accuracy;
    double speed, course;
    char source[256]; /* where it came from, for logs/probe */
} InaFix;

static void fix_defaults(InaFix *fix, const char *source) {
    memset(fix, 0, sizeof(*fix));
    fix->altitude = 0;
    fix->horizontal_accuracy = -1;
    fix->vertical_accuracy = -1;
    fix->speed = -1;
    fix->course = -1;
    snprintf(fix->source, sizeof(fix->source), "%s", source);
}
/* "lat,lon[,alt,hAcc[,vAcc[,speed[,course]]]]" */
static int parse_fix_csv(const char *text, InaFix *fix) {
    double values[7];
    int n = 0;
    const char *p = text;
    while (*p && n < 7) {
        while (*p == ',' || *p == ';' || isspace((unsigned char)*p)) p++;
        if (!*p || *p == '#') break;
        char *end = NULL;
        values[n] = strtod(p, &end);
        if (end == p) return 0;
        n++;
        p = end;
    }
    while (*p == ',' || *p == ';' || isspace((unsigned char)*p)) p++;
    if (n < 2 || (*p && *p != '#')) return 0;
    fix->coordinate = (InaCoord){values[0], values[1]};
    if (n > 2) fix->altitude = values[2];
    if (n > 3) fix->horizontal_accuracy = values[3];
    if (n > 4) fix->vertical_accuracy = values[4];
    if (n > 5) fix->speed = values[5];
    if (n > 6) fix->course = values[6];
    return coord_is_valid(fix->coordinate);
}
/* key=value (or key: value) lines; unknown keys are ignored */
static int parse_fix_key_value(const char *text, InaFix *fix) {
    int have_lat = 0, have_lon = 0;
    const char *line = text;
    while (*line) {
        const char *eol = strchr(line, '\n');
        size_t len = eol ? (size_t)(eol - line) : strlen(line);
        char buf[256];
        if (len >= sizeof(buf)) len = sizeof(buf) - 1;
        memcpy(buf, line, len);
        buf[len] = 0;
        char *sep = strchr(buf, '=');
        if (!sep) sep = strchr(buf, ':');
        if (sep && buf[0] != '#') {
            *sep = 0;
            char *key = buf, *value = sep + 1;
            while (isspace((unsigned char)*key)) key++;
            char *key_end = key + strlen(key);
            while (key_end > key && isspace((unsigned char)key_end[-1]))
                *--key_end = 0;
            char *end = NULL;
            double v = strtod(value, &end);
            if (end != value) {
                if (!strcasecmp(key, "lat") ||
                    !strcasecmp(key, "latitude")) {
                    fix->coordinate.latitude = v; have_lat = 1;
                } else if (!strcasecmp(key, "lon") ||
                           !strcasecmp(key, "lng") ||
                           !strcasecmp(key, "longitude")) {
                    fix->coordinate.longitude = v; have_lon = 1;
                } else if (!strcasecmp(key, "alt") ||
                           !strcasecmp(key, "altitude")) {
                    fix->altitude = v;
                } else if (!strcasecmp(key, "hacc") ||
                           !strcasecmp(key, "horizontalAccuracy") ||
                           !strcasecmp(key, "accuracy")) {
                    fix->horizontal_accuracy = v;
                } else if (!strcasecmp(key, "vacc") ||
                           !strcasecmp(key, "verticalAccuracy")) {
                    fix->vertical_accuracy = v;
                } else if (!strcasecmp(key, "speed")) {
                    fix->speed = v;
                } else if (!strcasecmp(key, "course") ||
                           !strcasecmp(key, "heading")) {
                    fix->course = v;
                }
            }
        }
        if (!eol) break;
        line = eol + 1;
    }
    return have_lat && have_lon && coord_is_valid(fix->coordinate);
}
static int parse_fix_text(const char *text, InaFix *fix) {
    return strchr(text, '=') ? parse_fix_key_value(text, fix)
                             : parse_fix_csv(text, fix);
}
static void log_bad_source_once(const char *source, const char *raw) {
    static char last[512];
    char msg[512];
    snprintf(msg, sizeof(msg), "%s: %s", source, raw ? raw : "");
    if (!strcmp(last, msg)) return;
    snprintf(last, sizeof(last), "%s", msg);
    fprintf(stderr,
            "[ina-locmap] configured location from %s is not a valid "
            "lat,lon; treating as no location\n", source);
}
static InaFix read_fix(void) {
    InaFix fix;
    const char *env = getenv("INA_LOCATION");
    if (env && *env) {
        fix_defaults(&fix, "INA_LOCATION");
        fix.valid = parse_fix_text(env, &fix);
        if (!fix.valid) log_bad_source_once("INA_LOCATION", env);
        return fix;
    }
    const char *path = getenv("INA_LOCATION_FILE");
    if (path && *path) {
        fix_defaults(&fix, path);
        FILE *f = fopen(path, "r");
        if (!f) {
            log_bad_source_once(path, "(unreadable)");
            return fix;
        }
        char text[65536];
        size_t n = fread(text, 1, sizeof(text) - 1, f);
        fclose(f);
        text[n] = 0;
        fix.valid = parse_fix_text(text, &fix);
        if (!fix.valid) log_bad_source_once(path, text);
        return fix;
    }
    fix_defaults(&fix, "none");
    return fix;
}
int ina_locmap_location_available(void) {
    return read_fix().valid;
}
const char *ina_locmap_source_description(void) {
    static char description[256];
    InaFix fix = read_fix();
    snprintf(description, sizeof(description), "%s", fix.source);
    return description;
}

/* ---------------- authorization state -------------------------------- */
/* One status per process (per app), shared by every manager. */
static long resolved_auth = INA_AUTH_NOT_DETERMINED;
static int auth_env_value(long *out) {
    const char *env = getenv("INA_LOCATION_AUTHORIZATION");
    if (!env || !*env) return 0;
    if (!strcasecmp(env, "notDetermined") ||
        !strcasecmp(env, "not-determined")) *out = INA_AUTH_NOT_DETERMINED;
    else if (!strcasecmp(env, "restricted")) *out = INA_AUTH_RESTRICTED;
    else if (!strcasecmp(env, "denied")) *out = INA_AUTH_DENIED;
    else if (!strcasecmp(env, "whenInUse") ||
             !strcasecmp(env, "authorizedWhenInUse") ||
             !strcasecmp(env, "when-in-use"))
        *out = INA_AUTH_WHEN_IN_USE;
    else if (!strcasecmp(env, "always") ||
             !strcasecmp(env, "authorizedAlways") ||
             !strcasecmp(env, "authorized"))
        *out = INA_AUTH_ALWAYS;
    else {
        char *end = NULL;
        long v = strtol(env, &end, 10);
        if (end == env || *end || v < 0 || v > 4) {
            static int warned;
            if (!warned) {
                warned = 1;
                fprintf(stderr, "[ina-locmap] ignoring invalid "
                        "INA_LOCATION_AUTHORIZATION value\n");
            }
            return 0;
        }
        *out = v;
    }
    return 1;
}
static long current_auth(void) {
    long env_status;
    if (auth_env_value(&env_status)) return env_status;
    return resolved_auth;
}
static int auth_is_authorized(long status) {
    return status == INA_AUTH_ALWAYS || status == INA_AUTH_WHEN_IN_USE;
}
static void notify_auth_change(void *manager) {
    void *delegate = ((InaCLManager *)manager)->delegate;
    if (!delegate) return;
    InaIMP imp = (InaIMP)ina_lookup_imp(
        *(void **)delegate, "locationManagerDidChangeAuthorization:");
    if (imp) {
        ((void (*)(void *, void *, void *))imp)(
            delegate, (void *)"locationManagerDidChangeAuthorization:",
            manager);
        return; /* new selector wins; do not also call the old one */
    }
    imp = (InaIMP)ina_lookup_imp(
        *(void **)delegate, "locationManager:didChangeAuthorizationStatus:");
    if (imp)
        ((void (*)(void *, void *, void *, long))imp)(
            delegate,
            (void *)"locationManager:didChangeAuthorizationStatus:",
            manager, current_auth());
}
static void request_authorization(void *manager, long wanted) {
    long before = current_auth();
    long env_status;
    if (auth_env_value(&env_status)) {
        resolved_auth = env_status; /* operator choice already recorded */
    } else if (before == INA_AUTH_ALWAYS) {
        resolved_auth = INA_AUTH_ALWAYS; /* never downgrade */
    } else if (read_fix().valid) {
        resolved_auth = wanted;
    } else {
        /* No prompt UI exists and nothing to authorize against. */
        resolved_auth = INA_AUTH_DENIED;
    }
    if (current_auth() != before) notify_auth_change(manager);
}

/* ---------------- CLLocation ----------------------------------------- */
static void location_fill(InaCLLocation *loc, InaCoord coordinate,
                          double altitude, double hacc, double vacc,
                          double course, double speed, void *timestamp) {
    loc->coordinate = coordinate;
    loc->altitude = altitude;
    loc->horizontal_accuracy = hacc;
    loc->vertical_accuracy = vacc;
    loc->course = course;
    loc->speed = speed;
    set_obj(&loc->timestamp, timestamp);
}
static void *location_new_from_fix(const InaFix *fix) {
    InaCLLocation *loc = ina_alloc_object(&ina_def_CLLocation.cls);
    if (!loc) return NULL;
    location_fill(loc, fix->coordinate, fix->altitude,
                  fix->horizontal_accuracy, fix->vertical_accuracy,
                  fix->course, fix->speed, NULL);
    return loc;
}
static void *loc_init(void *self, void *sel) {
    (void)sel;
    location_fill(self, (InaCoord){0, 0}, 0, -1, -1, -1, -1, NULL);
    return self;
}
static void *loc_init_lat_lon(void *self, void *sel,
                              double latitude, double longitude) {
    (void)sel;
    /* Like the public initializer: altitude/accuracies 0 (unknown
       here, but that is its documented shape), speed/course invalid,
       timestamp nil because this runtime has no NSDate. */
    location_fill(self, (InaCoord){latitude, longitude}, 0, 0, 0,
                  -1, -1, NULL);
    return self;
}
static void *loc_init_full(void *self, void *sel, InaCoord coordinate,
                           double altitude, double hacc, double vacc,
                           void *timestamp) {
    (void)sel;
    location_fill(self, coordinate, altitude, hacc, vacc, -1, -1,
                  timestamp);
    return self;
}
static void *loc_init_full_course_speed(
        void *self, void *sel, InaCoord coordinate, double altitude,
        double hacc, double vacc, double course, double speed,
        void *timestamp) {
    (void)sel;
    location_fill(self, coordinate, altitude, hacc, vacc, course, speed,
                  timestamp);
    return self;
}
static InaCoord loc_coordinate(void *self, void *sel) {
    (void)sel; return ((InaCLLocation *)self)->coordinate;
}
static double loc_altitude(void *self, void *sel) {
    (void)sel; return ((InaCLLocation *)self)->altitude;
}
static double loc_hacc(void *self, void *sel) {
    (void)sel; return ((InaCLLocation *)self)->horizontal_accuracy;
}
static double loc_vacc(void *self, void *sel) {
    (void)sel; return ((InaCLLocation *)self)->vertical_accuracy;
}
static double loc_speed(void *self, void *sel) {
    (void)sel; return ((InaCLLocation *)self)->speed;
}
static double loc_course(void *self, void *sel) {
    (void)sel; return ((InaCLLocation *)self)->course;
}
static void *loc_timestamp(void *self, void *sel) {
    (void)sel; return ((InaCLLocation *)self)->timestamp;
}
static double loc_distance_from(void *self, void *sel, void *other) {
    (void)sel;
    if (!other) return -1;
    InaCoord other_coord;
    if (ina_is_kind_of(other, &ina_def_CLLocation.cls)) {
        other_coord = ((InaCLLocation *)other)->coordinate;
    } else {
        InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)other, "coordinate");
        if (!imp) return -1;
        other_coord = ((InaCoord (*)(void *, void *))imp)(
            other, (void *)"coordinate");
    }
    return haversine_m(((InaCLLocation *)self)->coordinate, other_coord);
}
static int loc_is_equal(void *self, void *sel, void *other) {
    (void)sel;
    if (self == other) return 1;
    if (!other || !ina_is_kind_of(other, &ina_def_CLLocation.cls))
        return 0;
    InaCLLocation *a = self, *b = other;
    return a->coordinate.latitude == b->coordinate.latitude &&
           a->coordinate.longitude == b->coordinate.longitude &&
           a->altitude == b->altitude;
}
static unsigned long loc_hash(void *self, void *sel) {
    (void)sel;
    InaCLLocation *loc = self;
    unsigned long h = 1469598103934665603UL;
    const double parts[3] = {loc->coordinate.latitude,
                             loc->coordinate.longitude, loc->altitude};
    for (int i = 0; i < 3; i++) {
        unsigned long bits;
        memcpy(&bits, &parts[i], sizeof(bits));
        h = (h ^ bits) * 1099511628211UL;
    }
    return h;
}
static void *loc_description(void *self, void *sel) {
    (void)sel;
    InaCLLocation *loc = self;
    char buf[256];
    snprintf(buf, sizeof(buf),
             "<CLLocation: %+.6f,%+.6f alt %.2f hAcc %.2f vAcc %.2f "
             "speed %.2f course %.2f>",
             loc->coordinate.latitude, loc->coordinate.longitude,
             loc->altitude, loc->horizontal_accuracy,
             loc->vertical_accuracy, loc->speed, loc->course);
    return new_str(buf);
}
static void *loc_copy(void *self, void *sel, void *zone) {
    (void)sel; (void)zone;
    InaCLLocation *src = self;
    InaCLLocation *loc = ina_alloc_object(*(InaClass **)self);
    if (!loc) return NULL;
    location_fill(loc, src->coordinate, src->altitude,
                  src->horizontal_accuracy, src->vertical_accuracy,
                  src->course, src->speed, src->timestamp);
    return loc;
}
static void loc_dealloc(void *self, void *sel) {
    (void)sel;
    InaCLLocation *loc = self;
    release_obj(loc->timestamp);
    loc->timestamp = NULL;
}

/* ---------------- CLLocationManager ---------------------------------- */
static void manager_defaults(InaCLManager *m) {
    m->desired_accuracy = kCLLocationAccuracyBest;
    m->distance_filter = kCLDistanceFilterNone;
    m->activity_type = 1; /* CLActivityTypeOther */
    m->pauses_automatically = 1;
    m->allows_background = 0;
    m->updating = 0;
}
static void *manager_init(void *self, void *sel) {
    (void)sel;
    InaCLManager *m = self;
    m->delegate = NULL;
    release_obj(m->location);
    m->location = NULL;
    manager_defaults(m);
    return self;
}
static int manager_services_enabled(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    return read_fix().valid;
}
static long manager_class_auth_status(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    return current_auth();
}
static int manager_heading_available(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    return 0; /* no compass source in this subset */
}
static void *manager_delegate(void *self, void *sel) {
    (void)sel; return ((InaCLManager *)self)->delegate;
}
static void manager_set_delegate(void *self, void *sel, void *delegate) {
    (void)sel; ((InaCLManager *)self)->delegate = delegate;
}
static long manager_auth_status(void *self, void *sel) {
    (void)self; (void)sel; return current_auth();
}
static void *manager_location(void *self, void *sel) {
    (void)sel; return ((InaCLManager *)self)->location;
}
static double manager_desired_accuracy(void *self, void *sel) {
    (void)sel; return ((InaCLManager *)self)->desired_accuracy;
}
static void manager_set_desired_accuracy(void *self, void *sel, double v) {
    (void)sel; ((InaCLManager *)self)->desired_accuracy = v;
}
static double manager_distance_filter(void *self, void *sel) {
    (void)sel; return ((InaCLManager *)self)->distance_filter;
}
static void manager_set_distance_filter(void *self, void *sel, double v) {
    (void)sel; ((InaCLManager *)self)->distance_filter = v;
}
static long manager_activity_type(void *self, void *sel) {
    (void)sel; return ((InaCLManager *)self)->activity_type;
}
static void manager_set_activity_type(void *self, void *sel, long v) {
    (void)sel; ((InaCLManager *)self)->activity_type = v;
}
static int manager_pauses(void *self, void *sel) {
    (void)sel; return ((InaCLManager *)self)->pauses_automatically;
}
static void manager_set_pauses(void *self, void *sel, int v) {
    (void)sel; ((InaCLManager *)self)->pauses_automatically = v;
}
static int manager_allows_background(void *self, void *sel) {
    (void)sel; return ((InaCLManager *)self)->allows_background;
}
static void manager_set_allows_background(void *self, void *sel, int v) {
    (void)sel; ((InaCLManager *)self)->allows_background = v;
}
static void manager_request_when_in_use(void *self, void *sel) {
    (void)sel;
    request_authorization(self, INA_AUTH_WHEN_IN_USE);
}
static void manager_request_always(void *self, void *sel) {
    (void)sel;
    request_authorization(self, INA_AUTH_ALWAYS);
}
/* One synchronous read + delegate delivery; the whole update model. */
static void manager_deliver(void *self) {
    InaCLManager *m = self;
    if (!auth_is_authorized(current_auth())) {
        void *error = make_error(
            INA_CLERR_DENIED,
            "Location access is not authorized for this app.");
        delegate_call2(m->delegate, "locationManager:didFailWithError:",
                       self, error);
        release_obj(error);
        return;
    }
    InaFix fix = read_fix();
    if (!fix.valid) {
        void *error = make_error(
            INA_CLERR_LOCATION_UNKNOWN,
            "No location source is configured (set INA_LOCATION or "
            "INA_LOCATION_FILE).");
        delegate_call2(m->delegate, "locationManager:didFailWithError:",
                       self, error);
        release_obj(error);
        return;
    }
    void *location = location_new_from_fix(&fix);
    if (!location) return;
    set_obj(&m->location, location);
    void *locations = ina_nsarray_new(&location, 1);
    delegate_call2(m->delegate, "locationManager:didUpdateLocations:",
                   self, locations);
    release_obj(locations);
    release_obj(location);
}
static void manager_start_updating(void *self, void *sel) {
    (void)sel;
    ((InaCLManager *)self)->updating = 1;
    manager_deliver(self);
}
static void manager_stop_updating(void *self, void *sel) {
    (void)sel;
    ((InaCLManager *)self)->updating = 0;
}
static void manager_request_location(void *self, void *sel) {
    (void)sel;
    manager_deliver(self);
}
static void manager_dealloc(void *self, void *sel) {
    (void)sel;
    InaCLManager *m = self;
    release_obj(m->location);
    m->location = NULL;
    m->delegate = NULL;
}

/* ---------------- MKPointAnnotation / MKUserLocation ----------------- */
static InaCoord annotation_coordinate(void *self, void *sel) {
    (void)sel; return ((InaMKPointAnnotation *)self)->coordinate;
}
static void annotation_set_coordinate(void *self, void *sel,
                                      InaCoord coordinate) {
    (void)sel; ((InaMKPointAnnotation *)self)->coordinate = coordinate;
}
static void *annotation_title(void *self, void *sel) {
    (void)sel; return ((InaMKPointAnnotation *)self)->title;
}
static void annotation_set_title(void *self, void *sel, void *title) {
    (void)sel;
    InaMKPointAnnotation *a = self;
    void *copy = copy_str_obj(title);
    set_obj(&a->title, copy);
    release_obj(copy);
}
static void *annotation_subtitle(void *self, void *sel) {
    (void)sel; return ((InaMKPointAnnotation *)self)->subtitle;
}
static void annotation_set_subtitle(void *self, void *sel, void *subtitle) {
    (void)sel;
    InaMKPointAnnotation *a = self;
    void *copy = copy_str_obj(subtitle);
    set_obj(&a->subtitle, copy);
    release_obj(copy);
}
static void annotation_dealloc(void *self, void *sel) {
    (void)sel;
    InaMKPointAnnotation *a = self;
    release_obj(a->title);
    release_obj(a->subtitle);
    a->title = a->subtitle = NULL;
}
/* Re-reads the configured source on every access, like the manager. */
static void *user_location_refresh(void *self) {
    InaMKUserLocation *u = self;
    InaFix fix = read_fix();
    void *location = fix.valid ? location_new_from_fix(&fix) : NULL;
    set_obj(&u->location, location);
    release_obj(location);
    return u->location;
}
static void *user_location_location(void *self, void *sel) {
    (void)sel; return user_location_refresh(self);
}
static InaCoord user_location_coordinate(void *self, void *sel) {
    (void)sel;
    void *location = user_location_refresh(self);
    return location ? ((InaCLLocation *)location)->coordinate
                    : (InaCoord){0, 0};
}
static void *user_location_title(void *self, void *sel) {
    (void)self; (void)sel;
    return new_str("Current Location");
}
static void *user_location_subtitle(void *self, void *sel) {
    (void)self; (void)sel;
    return NULL;
}
static void user_location_dealloc(void *self, void *sel) {
    (void)sel;
    InaMKUserLocation *u = self;
    release_obj(u->location);
    u->location = NULL;
}

/* ---------------- MKMapView placeholder ------------------------------ */
static InaRegion normalize_region(InaRegion r) {
    if (!isfinite(r.center.latitude)) r.center.latitude = 0;
    if (!isfinite(r.center.longitude)) r.center.longitude = 0;
    r.center.latitude = clamp_double(r.center.latitude, -90, 90);
    r.center.longitude = wrap_longitude(r.center.longitude);
    if (!isfinite(r.span.latitude_delta) || r.span.latitude_delta <= 0)
        r.span.latitude_delta = 0.05;
    if (!isfinite(r.span.longitude_delta) || r.span.longitude_delta <= 0)
        r.span.longitude_delta = 0.05;
    r.span.latitude_delta = clamp_double(r.span.latitude_delta, 1e-7, 180);
    r.span.longitude_delta = clamp_double(r.span.longitude_delta, 1e-7, 360);
    return r;
}
static InaRegion default_region(void) {
    InaFix fix = read_fix();
    if (fix.valid)
        return (InaRegion){fix.coordinate, {0.05, 0.05}};
    return (InaRegion){{0, 0}, {90, 180}}; /* whole world, honestly empty */
}
static int map_layout_ok(void *self) {
    return self && ina_instance_size(*(InaClass **)self) >=
           sizeof(InaMKMapView);
}
static void *make_color(double r, double g, double b, double a) {
    InaUIColor *color = ina_alloc_object(&ina_def_UIColor.cls);
    if (!color) return NULL;
    color->r = r; color->g = g; color->b = b; color->a = a;
    return color;
}
/* UILabel owned by the map's subviews array after addSubview:. */
static void *make_label(void *map, double font_size,
                        double r, double g, double b) {
    void *label = ina_alloc_object(&ina_def_UILabel.cls);
    if (!label) return NULL;
    InaIMP init = (InaIMP)ina_lookup_imp(&ina_def_UILabel.cls,
                                         "initWithFrame:");
    if (init)
        ((void *(*)(void *, void *, InaRect))init)(
            label, (void *)"initWithFrame:", (InaRect){{0, 0}, {0, 0}});
    InaUILabel *l = label;
    if (l->font) ((InaUIFont *)l->font)->size = font_size;
    void *color = make_color(r, g, b, 1);
    release_obj(l->text_color);
    l->text_color = color; /* takes over our reference */
    ina_msg1(map, "addSubview:", label); /* retains */
    release_obj(label);                  /* subviews array owns it now */
    return label;
}
static void destroy_label(void *label) {
    if (!label) return;
    InaUILabel *l = label;
    ina_msg0(label, "removeFromSuperview");
    release_obj(l->text);
    release_obj(l->font);
    release_obj(l->text_color);
    l->text = l->font = l->text_color = NULL;
    release_obj(label);
}
static void label_set(void *label, InaRect frame, const char *text) {
    if (!label) return;
    InaUILabel *l = label;
    l->view.frame = frame;
    l->view.bounds = (InaRect){{0, 0}, frame.size};
    void *str = new_str(text);
    release_obj(l->text);
    l->text = str; /* takes over our reference */
}
/* Linear projection over the region; also used by convertCoordinate:. */
static InaPoint project_coordinate(InaMKMapView *map, InaCoord coord) {
    double width = map->view.frame.size.width;
    double height = map->view.frame.size.height;
    double dlon = wrap_longitude(coord.longitude - map->region.center.longitude);
    double dlat = coord.latitude - map->region.center.latitude;
    return (InaPoint){
        (dlon / map->region.span.longitude_delta + 0.5) * width,
        (0.5 - dlat / map->region.span.latitude_delta) * height};
}
static const char *map_type_name(long type) {
    switch (type) {
    case 1: return "satellite";
    case 2: return "hybrid";
    case 3: return "satelliteFlyover";
    case 4: return "hybridFlyover";
    case 5: return "mutedStandard";
    default: return "standard";
    }
}
#define INA_MAP_MAX_PINS 64
static void map_refresh(void *self) {
    if (!map_layout_ok(self)) return;
    InaMKMapView *map = self;
    if (map->region.span.latitude_delta <= 0 ||
        map->region.span.longitude_delta <= 0)
        map->region = default_region();
    map->region = normalize_region(map->region);
    if (!map->view.background_color)
        map->view.background_color = make_color(0.85, 0.90, 0.95, 1);
    if (!map->title_label)
        map->title_label = make_label(self, 14, 0.1, 0.1, 0.1);
    if (!map->detail_label)
        map->detail_label = make_label(self, 12, 0.25, 0.25, 0.25);
    double width = map->view.frame.size.width;
    double height = map->view.frame.size.height;
    char buf[512];
    if (width >= 520) {
        snprintf(buf, sizeof(buf), "Map placeholder - no tiles (%s)",
                 map_type_name(map->map_type));
    } else {
        snprintf(buf, sizeof(buf), "Map placeholder (no tiles)");
    }
    label_set(map->title_label, (InaRect){{8, 4}, {width - 16, 20}}, buf);
    if (width >= 520) {
        snprintf(buf, sizeof(buf),
                 "center %.5f, %.5f  span %.5f x %.5f  %ld pin(s)%s",
                 map->region.center.latitude, map->region.center.longitude,
                 map->region.span.latitude_delta,
                 map->region.span.longitude_delta, map->annotation_count,
                 map->annotation_count > INA_MAP_MAX_PINS
                     ? " (first 64 shown)" : "");
    } else {
        snprintf(buf, sizeof(buf), "%.4f,%.4f span %.3fx%.3f pins %ld",
                 map->region.center.latitude, map->region.center.longitude,
                 map->region.span.latitude_delta,
                 map->region.span.longitude_delta, map->annotation_count);
    }
    label_set(map->detail_label, (InaRect){{8, 24}, {width - 16, 18}}, buf);

    for (long i = 0; i < map->pin_count; i++)
        destroy_label(map->pin_labels[i]);
    map->pin_count = 0;

    /* pin list: user location first (when shown and known), then
       annotations in add order; off-region pins clamp to the edge
       and are marked with '~' instead of disappearing. */
    for (long i = -1; i < map->annotation_count; i++) {
        if (map->pin_count >= INA_MAP_MAX_PINS + 1) break;
        InaCoord coord;
        const char *title = NULL;
        char title_buf[256];
        int is_user = 0;
        if (i < 0) {
            if (!map->shows_user_location) continue;
            InaFix fix = read_fix();
            if (!fix.valid) continue;
            coord = fix.coordinate;
            title = "You";
            is_user = 1;
        } else {
            void *annotation = map->annotations[i];
            InaIMP imp = annotation
                ? (InaIMP)ina_lookup_imp(*(void **)annotation, "coordinate")
                : NULL;
            if (!imp) continue;
            coord = ((InaCoord (*)(void *, void *))imp)(
                annotation, (void *)"coordinate");
            void *title_obj = ina_msg0(annotation, "title");
            if (is_string_obj(title_obj) &&
                *ina_nsstring_utf8(title_obj)) {
                snprintf(title_buf, sizeof(title_buf), "%s",
                         ina_nsstring_utf8(title_obj));
                title = title_buf;
            } else {
                title = "(annotation)";
            }
        }
        InaPoint point = project_coordinate(map, coord);
        int off_region = point.x < 0 || point.y < 0 ||
                         point.x > width || point.y > height;
        double x = clamp_double(point.x, 0, width > 70 ? width - 70 : 0);
        double y = clamp_double(point.y, 44,
                                height > 62 ? height - 18 : 44);
        void *pin = make_label(self, 13, is_user ? 0.0 : 0.75,
                               is_user ? 0.35 : 0.1,
                               is_user ? 0.9 : 0.1);
        if (!pin) continue;
        snprintf(buf, sizeof(buf), "%s* %s", off_region ? "~" : "", title);
        label_set(pin, (InaRect){{x, y}, {200, 18}}, buf);
        if (map->pin_count == map->pin_cap) {
            map->pin_cap = map->pin_cap ? map->pin_cap * 2 : 8;
            map->pin_labels = realloc(
                map->pin_labels, sizeof(void *) * (size_t)map->pin_cap);
        }
        map->pin_labels[map->pin_count++] = pin;
    }
}
static void map_common_init(void *self) {
    if (!map_layout_ok(self)) return;
    InaMKMapView *map = self;
    if (!map->placeholder_ready) {
        map->placeholder_ready = 1;
        map->region = default_region();
        map->map_type = 0;
        map->zoom_enabled = 1;
        map->scroll_enabled = 1;
        map->rotate_enabled = 1;
        map->pitch_enabled = 1;
        map->shows_compass = 1;
        map->shows_scale = 0;
        map->view.clips_to_bounds = 1;
    }
    map_refresh(self);
}
static void *map_init_with_frame(void *self, void *sel, InaRect frame) {
    InaIMP super_init = (InaIMP)ina_lookup_imp(&ina_def_UIView.cls,
                                               "initWithFrame:");
    if (super_init)
        ((void *(*)(void *, void *, InaRect))super_init)(self, sel, frame);
    map_common_init(self);
    return self;
}
static void *map_init(void *self, void *sel) {
    return map_init_with_frame(self, sel, (InaRect){{0, 0}, {0, 0}});
}
static void map_set_frame(void *self, void *sel, InaRect frame) {
    InaIMP super_set = (InaIMP)ina_lookup_imp(&ina_def_UIView.cls,
                                              "setFrame:");
    if (super_set)
        ((void (*)(void *, void *, InaRect))super_set)(self, sel, frame);
    if (map_layout_ok(self) && ((InaMKMapView *)self)->placeholder_ready)
        map_refresh(self);
}
static void map_layout_subviews(void *self, void *sel) {
    (void)sel;
    if (map_layout_ok(self) && ((InaMKMapView *)self)->placeholder_ready)
        map_refresh(self);
}
static void map_notify_region_changed(void *self, int animated) {
    InaMKMapView *map = self;
    if (!map->delegate) return;
    InaIMP imp = (InaIMP)ina_lookup_imp(
        *(void **)map->delegate, "mapView:regionDidChangeAnimated:");
    if (imp)
        ((void (*)(void *, void *, void *, int))imp)(
            map->delegate, (void *)"mapView:regionDidChangeAnimated:",
            self, animated);
}
static InaRegion map_region(void *self, void *sel) {
    (void)sel;
    InaMKMapView *map = self;
    if (map->region.span.latitude_delta <= 0) map_common_init(self);
    return map->region;
}
static void map_set_region_animated(void *self, void *sel,
                                    InaRegion region, int animated) {
    (void)sel;
    InaMKMapView *map = self;
    map_common_init(self);
    map->region = normalize_region(region);
    map_refresh(self);
    map_notify_region_changed(self, animated);
}
static void map_set_region(void *self, void *sel, InaRegion region) {
    map_set_region_animated(self, sel, region, 0);
}
static InaCoord map_center_coordinate(void *self, void *sel) {
    return map_region(self, sel).center;
}
static void map_set_center_animated(void *self, void *sel,
                                    InaCoord coordinate, int animated) {
    InaMKMapView *map = self;
    map_common_init(self);
    InaRegion region = map->region;
    region.center = coordinate;
    map_set_region_animated(self, sel, region, animated);
}
static void map_set_center(void *self, void *sel, InaCoord coordinate) {
    map_set_center_animated(self, sel, coordinate, 0);
}
static long map_map_type(void *self, void *sel) {
    (void)sel; return ((InaMKMapView *)self)->map_type;
}
static void map_set_map_type(void *self, void *sel, long type) {
    (void)sel;
    InaMKMapView *map = self;
    map->map_type = type;
    if (map->placeholder_ready) map_refresh(self);
}
static void *map_delegate(void *self, void *sel) {
    (void)sel; return ((InaMKMapView *)self)->delegate;
}
static void map_set_delegate(void *self, void *sel, void *delegate) {
    (void)sel; ((InaMKMapView *)self)->delegate = delegate;
}
static void *map_annotations(void *self, void *sel) {
    (void)sel;
    InaMKMapView *map = self;
    return ina_nsarray_new(map->annotations, map->annotation_count);
}
static void map_add_annotation(void *self, void *sel, void *annotation) {
    (void)sel;
    if (!annotation || !map_layout_ok(self)) return;
    InaMKMapView *map = self;
    map_common_init(self);
    if (map->annotation_count == map->annotation_cap) {
        map->annotation_cap = map->annotation_cap
            ? map->annotation_cap * 2 : 8;
        map->annotations = realloc(
            map->annotations,
            sizeof(void *) * (size_t)map->annotation_cap);
    }
    map->annotations[map->annotation_count++] = retain_obj(annotation);
    map_refresh(self);
}
static void map_add_annotations(void *self, void *sel, void *annotations) {
    for (long i = 0, n = array_count(annotations); i < n; i++)
        map_add_annotation(self, sel, array_at(annotations, i));
}
static void map_remove_annotation(void *self, void *sel, void *annotation) {
    (void)sel;
    if (!annotation || !map_layout_ok(self)) return;
    InaMKMapView *map = self;
    long write = 0;
    for (long i = 0; i < map->annotation_count; i++) {
        if (map->annotations[i] == annotation) {
            release_obj(map->annotations[i]);
        } else {
            map->annotations[write++] = map->annotations[i];
        }
    }
    map->annotation_count = write;
    if (map->placeholder_ready) map_refresh(self);
}
static void map_remove_annotations(void *self, void *sel, void *annotations) {
    for (long i = 0, n = array_count(annotations); i < n; i++)
        map_remove_annotation(self, sel, array_at(annotations, i));
}
static int map_shows_user(void *self, void *sel) {
    (void)sel; return ((InaMKMapView *)self)->shows_user_location;
}
static void map_set_shows_user(void *self, void *sel, int shows) {
    (void)sel;
    InaMKMapView *map = self;
    map_common_init(self);
    map->shows_user_location = shows;
    map_refresh(self);
}
static void *map_user_location(void *self, void *sel) {
    (void)sel;
    InaMKMapView *map = self;
    if (!map->user_location)
        map->user_location = ina_alloc_object(&ina_def_MKUserLocation.cls);
    return map->user_location;
}
#define INA_MAP_FLAG_ACCESSORS(name, field)                              \
    static int map_##name(void *self, void *sel) {                      \
        (void)sel; return ((InaMKMapView *)self)->field;                 \
    }                                                                    \
    static void map_set_##name(void *self, void *sel, int v) {           \
        (void)sel; ((InaMKMapView *)self)->field = v;                    \
    }
INA_MAP_FLAG_ACCESSORS(zoom_enabled, zoom_enabled)
INA_MAP_FLAG_ACCESSORS(scroll_enabled, scroll_enabled)
INA_MAP_FLAG_ACCESSORS(rotate_enabled, rotate_enabled)
INA_MAP_FLAG_ACCESSORS(pitch_enabled, pitch_enabled)
INA_MAP_FLAG_ACCESSORS(shows_compass, shows_compass)
INA_MAP_FLAG_ACCESSORS(shows_scale, shows_scale)
#undef INA_MAP_FLAG_ACCESSORS
static InaPoint map_convert_coordinate(void *self, void *sel,
                                       InaCoord coordinate, void *view) {
    (void)sel; (void)view; /* only nil/self honoured; see header */
    InaMKMapView *map = self;
    map_common_init(self);
    return project_coordinate(map, coordinate);
}
static InaCoord map_convert_point(void *self, void *sel,
                                  InaPoint point, void *view) {
    (void)sel; (void)view;
    InaMKMapView *map = self;
    map_common_init(self);
    double width = map->view.frame.size.width;
    double height = map->view.frame.size.height;
    InaCoord coord = map->region.center;
    if (width > 0)
        coord.longitude = wrap_longitude(
            coord.longitude +
            (point.x / width - 0.5) * map->region.span.longitude_delta);
    if (height > 0)
        coord.latitude = clamp_double(
            coord.latitude +
            (0.5 - point.y / height) * map->region.span.latitude_delta,
            -90, 90);
    return coord;
}
static InaRegion map_region_that_fits(void *self, void *sel,
                                      InaRegion region) {
    (void)sel;
    InaMKMapView *map = self;
    region = normalize_region(region);
    double width = map->view.frame.size.width;
    double height = map->view.frame.size.height;
    if (width > 0 && height > 0) {
        /* Expand the smaller dimension so degrees-per-point match
           on both axes (approximation; no Mercator here). */
        double frame_aspect = width / height;
        double span_aspect = region.span.longitude_delta /
                             region.span.latitude_delta;
        if (span_aspect < frame_aspect)
            region.span.longitude_delta =
                region.span.latitude_delta * frame_aspect;
        else
            region.span.latitude_delta =
                region.span.longitude_delta / frame_aspect;
        region = normalize_region(region);
    }
    return region;
}
static void map_dealloc(void *self, void *sel) {
    (void)sel;
    if (!map_layout_ok(self)) return;
    InaMKMapView *map = self;
    for (long i = 0; i < map->pin_count; i++)
        destroy_label(map->pin_labels[i]);
    free(map->pin_labels);
    destroy_label(map->title_label);
    destroy_label(map->detail_label);
    for (long i = 0; i < map->annotation_count; i++)
        release_obj(map->annotations[i]);
    free(map->annotations);
    release_obj(map->user_location);
    release_obj(map->view.background_color);
    map->pin_labels = NULL;
    map->annotations = NULL;
    map->title_label = map->detail_label = map->user_location = NULL;
    map->view.background_color = NULL;
    map->delegate = NULL;
    /* subviews array / layer leak exactly as for every UIView here:
       UIView has no dealloc in this runtime. */
}

/* ---------------- class definitions ---------------------------------- */
#define INA_COORD_T "{CLLocationCoordinate2D=dd}"
#define INA_REGION_T \
    "{MKCoordinateRegion={CLLocationCoordinate2D=dd}{MKCoordinateSpan=dd}}"

static const InaHostMethod cllocation_methods[] = {
    {"init", "@16@0:8", (void *)loc_init},
    {"initWithLatitude:longitude:", "@32@0:8d16d24",
     (void *)loc_init_lat_lon},
    {"initWithCoordinate:altitude:horizontalAccuracy:verticalAccuracy:"
     "timestamp:",
     "@64@0:8" INA_COORD_T "16d32d40d48@56", (void *)loc_init_full},
    {"initWithCoordinate:altitude:horizontalAccuracy:verticalAccuracy:"
     "course:speed:timestamp:",
     "@80@0:8" INA_COORD_T "16d32d40d48d56d64@72",
     (void *)loc_init_full_course_speed},
    {"coordinate", INA_COORD_T "16@0:8", (void *)loc_coordinate},
    {"altitude", "d16@0:8", (void *)loc_altitude},
    {"horizontalAccuracy", "d16@0:8", (void *)loc_hacc},
    {"verticalAccuracy", "d16@0:8", (void *)loc_vacc},
    {"speed", "d16@0:8", (void *)loc_speed},
    {"course", "d16@0:8", (void *)loc_course},
    {"timestamp", "@16@0:8", (void *)loc_timestamp},
    {"distanceFromLocation:", "d24@0:8@16",
     (void *)loc_distance_from},
    {"isEqual:", "B24@0:8@16", (void *)loc_is_equal},
    {"hash", "Q16@0:8", (void *)loc_hash},
    {"description", "@16@0:8", (void *)loc_description},
    {"copyWithZone:", "@24@0:8^v16", (void *)loc_copy},
    {"copy", "@16@0:8", (void *)loc_copy},
    {"dealloc", "v16@0:8", (void *)loc_dealloc},
};
InaHostClassDef ina_def_CLLocation = {
    .methods = {sizeof(cllocation_methods) /
                sizeof(cllocation_methods[0]), cllocation_methods},
    .class_methods = {0, NULL},
    .name = "CLLocation", .super_name = "NSObject",
    .instance_size = sizeof(InaCLLocation),
};

static const InaHostMethod cllocationmanager_methods[] = {
    {"init", "@16@0:8", (void *)manager_init},
    {"delegate", "@16@0:8", (void *)manager_delegate},
    {"setDelegate:", "v24@0:8@16", (void *)manager_set_delegate},
    {"authorizationStatus", "q16@0:8", (void *)manager_auth_status},
    {"location", "@16@0:8", (void *)manager_location},
    {"desiredAccuracy", "d16@0:8", (void *)manager_desired_accuracy},
    {"setDesiredAccuracy:", "v24@0:8d16",
     (void *)manager_set_desired_accuracy},
    {"distanceFilter", "d16@0:8", (void *)manager_distance_filter},
    {"setDistanceFilter:", "v24@0:8d16",
     (void *)manager_set_distance_filter},
    {"activityType", "q16@0:8", (void *)manager_activity_type},
    {"setActivityType:", "v24@0:8q16", (void *)manager_set_activity_type},
    {"pausesLocationUpdatesAutomatically", "B16@0:8",
     (void *)manager_pauses},
    {"setPausesLocationUpdatesAutomatically:", "v20@0:8B16",
     (void *)manager_set_pauses},
    {"allowsBackgroundLocationUpdates", "B16@0:8",
     (void *)manager_allows_background},
    {"setAllowsBackgroundLocationUpdates:", "v20@0:8B16",
     (void *)manager_set_allows_background},
    {"requestWhenInUseAuthorization", "v16@0:8",
     (void *)manager_request_when_in_use},
    {"requestAlwaysAuthorization", "v16@0:8",
     (void *)manager_request_always},
    {"startUpdatingLocation", "v16@0:8",
     (void *)manager_start_updating},
    {"stopUpdatingLocation", "v16@0:8", (void *)manager_stop_updating},
    {"requestLocation", "v16@0:8", (void *)manager_request_location},
    {"dealloc", "v16@0:8", (void *)manager_dealloc},
};
static const InaHostMethod cllocationmanager_class_methods[] = {
    {"locationServicesEnabled", "B16@0:8",
     (void *)manager_services_enabled},
    {"authorizationStatus", "q16@0:8",
     (void *)manager_class_auth_status},
    {"headingAvailable", "B16@0:8", (void *)manager_heading_available},
};
InaHostClassDef ina_def_CLLocationManager = {
    .methods = {sizeof(cllocationmanager_methods) /
                sizeof(cllocationmanager_methods[0]),
                cllocationmanager_methods},
    .class_methods = {sizeof(cllocationmanager_class_methods) /
                      sizeof(cllocationmanager_class_methods[0]),
                      cllocationmanager_class_methods},
    .name = "CLLocationManager", .super_name = "NSObject",
    .instance_size = sizeof(InaCLManager),
};

static const InaHostMethod mkpointannotation_methods[] = {
    {"coordinate", INA_COORD_T "16@0:8", (void *)annotation_coordinate},
    {"setCoordinate:", "v32@0:8" INA_COORD_T "16",
     (void *)annotation_set_coordinate},
    {"title", "@16@0:8", (void *)annotation_title},
    {"setTitle:", "v24@0:8@16", (void *)annotation_set_title},
    {"subtitle", "@16@0:8", (void *)annotation_subtitle},
    {"setSubtitle:", "v24@0:8@16", (void *)annotation_set_subtitle},
    {"dealloc", "v16@0:8", (void *)annotation_dealloc},
};
InaHostClassDef ina_def_MKPointAnnotation = {
    .methods = {sizeof(mkpointannotation_methods) /
                sizeof(mkpointannotation_methods[0]),
                mkpointannotation_methods},
    .class_methods = {0, NULL},
    .name = "MKPointAnnotation", .super_name = "NSObject",
    .instance_size = sizeof(InaMKPointAnnotation),
};

static const InaHostMethod mkuserlocation_methods[] = {
    {"location", "@16@0:8", (void *)user_location_location},
    {"coordinate", INA_COORD_T "16@0:8",
     (void *)user_location_coordinate},
    {"title", "@16@0:8", (void *)user_location_title},
    {"subtitle", "@16@0:8", (void *)user_location_subtitle},
    {"dealloc", "v16@0:8", (void *)user_location_dealloc},
};
InaHostClassDef ina_def_MKUserLocation = {
    .methods = {sizeof(mkuserlocation_methods) /
                sizeof(mkuserlocation_methods[0]),
                mkuserlocation_methods},
    .class_methods = {0, NULL},
    .name = "MKUserLocation", .super_name = "NSObject",
    .instance_size = sizeof(InaMKUserLocation),
};

static const InaHostMethod mkmapview_methods[] = {
    {"init", "@16@0:8", (void *)map_init},
    {"initWithFrame:", "@48@0:8{CGRect={CGPoint=dd}{CGSize=dd}}16",
     (void *)map_init_with_frame},
    {"setFrame:", "v48@0:8{CGRect={CGPoint=dd}{CGSize=dd}}16",
     (void *)map_set_frame},
    {"layoutSubviews", "v16@0:8", (void *)map_layout_subviews},
    {"region", INA_REGION_T "16@0:8", (void *)map_region},
    {"setRegion:", "v48@0:8" INA_REGION_T "16", (void *)map_set_region},
    {"setRegion:animated:", "v52@0:8" INA_REGION_T "16B48",
     (void *)map_set_region_animated},
    {"centerCoordinate", INA_COORD_T "16@0:8",
     (void *)map_center_coordinate},
    {"setCenterCoordinate:", "v32@0:8" INA_COORD_T "16",
     (void *)map_set_center},
    {"setCenterCoordinate:animated:", "v36@0:8" INA_COORD_T "16B32",
     (void *)map_set_center_animated},
    {"mapType", "q16@0:8", (void *)map_map_type},
    {"setMapType:", "v24@0:8q16", (void *)map_set_map_type},
    {"delegate", "@16@0:8", (void *)map_delegate},
    {"setDelegate:", "v24@0:8@16", (void *)map_set_delegate},
    {"annotations", "@16@0:8", (void *)map_annotations},
    {"addAnnotation:", "v24@0:8@16", (void *)map_add_annotation},
    {"addAnnotations:", "v24@0:8@16", (void *)map_add_annotations},
    {"removeAnnotation:", "v24@0:8@16", (void *)map_remove_annotation},
    {"removeAnnotations:", "v24@0:8@16",
     (void *)map_remove_annotations},
    {"showsUserLocation", "B16@0:8", (void *)map_shows_user},
    {"setShowsUserLocation:", "v20@0:8B16", (void *)map_set_shows_user},
    {"userLocation", "@16@0:8", (void *)map_user_location},
    {"isZoomEnabled", "B16@0:8", (void *)map_zoom_enabled},
    {"setZoomEnabled:", "v20@0:8B16", (void *)map_set_zoom_enabled},
    {"isScrollEnabled", "B16@0:8", (void *)map_scroll_enabled},
    {"setScrollEnabled:", "v20@0:8B16", (void *)map_set_scroll_enabled},
    {"isRotateEnabled", "B16@0:8", (void *)map_rotate_enabled},
    {"setRotateEnabled:", "v20@0:8B16", (void *)map_set_rotate_enabled},
    {"isPitchEnabled", "B16@0:8", (void *)map_pitch_enabled},
    {"setPitchEnabled:", "v20@0:8B16", (void *)map_set_pitch_enabled},
    {"showsCompass", "B16@0:8", (void *)map_shows_compass},
    {"setShowsCompass:", "v20@0:8B16", (void *)map_set_shows_compass},
    {"showsScale", "B16@0:8", (void *)map_shows_scale},
    {"setShowsScale:", "v20@0:8B16", (void *)map_set_shows_scale},
    {"convertCoordinate:toPointToView:",
     "{CGPoint=dd}40@0:8" INA_COORD_T "16@32",
     (void *)map_convert_coordinate},
    {"convertPoint:toCoordinateFromView:",
     INA_COORD_T "40@0:8{CGPoint=dd}16@32",
     (void *)map_convert_point},
    {"regionThatFits:", INA_REGION_T "48@0:8" INA_REGION_T "16",
     (void *)map_region_that_fits},
    {"dealloc", "v16@0:8", (void *)map_dealloc},
};
InaHostClassDef ina_def_MKMapView = {
    .methods = {sizeof(mkmapview_methods) /
                sizeof(mkmapview_methods[0]), mkmapview_methods},
    .class_methods = {0, NULL},
    .name = "MKMapView", .super_name = "UIView",
    .instance_size = sizeof(InaMKMapView),
};

/* ---------------- registration + symbols ----------------------------- */
__attribute__((constructor)) static void register_locmap(void) {
    ina_register_host_class(&ina_def_CLLocation);
    ina_register_host_class(&ina_def_CLLocationManager);
    ina_register_host_class(&ina_def_MKPointAnnotation);
    ina_register_host_class(&ina_def_MKUserLocation);
    ina_register_host_class(&ina_def_MKMapView);
}

struct InaSym { const char *name; void *addr; };
#define CLS_SYM(n) {"_OBJC_CLASS_$_" #n, &ina_def_##n.cls}, \
                   {"_OBJC_METACLASS_$_" #n, &ina_def_##n.meta}
const struct InaSym ina_locmap_symbols[] = {
    CLS_SYM(CLLocation), CLS_SYM(CLLocationManager),
    CLS_SYM(MKPointAnnotation), CLS_SYM(MKUserLocation),
    CLS_SYM(MKMapView),
    {"_kCLErrorDomain", &kCLErrorDomain},
    {"_kCLLocationAccuracyBestForNavigation",
     (void *)&kCLLocationAccuracyBestForNavigation},
    {"_kCLLocationAccuracyBest", (void *)&kCLLocationAccuracyBest},
    {"_kCLLocationAccuracyNearestTenMeters",
     (void *)&kCLLocationAccuracyNearestTenMeters},
    {"_kCLLocationAccuracyHundredMeters",
     (void *)&kCLLocationAccuracyHundredMeters},
    {"_kCLLocationAccuracyKilometer",
     (void *)&kCLLocationAccuracyKilometer},
    {"_kCLLocationAccuracyThreeKilometers",
     (void *)&kCLLocationAccuracyThreeKilometers},
    {"_kCLDistanceFilterNone", (void *)&kCLDistanceFilterNone},
    {"_CLLocationCoordinate2DIsValid",
     (void *)CLLocationCoordinate2DIsValid},
    {"_CLLocationCoordinate2DMake", (void *)CLLocationCoordinate2DMake},
    {"_MKCoordinateRegionMakeWithDistance",
     (void *)MKCoordinateRegionMakeWithDistance},
    {"_MKCoordinateRegionMake", (void *)MKCoordinateRegionMake},
    {"_MKCoordinateSpanMake", (void *)MKCoordinateSpanMake},
    {"_ina_locmap_location_available",
     (void *)ina_locmap_location_available},
    {"_ina_locmap_source_description",
     (void *)ina_locmap_source_description},
    {NULL, NULL},
};
const int ina_locmap_symbol_count =
    (int)(sizeof(ina_locmap_symbols) / sizeof(ina_locmap_symbols[0])) - 1;
