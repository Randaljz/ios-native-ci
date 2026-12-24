/* Clean-room declarations of the public GameKit + PencilKit API
   surface our runtime implements (src/game_pencil.c). Written by us;
   no Apple headers. Except for PKCanvasView (whose ivars mirror the
   host layout so guest subclasses get correct offsets, as in
   ina_uikit.h), ivar layouts are NOT promised: do not subclass the
   other classes expecting host ivar offsets, and do not access
   ivars directly.
 *
 * Honest subset limits (see src/game_pencil.c):
 * - GameKit has NO Game Center account, Apple ID, entitlement or
 *   server behind it. Setting GKLocalPlayer.authenticateHandler
 *   "authenticates" a purely local placeholder player in-process
 *   (playerID @"ina-local-player", isGuest YES) and calls the handler
 *   synchronously with (nil view controller, nil error). That only
 *   lets app logic that branches on isAuthenticated keep flowing; it
 *   proves nothing about a real person and must not be treated as a
 *   verified identity. Scores are recorded in a local in-memory list
 *   only: submit/report completion with a nil error means "recorded
 *   locally", never uploaded, ranked by a server, or persisted
 *   across process runs. Leaderboard loads return those local
 *   records (best first) and nothing else.
 * - PencilKit stores stroke points and computes bounds; it does not
 *   render ink. There is no Apple Pencil/finger touch pipeline in
 *   this runtime (touches are opaque here), no tool picker, ruler or
 *   eraser behaviour, and imageFromRect:scale: returns nil. Strokes
 *   enter a canvas either by assigning a PKDrawing built from
 *   PKStroke/PKStrokePath/PKStrokePoint, or through the clearly
 *   marked ina_ programmatic-input extension below.
 *   PKDrawing.dataRepresentation is OUR OWN little-endian format
 *   ("INAPKD1"), round-trippable through initWithData:error: in this
 *   runtime only; it is not Apple's drawing format and Apple-format
 *   data is rejected. Ink masks and stroke-path creation dates are
 *   stored as opaque values in memory but are not serialized.
 * - All completion/authenticate handlers run synchronously, on the
 *   calling thread, before the method that took them returns.
 *   NSDate does not exist in this runtime yet, so date/creationDate
 *   are opaque `id` values (nil unless stored as given). */
#ifndef INA_GAME_PENCIL_H
#define INA_GAME_PENCIL_H
#import "ina_foundation.h"
#import "ina_uikit.h"

#ifndef INA_CGAFFINETRANSFORM_DEFINED
#define INA_CGAFFINETRANSFORM_DEFINED
typedef struct {
    double a, b, c, d, tx, ty;
} CGAffineTransform;
#endif
#ifndef INA_NSRANGE_DEFINED
#define INA_NSRANGE_DEFINED
typedef struct {
    NSUInteger location;
    NSUInteger length;
} NSRange;
#endif

/* ================================================================== */
/* GameKit                                                            */
/* ================================================================== */

extern NSString *GKErrorDomain;

/* Public GKErrorDomain codes this subset produces (plus the rest of
   the classic list for branching convenience). */
typedef enum {
    GKErrorUnknown = 1,
    GKErrorCancelled = 2,
    GKErrorCommunicationsFailure = 3,
    GKErrorUserDenied = 4,
    GKErrorInvalidCredentials = 5,
    GKErrorNotAuthenticated = 6,
    GKErrorAuthenticationInProgress = 7,
    GKErrorInvalidPlayer = 8,
    GKErrorScoreNotSet = 9,
    GKErrorParentalControlsBlocked = 10,
    GKErrorPlayerStatusExceedsMaximumLength = 11,
    GKErrorPlayerStatusInvalid = 12,
    GKErrorMatchRequestInvalid = 13,
    GKErrorUnderage = 14,
    GKErrorGameUnrecognized = 15,
    GKErrorNotSupported = 16,
    GKErrorInvalidParameter = 17
} GKErrorCode;

typedef enum {
    GKLeaderboardPlayerScopeGlobal = 0,
    GKLeaderboardPlayerScopeFriendsOnly = 1
} GKLeaderboardPlayerScope;

typedef enum {
    GKLeaderboardTimeScopeToday = 0,
    GKLeaderboardTimeScopeWeek = 1,
    GKLeaderboardTimeScopeAllTime = 2
} GKLeaderboardTimeScope;

@class GKScore, GKLeaderboard;

/* ---------------- GKPlayer ---------------- */
/* Only the local placeholder player is ever vended by this subset;
   a bare alloc/init is an empty player with nil identifiers. */
@interface GKPlayer : NSObject
- (NSString *)playerID;       /* nil until locally authenticated */
- (NSString *)gamePlayerID;   /* same value as playerID here */
- (NSString *)teamPlayerID;   /* same value as playerID here */
- (NSString *)displayName;    /* nil until locally authenticated */
- (NSString *)alias;          /* nil until locally authenticated */
- (BOOL)isGuest;              /* YES: never a real Game Center account */
@end

/* ---------------- GKLocalPlayer ---------------- */
@interface GKLocalPlayer : GKPlayer
+ (id)localPlayer;            /* immortal singleton */
/* NO until an authenticateHandler is set (see below). */
- (BOOL)isAuthenticated;
- (BOOL)isUnderage;                       /* always NO here */
- (BOOL)isMultiplayerGamingRestricted;    /* always NO here */
/* The handler is copied and stored. Setting a non-nil handler
   performs the local placeholder authentication described at the
   top of this file and invokes the handler synchronously with
   (nil, nil) -- no sign-in UI is ever presented. Setting nil only
   clears the handler; it does not de-authenticate. */
- (void (^)(id viewController, NSError *error))authenticateHandler;
- (void)setAuthenticateHandler:
    (void (^)(id viewController, NSError *error))handler;
@end

/* ---------------- GKScore ---------------- */
@interface GKScore : NSObject
/* nil when leaderboardIdentifier is nil/empty. */
- (id)initWithLeaderboardIdentifier:(NSString *)identifier;
- (NSString *)leaderboardIdentifier;
- (long long)value;
- (void)setValue:(long long)value;
- (unsigned long long)context;
- (void)setContext:(unsigned long long)context;
- (GKPlayer *)player;         /* local player, or the submitting player */
- (id)date;                   /* always nil: no NSDate/server clock */
- (long)rank;                 /* 0 until a leaderboard load ranks it */
- (NSString *)formattedValue; /* decimal rendering of value */
- (BOOL)shouldSetDefaultLeaderboard;
- (void)setShouldSetDefaultLeaderboard:(BOOL)flag;
/* Records every score in the local list (all-or-nothing: one invalid
   score, or no local authentication, records none and completes
   with GKErrorDomain GKErrorInvalidParameter /
   GKErrorNotAuthenticated). At most 512 records are kept; the
   oldest are dropped beyond that. A nil error means "recorded
   locally only" -- nothing is uploaded. */
+ (void)reportScores:(NSArray *)scores
    withCompletionHandler:(void (^)(NSError *error))handler;
@end

/* ---------------- GKLeaderboard ---------------- */
@interface GKLeaderboard : NSObject
- (id)init; /* empty: no identifier until setIdentifier: (extension) */
/* Local extension, not an Apple initializer: names the leaderboard
   whose local records loadScores.../localPlayerScore report. */
- (id)initWithIdentifier:(NSString *)identifier;
- (NSString *)identifier;
- (void)setIdentifier:(NSString *)identifier; /* local extension */
- (NSString *)title;          /* identifier unless setTitle: was used */
- (void)setTitle:(NSString *)title;           /* local extension */
- (NSString *)groupIdentifier;                /* always nil here */
/* Stored and reported back; loads ignore scope because the only
   records that exist are this process's local submissions. */
- (GKLeaderboardPlayerScope)playerScope;
- (void)setPlayerScope:(GKLeaderboardPlayerScope)scope;
- (GKLeaderboardTimeScope)timeScope;
- (void)setTimeScope:(GKLeaderboardTimeScope)scope;
/* 1-based slice applied by loadScores...; default {1, 25}. A length
   of 0 means "all recorded scores for this leaderboard". */
- (NSRange)range;
- (void)setRange:(NSRange)range;
- (NSUInteger)maxRange;       /* recorded count for this identifier */
/* Snapshot of the last loadScores... (empty NSArray before any). */
- (NSArray *)scores;
/* Best locally recorded score by the local player on this
   leaderboard, or nil when there is none. Computed on demand. */
- (GKScore *)localPlayerScore;
/* Completes synchronously with the local records for this
   identifier, best value first, ranks assigned from 1, sliced by
   range. An empty identifier completes with GKErrorInvalidParameter
   and an empty array. No server is contacted. */
- (void)loadScoresWithCompletionHandler:
    (void (^)(NSArray *scores, NSError *error))handler;
/* One GKLeaderboard per identifier that has local records, in
   first-recorded order; empty when nothing was ever submitted. */
+ (void)loadLeaderboardsWithCompletionHandler:
    (void (^)(NSArray *leaderboards, NSError *error))handler;
/* Records one score locally (player nil means the local player;
   local authentication is required either way). Same honesty rule
   as +[GKScore reportScores:withCompletionHandler:]. */
+ (void)submitScore:(long long)value
            context:(unsigned long long)context
             player:(GKPlayer *)player
  completionHandler:(void (^)(NSError *error))handler;
/* Same, with an explicit leaderboard identifier. This is the form
   that records under a named leaderboard; the identifier-less form
   above records under @"ina-default-leaderboard". */
+ (void)submitScore:(long long)value
            context:(unsigned long long)context
             player:(GKPlayer *)player
leaderboardIdentifier:(NSString *)identifier
  completionHandler:(void (^)(NSError *error))handler;
@end

/* ================================================================== */
/* PencilKit                                                          */
/* ================================================================== */

extern NSString *PKDrawingErrorDomain; /* our data-format errors */

typedef enum {
    PKInkTypePen = 0,
    PKInkTypePencil = 1,
    PKInkTypeMarker = 2,
    PKInkTypeMonoline = 3,
    PKInkTypeFountainPen = 4,
    PKInkTypeWatercolor = 5,
    PKInkTypeCrayon = 6
} PKInkType;

typedef enum {
    PKCanvasViewDrawingPolicyDefault = 0,
    PKCanvasViewDrawingPolicyAnyInput = 1,
    PKCanvasViewDrawingPolicyPencilOnly = 2
} PKCanvasViewDrawingPolicy;

@class PKDrawing, PKStroke, PKCanvasView;

/* ---------------- PKInk / PKInkingTool ---------------- */
/* Stored values only: no ink is ever rendered in this subset.
   color is an opaque retained value (a UIColor in normal use). */
@interface PKInk : NSObject
- (id)initWithInkType:(PKInkType)inkType color:(id)color;
- (PKInkType)inkType;
- (id)color;
@end

@interface PKInkingTool : NSObject
- (id)initWithInkType:(PKInkType)inkType color:(id)color
                width:(double)width;
- (PKInkType)inkType;
- (id)color;
- (double)width;
@end

/* ---------------- PKStrokePoint ---------------- */
@interface PKStrokePoint : NSObject
- (id)initWithLocation:(CGPoint)location
            timeOffset:(double)timeOffset
                  size:(CGSize)size
               opacity:(double)opacity
                 force:(double)force
               azimuth:(double)azimuth
              altitude:(double)altitude;
- (CGPoint)location;
- (double)timeOffset;
- (CGSize)size;
- (double)opacity;
- (double)force;
- (double)azimuth;
- (double)altitude;
@end

/* ---------------- PKStrokePath ---------------- */
/* An ordered, immutable list of PKStrokePoint. Non-point entries in
   controlPoints are dropped. creationDate is opaque stored data. */
@interface PKStrokePath : NSObject
- (id)initWithControlPoints:(NSArray *)controlPoints
               creationDate:(id)creationDate;
- (NSUInteger)count;
- (PKStrokePoint *)pointAtIndex:(NSUInteger)index; /* nil out of range */
- (PKStrokePoint *)objectAtIndexedSubscript:(NSUInteger)index;
- (NSArray *)controlPoints;   /* snapshot copy, in order */
- (id)creationDate;
/* Exact union of the point locations (no ink-width expansion);
   CGRectZero when the path has no points. */
- (CGRect)bounds;
@end

/* ---------------- PKStroke ---------------- */
/* ink is a PKInk (or any opaque retained value); mask is opaque
   stored data and is never applied or serialized. */
@interface PKStroke : NSObject
- (id)initWithInk:(id)ink
             path:(PKStrokePath *)path
        transform:(CGAffineTransform)transform
             mask:(id)mask;
- (id)ink;
- (PKStrokePath *)path;
- (CGAffineTransform)transform;
- (id)mask;
/* Transformed point locations expanded by half of each point's
   size (scaled by the transform); CGRectZero for an empty path. */
- (CGRect)renderBounds;
@end

/* ---------------- PKDrawing ---------------- */
/* Immutable snapshot of an ordered stroke list. Non-stroke entries
   are dropped at creation. */
@interface PKDrawing : NSObject
- (id)init;                              /* empty drawing */
- (id)initWithStrokes:(NSArray *)strokes;
/* Parses only this runtime's own dataRepresentation format; nil
   (with a PKDrawingErrorDomain error) for anything else, including
   genuine Apple-format drawing data. */
- (id)initWithData:(NSData *)data error:(NSError **)error;
- (NSArray *)strokes;                    /* snapshot copy, in order */
/* Union of the strokes' renderBounds; CGRectZero when empty. */
- (CGRect)bounds;
- (NSData *)dataRepresentation;          /* our "INAPKD1" format */
- (id)drawingByAppendingDrawing:(PKDrawing *)drawing;
- (id)drawingByAppendingStroke:(PKStroke *)stroke; /* extension */
/* Always nil: this subset stores points, it does not rasterize. */
- (id)imageFromRect:(CGRect)rect scale:(double)scale;
@end

/* ---------------- PKCanvasView ---------------- */
@protocol PKCanvasViewDelegate
- (void)canvasViewDrawingDidChange:(PKCanvasView *)canvasView;
- (void)canvasViewDidBeginUsingTool:(PKCanvasView *)canvasView;
- (void)canvasViewDidEndUsingTool:(PKCanvasView *)canvasView;
@end

/* Ivars mirror src/game_pencil.c (InaPKCanvasView) after the
   UIScrollView layout from ina_uikit.h. */
@interface PKCanvasView : UIScrollView {
    id _inaDrawing;
    id _inaTool;
    id _inaDelegate;            /* assign, never retained */
    long _inaDrawingPolicy;
    int _inaAllowsFingerDrawing;
    int _inaRulerActive;
    int _inaAlwaysBounceVertical;
    int _inaAlwaysBounceHorizontal;
    id _inaCurrentPoints;       /* NSMutableArray or nil */
    double _inaCurrentWidth;
    double _inaStrokeStartTime; /* monotonic seconds, extension input */
    long _inaLiveMark;
}
- (id)initWithFrame:(CGRect)frame;
- (id)init;
/* Assigning copies the drawing snapshot (strokes are shared);
   assigning nil clears to an empty drawing. The getter never
   returns nil. No ink is rendered either way. */
- (PKDrawing *)drawing;
- (void)setDrawing:(PKDrawing *)drawing;
/* Opaque stored tool (a PKInkingTool in normal use). Its width and
   ink type/color seed strokes built by the ina_ extension below;
   nothing is drawn with it. Default: pen, black, width 1. */
- (id)tool;
- (void)setTool:(id)tool;
- (id)delegate;
- (void)setDelegate:(id)delegate;
/* Stored and reported; there is no touch pipeline for it to gate. */
- (PKCanvasViewDrawingPolicy)drawingPolicy;
- (void)setDrawingPolicy:(PKCanvasViewDrawingPolicy)policy;
- (BOOL)allowsFingerDrawing;
- (void)setAllowsFingerDrawing:(BOOL)allows;
- (BOOL)isRulerActive;          /* stored flag; no ruler exists */
- (void)setRulerActive:(BOOL)active;
- (BOOL)alwaysBounceVertical;
- (void)setAlwaysBounceVertical:(BOOL)flag;
- (BOOL)alwaysBounceHorizontal;
- (void)setAlwaysBounceHorizontal:(BOOL)flag;

/* ---- ina_ programmatic-input extension (not Apple API) ----
   The only way strokes are created by "drawing" in this runtime:
   begin, feed points, end. Points are stored verbatim (location,
   size from the current tool width, opacity/force 1, azimuth/
   altitude 0, timeOffset from a monotonic clock). Ending a stroke
   with at least one point appends it to the drawing and calls the
   delegate's canvasViewDrawingDidChange: if it implements it;
   begin/end likewise call canvasViewDidBegin/EndUsingTool:.
   ina_addStroke: appends a ready-made stroke the same way.
   ina_clearDrawing resets to an empty drawing (delegate notified
   only when something was actually removed). */
- (void)ina_beginStrokeAtPoint:(CGPoint)point;
- (void)ina_addPointToCurrentStroke:(CGPoint)point;
- (void)ina_endStroke;
- (void)ina_cancelCurrentStroke;
- (BOOL)ina_isDrawingStroke;
- (NSUInteger)ina_currentStrokePointCount;
- (void)ina_addStroke:(PKStroke *)stroke;
- (void)ina_clearDrawing;
@end

/* Host probes. The Game Center server and PencilKit rendering are
   not supported, ever, in this subset. */
int ina_gamekit_server_supported(void);   /* always 0 */
long ina_gamekit_local_authenticated(void);
long ina_gamekit_recorded_score_count(void);
int ina_pencilkit_rendering_supported(void); /* always 0 */
long ina_pencil_canvas_count(void);       /* live PKCanvasView count */

#endif
