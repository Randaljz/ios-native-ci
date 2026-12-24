/* Clean-room AVFoundation audio + Photos subsets: AVAudioSession,
   AVAudioPlayer, AVAudioFormat, PHPhotoLibrary, PHAsset,
   PHFetchResult, PHFetchOptions. Written from the public API surface;
   behaviour is ours. No Apple code, headers, or binaries.
 *
 * Audio honesty: there is no speaker and no microphone behind this
 * file. AVAudioPlayer really parses WAV (RIFF/RF64, PCM and IEEE
 * float, WAVE_FORMAT_EXTENSIBLE) and runs a real playback clock:
 * play/pause/stop/seek/rate/loops advance currentTime by monotonic
 * time and the finish delegate fires at the true end. But nothing is
 * audible (ina_av_audio_output_available() == 0), metering reads the
 * -160 dB silence floor, and AVAudioSession reports 0 channels, a 0
 * hardware sample rate, no input, and record permission denied.
 * Compressed formats (MP3/AAC/ALAC/...) are not decoded and fail
 * init with AVErrorFileFormatNotRecognized. Session category/mode/
 * activation are validated, stored state only; they do not gate the
 * player. The finish delegate is called from a small watcher thread,
 * not the main thread.
 *
 * Photos honesty: there is no system photo library and no permission
 * prompt. The library is one local directory named by INA_PHOTOS_DIR,
 * rescanned (top level only, name-sorted) on every fetch. Unset =>
 * authorizationStatus notDetermined and empty fetches; set but
 * unreadable => denied; set and readable => authorized (AddOnly also
 * needs writable). requestAuthorization answers synchronously.
 * PHAsset localIdentifier is the file name, pixel size is parsed from
 * PNG/JPEG/GIF/BMP headers (0 when unknown), duration is real only
 * for WAV audio, and creation/modification dates are nil because the
 * runtime has no NSDate yet (ina_ extensions expose path/size/epoch).
 * No PHImageManager/thumbnails, no change observation, no writes. */
#define _GNU_SOURCE
#include "ina_internal.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

extern InaHostClassDef ina_def_NSString, ina_def_NSData, ina_def_NSURL,
    ina_def_NSArray;
extern InaHostClassDef ina_def_AVAudioSession, ina_def_AVAudioPlayer,
    ina_def_AVAudioFormat, ina_def_PHPhotoLibrary, ina_def_PHAsset,
    ina_def_PHFetchResult, ina_def_PHFetchOptions;

/* ---------------- retain/release (header-magic aware) ----------------
   Same pattern as src/network.c: objects from ina_alloc_object carry
   {refcount, magic} in front of isa; guest constant strings and our
   static constants do not and are immortal here. Strings we store are
   copied into heap NSStrings so releasing them is always safe. */
#define INA_OBJ_MAGIC 0x696e614f626a21L
struct InaConstString {
    void *isa; long flags; const char *utf8; long len; long cap;
};
#define CONST_STR(var, text)                                            \
    static struct InaConstString const_##var = {                        \
        &ina_def_NSString.cls, 1, text, (long)sizeof(text) - 1, 0 };    \
    void *var = &const_##var
CONST_STR(AVErrorDomain, "AVFoundationErrorDomain");
CONST_STR(AVFormatIDKey, "AVFormatIDKey");
CONST_STR(AVSampleRateKey, "AVSampleRateKey");
CONST_STR(AVNumberOfChannelsKey, "AVNumberOfChannelsKey");
CONST_STR(AVLinearPCMBitDepthKey, "AVLinearPCMBitDepthKey");
CONST_STR(AVLinearPCMIsFloatKey, "AVLinearPCMIsFloatKey");
CONST_STR(AVLinearPCMIsBigEndianKey, "AVLinearPCMIsBigEndianKey");
CONST_STR(AVLinearPCMIsNonInterleavedKey, "AVLinearPCMIsNonInterleavedKey");
CONST_STR(AVAudioSessionCategoryAmbient, "AVAudioSessionCategoryAmbient");
CONST_STR(AVAudioSessionCategorySoloAmbient,
          "AVAudioSessionCategorySoloAmbient");
CONST_STR(AVAudioSessionCategoryPlayback, "AVAudioSessionCategoryPlayback");
CONST_STR(AVAudioSessionCategoryRecord, "AVAudioSessionCategoryRecord");
CONST_STR(AVAudioSessionCategoryPlayAndRecord,
          "AVAudioSessionCategoryPlayAndRecord");
CONST_STR(AVAudioSessionCategoryMultiRoute,
          "AVAudioSessionCategoryMultiRoute");
CONST_STR(AVAudioSessionModeDefault, "AVAudioSessionModeDefault");
CONST_STR(AVAudioSessionModeVoiceChat, "AVAudioSessionModeVoiceChat");
CONST_STR(AVAudioSessionModeVideoChat, "AVAudioSessionModeVideoChat");
CONST_STR(AVAudioSessionModeGameChat, "AVAudioSessionModeGameChat");
CONST_STR(AVAudioSessionModeVideoRecording,
          "AVAudioSessionModeVideoRecording");
CONST_STR(AVAudioSessionModeMeasurement, "AVAudioSessionModeMeasurement");
CONST_STR(AVAudioSessionModeMoviePlayback,
          "AVAudioSessionModeMoviePlayback");
CONST_STR(AVAudioSessionModeSpokenAudio, "AVAudioSessionModeSpokenAudio");
CONST_STR(AVAudioSessionInterruptionNotification,
          "AVAudioSessionInterruptionNotification");
CONST_STR(AVAudioSessionRouteChangeNotification,
          "AVAudioSessionRouteChangeNotification");
CONST_STR(AVAudioSessionMediaServicesWereResetNotification,
          "AVAudioSessionMediaServicesWereResetNotification");
CONST_STR(AVAudioSessionSilenceSecondaryAudioHintNotification,
          "AVAudioSessionSilenceSecondaryAudioHintNotification");
CONST_STR(AVAudioSessionInterruptionTypeKey,
          "AVAudioSessionInterruptionTypeKey");
CONST_STR(AVAudioSessionInterruptionOptionKey,
          "AVAudioSessionInterruptionOptionKey");
CONST_STR(AVAudioSessionRouteChangeReasonKey,
          "AVAudioSessionRouteChangeReasonKey");
CONST_STR(AVAudioSessionRouteChangePreviousRouteKey,
          "AVAudioSessionRouteChangePreviousRouteKey");
CONST_STR(PHPhotosErrorDomain, "PHPhotosErrorDomain");

static int obj_has_header(void *obj) {
    if (!obj) return 0;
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

/* ---------------- small helpers ---------------- */
static void *msg0(void *obj, const char *sel) {
    if (!obj) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    return imp ? imp(obj, (void *)sel) : NULL;
}
static unsigned long imp_ulong(void *obj, const char *sel) {
    if (!obj) return 0;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    if (!imp) return 0;
    unsigned long (*fn)(void *, void *) = (void *)imp;
    return fn(obj, (void *)sel);
}
static void *new_str(const char *utf8) {
    return ina_nsstring_new(utf8 ? utf8 : "", -1);
}
static int is_string_obj(void *obj) {
    return obj && ina_is_kind_of(obj, &ina_def_NSString.cls);
}
static double monotonic_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}
/* NSError with a localized description. The userInfo key is a heap
   string, not the NSLocalizedDescriptionKey global, so this file has
   no link dependency on src/network.c (which defines that symbol). */
static void *make_error(void *domain, long code, const char *description) {
    void *keys[1] = { new_str("NSLocalizedDescriptionKey") };
    void *vals[1] = { new_str(description ? description : "error") };
    void *info = ina_nsdictionary_new(keys, vals, 1);
    release_obj(keys[0]);
    release_obj(vals[0]);
    InaClass *cls = ina_class_named("NSError");
    if (!cls) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(cls->isa,
                                        "errorWithDomain:code:userInfo:");
    if (!imp) return NULL;
    void *error = ((void *(*)(void *, void *, void *, long, void *))imp)(
        cls, (void *)"errorWithDomain:code:userInfo:", domain, code, info);
    release_obj(info);
    return error;
}
static void set_error(void **error_out, void *domain, long code,
                      const char *description) {
    if (error_out) *error_out = make_error(domain, code, description);
}
/* Blocks are invoked synchronously in this subset, so no block copy
   is needed; layout matches src/network.c / src/dispatch.c. */
struct InaBlock {
    void *isa;
    int flags;
    int reserved;
    void (*invoke)(void *, ...);
    void *descriptor;
};

/* ================= AVAudioSession =================
   One process-wide state; instances are tokens for it. */
static struct {
    pthread_mutex_t mutex;
    char category[64];
    char mode[64];
    unsigned long options;
    int active;
    double preferred_sample_rate;
    double preferred_io_buffer_duration;
} session_state = { PTHREAD_MUTEX_INITIALIZER,
                    "AVAudioSessionCategorySoloAmbient",
                    "AVAudioSessionModeDefault", 0, 0, 44100.0, 0.0 };

static const char *const known_categories[] = {
    "AVAudioSessionCategoryAmbient", "AVAudioSessionCategorySoloAmbient",
    "AVAudioSessionCategoryPlayback", "AVAudioSessionCategoryRecord",
    "AVAudioSessionCategoryPlayAndRecord",
    "AVAudioSessionCategoryMultiRoute", NULL
};
static const char *const known_modes[] = {
    "AVAudioSessionModeDefault", "AVAudioSessionModeVoiceChat",
    "AVAudioSessionModeVideoChat", "AVAudioSessionModeGameChat",
    "AVAudioSessionModeVideoRecording", "AVAudioSessionModeMeasurement",
    "AVAudioSessionModeMoviePlayback", "AVAudioSessionModeSpokenAudio",
    NULL
};
static int string_in_list(void *str, const char *const *list) {
    if (!is_string_obj(str)) return 0;
    const char *utf8 = ina_nsstring_utf8(str);
    for (int i = 0; list[i]; i++)
        if (!strcmp(utf8, list[i])) return 1;
    return 0;
}
static void *session_singleton;
static pthread_mutex_t session_singleton_mutex = PTHREAD_MUTEX_INITIALIZER;
static void *sess_class_shared(InaClass *cls, void *sel) {
    (void)sel;
    pthread_mutex_lock(&session_singleton_mutex);
    if (!session_singleton) {
        session_singleton = ina_alloc_object(cls);
        /* Immortal singleton: a guest release must not free it. */
        if (session_singleton)
            ina_set_refcount(session_singleton, 1000000);
    }
    void *result = session_singleton;
    pthread_mutex_unlock(&session_singleton_mutex);
    return result;
}
static void *sess_init(void *self, void *sel) { (void)sel; return self; }
static void *sess_category(void *self, void *sel) {
    (void)self; (void)sel;
    pthread_mutex_lock(&session_state.mutex);
    void *result = new_str(session_state.category);
    pthread_mutex_unlock(&session_state.mutex);
    return result;
}
static void *sess_mode(void *self, void *sel) {
    (void)self; (void)sel;
    pthread_mutex_lock(&session_state.mutex);
    void *result = new_str(session_state.mode);
    pthread_mutex_unlock(&session_state.mutex);
    return result;
}
static unsigned long sess_category_options(void *self, void *sel) {
    (void)self; (void)sel;
    pthread_mutex_lock(&session_state.mutex);
    unsigned long result = session_state.options;
    pthread_mutex_unlock(&session_state.mutex);
    return result;
}
static int sess_set_category_mode_options(void *category, void *mode,
                                          unsigned long options,
                                          void **error) {
    if (!string_in_list(category, known_categories)) {
        set_error(error, AVErrorDomain, -11800,
                  "The audio session category is not recognized.");
        return 0;
    }
    if (mode && !string_in_list(mode, known_modes)) {
        set_error(error, AVErrorDomain, -11800,
                  "The audio session mode is not recognized.");
        return 0;
    }
    pthread_mutex_lock(&session_state.mutex);
    snprintf(session_state.category, sizeof(session_state.category),
             "%s", ina_nsstring_utf8(category));
    if (mode)
        snprintf(session_state.mode, sizeof(session_state.mode),
                 "%s", ina_nsstring_utf8(mode));
    session_state.options = options;
    pthread_mutex_unlock(&session_state.mutex);
    if (error) *error = NULL;
    return 1;
}
static int sess_set_category(void *self, void *sel, void *category,
                             void **error) {
    (void)self; (void)sel;
    return sess_set_category_mode_options(category, NULL, 0, error);
}
static int sess_set_category_options(void *self, void *sel, void *category,
                                     unsigned long options, void **error) {
    (void)self; (void)sel;
    return sess_set_category_mode_options(category, NULL, options, error);
}
static int sess_set_category_mode(void *self, void *sel, void *category,
                                  void *mode, unsigned long options,
                                  void **error) {
    (void)self; (void)sel;
    return sess_set_category_mode_options(category, mode, options, error);
}
static int sess_set_mode(void *self, void *sel, void *mode, void **error) {
    (void)self; (void)sel;
    if (!string_in_list(mode, known_modes)) {
        set_error(error, AVErrorDomain, -11800,
                  "The audio session mode is not recognized.");
        return 0;
    }
    pthread_mutex_lock(&session_state.mutex);
    snprintf(session_state.mode, sizeof(session_state.mode),
             "%s", ina_nsstring_utf8(mode));
    pthread_mutex_unlock(&session_state.mutex);
    if (error) *error = NULL;
    return 1;
}
static int sess_set_active_options(void *self, void *sel, int active,
                                   unsigned long options, void **error) {
    (void)self; (void)sel; (void)options;
    pthread_mutex_lock(&session_state.mutex);
    session_state.active = !!active;
    pthread_mutex_unlock(&session_state.mutex);
    if (error) *error = NULL;
    return 1;
}
static int sess_set_active(void *self, void *sel, int active, void **error) {
    return sess_set_active_options(self, sel, active, 0, error);
}
static int sess_is_active(void *self, void *sel) {
    (void)self; (void)sel;
    pthread_mutex_lock(&session_state.mutex);
    int result = session_state.active;
    pthread_mutex_unlock(&session_state.mutex);
    return result;
}
static int sess_always_no(void *self, void *sel) {
    (void)self; (void)sel; return 0;
}
static long sess_always_zero_long(void *self, void *sel) {
    (void)self; (void)sel; return 0;
}
static double sess_always_zero_double(void *self, void *sel) {
    (void)self; (void)sel; return 0.0;
}
static void *sess_always_nil(void *self, void *sel) {
    (void)self; (void)sel; return NULL;
}
static double sess_preferred_sample_rate(void *self, void *sel) {
    (void)self; (void)sel;
    pthread_mutex_lock(&session_state.mutex);
    double result = session_state.preferred_sample_rate;
    pthread_mutex_unlock(&session_state.mutex);
    return result;
}
static int sess_set_preferred_sample_rate(void *self, void *sel, double rate,
                                          void **error) {
    (void)self; (void)sel;
    if (!(rate > 0.0) || rate > 768000.0) {
        set_error(error, AVErrorDomain, -11800,
                  "The preferred sample rate is out of range.");
        return 0;
    }
    pthread_mutex_lock(&session_state.mutex);
    session_state.preferred_sample_rate = rate;
    pthread_mutex_unlock(&session_state.mutex);
    if (error) *error = NULL;
    return 1;
}
static double sess_preferred_io_duration(void *self, void *sel) {
    (void)self; (void)sel;
    pthread_mutex_lock(&session_state.mutex);
    double result = session_state.preferred_io_buffer_duration;
    pthread_mutex_unlock(&session_state.mutex);
    return result;
}
static int sess_set_preferred_io_duration(void *self, void *sel,
                                          double duration, void **error) {
    (void)self; (void)sel;
    if (!(duration >= 0.0) || duration > 10.0) {
        set_error(error, AVErrorDomain, -11800,
                  "The preferred IO buffer duration is out of range.");
        return 0;
    }
    pthread_mutex_lock(&session_state.mutex);
    session_state.preferred_io_buffer_duration = duration;
    pthread_mutex_unlock(&session_state.mutex);
    if (error) *error = NULL;
    return 1;
}
static int sess_override_port(void *self, void *sel, long port,
                              void **error) {
    (void)self; (void)sel; (void)port;
    set_error(error, AVErrorDomain, -11827,
              "There is no audio output port to override.");
    return 0;
}
static long sess_record_permission(void *self, void *sel) {
    (void)self; (void)sel;
    return 1; /* Denied: no microphone in this runtime */
}
static void sess_request_record_permission(void *self, void *sel,
                                           void *block) {
    (void)self; (void)sel;
    if (block) {
        struct InaBlock *b = block;
        ((void (*)(void *, int))b->invoke)(b, 0);
    }
}
int ina_av_audio_output_available(void) { return 0; }

/* ================= AVAudioFormat ================= */
typedef struct {
    void *isa;
    long common_format;
    double sample_rate;
    unsigned long channels;
    int interleaved;
} InaAudioFormat;
static void *format_init(void *self, void *sel, long format, double rate,
                         unsigned long channels, int interleaved) {
    (void)sel;
    InaAudioFormat *f = self;
    f->common_format = format;
    f->sample_rate = rate;
    f->channels = channels;
    f->interleaved = !!interleaved;
    return self;
}
static long format_common(void *self, void *sel) {
    (void)sel; return ((InaAudioFormat *)self)->common_format;
}
static double format_rate(void *self, void *sel) {
    (void)sel; return ((InaAudioFormat *)self)->sample_rate;
}
static unsigned long format_channels(void *self, void *sel) {
    (void)sel; return ((InaAudioFormat *)self)->channels;
}
static int format_interleaved(void *self, void *sel) {
    (void)sel; return ((InaAudioFormat *)self)->interleaved;
}

/* ================= WAV parsing ================= */
typedef struct {
    int format_tag; /* 1 = PCM, 3 = IEEE float */
    int channels;
    long sample_rate;
    int bits_per_sample;
    int block_align;
    unsigned long long frames;
    double duration;
} InaWavInfo;

struct InaReader {
    const unsigned char *mem;      /* memory source, or NULL */
    unsigned long long length;     /* total bytes available */
    FILE *file;                    /* file source, or NULL */
    int big_endian;                /* RIFX */
};
static int reader_read(struct InaReader *r, unsigned long long offset,
                       void *buf, size_t len) {
    if (offset > r->length || len > r->length - offset) return 0;
    if (r->mem) {
        memcpy(buf, r->mem + offset, len);
        return 1;
    }
    if (fseeko(r->file, (off_t)offset, SEEK_SET) != 0) return 0;
    return fread(buf, 1, len, r->file) == len;
}
static unsigned rd_u16(struct InaReader *r, const unsigned char *p) {
    return r->big_endian ? ((unsigned)p[0] << 8) | p[1]
                         : ((unsigned)p[1] << 8) | p[0];
}
static unsigned long rd_u32(struct InaReader *r, const unsigned char *p) {
    if (r->big_endian)
        return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) |
               ((unsigned long)p[2] << 8) | p[3];
    return ((unsigned long)p[3] << 24) | ((unsigned long)p[2] << 16) |
           ((unsigned long)p[1] << 8) | p[0];
}
static unsigned long long rd_u64(struct InaReader *r,
                                 const unsigned char *p) {
    unsigned long long v = 0;
    if (r->big_endian) {
        for (int i = 0; i < 8; i++) v = (v << 8) | p[i];
    } else {
        for (int i = 7; i >= 0; i--) v = (v << 8) | p[i];
    }
    return v;
}
/* Returns 0 on success, else an AVError code; description is filled. */
static long parse_wav(struct InaReader *r, InaWavInfo *out,
                      char *description, size_t description_size) {
    unsigned char head[12];
    if (!reader_read(r, 0, head, sizeof(head)) ||
        memcmp(head + 8, "WAVE", 4) != 0 ||
        (memcmp(head, "RIFF", 4) != 0 && memcmp(head, "RIFX", 4) != 0 &&
         memcmp(head, "RF64", 4) != 0)) {
        snprintf(description, description_size,
                 "The file format is not recognized (only WAV is "
                 "supported in this subset).");
        return -11810;
    }
    r->big_endian = memcmp(head, "RIFX", 4) == 0;
    int is_rf64 = memcmp(head, "RF64", 4) == 0;
    unsigned long long ds64_data_size = ULLONG_MAX;
    int have_fmt = 0, have_data = 0;
    unsigned long long data_bytes = 0;
    memset(out, 0, sizeof(*out));

    unsigned long long offset = 12;
    while (offset + 8 <= r->length) {
        unsigned char chunk_head[8];
        if (!reader_read(r, offset, chunk_head, sizeof(chunk_head)))
            break;
        unsigned long chunk_size = rd_u32(r, chunk_head + 4);
        unsigned long long chunk_data = offset + 8;
        unsigned long long chunk_bytes = chunk_size;
        if (is_rf64 && chunk_size == 0xffffffffUL &&
            memcmp(chunk_head, "data", 4) == 0 &&
            ds64_data_size != ULLONG_MAX)
            chunk_bytes = ds64_data_size;
        /* A truncated final chunk contributes only the bytes present. */
        unsigned long long present = chunk_data < r->length
            ? r->length - chunk_data : 0;
        if (chunk_bytes > present &&
            memcmp(chunk_head, "data", 4) != 0) {
            snprintf(description, description_size,
                     "The WAV file is truncated.");
            return -11811;
        }

        if (memcmp(chunk_head, "fmt ", 4) == 0) {
            unsigned char fmt[40];
            size_t want = chunk_bytes < sizeof(fmt)
                ? (size_t)chunk_bytes : sizeof(fmt);
            if (chunk_bytes < 16 ||
                !reader_read(r, chunk_data, fmt, want)) {
                snprintf(description, description_size,
                         "The WAV fmt chunk is malformed.");
                return -11811;
            }
            out->format_tag = (int)rd_u16(r, fmt);
            out->channels = (int)rd_u16(r, fmt + 2);
            out->sample_rate = (long)rd_u32(r, fmt + 4);
            out->block_align = (int)rd_u16(r, fmt + 12);
            out->bits_per_sample = (int)rd_u16(r, fmt + 14);
            if (out->format_tag == 0xfffe && chunk_bytes >= 40) {
                /* WAVE_FORMAT_EXTENSIBLE: real tag is in the GUID. */
                int valid_bits = (int)rd_u16(r, fmt + 18);
                out->format_tag = (int)rd_u16(r, fmt + 24);
                if (out->bits_per_sample == 0)
                    out->bits_per_sample = valid_bits;
            }
            have_fmt = 1;
        } else if (memcmp(chunk_head, "ds64", 4) == 0 && is_rf64) {
            unsigned char ds64[28];
            if (chunk_bytes >= 28 &&
                reader_read(r, chunk_data, ds64, sizeof(ds64)))
                ds64_data_size = rd_u64(r, ds64 + 8);
        } else if (memcmp(chunk_head, "data", 4) == 0) {
            data_bytes = chunk_bytes < present ? chunk_bytes : present;
            have_data = 1;
        }
        if (have_fmt && have_data) break;
        unsigned long long advance = 8 + chunk_bytes + (chunk_bytes & 1);
        if (advance == 0 || offset + advance <= offset) break;
        offset += advance;
    }
    if (!have_fmt || !have_data) {
        snprintf(description, description_size,
                 "The WAV file has no %s chunk.",
                 have_fmt ? "data" : "fmt");
        return -11811;
    }
    if (out->format_tag != 1 && out->format_tag != 3) {
        snprintf(description, description_size,
                 "WAV format tag %d is not supported (only PCM and "
                 "IEEE float).", out->format_tag);
        return -11810;
    }
    int bits_ok = out->format_tag == 1
        ? (out->bits_per_sample == 8 || out->bits_per_sample == 16 ||
           out->bits_per_sample == 24 || out->bits_per_sample == 32)
        : (out->bits_per_sample == 32 || out->bits_per_sample == 64);
    if (!bits_ok || out->channels < 1 || out->channels > 64 ||
        out->sample_rate < 1 || out->sample_rate > 768000) {
        snprintf(description, description_size,
                 "The WAV fmt chunk has unsupported values "
                 "(channels %d, sample rate %ld, bits %d).",
                 out->channels, out->sample_rate, out->bits_per_sample);
        return -11811;
    }
    int frame_bytes = out->channels * ((out->bits_per_sample + 7) / 8);
    if (out->block_align == 0) out->block_align = frame_bytes;
    if (out->block_align < frame_bytes) {
        snprintf(description, description_size,
                 "The WAV block align is smaller than one frame.");
        return -11811;
    }
    out->frames = data_bytes / (unsigned long long)out->block_align;
    out->duration = (double)out->frames / (double)out->sample_rate;
    return 0;
}
static long parse_wav_file(const char *path, InaWavInfo *out,
                           char *description, size_t description_size) {
    FILE *file = fopen(path, "rb");
    if (!file) {
        snprintf(description, description_size, "Cannot open %s: %s",
                 path, strerror(errno));
        return -11800;
    }
    struct InaReader reader = { NULL, 0, file, 0 };
    if (fseeko(file, 0, SEEK_END) == 0) {
        off_t size = ftello(file);
        if (size > 0) reader.length = (unsigned long long)size;
    }
    long result = parse_wav(&reader, out, description, description_size);
    fclose(file);
    return result;
}
static long parse_wav_memory(const void *bytes, unsigned long length,
                             InaWavInfo *out, char *description,
                             size_t description_size) {
    struct InaReader reader = { bytes, length, NULL, 0 };
    return parse_wav(&reader, out, description, description_size);
}
/* file URL (or plain path) -> malloc'ed local path, or NULL with an
   error description for non-file schemes / remote hosts. */
static char *path_from_url(void *url, char *description,
                           size_t description_size) {
    if (!url || !ina_is_kind_of(url, &ina_def_NSURL.cls)) {
        snprintf(description, description_size, "The URL is not valid.");
        return NULL;
    }
    void *absolute = msg0(url, "absoluteString");
    const char *text = is_string_obj(absolute)
        ? ina_nsstring_utf8(absolute) : "";
    const char *path = text;
    if (!strncasecmp(text, "file://", 7)) {
        path = text + 7;
        if (*path != '/') { /* host part present */
            const char *slash = strchr(path, '/');
            if (!slash ||
                !((size_t)(slash - path) == 9 &&
                  !strncasecmp(path, "localhost", 9))) {
                snprintf(description, description_size,
                         "Only local file URLs are supported.");
                return NULL;
            }
            path = slash;
        }
    } else if (strstr(text, "://")) {
        snprintf(description, description_size,
                 "Only local file URLs are supported.");
        return NULL;
    }
    char *out = malloc(strlen(path) + 1);
    if (!out) return NULL;
    size_t n = 0;
    for (size_t i = 0; path[i]; i++) {
        if (path[i] == '%' && isxdigit((unsigned char)path[i + 1]) &&
            isxdigit((unsigned char)path[i + 2])) {
            char hex[3] = { path[i + 1], path[i + 2], 0 };
            out[n++] = (char)strtol(hex, NULL, 16);
            i += 2;
        } else {
            out[n++] = path[i];
        }
    }
    out[n] = 0;
    return out;
}

/* ================= AVAudioPlayer =================
   Playback state lives in a separately refcounted struct so the
   watcher thread never dereferences a freed player object: dealloc
   cancels the state, the watcher notices and exits. The timeline is
   measured across all loops; currentTime is timeline mod duration. */
typedef struct InaPlayerState {
    pthread_mutex_t mutex;
    int refs;               /* atomic */
    void *player;           /* backpointer, NULL after dealloc */
    void *url;              /* retained or NULL */
    void *data;             /* retained or NULL */
    void *delegate;         /* not retained */
    InaWavInfo wav;
    int has_media;
    int prepared;
    int playing;
    int finished;
    int cancelled;
    int watcher_running;
    double base_timeline;   /* timeline position at start_wall */
    double start_wall;      /* monotonic; may be future (playAtTime:) */
    float volume;
    float pan;
    float rate;
    int enable_rate;
    long loops;             /* 0 once, n repeats, -1 forever */
    int metering;
} InaPlayerState;
typedef struct {
    void *isa;
    InaPlayerState *state;
} InaPlayer;

static void player_state_retain(InaPlayerState *st) {
    __atomic_add_fetch(&st->refs, 1, __ATOMIC_SEQ_CST);
}
static void player_state_release(InaPlayerState *st) {
    if (__atomic_sub_fetch(&st->refs, 1, __ATOMIC_SEQ_CST) == 0) {
        release_obj(st->url);
        release_obj(st->data);
        pthread_mutex_destroy(&st->mutex);
        free(st);
    }
}
static InaPlayerState *player_state(void *self, int create) {
    InaPlayer *player = self;
    if (!player->state && create) {
        InaPlayerState *st = calloc(1, sizeof(*st));
        if (!st) return NULL;
        pthread_mutex_init(&st->mutex, NULL);
        st->refs = 1;
        st->player = self;
        st->volume = 1.0f;
        st->rate = 1.0f;
        player->state = st;
    }
    return player->state;
}
static double player_effective_rate(InaPlayerState *st) {
    return st->enable_rate ? (double)st->rate : 1.0;
}
/* Lock held. Advances the timeline; returns 1 exactly once, on the
   call that crosses the end, so the caller can notify the delegate
   after unlocking. */
static int player_sync_locked(InaPlayerState *st, double now) {
    if (!st->playing || !st->has_media || st->wav.duration <= 0)
        return 0;
    double elapsed = now - st->start_wall;
    if (elapsed < 0) return 0; /* playAtTime: not started yet */
    double timeline = st->base_timeline +
                      elapsed * player_effective_rate(st);
    if (st->loops >= 0) {
        double total = st->wav.duration * (double)(st->loops + 1);
        if (timeline >= total) {
            st->base_timeline = total;
            st->playing = 0;
            st->finished = 1;
            return 1;
        }
    }
    st->base_timeline = timeline;
    st->start_wall = now;
    return 0;
}
static double player_position_locked(InaPlayerState *st) {
    if (!st->has_media || st->wav.duration <= 0) return 0;
    if (st->finished) return st->wav.duration;
    double position = fmod(st->base_timeline, st->wav.duration);
    return position < 0 ? 0 : position;
}
/* Called with the lock NOT held, after player_sync_locked returned 1. */
static void player_deliver_finish(InaPlayerState *st) {
    pthread_mutex_lock(&st->mutex);
    void *delegate = st->delegate;
    void *player = st->player;
    if (player) retain_obj(player);
    pthread_mutex_unlock(&st->mutex);
    if (delegate && player) {
        InaIMP imp = (InaIMP)ina_lookup_imp(
            *(void **)delegate, "audioPlayerDidFinishPlaying:successfully:");
        if (imp) {
            void (*fn)(void *, void *, void *, int) = (void *)imp;
            fn(delegate,
               (void *)"audioPlayerDidFinishPlaying:successfully:",
               player, 1);
        }
    }
    if (player) release_obj(player);
}
static void *player_watcher(void *arg) {
    InaPlayerState *st = arg;
    for (;;) {
        pthread_mutex_lock(&st->mutex);
        if (st->cancelled || !st->playing) {
            st->watcher_running = 0;
            pthread_mutex_unlock(&st->mutex);
            break;
        }
        int finished_now = player_sync_locked(st, monotonic_now());
        int still_playing = st->playing;
        if (!still_playing) st->watcher_running = 0;
        pthread_mutex_unlock(&st->mutex);
        if (finished_now) player_deliver_finish(st);
        if (!still_playing) break;
        struct timespec pause = { 0, 10 * 1000 * 1000 }; /* 10 ms */
        nanosleep(&pause, NULL);
    }
    player_state_release(st);
    return NULL;
}
/* Lock held. */
static void player_start_watcher_locked(InaPlayerState *st) {
    if (st->watcher_running) return;
    st->watcher_running = 1;
    player_state_retain(st);
    pthread_t thread;
    if (pthread_create(&thread, NULL, player_watcher, st) != 0) {
        /* No watcher: finish is still delivered lazily by the next
           player call that syncs the timeline. */
        st->watcher_running = 0;
        player_state_release(st);
        return;
    }
    pthread_detach(thread);
}
static void *player_init_common(void *self, const InaWavInfo *wav,
                                void *url, void *data) {
    InaPlayerState *st = player_state(self, 1);
    if (!st) return NULL;
    pthread_mutex_lock(&st->mutex);
    st->playing = 0;
    st->finished = 0;
    st->prepared = 0;
    st->base_timeline = 0;
    st->loops = 0;
    st->wav = *wav;
    st->has_media = 1;
    void *old_url = st->url;
    void *old_data = st->data;
    st->url = retain_obj(url);
    st->data = retain_obj(data);
    pthread_mutex_unlock(&st->mutex);
    release_obj(old_url);
    release_obj(old_data);
    return self;
}
static void *player_init(void *self, void *sel) {
    (void)sel;
    return player_state(self, 1) ? self : NULL;
}
static void *player_init_with_url_hint(void *self, void *sel, void *url,
                                       void *hint, void **error) {
    (void)sel; (void)hint; /* the bytes decide, not the hint */
    char description[512];
    char *path = path_from_url(url, description, sizeof(description));
    if (!path) {
        set_error(error, AVErrorDomain, -11827, description);
        release_obj(self);
        return NULL;
    }
    InaWavInfo wav;
    long code = parse_wav_file(path, &wav, description,
                               sizeof(description));
    free(path);
    if (code != 0) {
        set_error(error, AVErrorDomain, code, description);
        release_obj(self);
        return NULL;
    }
    if (error) *error = NULL;
    return player_init_common(self, &wav, url, NULL);
}
static void *player_init_with_url(void *self, void *sel, void *url,
                                  void **error) {
    return player_init_with_url_hint(self, sel, url, NULL, error);
}
static void *player_init_with_data_hint(void *self, void *sel, void *data,
                                        void *hint, void **error) {
    (void)sel; (void)hint;
    if (!data || !ina_is_kind_of(data, &ina_def_NSData.cls)) {
        set_error(error, AVErrorDomain, -11800,
                  "The audio data is not valid.");
        release_obj(self);
        return NULL;
    }
    const void *bytes = msg0(data, "bytes");
    unsigned long length = imp_ulong(data, "length");
    InaWavInfo wav;
    char description[512];
    long code = parse_wav_memory(bytes, length, &wav, description,
                                 sizeof(description));
    if (code != 0) {
        set_error(error, AVErrorDomain, code, description);
        release_obj(self);
        return NULL;
    }
    if (error) *error = NULL;
    return player_init_common(self, &wav, NULL, data);
}
static void *player_init_with_data(void *self, void *sel, void *data,
                                   void **error) {
    return player_init_with_data_hint(self, sel, data, NULL, error);
}
static int player_prepare(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 1);
    if (!st) return 0;
    pthread_mutex_lock(&st->mutex);
    int ok = st->has_media;
    if (ok) st->prepared = 1;
    pthread_mutex_unlock(&st->mutex);
    return ok;
}
static int player_play_at(void *self, double start_wall) {
    InaPlayerState *st = player_state(self, 1);
    if (!st) return 0;
    pthread_mutex_lock(&st->mutex);
    int finished_now = player_sync_locked(st, monotonic_now());
    int ok = st->has_media && st->wav.duration > 0;
    if (ok && !st->playing) {
        if (st->finished) { /* play after finish restarts */
            st->finished = 0;
            st->base_timeline = 0;
        }
        st->playing = 1;
        st->prepared = 1;
        st->start_wall = start_wall;
        player_start_watcher_locked(st);
    }
    pthread_mutex_unlock(&st->mutex);
    if (finished_now) player_deliver_finish(st);
    return ok;
}
static int player_play(void *self, void *sel) {
    (void)sel;
    return player_play_at(self, monotonic_now());
}
static int player_play_at_time(void *self, void *sel, double time) {
    (void)sel;
    double now = monotonic_now();
    return player_play_at(self, time > now ? time : now);
}
static void player_pause(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 0);
    if (!st) return;
    pthread_mutex_lock(&st->mutex);
    int finished_now = player_sync_locked(st, monotonic_now());
    st->playing = 0;
    pthread_mutex_unlock(&st->mutex);
    if (finished_now) player_deliver_finish(st);
}
static void player_stop(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 0);
    if (!st) return;
    pthread_mutex_lock(&st->mutex);
    st->playing = 0;
    st->prepared = 0;
    st->finished = 0;
    st->base_timeline = 0;
    pthread_mutex_unlock(&st->mutex);
}
static int player_is_playing(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 0);
    if (!st) return 0;
    pthread_mutex_lock(&st->mutex);
    int finished_now = player_sync_locked(st, monotonic_now());
    int result = st->playing;
    pthread_mutex_unlock(&st->mutex);
    if (finished_now) player_deliver_finish(st);
    return result;
}
static double player_device_time(void *self, void *sel) {
    (void)self; (void)sel;
    return monotonic_now();
}
static double player_duration(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 0);
    if (!st) return 0;
    pthread_mutex_lock(&st->mutex);
    double result = st->has_media ? st->wav.duration : 0;
    pthread_mutex_unlock(&st->mutex);
    return result;
}
static double player_current_time(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 0);
    if (!st) return 0;
    pthread_mutex_lock(&st->mutex);
    int finished_now = player_sync_locked(st, monotonic_now());
    double result = player_position_locked(st);
    pthread_mutex_unlock(&st->mutex);
    if (finished_now) player_deliver_finish(st);
    return result;
}
static void player_set_current_time(void *self, void *sel, double time) {
    (void)sel;
    InaPlayerState *st = player_state(self, 1);
    if (!st) return;
    pthread_mutex_lock(&st->mutex);
    int finished_now = player_sync_locked(st, monotonic_now());
    if (st->has_media) {
        if (time < 0) time = 0;
        if (time > st->wav.duration) time = st->wav.duration;
        st->base_timeline = time;
        if (st->finished && time < st->wav.duration) st->finished = 0;
        if (st->playing) st->start_wall = monotonic_now();
    }
    pthread_mutex_unlock(&st->mutex);
    if (finished_now) player_deliver_finish(st);
}
static unsigned long player_channels(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 0);
    if (!st) return 0;
    pthread_mutex_lock(&st->mutex);
    unsigned long result =
        st->has_media ? (unsigned long)st->wav.channels : 0;
    pthread_mutex_unlock(&st->mutex);
    return result;
}
static void *player_format(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 0);
    if (!st) return NULL;
    pthread_mutex_lock(&st->mutex);
    int has_media = st->has_media;
    InaWavInfo wav = st->wav;
    pthread_mutex_unlock(&st->mutex);
    if (!has_media) return NULL;
    InaAudioFormat *format =
        ina_alloc_object(&ina_def_AVAudioFormat.cls);
    if (!format) return NULL;
    long common = 0; /* Other */
    if (wav.format_tag == 3 && wav.bits_per_sample == 32) common = 1;
    else if (wav.format_tag == 3 && wav.bits_per_sample == 64) common = 2;
    else if (wav.format_tag == 1 && wav.bits_per_sample == 16) common = 3;
    else if (wav.format_tag == 1 && wav.bits_per_sample == 32) common = 4;
    format->common_format = common;
    format->sample_rate = (double)wav.sample_rate;
    format->channels = (unsigned long)wav.channels;
    format->interleaved = 1;
    return format;
}
static void *player_settings(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 0);
    if (!st) return NULL;
    pthread_mutex_lock(&st->mutex);
    int has_media = st->has_media;
    InaWavInfo wav = st->wav;
    pthread_mutex_unlock(&st->mutex);
    if (!has_media) return NULL;
    /* Heap keys, not the exported constants: NSDictionary dealloc
       releases its keys through foundation code that does not know
       our static constants are immortal. */
    void *keys[7] = {
        new_str("AVFormatIDKey"), new_str("AVSampleRateKey"),
        new_str("AVNumberOfChannelsKey"), new_str("AVLinearPCMBitDepthKey"),
        new_str("AVLinearPCMIsFloatKey"),
        new_str("AVLinearPCMIsBigEndianKey"),
        new_str("AVLinearPCMIsNonInterleavedKey")
    };
    void *vals[7] = {
        ina_nsnumber_new_longlong(0x6c70636dLL),
        ina_nsnumber_new_double((double)wav.sample_rate),
        ina_nsnumber_new_longlong(wav.channels),
        ina_nsnumber_new_longlong(wav.bits_per_sample),
        ina_nsnumber_new_longlong(wav.format_tag == 3 ? 1 : 0),
        ina_nsnumber_new_longlong(0),
        ina_nsnumber_new_longlong(0)
    };
    void *dict = ina_nsdictionary_new(keys, vals, 7);
    for (int i = 0; i < 7; i++) {
        release_obj(keys[i]);
        release_obj(vals[i]);
    }
    return dict;
}
static void *player_url(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 0);
    if (!st) return NULL;
    pthread_mutex_lock(&st->mutex);
    void *result = st->url;
    pthread_mutex_unlock(&st->mutex);
    return result;
}
static void *player_data(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 0);
    if (!st) return NULL;
    pthread_mutex_lock(&st->mutex);
    void *result = st->data;
    pthread_mutex_unlock(&st->mutex);
    return result;
}
static void *player_delegate(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 0);
    if (!st) return NULL;
    pthread_mutex_lock(&st->mutex);
    void *result = st->delegate;
    pthread_mutex_unlock(&st->mutex);
    return result;
}
static void player_set_delegate(void *self, void *sel, void *delegate) {
    (void)sel;
    InaPlayerState *st = player_state(self, 1);
    if (!st) return;
    pthread_mutex_lock(&st->mutex);
    st->delegate = delegate; /* assign, like the real weak delegate */
    pthread_mutex_unlock(&st->mutex);
}
static float player_volume(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 0);
    if (!st) return 0;
    pthread_mutex_lock(&st->mutex);
    float result = st->volume;
    pthread_mutex_unlock(&st->mutex);
    return result;
}
static void player_set_volume(void *self, void *sel, float volume) {
    (void)sel;
    InaPlayerState *st = player_state(self, 1);
    if (!st) return;
    if (volume < 0) volume = 0;
    if (volume > 1) volume = 1;
    pthread_mutex_lock(&st->mutex);
    st->volume = volume;
    pthread_mutex_unlock(&st->mutex);
}
static float player_pan(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 0);
    if (!st) return 0;
    pthread_mutex_lock(&st->mutex);
    float result = st->pan;
    pthread_mutex_unlock(&st->mutex);
    return result;
}
static void player_set_pan(void *self, void *sel, float pan) {
    (void)sel;
    InaPlayerState *st = player_state(self, 1);
    if (!st) return;
    if (pan < -1) pan = -1;
    if (pan > 1) pan = 1;
    pthread_mutex_lock(&st->mutex);
    st->pan = pan;
    pthread_mutex_unlock(&st->mutex);
}
/* Rebase the timeline before an effective-rate change so the
   position does not jump. Lock held; returns finished_now. */
static int player_rebase_locked(InaPlayerState *st) {
    int finished_now = player_sync_locked(st, monotonic_now());
    if (st->playing && st->start_wall < monotonic_now())
        st->start_wall = monotonic_now();
    return finished_now;
}
static int player_enable_rate(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 0);
    if (!st) return 0;
    pthread_mutex_lock(&st->mutex);
    int result = st->enable_rate;
    pthread_mutex_unlock(&st->mutex);
    return result;
}
static void player_set_enable_rate(void *self, void *sel, int enable) {
    (void)sel;
    InaPlayerState *st = player_state(self, 1);
    if (!st) return;
    pthread_mutex_lock(&st->mutex);
    int finished_now = player_rebase_locked(st);
    st->enable_rate = !!enable;
    pthread_mutex_unlock(&st->mutex);
    if (finished_now) player_deliver_finish(st);
}
static float player_rate(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 0);
    if (!st) return 1.0f;
    pthread_mutex_lock(&st->mutex);
    float result = st->rate;
    pthread_mutex_unlock(&st->mutex);
    return result;
}
static void player_set_rate(void *self, void *sel, float rate) {
    (void)sel;
    InaPlayerState *st = player_state(self, 1);
    if (!st) return;
    if (!(rate > 0)) rate = 1.0f;
    if (rate < 0.5f) rate = 0.5f;
    if (rate > 2.0f) rate = 2.0f;
    pthread_mutex_lock(&st->mutex);
    int finished_now = player_rebase_locked(st);
    st->rate = rate;
    pthread_mutex_unlock(&st->mutex);
    if (finished_now) player_deliver_finish(st);
}
static long player_loops(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 0);
    if (!st) return 0;
    pthread_mutex_lock(&st->mutex);
    long result = st->loops;
    pthread_mutex_unlock(&st->mutex);
    return result;
}
static void player_set_loops(void *self, void *sel, long loops) {
    (void)sel;
    InaPlayerState *st = player_state(self, 1);
    if (!st) return;
    pthread_mutex_lock(&st->mutex);
    int finished_now = player_sync_locked(st, monotonic_now());
    st->loops = loops < -1 ? -1 : loops;
    pthread_mutex_unlock(&st->mutex);
    if (finished_now) player_deliver_finish(st);
}
static int player_metering(void *self, void *sel) {
    (void)sel;
    InaPlayerState *st = player_state(self, 0);
    if (!st) return 0;
    pthread_mutex_lock(&st->mutex);
    int result = st->metering;
    pthread_mutex_unlock(&st->mutex);
    return result;
}
static void player_set_metering(void *self, void *sel, int enabled) {
    (void)sel;
    InaPlayerState *st = player_state(self, 1);
    if (!st) return;
    pthread_mutex_lock(&st->mutex);
    st->metering = !!enabled;
    pthread_mutex_unlock(&st->mutex);
}
static void player_update_meters(void *self, void *sel) {
    (void)self; (void)sel; /* no output signal exists to meter */
}
static float player_power(void *self, void *sel, unsigned long channel) {
    (void)self; (void)sel; (void)channel;
    return -160.0f; /* silence floor: nothing is audible */
}
static void *player_channel_assignments(void *self, void *sel) {
    (void)self; (void)sel; return NULL;
}
static void player_dealloc(void *self, void *sel) {
    (void)sel;
    InaPlayer *player = self;
    InaPlayerState *st = player->state;
    player->state = NULL;
    if (!st) return;
    pthread_mutex_lock(&st->mutex);
    st->cancelled = 1;
    st->playing = 0;
    st->delegate = NULL;
    st->player = NULL;
    pthread_mutex_unlock(&st->mutex);
    player_state_release(st); /* watcher may hold the last reference */
}

/* ================= Photos ================= */
typedef struct {
    void *isa;
    char *path;
    char *identifier;
    long media_type; /* 0 unknown, 1 image, 2 video, 3 audio */
    unsigned long pixel_width;
    unsigned long pixel_height;
    double duration;
    unsigned long long file_size;
    double mtime;
    int from_library;
} InaAsset;
typedef struct {
    void *isa;
    void **items;
    unsigned long count;
} InaFetchResult;
typedef struct {
    void *isa;
    unsigned long fetch_limit;
    int include_hidden;
    int include_burst;
    void *sort_descriptors;
    void *predicate;
} InaFetchOptions;

const char *ina_photos_library_path(void) {
    const char *dir = getenv("INA_PHOTOS_DIR");
    return dir && *dir ? dir : NULL;
}
static int photos_auth_requested;
static long photos_status_for_level(long level) {
    const char *dir = ina_photos_library_path();
    if (!dir) return photos_auth_requested ? 2 : 0; /* denied/notDetermined */
    struct stat st;
    if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) return 2;
    if (access(dir, R_OK | X_OK) != 0) return 2;
    if (level == 1 && access(dir, W_OK) != 0) return 2; /* AddOnly */
    return 3; /* Authorized */
}
long ina_photos_authorization_status(void) {
    return photos_status_for_level(2); /* ReadWrite */
}
static void *library_singleton;
static pthread_mutex_t library_singleton_mutex = PTHREAD_MUTEX_INITIALIZER;
static void *library_class_shared(InaClass *cls, void *sel) {
    (void)sel;
    pthread_mutex_lock(&library_singleton_mutex);
    if (!library_singleton) {
        library_singleton = ina_alloc_object(cls);
        if (library_singleton)
            ina_set_refcount(library_singleton, 1000000);
    }
    void *result = library_singleton;
    pthread_mutex_unlock(&library_singleton_mutex);
    return result;
}
static void *library_init(void *self, void *sel) { (void)sel; return self; }
static long library_class_status(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    return photos_status_for_level(2);
}
static long library_class_status_level(InaClass *cls, void *sel, long level) {
    (void)cls; (void)sel;
    return photos_status_for_level(level);
}
static void library_request_level(long level, void *block) {
    photos_auth_requested = 1;
    long status = photos_status_for_level(level);
    if (status == 0) status = 2; /* no prompt exists to grant access */
    if (block) {
        struct InaBlock *b = block;
        ((void (*)(void *, long))b->invoke)(b, status);
    }
}
static void library_class_request(InaClass *cls, void *sel, void *block) {
    (void)cls; (void)sel;
    library_request_level(2, block);
}
static void library_class_request_level(InaClass *cls, void *sel, long level,
                                        void *block) {
    (void)cls; (void)sel;
    library_request_level(level, block);
}
static void library_observer_noop(void *self, void *sel, void *observer) {
    (void)self; (void)sel; (void)observer;
    /* Accepted and ignored: observers are never called. */
}
static void library_perform_changes(void *self, void *sel, void *change_block,
                                    void *completion) {
    (void)self; (void)sel; (void)change_block; /* deliberately not run */
    if (completion) {
        void *error = make_error(PHPhotosErrorDomain, -1,
                                 "Writing to the photo library is not "
                                 "implemented in this subset.");
        struct InaBlock *b = completion;
        ((void (*)(void *, int, void *))b->invoke)(b, 0, error);
    }
}

/* ---- asset construction from local files ---- */
static const char *path_extension(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *dot = strrchr(path, '.');
    if (!dot || (slash && dot < slash) || dot == path) return "";
    return dot + 1;
}
static int extension_in(const char *ext, const char *const *list) {
    for (int i = 0; list[i]; i++)
        if (!strcasecmp(ext, list[i])) return 1;
    return 0;
}
static long media_type_for_path(const char *path) {
    static const char *const images[] = {
        "jpg", "jpeg", "png", "gif", "heic", "heif", "webp", "bmp",
        "tif", "tiff", NULL
    };
    static const char *const videos[] = { "mp4", "mov", "m4v", NULL };
    static const char *const audios[] = {
        "mp3", "m4a", "wav", "aac", NULL
    };
    const char *ext = path_extension(path);
    if (extension_in(ext, images)) return 1;
    if (extension_in(ext, videos)) return 2;
    if (extension_in(ext, audios)) return 3;
    return 0;
}
static unsigned be32(const unsigned char *p) {
    return ((unsigned)p[0] << 24) | ((unsigned)p[1] << 16) |
           ((unsigned)p[2] << 8) | p[3];
}
static unsigned le16(const unsigned char *p) {
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}
static unsigned le32(const unsigned char *p) {
    return (unsigned)p[0] | ((unsigned)p[1] << 8) |
           ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}
/* Real pixel size from PNG/JPEG/GIF/BMP headers; 0x0 when unknown. */
static void image_dimensions(const char *path, unsigned long *width,
                             unsigned long *height) {
    *width = 0;
    *height = 0;
    FILE *file = fopen(path, "rb");
    if (!file) return;
    unsigned char head[32];
    size_t got = fread(head, 1, sizeof(head), file);
    static const unsigned char png_sig[8] = {
        0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'
    };
    if (got >= 24 && memcmp(head, png_sig, 8) == 0 &&
        memcmp(head + 12, "IHDR", 4) == 0) {
        *width = be32(head + 16);
        *height = be32(head + 20);
    } else if (got >= 10 &&
               (memcmp(head, "GIF87a", 6) == 0 ||
                memcmp(head, "GIF89a", 6) == 0)) {
        *width = le16(head + 6);
        *height = le16(head + 8);
    } else if (got >= 26 && head[0] == 'B' && head[1] == 'M') {
        unsigned dib = le32(head + 14);
        if (dib >= 40) {
            long w = (long)(int)le32(head + 18);
            long h = (long)(int)le32(head + 22);
            *width = (unsigned long)(w < 0 ? -w : w);
            *height = (unsigned long)(h < 0 ? -h : h);
        } else if (dib == 12) {
            *width = le16(head + 18);
            *height = le16(head + 20);
        }
    } else if (got >= 2 && head[0] == 0xff && head[1] == 0xd8) {
        /* JPEG: walk segments to a Start Of Frame marker. */
        long offset = 2;
        for (int guard = 0; guard < 256; guard++) {
            unsigned char marker[4];
            if (fseeko(file, offset, SEEK_SET) != 0 ||
                fread(marker, 1, 4, file) != 4)
                break;
            if (marker[0] != 0xff) break;
            unsigned code = marker[1];
            if (code == 0xd9 || code == 0xda) break; /* EOI / SOS */
            unsigned segment = ((unsigned)marker[2] << 8) | marker[3];
            if (segment < 2) break;
            int is_sof = code >= 0xc0 && code <= 0xcf &&
                         code != 0xc4 && code != 0xc8 && code != 0xcc;
            if (is_sof) {
                unsigned char sof[5];
                if (fread(sof, 1, sizeof(sof), file) == sizeof(sof)) {
                    *height = ((unsigned)sof[1] << 8) | sof[2];
                    *width = ((unsigned)sof[3] << 8) | sof[4];
                }
                break;
            }
            offset += 2 + (long)segment;
        }
    }
    fclose(file);
}
static void *asset_new(const char *path, const char *identifier,
                       int from_library) {
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return NULL;
    InaAsset *asset = ina_alloc_object(&ina_def_PHAsset.cls);
    if (!asset) return NULL;
    asset->path = strdup(path);
    asset->identifier = strdup(identifier);
    asset->media_type = media_type_for_path(path);
    asset->file_size = (unsigned long long)st.st_size;
    asset->mtime = (double)st.st_mtime;
    asset->from_library = from_library;
    if (asset->media_type == 1)
        image_dimensions(path, &asset->pixel_width, &asset->pixel_height);
    if (asset->media_type == 3 &&
        !strcasecmp(path_extension(path), "wav")) {
        InaWavInfo wav;
        char description[128];
        if (parse_wav_file(path, &wav, description,
                           sizeof(description)) == 0)
            asset->duration = wav.duration;
    }
    return asset;
}
static void *asset_class_with_file(InaClass *cls, void *sel, void *path_obj) {
    (void)cls; (void)sel;
    if (!is_string_obj(path_obj)) return NULL;
    const char *path = ina_nsstring_utf8(path_obj);
    const char *slash = strrchr(path, '/');
    return asset_new(path, slash ? slash + 1 : path, 0);
}

/* ---- fetch ---- */
static void *fetch_result_new(void **items, unsigned long count) {
    InaFetchResult *result = ina_alloc_object(&ina_def_PHFetchResult.cls);
    if (!result) {
        for (unsigned long i = 0; i < count; i++) release_obj(items[i]);
        free(items);
        return NULL;
    }
    result->items = items; /* takes ownership of the array + assets */
    result->count = count;
    return result;
}
static unsigned long fetch_limit_of(void *options) {
    if (options && ina_is_kind_of(options, &ina_def_PHFetchOptions.cls))
        return ((InaFetchOptions *)options)->fetch_limit;
    return 0;
}
static int compare_names(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}
static void *asset_fetch(long media_type_filter, int use_filter,
                         void *options) {
    unsigned long limit = fetch_limit_of(options);
    void **items = NULL;
    unsigned long count = 0, cap = 0;
    const char *dir = ina_photos_library_path();
    if (dir && photos_status_for_level(2) == 3) {
        DIR *handle = opendir(dir);
        if (handle) {
            char **names = NULL;
            unsigned long name_count = 0, name_cap = 0;
            struct dirent *entry;
            while ((entry = readdir(handle)) != NULL) {
                if (entry->d_name[0] == '.') continue;
                if (name_count == name_cap) {
                    name_cap = name_cap ? name_cap * 2 : 32;
                    names = realloc(names, name_cap * sizeof(char *));
                }
                names[name_count++] = strdup(entry->d_name);
            }
            closedir(handle);
            qsort(names, name_count, sizeof(char *), compare_names);
            for (unsigned long i = 0; i < name_count; i++) {
                if (!limit || count < limit) {
                    size_t size = strlen(dir) + strlen(names[i]) + 2;
                    char *path = malloc(size);
                    snprintf(path, size, "%s/%s", dir, names[i]);
                    long type = media_type_for_path(path);
                    if (type != 0 &&
                        (!use_filter || type == media_type_filter)) {
                        void *asset = asset_new(path, names[i], 1);
                        if (asset) {
                            if (count == cap) {
                                cap = cap ? cap * 2 : 32;
                                items = realloc(items,
                                                cap * sizeof(void *));
                            }
                            items[count++] = asset;
                        }
                    }
                    free(path);
                }
                free(names[i]);
            }
            free(names);
        }
    }
    return fetch_result_new(items, count);
}
static void *asset_class_fetch_options(InaClass *cls, void *sel,
                                       void *options) {
    (void)cls; (void)sel;
    return asset_fetch(0, 0, options);
}
static void *asset_class_fetch_type(InaClass *cls, void *sel, long type,
                                    void *options) {
    (void)cls; (void)sel;
    return asset_fetch(type, 1, options);
}
static void *asset_class_fetch_identifiers(InaClass *cls, void *sel,
                                           void *identifiers,
                                           void *options) {
    (void)cls; (void)sel;
    unsigned long limit = fetch_limit_of(options);
    void **items = NULL;
    unsigned long count = 0, cap = 0;
    const char *dir = ina_photos_library_path();
    if (dir && photos_status_for_level(2) == 3 && identifiers &&
        ina_is_kind_of(identifiers, &ina_def_NSArray.cls)) {
        unsigned long total = imp_ulong(identifiers, "count");
        InaIMP at_index = (InaIMP)ina_lookup_imp(
            *(void **)identifiers, "objectAtIndex:");
        for (unsigned long i = 0; i < total && at_index; i++) {
            if (limit && count >= limit) break;
            void *identifier = at_index(identifiers,
                                        (void *)"objectAtIndex:", i);
            if (!is_string_obj(identifier)) continue;
            const char *name = ina_nsstring_utf8(identifier);
            /* Identifiers are plain file names, never paths. */
            if (!*name || strchr(name, '/') || !strcmp(name, ".."))
                continue;
            size_t size = strlen(dir) + strlen(name) + 2;
            char *path = malloc(size);
            snprintf(path, size, "%s/%s", dir, name);
            if (media_type_for_path(path) != 0) {
                void *asset = asset_new(path, name, 1);
                if (asset) {
                    if (count == cap) {
                        cap = cap ? cap * 2 : 16;
                        items = realloc(items, cap * sizeof(void *));
                    }
                    items[count++] = asset;
                }
            }
            free(path);
        }
    }
    return fetch_result_new(items, count);
}

/* ---- PHAsset getters ---- */
static void *asset_identifier(void *self, void *sel) {
    (void)sel; return new_str(((InaAsset *)self)->identifier);
}
static long asset_media_type(void *self, void *sel) {
    (void)sel; return ((InaAsset *)self)->media_type;
}
static unsigned long asset_subtypes(void *self, void *sel) {
    (void)self; (void)sel; return 0;
}
static long asset_playback_style(void *self, void *sel) {
    (void)sel;
    switch (((InaAsset *)self)->media_type) {
    case 1: return 1; /* Image */
    case 2: return 4; /* Video */
    default: return 0; /* Unsupported (incl. audio) */
    }
}
static unsigned long asset_source_type(void *self, void *sel) {
    (void)sel;
    return ((InaAsset *)self)->from_library ? 1 : 0; /* UserLibrary/None */
}
static unsigned long asset_pixel_width(void *self, void *sel) {
    (void)sel; return ((InaAsset *)self)->pixel_width;
}
static unsigned long asset_pixel_height(void *self, void *sel) {
    (void)sel; return ((InaAsset *)self)->pixel_height;
}
static double asset_duration(void *self, void *sel) {
    (void)sel; return ((InaAsset *)self)->duration;
}
static void *asset_always_nil(void *self, void *sel) {
    (void)self; (void)sel; return NULL;
}
static int asset_always_no(void *self, void *sel) {
    (void)self; (void)sel; return 0;
}
static void *asset_file_path(void *self, void *sel) {
    (void)sel; return new_str(((InaAsset *)self)->path);
}
static unsigned long long asset_file_size(void *self, void *sel) {
    (void)sel; return ((InaAsset *)self)->file_size;
}
static double asset_mtime(void *self, void *sel) {
    (void)sel; return ((InaAsset *)self)->mtime;
}
static void asset_dealloc(void *self, void *sel) {
    (void)sel;
    InaAsset *asset = self;
    free(asset->path);
    free(asset->identifier);
    asset->path = NULL;
    asset->identifier = NULL;
}

/* ---- PHFetchResult ---- */
static unsigned long fetch_count(void *self, void *sel) {
    (void)sel; return ((InaFetchResult *)self)->count;
}
static void *fetch_object_at(void *self, void *sel, unsigned long index) {
    (void)sel;
    InaFetchResult *result = self;
    return index < result->count ? result->items[index] : NULL;
}
static void *fetch_first(void *self, void *sel) {
    (void)sel;
    InaFetchResult *result = self;
    return result->count ? result->items[0] : NULL;
}
static void *fetch_last(void *self, void *sel) {
    (void)sel;
    InaFetchResult *result = self;
    return result->count ? result->items[result->count - 1] : NULL;
}
static unsigned long fetch_index_of(void *self, void *sel, void *object) {
    (void)sel;
    InaFetchResult *result = self;
    for (unsigned long i = 0; i < result->count; i++) {
        if (result->items[i] == object) return i;
        if (object && ina_is_kind_of(object, &ina_def_PHAsset.cls) &&
            !strcmp(((InaAsset *)result->items[i])->identifier,
                    ((InaAsset *)object)->identifier))
            return i;
    }
    return (unsigned long)LONG_MAX; /* NSNotFound */
}
static int fetch_contains(void *self, void *sel, void *object) {
    return fetch_index_of(self, sel, object) != (unsigned long)LONG_MAX;
}
static unsigned long fetch_count_type(void *self, void *sel, long type) {
    (void)sel;
    InaFetchResult *result = self;
    unsigned long count = 0;
    for (unsigned long i = 0; i < result->count; i++)
        if (((InaAsset *)result->items[i])->media_type == type) count++;
    return count;
}
static void fetch_enumerate(void *self, void *sel, void *block) {
    (void)sel;
    if (!block) return;
    InaFetchResult *result = self;
    struct InaBlock *b = block;
    for (unsigned long i = 0; i < result->count; i++) {
        unsigned char stop = 0;
        ((void (*)(void *, void *, unsigned long, unsigned char *))
             b->invoke)(b, result->items[i], i, &stop);
        if (stop) break;
    }
}
static void fetch_dealloc(void *self, void *sel) {
    (void)sel;
    InaFetchResult *result = self;
    for (unsigned long i = 0; i < result->count; i++)
        release_obj(result->items[i]);
    free(result->items);
    result->items = NULL;
    result->count = 0;
}

/* ---- PHFetchOptions ---- */
static unsigned long options_limit(void *self, void *sel) {
    (void)sel; return ((InaFetchOptions *)self)->fetch_limit;
}
static void options_set_limit(void *self, void *sel, unsigned long limit) {
    (void)sel; ((InaFetchOptions *)self)->fetch_limit = limit;
}
static int options_hidden(void *self, void *sel) {
    (void)sel; return ((InaFetchOptions *)self)->include_hidden;
}
static void options_set_hidden(void *self, void *sel, int include) {
    (void)sel; ((InaFetchOptions *)self)->include_hidden = !!include;
}
static int options_burst(void *self, void *sel) {
    (void)sel; return ((InaFetchOptions *)self)->include_burst;
}
static void options_set_burst(void *self, void *sel, int include) {
    (void)sel; ((InaFetchOptions *)self)->include_burst = !!include;
}
static void *options_sort(void *self, void *sel) {
    (void)sel; return ((InaFetchOptions *)self)->sort_descriptors;
}
static void options_set_sort(void *self, void *sel, void *sort) {
    (void)sel;
    set_obj(&((InaFetchOptions *)self)->sort_descriptors, sort);
}
static void *options_predicate(void *self, void *sel) {
    (void)sel; return ((InaFetchOptions *)self)->predicate;
}
static void options_set_predicate(void *self, void *sel, void *predicate) {
    (void)sel;
    set_obj(&((InaFetchOptions *)self)->predicate, predicate);
}
static void options_dealloc(void *self, void *sel) {
    (void)sel;
    InaFetchOptions *options = self;
    release_obj(options->sort_descriptors);
    release_obj(options->predicate);
    options->sort_descriptors = NULL;
    options->predicate = NULL;
}

/* ================= class definitions ================= */
static const InaHostMethod avaudiosession_methods[] = {
    {"init", "@16@0:8", (void *)sess_init},
    {"category", "@16@0:8", (void *)sess_category},
    {"mode", "@16@0:8", (void *)sess_mode},
    {"categoryOptions", "Q16@0:8", (void *)sess_category_options},
    {"setCategory:error:", "B32@0:8@16^@24", (void *)sess_set_category},
    {"setCategory:withOptions:error:", "B40@0:8@16Q24^@32",
     (void *)sess_set_category_options},
    {"setCategory:mode:options:error:", "B48@0:8@16@24Q32^@40",
     (void *)sess_set_category_mode},
    {"setMode:error:", "B32@0:8@16^@24", (void *)sess_set_mode},
    {"setActive:error:", "B32@0:8B16^@24", (void *)sess_set_active},
    {"setActive:withOptions:error:", "B40@0:8B16Q24^@32",
     (void *)sess_set_active_options},
    {"isActive", "B16@0:8", (void *)sess_is_active},
    {"isOtherAudioPlaying", "B16@0:8", (void *)sess_always_no},
    {"secondaryAudioShouldBeSilencedHint", "B16@0:8",
     (void *)sess_always_no},
    {"isInputAvailable", "B16@0:8", (void *)sess_always_no},
    {"inputNumberOfChannels", "q16@0:8", (void *)sess_always_zero_long},
    {"outputNumberOfChannels", "q16@0:8", (void *)sess_always_zero_long},
    {"sampleRate", "d16@0:8", (void *)sess_always_zero_double},
    {"preferredSampleRate", "d16@0:8",
     (void *)sess_preferred_sample_rate},
    {"setPreferredSampleRate:error:", "B32@0:8d16^@24",
     (void *)sess_set_preferred_sample_rate},
    {"preferredIOBufferDuration", "d16@0:8",
     (void *)sess_preferred_io_duration},
    {"setPreferredIOBufferDuration:error:", "B32@0:8d16^@24",
     (void *)sess_set_preferred_io_duration},
    {"outputVolume", "d16@0:8", (void *)sess_always_zero_double},
    {"currentRoute", "@16@0:8", (void *)sess_always_nil},
    {"overrideOutputAudioPort:error:", "B32@0:8q16^@24",
     (void *)sess_override_port},
    {"recordPermission", "q16@0:8", (void *)sess_record_permission},
    {"requestRecordPermission:", "v24@0:8@?16",
     (void *)sess_request_record_permission},
};
static const InaHostMethod avaudiosession_class_methods[] = {
    {"sharedInstance", "@16@0:8", (void *)sess_class_shared},
};
InaHostClassDef ina_def_AVAudioSession = {
    .methods = {sizeof(avaudiosession_methods) /
                sizeof(avaudiosession_methods[0]), avaudiosession_methods},
    .class_methods = {sizeof(avaudiosession_class_methods) /
                      sizeof(avaudiosession_class_methods[0]),
                      avaudiosession_class_methods},
    .name = "AVAudioSession", .super_name = "NSObject",
    .instance_size = sizeof(void *),
};

static const InaHostMethod avaudioformat_methods[] = {
    {"initWithCommonFormat:sampleRate:channels:interleaved:",
     "@48@0:8q16d24Q32B40", (void *)format_init},
    {"commonFormat", "q16@0:8", (void *)format_common},
    {"sampleRate", "d16@0:8", (void *)format_rate},
    {"channelCount", "Q16@0:8", (void *)format_channels},
    {"isInterleaved", "B16@0:8", (void *)format_interleaved},
};
InaHostClassDef ina_def_AVAudioFormat = {
    .methods = {sizeof(avaudioformat_methods) /
                sizeof(avaudioformat_methods[0]), avaudioformat_methods},
    .class_methods = {0, NULL},
    .name = "AVAudioFormat", .super_name = "NSObject",
    .instance_size = sizeof(InaAudioFormat),
};

static const InaHostMethod avaudioplayer_methods[] = {
    {"init", "@16@0:8", (void *)player_init},
    {"initWithContentsOfURL:error:", "@32@0:8@16^@24",
     (void *)player_init_with_url},
    {"initWithContentsOfURL:fileTypeHint:error:", "@40@0:8@16@24^@32",
     (void *)player_init_with_url_hint},
    {"initWithData:error:", "@32@0:8@16^@24",
     (void *)player_init_with_data},
    {"initWithData:fileTypeHint:error:", "@40@0:8@16@24^@32",
     (void *)player_init_with_data_hint},
    {"prepareToPlay", "B16@0:8", (void *)player_prepare},
    {"play", "B16@0:8", (void *)player_play},
    {"playAtTime:", "B24@0:8d16", (void *)player_play_at_time},
    {"pause", "v16@0:8", (void *)player_pause},
    {"stop", "v16@0:8", (void *)player_stop},
    {"isPlaying", "B16@0:8", (void *)player_is_playing},
    {"deviceCurrentTime", "d16@0:8", (void *)player_device_time},
    {"duration", "d16@0:8", (void *)player_duration},
    {"currentTime", "d16@0:8", (void *)player_current_time},
    {"setCurrentTime:", "v24@0:8d16", (void *)player_set_current_time},
    {"numberOfChannels", "Q16@0:8", (void *)player_channels},
    {"format", "@16@0:8", (void *)player_format},
    {"settings", "@16@0:8", (void *)player_settings},
    {"url", "@16@0:8", (void *)player_url},
    {"data", "@16@0:8", (void *)player_data},
    {"delegate", "@16@0:8", (void *)player_delegate},
    {"setDelegate:", "v24@0:8@16", (void *)player_set_delegate},
    {"volume", "f16@0:8", (void *)player_volume},
    {"setVolume:", "v20@0:8f16", (void *)player_set_volume},
    {"pan", "f16@0:8", (void *)player_pan},
    {"setPan:", "v20@0:8f16", (void *)player_set_pan},
    {"enableRate", "B16@0:8", (void *)player_enable_rate},
    {"setEnableRate:", "v24@0:8B16", (void *)player_set_enable_rate},
    {"rate", "f16@0:8", (void *)player_rate},
    {"setRate:", "v20@0:8f16", (void *)player_set_rate},
    {"numberOfLoops", "q16@0:8", (void *)player_loops},
    {"setNumberOfLoops:", "v24@0:8q16", (void *)player_set_loops},
    {"isMeteringEnabled", "B16@0:8", (void *)player_metering},
    {"setMeteringEnabled:", "v24@0:8B16", (void *)player_set_metering},
    {"updateMeters", "v16@0:8", (void *)player_update_meters},
    {"averagePowerForChannel:", "f24@0:8Q16", (void *)player_power},
    {"peakPowerForChannel:", "f24@0:8Q16", (void *)player_power},
    {"channelAssignments", "@16@0:8",
     (void *)player_channel_assignments},
    {"dealloc", "v16@0:8", (void *)player_dealloc},
};
InaHostClassDef ina_def_AVAudioPlayer = {
    .methods = {sizeof(avaudioplayer_methods) /
                sizeof(avaudioplayer_methods[0]), avaudioplayer_methods},
    .class_methods = {0, NULL},
    .name = "AVAudioPlayer", .super_name = "NSObject",
    .instance_size = sizeof(InaPlayer),
};

static const InaHostMethod phphotolibrary_methods[] = {
    {"init", "@16@0:8", (void *)library_init},
    {"registerChangeObserver:", "v24@0:8@16",
     (void *)library_observer_noop},
    {"unregisterChangeObserver:", "v24@0:8@16",
     (void *)library_observer_noop},
    {"performChanges:completionHandler:", "v32@0:8@?16@?24",
     (void *)library_perform_changes},
};
static const InaHostMethod phphotolibrary_class_methods[] = {
    {"sharedPhotoLibrary", "@16@0:8", (void *)library_class_shared},
    {"authorizationStatus", "q16@0:8", (void *)library_class_status},
    {"authorizationStatusForAccessLevel:", "q24@0:8q16",
     (void *)library_class_status_level},
    {"requestAuthorization:", "v24@0:8@?16",
     (void *)library_class_request},
    {"requestAuthorizationForAccessLevel:handler:", "v32@0:8q16@?24",
     (void *)library_class_request_level},
};
InaHostClassDef ina_def_PHPhotoLibrary = {
    .methods = {sizeof(phphotolibrary_methods) /
                sizeof(phphotolibrary_methods[0]), phphotolibrary_methods},
    .class_methods = {sizeof(phphotolibrary_class_methods) /
                      sizeof(phphotolibrary_class_methods[0]),
                      phphotolibrary_class_methods},
    .name = "PHPhotoLibrary", .super_name = "NSObject",
    .instance_size = sizeof(void *),
};

static const InaHostMethod phfetchoptions_methods[] = {
    {"fetchLimit", "Q16@0:8", (void *)options_limit},
    {"setFetchLimit:", "v24@0:8Q16", (void *)options_set_limit},
    {"includeHiddenAssets", "B16@0:8", (void *)options_hidden},
    {"setIncludeHiddenAssets:", "v24@0:8B16", (void *)options_set_hidden},
    {"includeAllBurstAssets", "B16@0:8", (void *)options_burst},
    {"setIncludeAllBurstAssets:", "v24@0:8B16",
     (void *)options_set_burst},
    {"sortDescriptors", "@16@0:8", (void *)options_sort},
    {"setSortDescriptors:", "v24@0:8@16", (void *)options_set_sort},
    {"predicate", "@16@0:8", (void *)options_predicate},
    {"setPredicate:", "v24@0:8@16", (void *)options_set_predicate},
    {"dealloc", "v16@0:8", (void *)options_dealloc},
};
InaHostClassDef ina_def_PHFetchOptions = {
    .methods = {sizeof(phfetchoptions_methods) /
                sizeof(phfetchoptions_methods[0]), phfetchoptions_methods},
    .class_methods = {0, NULL},
    .name = "PHFetchOptions", .super_name = "NSObject",
    .instance_size = sizeof(InaFetchOptions),
};

static const InaHostMethod phfetchresult_methods[] = {
    {"count", "Q16@0:8", (void *)fetch_count},
    {"objectAtIndex:", "@24@0:8Q16", (void *)fetch_object_at},
    {"firstObject", "@16@0:8", (void *)fetch_first},
    {"lastObject", "@16@0:8", (void *)fetch_last},
    {"containsObject:", "B24@0:8@16", (void *)fetch_contains},
    {"indexOfObject:", "Q24@0:8@16", (void *)fetch_index_of},
    {"countOfAssetsWithMediaType:", "Q24@0:8q16",
     (void *)fetch_count_type},
    {"enumerateObjectsUsingBlock:", "v24@0:8@?16",
     (void *)fetch_enumerate},
    {"dealloc", "v16@0:8", (void *)fetch_dealloc},
};
InaHostClassDef ina_def_PHFetchResult = {
    .methods = {sizeof(phfetchresult_methods) /
                sizeof(phfetchresult_methods[0]), phfetchresult_methods},
    .class_methods = {0, NULL},
    .name = "PHFetchResult", .super_name = "NSObject",
    .instance_size = sizeof(InaFetchResult),
};

static const InaHostMethod phasset_methods[] = {
    {"localIdentifier", "@16@0:8", (void *)asset_identifier},
    {"mediaType", "q16@0:8", (void *)asset_media_type},
    {"mediaSubtypes", "Q16@0:8", (void *)asset_subtypes},
    {"playbackStyle", "q16@0:8", (void *)asset_playback_style},
    {"sourceType", "Q16@0:8", (void *)asset_source_type},
    {"pixelWidth", "Q16@0:8", (void *)asset_pixel_width},
    {"pixelHeight", "Q16@0:8", (void *)asset_pixel_height},
    {"duration", "d16@0:8", (void *)asset_duration},
    {"creationDate", "@16@0:8", (void *)asset_always_nil},
    {"modificationDate", "@16@0:8", (void *)asset_always_nil},
    {"location", "@16@0:8", (void *)asset_always_nil},
    {"isFavorite", "B16@0:8", (void *)asset_always_no},
    {"isHidden", "B16@0:8", (void *)asset_always_no},
    {"burstIdentifier", "@16@0:8", (void *)asset_always_nil},
    {"representsBurst", "B16@0:8", (void *)asset_always_no},
    {"ina_filePath", "@16@0:8", (void *)asset_file_path},
    {"ina_fileSize", "Q16@0:8", (void *)asset_file_size},
    {"ina_creationTime", "d16@0:8", (void *)asset_mtime},
    {"ina_modificationTime", "d16@0:8", (void *)asset_mtime},
    {"dealloc", "v16@0:8", (void *)asset_dealloc},
};
static const InaHostMethod phasset_class_methods[] = {
    {"fetchAssetsWithOptions:", "@24@0:8@16",
     (void *)asset_class_fetch_options},
    {"fetchAssetsWithMediaType:options:", "@32@0:8q16@24",
     (void *)asset_class_fetch_type},
    {"fetchAssetsWithLocalIdentifiers:options:", "@32@0:8@16@24",
     (void *)asset_class_fetch_identifiers},
    {"ina_assetWithContentsOfFile:", "@24@0:8@16",
     (void *)asset_class_with_file},
};
InaHostClassDef ina_def_PHAsset = {
    .methods = {sizeof(phasset_methods) / sizeof(phasset_methods[0]),
                phasset_methods},
    .class_methods = {sizeof(phasset_class_methods) /
                      sizeof(phasset_class_methods[0]),
                      phasset_class_methods},
    .name = "PHAsset", .super_name = "NSObject",
    .instance_size = sizeof(InaAsset),
};

/* ---------------- registration + symbols ---------------- */
__attribute__((constructor)) static void register_avphotos(void) {
    ina_register_host_class(&ina_def_AVAudioSession);
    ina_register_host_class(&ina_def_AVAudioFormat);
    ina_register_host_class(&ina_def_AVAudioPlayer);
    ina_register_host_class(&ina_def_PHPhotoLibrary);
    ina_register_host_class(&ina_def_PHFetchOptions);
    ina_register_host_class(&ina_def_PHFetchResult);
    ina_register_host_class(&ina_def_PHAsset);
}

struct InaSym { const char *name; void *addr; };
#define CLS_SYM(n) {"_OBJC_CLASS_$_" #n, &ina_def_##n.cls}, \
                   {"_OBJC_METACLASS_$_" #n, &ina_def_##n.meta}
#define VAR_SYM(n) {"_" #n, &n}
const struct InaSym ina_avphotos_symbols[] = {
    CLS_SYM(AVAudioSession), CLS_SYM(AVAudioFormat),
    CLS_SYM(AVAudioPlayer), CLS_SYM(PHPhotoLibrary),
    CLS_SYM(PHFetchOptions), CLS_SYM(PHFetchResult), CLS_SYM(PHAsset),
    VAR_SYM(AVErrorDomain),
    VAR_SYM(AVFormatIDKey), VAR_SYM(AVSampleRateKey),
    VAR_SYM(AVNumberOfChannelsKey), VAR_SYM(AVLinearPCMBitDepthKey),
    VAR_SYM(AVLinearPCMIsFloatKey), VAR_SYM(AVLinearPCMIsBigEndianKey),
    VAR_SYM(AVLinearPCMIsNonInterleavedKey),
    VAR_SYM(AVAudioSessionCategoryAmbient),
    VAR_SYM(AVAudioSessionCategorySoloAmbient),
    VAR_SYM(AVAudioSessionCategoryPlayback),
    VAR_SYM(AVAudioSessionCategoryRecord),
    VAR_SYM(AVAudioSessionCategoryPlayAndRecord),
    VAR_SYM(AVAudioSessionCategoryMultiRoute),
    VAR_SYM(AVAudioSessionModeDefault),
    VAR_SYM(AVAudioSessionModeVoiceChat),
    VAR_SYM(AVAudioSessionModeVideoChat),
    VAR_SYM(AVAudioSessionModeGameChat),
    VAR_SYM(AVAudioSessionModeVideoRecording),
    VAR_SYM(AVAudioSessionModeMeasurement),
    VAR_SYM(AVAudioSessionModeMoviePlayback),
    VAR_SYM(AVAudioSessionModeSpokenAudio),
    VAR_SYM(AVAudioSessionInterruptionNotification),
    VAR_SYM(AVAudioSessionRouteChangeNotification),
    VAR_SYM(AVAudioSessionMediaServicesWereResetNotification),
    VAR_SYM(AVAudioSessionSilenceSecondaryAudioHintNotification),
    VAR_SYM(AVAudioSessionInterruptionTypeKey),
    VAR_SYM(AVAudioSessionInterruptionOptionKey),
    VAR_SYM(AVAudioSessionRouteChangeReasonKey),
    VAR_SYM(AVAudioSessionRouteChangePreviousRouteKey),
    VAR_SYM(PHPhotosErrorDomain),
    {"_ina_av_audio_output_available",
     (void *)ina_av_audio_output_available},
    {"_ina_photos_library_path", (void *)ina_photos_library_path},
    {"_ina_photos_authorization_status",
     (void *)ina_photos_authorization_status},
    {NULL, NULL},
};
const int ina_avphotos_symbol_count =
    (int)(sizeof(ina_avphotos_symbols) /
          sizeof(ina_avphotos_symbols[0])) - 1;
