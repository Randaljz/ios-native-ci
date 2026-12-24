/* Clean-room declarations: AVFoundation audio subset (AVAudioSession,
   AVAudioPlayer, AVAudioFormat) and Photos subset (PHPhotoLibrary,
   PHAsset, PHFetchResult, PHFetchOptions). Public API surface only,
   written by us; no Apple headers. Implementation: src/avphotos.c.
 *
 * Honest limits of this subset (see src/avphotos.c for details):
 * - There is NO audio output device and NO microphone. AVAudioPlayer
 *   parses WAV (RIFF/RF64, PCM and IEEE-float) for real and runs a
 *   real playback clock/state machine (play/pause/stop/seek/rate/
 *   loops, finish delegate), but nothing is audible:
 *   ina_av_audio_output_available() returns 0, metering reads the
 *   -160 dB silence floor, and AVAudioSession reports 0 output/input
 *   channels. MP3/AAC/ALAC and other compressed formats are NOT
 *   decoded; init fails with AVErrorFileFormatNotRecognized.
 * - There is NO system photo library and NO permission prompt. The
 *   library is backed by one local directory named by the
 *   INA_PHOTOS_DIR environment variable (top level only). When it is
 *   unset or unreadable, authorization is notDetermined/denied and
 *   every fetch returns an empty result. No thumbnails or image data
 *   are delivered (no PHImageManager), no changes are observed, and
 *   creation/modification dates are nil (the runtime has no NSDate
 *   yet); use the ina_ extensions on PHAsset for path/size/epoch. */
#ifndef INA_AVPHOTOS_H
#define INA_AVPHOTOS_H
#import "ina_foundation.h"

@class NSDate;
@class AVAudioPlayer;

/* ================= AVFoundation: errors and keys ================= */
extern NSString *AVErrorDomain; /* @"AVFoundationErrorDomain" */
enum {
    AVErrorUnknown = -11800,
    AVErrorOutOfMemory = -11801,
    AVErrorSessionNotRunning = -11802,
    AVErrorFileFormatNotRecognized = -11810,
    AVErrorFileFailedToParse = -11811,
    AVErrorOperationNotSupportedForAsset = -11827
};

/* AVAudioPlayer -settings dictionary keys (values are NSNumber). */
extern NSString *AVFormatIDKey;
extern NSString *AVSampleRateKey;
extern NSString *AVNumberOfChannelsKey;
extern NSString *AVLinearPCMBitDepthKey;
extern NSString *AVLinearPCMIsFloatKey;
extern NSString *AVLinearPCMIsBigEndianKey;
extern NSString *AVLinearPCMIsNonInterleavedKey;
#define kAudioFormatLinearPCM 0x6c70636du /* 'lpcm' */

/* ================= AVAudioSession ================= */
typedef NSString *AVAudioSessionCategory;
extern AVAudioSessionCategory AVAudioSessionCategoryAmbient;
extern AVAudioSessionCategory AVAudioSessionCategorySoloAmbient;
extern AVAudioSessionCategory AVAudioSessionCategoryPlayback;
extern AVAudioSessionCategory AVAudioSessionCategoryRecord;
extern AVAudioSessionCategory AVAudioSessionCategoryPlayAndRecord;
extern AVAudioSessionCategory AVAudioSessionCategoryMultiRoute;

typedef NSString *AVAudioSessionMode;
extern AVAudioSessionMode AVAudioSessionModeDefault;
extern AVAudioSessionMode AVAudioSessionModeVoiceChat;
extern AVAudioSessionMode AVAudioSessionModeVideoChat;
extern AVAudioSessionMode AVAudioSessionModeGameChat;
extern AVAudioSessionMode AVAudioSessionModeVideoRecording;
extern AVAudioSessionMode AVAudioSessionModeMeasurement;
extern AVAudioSessionMode AVAudioSessionModeMoviePlayback;
extern AVAudioSessionMode AVAudioSessionModeSpokenAudio;

typedef NSUInteger AVAudioSessionCategoryOptions;
enum {
    AVAudioSessionCategoryOptionMixWithOthers = 1u << 0,
    AVAudioSessionCategoryOptionDuckOthers = 1u << 1,
    AVAudioSessionCategoryOptionAllowBluetooth = 1u << 2,
    AVAudioSessionCategoryOptionDefaultToSpeaker = 1u << 3,
    AVAudioSessionCategoryOptionInterruptSpokenAudioAndMixWithOthers = 0x11u,
    AVAudioSessionCategoryOptionAllowBluetoothA2DP = 1u << 5,
    AVAudioSessionCategoryOptionAllowAirPlay = 1u << 6
};
typedef NSUInteger AVAudioSessionSetActiveOptions;
enum {
    AVAudioSessionSetActiveOptionNotifyOthersOnDeactivation = 1u << 0
};
typedef NSInteger AVAudioSessionPortOverride;
enum {
    AVAudioSessionPortOverrideNone = 0,
    AVAudioSessionPortOverrideSpeaker = 1
};
typedef NSInteger AVAudioSessionRecordPermission;
enum {
    AVAudioSessionRecordPermissionUndetermined = 0,
    AVAudioSessionRecordPermissionDenied = 1,
    AVAudioSessionRecordPermissionGranted = 2
};
typedef NSInteger AVAudioSessionInterruptionType;
enum {
    AVAudioSessionInterruptionTypeEnded = 0,
    AVAudioSessionInterruptionTypeBegan = 1
};
typedef NSUInteger AVAudioSessionInterruptionOptions;
enum {
    AVAudioSessionInterruptionOptionShouldResume = 1u << 0
};
/* Exported for source compatibility; never posted in this subset. */
extern NSString *AVAudioSessionInterruptionNotification;
extern NSString *AVAudioSessionRouteChangeNotification;
extern NSString *AVAudioSessionMediaServicesWereResetNotification;
extern NSString *AVAudioSessionSilenceSecondaryAudioHintNotification;
extern NSString *AVAudioSessionInterruptionTypeKey;
extern NSString *AVAudioSessionInterruptionOptionKey;
extern NSString *AVAudioSessionRouteChangeReasonKey;
extern NSString *AVAudioSessionRouteChangePreviousRouteKey;

@interface AVAudioSession : NSObject
+ (id)sharedInstance;
- (AVAudioSessionCategory)category;
- (AVAudioSessionMode)mode;
- (AVAudioSessionCategoryOptions)categoryOptions;
/* Category/mode are validated against the constants above and stored;
   they do not route audio anywhere (there is no output device) and do
   not gate AVAudioPlayer. Unknown values fail with AVErrorDomain. */
- (BOOL)setCategory:(AVAudioSessionCategory)category error:(NSError **)error;
- (BOOL)setCategory:(AVAudioSessionCategory)category
        withOptions:(AVAudioSessionCategoryOptions)options
              error:(NSError **)error;
- (BOOL)setCategory:(AVAudioSessionCategory)category
               mode:(AVAudioSessionMode)mode
            options:(AVAudioSessionCategoryOptions)options
              error:(NSError **)error;
- (BOOL)setMode:(AVAudioSessionMode)mode error:(NSError **)error;
/* Activation is stored state only; it succeeds and changes nothing
   audible. -isActive is our extension (the real API has no getter). */
- (BOOL)setActive:(BOOL)active error:(NSError **)error;
- (BOOL)setActive:(BOOL)active
      withOptions:(AVAudioSessionSetActiveOptions)options
            error:(NSError **)error;
- (BOOL)isActive;
- (BOOL)isOtherAudioPlaying;             /* always NO */
- (BOOL)secondaryAudioShouldBeSilencedHint; /* always NO */
- (BOOL)isInputAvailable;                /* always NO: no microphone */
- (NSInteger)inputNumberOfChannels;      /* always 0 */
- (NSInteger)outputNumberOfChannels;     /* always 0: no speaker */
- (double)sampleRate;                    /* always 0: no hardware rate */
- (double)preferredSampleRate;
- (BOOL)setPreferredSampleRate:(double)sampleRate error:(NSError **)error;
- (double)preferredIOBufferDuration;
- (BOOL)setPreferredIOBufferDuration:(double)duration error:(NSError **)error;
- (double)outputVolume;                  /* always 0 */
- (id)currentRoute;                      /* always nil */
- (BOOL)overrideOutputAudioPort:(AVAudioSessionPortOverride)portOverride
                          error:(NSError **)error; /* always NO */
- (AVAudioSessionRecordPermission)recordPermission; /* always Denied */
/* Handler is called synchronously with NO (no microphone/permission UI). */
- (void)requestRecordPermission:(void (^)(BOOL granted))response;
@end

/* ================= AVAudioFormat ================= */
typedef NSInteger AVAudioCommonFormat;
enum {
    AVAudioCommonFormatOther = 0,
    AVAudioCommonFormatFloat32 = 1,
    AVAudioCommonFormatFloat64 = 2,
    AVAudioCommonFormatInt16 = 3,
    AVAudioCommonFormatInt32 = 4
};

@interface AVAudioFormat : NSObject
- (id)initWithCommonFormat:(AVAudioCommonFormat)format
                sampleRate:(double)sampleRate
                  channels:(NSUInteger)channels
               interleaved:(BOOL)interleaved;
- (AVAudioCommonFormat)commonFormat;
- (double)sampleRate;
- (NSUInteger)channelCount;
- (BOOL)isInterleaved;
@end

/* ================= AVAudioPlayer ================= */
@protocol AVAudioPlayerDelegate
@optional
- (void)audioPlayerDidFinishPlaying:(AVAudioPlayer *)player
                       successfully:(BOOL)flag;
- (void)audioPlayerDecodeErrorDidOccur:(AVAudioPlayer *)player
                                 error:(NSError *)error;
- (void)audioPlayerBeginInterruption:(AVAudioPlayer *)player;
- (void)audioPlayerEndInterruption:(AVAudioPlayer *)player
                       withOptions:(NSUInteger)flags;
@end

@interface AVAudioPlayer : NSObject
/* WAV only (RIFF/RF64 PCM 8/16/24/32-bit, IEEE float 32/64, WAVE_FORMAT_
   EXTENSIBLE). fileTypeHint is accepted and ignored: the bytes decide.
   The URL must be a file URL (or a plain path); http(s) fails. */
- (id)initWithContentsOfURL:(NSURL *)url error:(NSError **)error;
- (id)initWithContentsOfURL:(NSURL *)url
               fileTypeHint:(NSString *)utiString
                      error:(NSError **)error;
- (id)initWithData:(NSData *)data error:(NSError **)error;
- (id)initWithData:(NSData *)data
      fileTypeHint:(NSString *)utiString
             error:(NSError **)error;

- (BOOL)prepareToPlay;
- (BOOL)play;
- (BOOL)playAtTime:(double)time; /* deviceCurrentTime clock, see below */
- (void)pause;
- (void)stop; /* also resets currentTime to 0 and undoes prepare */
- (BOOL)isPlaying;
- (double)deviceCurrentTime; /* monotonic seconds, our clock */
- (double)duration;
- (double)currentTime;
- (void)setCurrentTime:(double)time; /* clamped to [0, duration] */
- (NSUInteger)numberOfChannels;
- (AVAudioFormat *)format;
- (NSDictionary *)settings;
- (NSURL *)url;   /* nil when created from data */
- (NSData *)data; /* nil when created from a URL */
- (id)delegate;   /* stored, not retained */
- (void)setDelegate:(id)delegate;
- (float)volume;  /* logical 0..1, stored; nothing is audible */
- (void)setVolume:(float)volume;
- (float)pan;     /* logical -1..1, stored */
- (void)setPan:(float)pan;
- (BOOL)enableRate;
- (void)setEnableRate:(BOOL)enableRate;
- (float)rate;    /* effective only when enableRate, clamped 0.5..2 */
- (void)setRate:(float)rate;
- (NSInteger)numberOfLoops; /* 0 = once, n = n repeats, -1 = forever */
- (void)setNumberOfLoops:(NSInteger)numberOfLoops;
- (BOOL)isMeteringEnabled;
- (void)setMeteringEnabled:(BOOL)enabled;
- (void)updateMeters; /* no-op: no output signal to meter */
- (float)averagePowerForChannel:(NSUInteger)channelNumber; /* -160 */
- (float)peakPowerForChannel:(NSUInteger)channelNumber;    /* -160 */
- (id)channelAssignments; /* always nil */
@end

/* Host probe: 1 when an audio output device backs playback, else 0.
   Currently always 0: the playback clock runs, nothing is heard. */
int ina_av_audio_output_available(void);

/* ================= Photos ================= */
extern NSString *PHPhotosErrorDomain;

typedef NSInteger PHAuthorizationStatus;
enum {
    PHAuthorizationStatusNotDetermined = 0,
    PHAuthorizationStatusRestricted = 1,
    PHAuthorizationStatusDenied = 2,
    PHAuthorizationStatusAuthorized = 3,
    PHAuthorizationStatusLimited = 4
};
typedef NSInteger PHAccessLevel;
enum {
    PHAccessLevelAddOnly = 1,
    PHAccessLevelReadWrite = 2
};
typedef NSInteger PHAssetMediaType;
enum {
    PHAssetMediaTypeUnknown = 0,
    PHAssetMediaTypeImage = 1,
    PHAssetMediaTypeVideo = 2,
    PHAssetMediaTypeAudio = 3
};
typedef NSUInteger PHAssetMediaSubtype;
enum {
    PHAssetMediaSubtypeNone = 0,
    PHAssetMediaSubtypePhotoPanorama = 1u << 0,
    PHAssetMediaSubtypePhotoHDR = 1u << 1,
    PHAssetMediaSubtypePhotoScreenshot = 1u << 2,
    PHAssetMediaSubtypePhotoLive = 1u << 3,
    PHAssetMediaSubtypePhotoDepthEffect = 1u << 4,
    PHAssetMediaSubtypeVideoStreamed = 1u << 16,
    PHAssetMediaSubtypeVideoHighFrameRate = 1u << 17,
    PHAssetMediaSubtypeVideoTimelapse = 1u << 18
};
typedef NSInteger PHAssetPlaybackStyle;
enum {
    PHAssetPlaybackStyleUnsupported = 0,
    PHAssetPlaybackStyleImage = 1,
    PHAssetPlaybackStyleImageAnimated = 2,
    PHAssetPlaybackStyleLivePhoto = 3,
    PHAssetPlaybackStyleVideo = 4,
    PHAssetPlaybackStyleVideoLooping = 5
};
typedef NSUInteger PHAssetSourceType;
enum {
    PHAssetSourceTypeNone = 0,
    PHAssetSourceTypeUserLibrary = 1u << 0,
    PHAssetSourceTypeCloudShared = 1u << 1,
    PHAssetSourceTypeiTunesSynced = 1u << 2
};

@class PHFetchResult;
@class PHFetchOptions;
@class PHAsset;

@interface PHPhotoLibrary : NSObject
+ (id)sharedPhotoLibrary;
/* Status is derived from INA_PHOTOS_DIR: set+readable => Authorized,
   unset => NotDetermined, set but unreadable => Denied. AddOnly also
   requires the directory to be writable. */
+ (PHAuthorizationStatus)authorizationStatus;
+ (PHAuthorizationStatus)authorizationStatusForAccessLevel:(PHAccessLevel)level;
/* No permission prompt exists: the handler is called synchronously
   with Authorized when INA_PHOTOS_DIR is usable, else Denied. */
+ (void)requestAuthorization:(void (^)(PHAuthorizationStatus status))handler;
+ (void)requestAuthorizationForAccessLevel:(PHAccessLevel)level
                                   handler:(void (^)(PHAuthorizationStatus status))handler;
/* Change observation is accepted and ignored: observers are never
   called (the directory is rescanned on every fetch instead). */
- (void)registerChangeObserver:(id)observer;
- (void)unregisterChangeObserver:(id)observer;
/* Writing to the library is not implemented: the change block is not
   run and the handler is called synchronously with NO + an error. */
- (void)performChanges:(void (^)(void))changeBlock
     completionHandler:(void (^)(BOOL success, NSError *error))completionHandler;
@end

@interface PHFetchOptions : NSObject
- (NSUInteger)fetchLimit; /* 0 = no limit; honored by fetch */
- (void)setFetchLimit:(NSUInteger)fetchLimit;
- (BOOL)includeHiddenAssets; /* stored; no hidden assets exist here */
- (void)setIncludeHiddenAssets:(BOOL)include;
- (BOOL)includeAllBurstAssets; /* stored; no burst assets exist here */
- (void)setIncludeAllBurstAssets:(BOOL)include;
- (NSArray *)sortDescriptors; /* stored and IGNORED: fetch is name-sorted */
- (void)setSortDescriptors:(NSArray *)sortDescriptors;
- (id)predicate; /* stored and IGNORED */
- (void)setPredicate:(id)predicate;
@end

@interface PHFetchResult : NSObject
- (NSUInteger)count;
- (id)objectAtIndex:(NSUInteger)index; /* nil when out of range */
- (id)firstObject;
- (id)lastObject;
- (BOOL)containsObject:(id)object;
- (NSUInteger)indexOfObject:(id)object; /* NSNotFound when absent */
- (NSUInteger)countOfAssetsWithMediaType:(PHAssetMediaType)mediaType;
- (void)enumerateObjectsUsingBlock:(void (^)(id obj, NSUInteger idx,
                                             BOOL *stop))block;
@end
#define NSNotFound ((NSInteger)0x7fffffffffffffffLL)

@interface PHAsset : NSObject
/* Fetch rescans INA_PHOTOS_DIR (top level only) on every call and
   returns assets sorted by file name. Unauthorized/unconfigured
   library => empty result. Recognized by extension: jpg/jpeg/png/
   gif/heic/heif/webp/bmp/tif/tiff (image), mp4/mov/m4v (video),
   mp3/m4a/wav/aac (audio). */
+ (PHFetchResult *)fetchAssetsWithOptions:(PHFetchOptions *)options;
+ (PHFetchResult *)fetchAssetsWithMediaType:(PHAssetMediaType)mediaType
                                    options:(PHFetchOptions *)options;
/* localIdentifier is the file name inside INA_PHOTOS_DIR (not a UUID). */
+ (PHFetchResult *)fetchAssetsWithLocalIdentifiers:(NSArray *)identifiers
                                           options:(PHFetchOptions *)options;
/* Our extension: build an asset from one local file. Any regular file
   is accepted; mediaType comes from the extension (Unknown otherwise)
   and pixel size is parsed from PNG/JPEG/GIF/BMP headers when present.
   Returns nil when the file does not exist or is not a regular file. */
+ (PHAsset *)ina_assetWithContentsOfFile:(NSString *)path;

- (NSString *)localIdentifier;
- (PHAssetMediaType)mediaType;
- (PHAssetMediaSubtype)mediaSubtypes; /* always None in this subset */
- (PHAssetPlaybackStyle)playbackStyle;
- (PHAssetSourceType)sourceType;
- (NSUInteger)pixelWidth;  /* 0 when not parsed (heic/webp/video/...) */
- (NSUInteger)pixelHeight;
- (double)duration; /* real for WAV audio, else 0 (unknown) */
- (NSDate *)creationDate;     /* always nil: no NSDate in runtime yet */
- (NSDate *)modificationDate; /* always nil */
- (id)location;               /* always nil */
- (BOOL)isFavorite;           /* always NO */
- (BOOL)isHidden;             /* always NO */
- (NSString *)burstIdentifier; /* always nil */
- (BOOL)representsBurst;      /* always NO */
/* Our extensions for the local-file backing store. */
- (NSString *)ina_filePath;
- (unsigned long long)ina_fileSize;
- (double)ina_creationTime;     /* seconds since 1970, file mtime */
- (double)ina_modificationTime; /* seconds since 1970, file mtime */
@end

/* Host probes: the configured library directory (NULL when
   INA_PHOTOS_DIR is unset) and the current authorization status. */
const char *ina_photos_library_path(void);
long ina_photos_authorization_status(void);

#endif
