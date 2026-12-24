/* Clean-room SwiftUI Scene/WindowGroup descriptor registry.
 *
 * This is the contract between the Scene lane (this file +
 * swiftui_scene.c) and the view-tree/render lanes: when guest Swift
 * code evaluates `App.body` and constructs a WindowGroup, the
 * initializer below captures the content closure (function + context),
 * the generic Content metadata/witness pointers, and any id/title it
 * can decode, registers an InaSceneDescriptor, and writes a real
 * scene value into the caller's indirect-result (sret) buffer instead
 * of leaving it zeroed. Consumers read the descriptor back either
 * from that value buffer (ina_scene_descriptor_from_value) or from
 * the registry (ina_scene_latest / ina_scene_at), then invoke the
 * content closure themselves when they are ready to build a view
 * tree (ina_scene_invoke_content).
 *
 * No Apple code, headers, or binaries. Layouts here are our own;
 * the only guest-facing ABI facts used are the public Swift arm64
 * calling convention (arguments x0-x7, indirect result x8, self/
 * context x20, closure = function+context pair, generic metadata/
 * witness tables as trailing arguments) and the public Swift
 * small-string discriminator shape.
 *
 * HONEST LIMITS:
 * - Only WindowGroup (both imported initializers) and
 *   SceneBuilder.buildBlock are interpreted. Other Scene types that
 *   pass through buildBlock are registered as generic descriptors
 *   carrying their raw input words; their semantics are not decoded.
 * - The content closure is captured, not executed, by this lane:
 *   executing it builds the guest's root view, which is the
 *   view-tree lane's job. ina_scene_invoke_content exists for that
 *   lane and is arm64-only (returns 0 elsewhere).
 * - id/title decoding is best-effort: Swift small strings and
 *   immortal C strings decode; heap/bridged strings and Text values
 *   are stored raw (raw_id_words/raw_title_words) with has_id/
 *   has_title clear rather than guessed.
 * - Default size is the device size this runtime already renders
 *   (440x956) until a modifier lane calls ina_scene_set_default_size.
 */
#ifndef INA_SCENE_H
#define INA_SCENE_H
#include <stddef.h>
#include <stdint.h>

#define INA_SCENE_VALUE_MAGIC 0x696e615363656e65ULL /* "inaScene" */
#define INA_SCENE_DESCRIPTOR_MAGIC 0x696e615363446573ULL /* "inaScDes" */
/* Bytes of scene value we write into the sret buffer. The fake
   metadata value-witness size used across this runtime is 64, so the
   whole descriptor reference fits inside one guest value copy. */
#define INA_SCENE_VALUE_SIZE 64
#define INA_SCENE_DEFAULT_WIDTH 440.0
#define INA_SCENE_DEFAULT_HEIGHT 956.0

enum InaSceneKind {
    INA_SCENE_KIND_UNKNOWN = 0,
    INA_SCENE_KIND_WINDOW_GROUP = 1,
    INA_SCENE_KIND_BUILDER_BLOCK = 2 /* non-WindowGroup scene via buildBlock */
};
enum InaSceneCreatedVia {
    INA_SCENE_VIA_UNKNOWN = 0,
    INA_SCENE_VIA_WINDOW_GROUP_CONTENT = 1,    /* WindowGroup(content:) */
    INA_SCENE_VIA_WINDOW_GROUP_ID_TITLE = 2,   /* WindowGroup(id:title:lazyContent:) */
    INA_SCENE_VIA_SCENE_BUILDER_BLOCK = 3,     /* SceneBuilder.buildBlock(_:) */
    INA_SCENE_VIA_HOST_API = 4                 /* ina_scene_register_window_group */
};

typedef struct InaSceneDescriptor {
    uint64_t magic;              /* INA_SCENE_DESCRIPTOR_MAGIC */
    uint32_t version;            /* 1 */
    uint32_t kind;               /* enum InaSceneKind */
    uint64_t sequence;           /* 1-based registration order */
    uint32_t created_via;        /* enum InaSceneCreatedVia */
    uint32_t built_via_builder;  /* SceneBuilder.buildBlock saw this value */
    void *content_fn;            /* Swift closure function, or NULL */
    void *content_ctx;           /* Swift closure context, or NULL */
    void *content_metadata;      /* generic Content metadata (raw, not derefed) */
    void *content_witness;       /* Content conformance witness (raw) */
    void *self_metadata;         /* x20 at init: WindowGroup<Content> metadata (raw) */
    char id_utf8[64];
    char title_utf8[128];
    int has_id;
    int has_title;
    double width;                /* window size in points */
    double height;
    int size_is_default;         /* 1 until ina_scene_set_default_size */
    uint64_t raw_id_words[2];    /* undecided id argument words, verbatim */
    uint64_t raw_title_words[4]; /* undecided title argument words, verbatim */
    uint64_t raw_input_words[4]; /* buildBlock generic input, verbatim */
    struct InaSceneDescriptor *next;
} InaSceneDescriptor;

/* Register a WindowGroup descriptor. id_utf8/title_utf8 may be NULL.
   Returns the registry-owned descriptor (never freed). */
InaSceneDescriptor *ina_scene_register_window_group(
    void *content_fn, void *content_ctx, void *content_metadata,
    void *content_witness, void *self_metadata, const char *id_utf8,
    const char *title_utf8, int created_via);

/* Registry access for view-tree/render consumers. */
long ina_scene_count(void);
InaSceneDescriptor *ina_scene_at(long index); /* 0-based, NULL out of range */
InaSceneDescriptor *ina_scene_latest(void);
InaSceneDescriptor *ina_scene_find_by_id(const char *id_utf8);

/* Scene value <-> descriptor. The value layout (INA_SCENE_VALUE_SIZE
   bytes) is: [0]=descriptor*, [1]=INA_SCENE_VALUE_MAGIC,
   [2]=kind | sequence<<8, [3]=content_fn, [4]=content_ctx,
   [5]=content_metadata, [6]=content_witness, [7]=self_metadata.
   ina_scene_write_value writes at most buf_size bytes and returns
   bytes written (0 if buf/descriptor invalid).
   ina_scene_descriptor_from_value validates magic + registry
   membership and returns NULL for a zeroed/foreign buffer. */
size_t ina_scene_write_value(InaSceneDescriptor *descriptor, void *buf,
                             size_t buf_size);
InaSceneDescriptor *ina_scene_descriptor_from_value(const void *buf);

/* SceneBuilder.buildBlock core: copies the input scene value to the
   output buffer. If the input is one of our values, the same
   descriptor is carried over and marked built_via_builder; otherwise
   a generic descriptor is registered from the raw input words.
   input_buf may be NULL when the value arrived in registers, in
   which case raw_words (4 words) describe it. Returns descriptor. */
InaSceneDescriptor *ina_scene_build_block_value(const void *input_buf,
                                                const uint64_t *raw_words,
                                                void *output_buf,
                                                size_t output_size,
                                                void *metadata,
                                                void *witness);

/* Modifier-lane setters (defaultSize / title / id overrides). */
void ina_scene_set_default_size(InaSceneDescriptor *descriptor, double width,
                                double height);
void ina_scene_set_title(InaSceneDescriptor *descriptor, const char *title);
void ina_scene_set_id(InaSceneDescriptor *descriptor, const char *id);

/* Invoke the captured content closure with an indirect-result buffer
   for the root view value: arm64 sets x20=content_ctx, x8=result_buf,
   x0=content_metadata, x1=content_witness and calls content_fn.
   Returns 1 if called, 0 if no closure or not arm64. The caller owns
   result_buf and must size it for the root view type; a root view
   returned in registers instead of via sret will not land in it. */
int ina_scene_invoke_content(InaSceneDescriptor *descriptor, void *result_buf);

/* Best-effort Swift String decode of a two-word value (small string
   or immortal C string). Returns 1 and fills out on success. */
int ina_scene_decode_swift_string(uint64_t word0, uint64_t word1, char *out,
                                  size_t out_cap);

/* Scalar accessors exported to guests (see guest/ina_scene.h). */
long ina_scene_latest_kind(void);
double ina_scene_latest_width(void);
double ina_scene_latest_height(void);
void *ina_scene_latest_content_fn(void);
int ina_scene_invoke_latest_content(void *result_buf);

#endif
