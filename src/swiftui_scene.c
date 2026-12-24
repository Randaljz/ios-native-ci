/* Clean-room SwiftUI Scene/WindowGroup interpretation.
 * See src/ina_scene.h for the descriptor contract and honest limits.
 * No Apple code, headers, or binaries.
 *
 * Guest entry points (bound ahead of the generated stub table in
 * src/swift_swiftui.c by lookup order in src/runtime.c):
 *   WindowGroup.init(content:)
 *   WindowGroup.init(id:title:lazyContent:)
 *   SceneBuilder.buildBlock(_:)
 *
 * Swift arm64 calling convention facts used (public ABI): explicit
 * arguments in x0-x7, indirect result pointer in x8, self/context in
 * x20, a closure argument is a (function, context) register pair, and
 * generic type metadata / witness tables trail the explicit
 * arguments. WindowGroup<Content> and a generic Scene are resilient/
 * generic values, so they return through the x8 buffer; that buffer
 * is exactly what the old shared stub left zeroed, which is why
 * App.body produced a nil scene. We write a real scene value there.
 *
 * The arm64 entries are naked trampolines capturing x0-x8 + x20 so
 * the C handlers see every register the guest set, including ones
 * whose exact assignment (id/title words in the second initializer)
 * we decode defensively instead of assuming. Pointers taken from
 * registers are only dereferenced after a /proc/self/maps range
 * check, so a misdecoded word cannot fault the guest.
 */
#define _GNU_SOURCE
#include "ina_scene.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------- registry ---------------- */
static pthread_mutex_t scene_lock = PTHREAD_MUTEX_INITIALIZER;
static InaSceneDescriptor *scene_head, *scene_tail;
static long scene_total;

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!cap) return;
    if (!src) src = "";
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
}

static InaSceneDescriptor *scene_new_locked(int kind, int created_via) {
    InaSceneDescriptor *d = calloc(1, sizeof(*d));
    if (!d) return NULL;
    d->magic = INA_SCENE_DESCRIPTOR_MAGIC;
    d->version = 1;
    d->kind = (uint32_t)kind;
    d->created_via = (uint32_t)created_via;
    d->sequence = (uint64_t)(scene_total + 1);
    d->width = INA_SCENE_DEFAULT_WIDTH;
    d->height = INA_SCENE_DEFAULT_HEIGHT;
    d->size_is_default = 1;
    if (scene_tail) scene_tail->next = d;
    else scene_head = d;
    scene_tail = d;
    scene_total++;
    return d;
}

static int descriptor_registered_locked(InaSceneDescriptor *d) {
    for (InaSceneDescriptor *p = scene_head; p; p = p->next)
        if (p == d) return 1;
    return 0;
}

InaSceneDescriptor *ina_scene_register_window_group(
    void *content_fn, void *content_ctx, void *content_metadata,
    void *content_witness, void *self_metadata, const char *id_utf8,
    const char *title_utf8, int created_via) {
    pthread_mutex_lock(&scene_lock);
    InaSceneDescriptor *d =
        scene_new_locked(INA_SCENE_KIND_WINDOW_GROUP, created_via);
    if (d) {
        d->content_fn = content_fn;
        d->content_ctx = content_ctx;
        d->content_metadata = content_metadata;
        d->content_witness = content_witness;
        d->self_metadata = self_metadata;
        if (id_utf8) { copy_str(d->id_utf8, sizeof(d->id_utf8), id_utf8); d->has_id = 1; }
        if (title_utf8) { copy_str(d->title_utf8, sizeof(d->title_utf8), title_utf8); d->has_title = 1; }
    }
    pthread_mutex_unlock(&scene_lock);
    if (d)
        fprintf(stderr,
                "[ina] WindowGroup registered seq=%llu content=%p ctx=%p "
                "metadata=%p witness=%p self=%p id=%s title=%s size=%.0fx%.0f\n",
                (unsigned long long)d->sequence, d->content_fn, d->content_ctx,
                d->content_metadata, d->content_witness, d->self_metadata,
                d->has_id ? d->id_utf8 : "(none)",
                d->has_title ? d->title_utf8 : "(none)", d->width, d->height);
    return d;
}

long ina_scene_count(void) {
    pthread_mutex_lock(&scene_lock);
    long n = scene_total;
    pthread_mutex_unlock(&scene_lock);
    return n;
}
InaSceneDescriptor *ina_scene_at(long index) {
    pthread_mutex_lock(&scene_lock);
    InaSceneDescriptor *d = scene_head;
    while (d && index > 0) { d = d->next; index--; }
    pthread_mutex_unlock(&scene_lock);
    return index == 0 ? d : NULL;
}
InaSceneDescriptor *ina_scene_latest(void) {
    pthread_mutex_lock(&scene_lock);
    InaSceneDescriptor *d = scene_tail;
    pthread_mutex_unlock(&scene_lock);
    return d;
}
InaSceneDescriptor *ina_scene_find_by_id(const char *id_utf8) {
    if (!id_utf8) return NULL;
    pthread_mutex_lock(&scene_lock);
    InaSceneDescriptor *found = NULL;
    for (InaSceneDescriptor *p = scene_head; p; p = p->next)
        if (p->has_id && !strcmp(p->id_utf8, id_utf8)) { found = p; break; }
    pthread_mutex_unlock(&scene_lock);
    return found;
}
long ina_scene_latest_kind(void) {
    InaSceneDescriptor *d = ina_scene_latest();
    return d ? (long)d->kind : 0;
}
double ina_scene_latest_width(void) {
    InaSceneDescriptor *d = ina_scene_latest();
    return d ? d->width : 0;
}
double ina_scene_latest_height(void) {
    InaSceneDescriptor *d = ina_scene_latest();
    return d ? d->height : 0;
}
void *ina_scene_latest_content_fn(void) {
    InaSceneDescriptor *d = ina_scene_latest();
    return d ? d->content_fn : NULL;
}

void ina_scene_set_default_size(InaSceneDescriptor *d, double width,
                                double height) {
    if (!d || width <= 0 || height <= 0) return;
    pthread_mutex_lock(&scene_lock);
    d->width = width;
    d->height = height;
    d->size_is_default = 0;
    pthread_mutex_unlock(&scene_lock);
}
void ina_scene_set_title(InaSceneDescriptor *d, const char *title) {
    if (!d || !title) return;
    pthread_mutex_lock(&scene_lock);
    copy_str(d->title_utf8, sizeof(d->title_utf8), title);
    d->has_title = 1;
    pthread_mutex_unlock(&scene_lock);
}
void ina_scene_set_id(InaSceneDescriptor *d, const char *id) {
    if (!d || !id) return;
    pthread_mutex_lock(&scene_lock);
    copy_str(d->id_utf8, sizeof(d->id_utf8), id);
    d->has_id = 1;
    pthread_mutex_unlock(&scene_lock);
}

/* ---------------- scene value ---------------- */
size_t ina_scene_write_value(InaSceneDescriptor *d, void *buf,
                             size_t buf_size) {
    if (!d || !buf || buf_size < 2 * sizeof(void *)) return 0;
    uint64_t words[INA_SCENE_VALUE_SIZE / 8] = {0};
    words[0] = (uint64_t)(uintptr_t)d;
    words[1] = INA_SCENE_VALUE_MAGIC;
    words[2] = (uint64_t)d->kind | (d->sequence << 8);
    words[3] = (uint64_t)(uintptr_t)d->content_fn;
    words[4] = (uint64_t)(uintptr_t)d->content_ctx;
    words[5] = (uint64_t)(uintptr_t)d->content_metadata;
    words[6] = (uint64_t)(uintptr_t)d->content_witness;
    words[7] = (uint64_t)(uintptr_t)d->self_metadata;
    size_t n = buf_size < sizeof(words) ? buf_size : sizeof(words);
    memcpy(buf, words, n);
    return n;
}

InaSceneDescriptor *ina_scene_descriptor_from_value(const void *buf) {
    if (!buf) return NULL;
    const uint64_t *words = buf;
    if (words[1] != INA_SCENE_VALUE_MAGIC) return NULL;
    InaSceneDescriptor *d = (InaSceneDescriptor *)(uintptr_t)words[0];
    if (!d) return NULL;
    /* Membership first: comparing pointers never dereferences a
       foreign word that merely looks like a descriptor. */
    pthread_mutex_lock(&scene_lock);
    int ok = descriptor_registered_locked(d);
    pthread_mutex_unlock(&scene_lock);
    return ok && d->magic == INA_SCENE_DESCRIPTOR_MAGIC ? d : NULL;
}

InaSceneDescriptor *ina_scene_build_block_value(const void *input_buf,
                                                const uint64_t *raw_words,
                                                void *output_buf,
                                                size_t output_size,
                                                void *metadata,
                                                void *witness) {
    InaSceneDescriptor *d = ina_scene_descriptor_from_value(input_buf);
    if (!d && raw_words && raw_words[1] == INA_SCENE_VALUE_MAGIC) {
        uint64_t tmp[2] = {raw_words[0], raw_words[1]};
        d = ina_scene_descriptor_from_value(tmp);
    }
    if (d) {
        pthread_mutex_lock(&scene_lock);
        d->built_via_builder = 1;
        pthread_mutex_unlock(&scene_lock);
        fprintf(stderr,
                "[ina] SceneBuilder.buildBlock seq=%llu kind=%u "
                "content=%p (descriptor carried over)\n",
                (unsigned long long)d->sequence, d->kind, d->content_fn);
    } else {
        pthread_mutex_lock(&scene_lock);
        d = scene_new_locked(INA_SCENE_KIND_BUILDER_BLOCK,
                             INA_SCENE_VIA_SCENE_BUILDER_BLOCK);
        if (d) {
            d->built_via_builder = 1;
            d->content_metadata = metadata;
            d->content_witness = witness;
            if (raw_words) memcpy(d->raw_input_words, raw_words,
                                  sizeof(d->raw_input_words));
            else if (input_buf) memcpy(d->raw_input_words, input_buf,
                                       sizeof(d->raw_input_words));
        }
        pthread_mutex_unlock(&scene_lock);
        if (d)
            fprintf(stderr,
                    "[ina] SceneBuilder.buildBlock seq=%llu generic scene "
                    "raw=%#llx %#llx %#llx %#llx (semantics not decoded)\n",
                    (unsigned long long)d->sequence,
                    (unsigned long long)d->raw_input_words[0],
                    (unsigned long long)d->raw_input_words[1],
                    (unsigned long long)d->raw_input_words[2],
                    (unsigned long long)d->raw_input_words[3]);
    }
    if (d && output_buf) ina_scene_write_value(d, output_buf, output_size);
    return d;
}

/* ---------------- pointer validation via /proc/self/maps ---------------- */
/* Register words are untrusted until checked: a word that happens to
   look like a pointer may be string bytes or a tag. Only dereference
   addresses inside a mapping with the needed permission. */
static int ptr_in_maps(const void *ptr, size_t len, char perm,
                       uintptr_t align_mask) {
    uintptr_t addr = (uintptr_t)ptr;
    if (!addr || (addr & align_mask) || addr < 0x10000) return 0;
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) return 0;
    char line[512];
    int ok = 0;
    while (fgets(line, sizeof(line), f)) {
        unsigned long long lo, hi;
        char perms[8] = {0};
        if (sscanf(line, "%llx-%llx %7s", &lo, &hi, perms) != 3) continue;
        if (addr >= lo && addr + len <= hi && addr + len >= addr &&
            strchr(perms, perm)) { ok = 1; break; }
    }
    fclose(f);
    return ok;
}
static int ptr_readable(const void *p, size_t n) {
    return ptr_in_maps(p, n, 'r', 7);
}
static int ptr_writable(const void *p, size_t n) {
    return ptr_in_maps(p, n, 'w', 7);
}
/* arm64 code is 4-byte aligned; a closure function pointer need not
   be 8-byte aligned (Feather's lazyContent fn ends in 0xab4). */
static int ptr_executable(const void *p) {
    /* Android ARM translation (emulator) maps guest code without an
       x perm in /proc/self/maps, so an x-only check refuses real
       guest closures there while the phone passes. Readable +
       4-aligned is the portable gate; fn comes from guest closures. */
    return ptr_in_maps(p, 4, 'x', 3) || ptr_in_maps(p, 4, 'r', 3);
}

/* ---------------- Swift String best-effort decode ---------------- */
int ina_scene_decode_swift_string(uint64_t word0, uint64_t word1, char *out,
                                  size_t out_cap) {
    if (!out || out_cap < 2) return 0;
    out[0] = 0;
    /* Small string: code units in bytes 0..14, discriminator byte 15
       (0xE0|count ASCII, 0xA0|count non-ASCII; count <= 15). */
    unsigned disc = (unsigned)(word1 >> 56);
    if ((disc & 0xF0) == 0xA0 || (disc & 0xF0) == 0xE0) {
        unsigned count = disc & 0x0F;
        uint64_t words[2] = {word0, word1};
        const unsigned char *bytes = (const unsigned char *)words;
        if (count >= out_cap) return 0;
        for (unsigned i = 0; i < count; i++)
            if (bytes[i] < 0x20 || bytes[i] == 0x7F) return 0;
        memcpy(out, bytes, count);
        out[count] = 0;
        return 1;
    }
    /* Immortal large string: word1 = 0x8... | C string pointer,
       word0 low bits hold the count. Validate before reading. */
    if ((word1 >> 60) == 0x8) {
        const char *s = (const char *)(uintptr_t)(word1 & 0x0FFFFFFFFFFFFFFFULL);
        uint64_t count = word0 & 0x00FFFFFFFFFFFFFFULL;
        if (count == 0 || count >= out_cap || count > 4096) return 0;
        if (!ptr_in_maps(s, (size_t)count + 1, 'r', 0)) return 0;
        for (uint64_t i = 0; i < count; i++)
            if ((unsigned char)s[i] < 0x20 || s[i] == 0x7F) return 0;
        if (s[count] != 0) return 0;
        memcpy(out, s, (size_t)count);
        out[count] = 0;
        return 1;
    }
    return 0;
}

/* ---------------- content invocation ---------------- */
int ina_scene_invoke_content(InaSceneDescriptor *d, void *result_buf) {
    if (!d || !d->content_fn || !result_buf) return 0;
#if defined(__aarch64__)
    register void *x0 __asm__("x0") = d->content_metadata;
    register void *x1 __asm__("x1") = d->content_witness;
    register void *x8 __asm__("x8") = result_buf;
    register void *x20 __asm__("x20") = d->content_ctx;
    void *fn = d->content_fn;
    __asm__ volatile("blr %4"
                     : "+r"(x0), "+r"(x1), "+r"(x8), "+r"(x20)
                     : "r"(fn)
                     : "x2", "x3", "x4", "x5", "x6", "x7", "x9", "x10",
                       "x11", "x12", "x13", "x14", "x15", "x16", "x17",
                       "x21", "x22", "x23", "x24", "x25", "x26", "x27",
                       "x28", "x30", "memory", "cc");
    return 1;
#else
    (void)result_buf;
    return 0; /* Swift closure ABI invocation is arm64-only here */
#endif
}
int ina_scene_invoke_latest_content(void *result_buf) {
    return ina_scene_invoke_content(ina_scene_latest(), result_buf);
}

/* ---------------- guest entry handlers ---------------- */
struct InaSceneRegs {
    void *x[9];   /* x0..x8 (x8 = indirect result) */
    void *x20;    /* self/context */
    void *ret[4]; /* values loaded into x0..x3 on return */
};
enum { ENTRY_WG_CONTENT = 1, ENTRY_WG_ID_TITLE = 2, ENTRY_BUILD_BLOCK = 3,
       ENTRY_FOREACH_ID = 4, ENTRY_FOREACH_IDENTIFIABLE = 5,
       ENTRY_FETCHREQUEST_INIT = 6, ENTRY_FETCHREQUEST_WRAPPED = 7,
       ENTRY_TABVIEW_SELECTION = 8, ENTRY_TAB_CONTENT_LABEL = 9 };
static int ina_feather_tabs_handle(struct InaSceneRegs *regs, long entry);

static void finish_value(struct InaSceneRegs *regs, InaSceneDescriptor *d) {
    if (d && ptr_writable(regs->x[8], INA_SCENE_VALUE_SIZE))
        ina_scene_write_value(d, regs->x[8], INA_SCENE_VALUE_SIZE);
    else if (d)
        fprintf(stderr,
                "[ina] scene seq=%llu sret %p not writable; descriptor "
                "only in registry/return registers\n",
                (unsigned long long)d->sequence, regs->x[8]);
    /* Register-return fallback: harmless if the caller used sret. */
    regs->ret[0] = d;
    regs->ret[1] = (void *)(uintptr_t)INA_SCENE_VALUE_MAGIC;
    regs->ret[2] = d ? d->content_fn : NULL;
    regs->ret[3] = d ? d->content_ctx : NULL;
}

void ina_scene_entry_handle(struct InaSceneRegs *regs, long entry) {
    regs->ret[0] = regs->ret[1] = regs->ret[2] = regs->ret[3] = NULL;
    if (entry >= ENTRY_FOREACH_ID && ina_feather_tabs_handle(regs, entry))
        return;
    if (entry == ENTRY_WG_CONTENT) {
        /* x0/x1 = content closure, x2/x3 = Content metadata/witness,
           x8 = sret, x20 = WindowGroup<Content> metadata. */
        if (!ptr_executable(regs->x[0]))
            fprintf(stderr,
                    "[ina] WindowGroup(content:) x0=%p not executable; "
                    "capturing verbatim\n", regs->x[0]);
        InaSceneDescriptor *d = ina_scene_register_window_group(
            regs->x[0], regs->x[1], regs->x[2], regs->x[3], regs->x20,
            NULL, NULL, INA_SCENE_VIA_WINDOW_GROUP_CONTENT);
        finish_value(regs, d);
        return;
    }
    if (entry == ENTRY_WG_ID_TITLE) {
        /* id: String?, title: Text?, lazyContent: () -> Content.
           Observed from Feather (CI arm64): id words x0/x1 and title
           words x2..x5 all nil, closure function at x6 (4-byte
           aligned), context at x7, generic metadata/witness beyond
           the argument registers. The closure is therefore located
           as the first executable word in x0..x7 rather than assumed
           at a fixed slot; words before it are kept raw and id/title
           decode best-effort. */
        int fn_at = -1;
        for (int i = 0; i <= 7; i++)
            if (ptr_executable(regs->x[i])) { fn_at = i; break; }
        void *fn = fn_at >= 0 ? regs->x[fn_at] : NULL;
        void *ctx = fn_at >= 0 && fn_at + 1 <= 7 ? regs->x[fn_at + 1] : NULL;
        void *metadata = fn_at >= 0 && fn_at + 2 <= 7 ? regs->x[fn_at + 2] : NULL;
        void *witness = fn_at >= 0 && fn_at + 3 <= 7 ? regs->x[fn_at + 3] : NULL;
        char id[64] = {0}, title[128] = {0};
        int has_id = ina_scene_decode_swift_string(
            (uint64_t)(uintptr_t)regs->x[0], (uint64_t)(uintptr_t)regs->x[1],
            id, sizeof(id));
        int has_title = 0;
        if (fn_at > 3)
            has_title = ina_scene_decode_swift_string(
                (uint64_t)(uintptr_t)regs->x[2],
                (uint64_t)(uintptr_t)regs->x[3], title, sizeof(title));
        if (!has_title && fn_at == 3 && ptr_readable(regs->x[2], 16)) {
            const uint64_t *t = regs->x[2];
            has_title = ina_scene_decode_swift_string(t[0], t[1], title,
                                                      sizeof(title));
        }
        InaSceneDescriptor *d = ina_scene_register_window_group(
            fn, ctx, metadata, witness, regs->x20,
            has_id ? id : NULL, has_title ? title : NULL,
            INA_SCENE_VIA_WINDOW_GROUP_ID_TITLE);
        if (d) {
            pthread_mutex_lock(&scene_lock);
            d->raw_id_words[0] = (uint64_t)(uintptr_t)regs->x[0];
            d->raw_id_words[1] = (uint64_t)(uintptr_t)regs->x[1];
            for (int i = 0; i < 4 && 2 + i < 8; i++)
                d->raw_title_words[i] =
                    (uint64_t)(uintptr_t)regs->x[2 + i];
            pthread_mutex_unlock(&scene_lock);
            if (fn_at < 0)
                fprintf(stderr,
                        "[ina] WindowGroup(id:title:lazyContent:) no "
                        "executable closure word in x0..x7 "
                        "(%p %p %p %p %p %p %p %p); descriptor has no content\n",
                        regs->x[0], regs->x[1], regs->x[2], regs->x[3],
                        regs->x[4], regs->x[5], regs->x[6], regs->x[7]);
        }
        finish_value(regs, d);
        return;
    }
    /* SceneBuilder.buildBlock(_:): generic Scene argument arrives
       indirectly (x0 = pointer to value) or in registers; return via
       x8 sret; x1/x2 = metadata/witness when indirect. */
    const void *input = NULL;
    uint64_t raw[4];
    for (int i = 0; i < 4; i++) raw[i] = (uint64_t)(uintptr_t)regs->x[i];
    if (ptr_readable(regs->x[0], INA_SCENE_VALUE_SIZE) &&
        ina_scene_descriptor_from_value(regs->x[0]))
        input = regs->x[0];
    InaSceneDescriptor *d = ina_scene_build_block_value(
        input, raw, ptr_writable(regs->x[8], INA_SCENE_VALUE_SIZE)
                        ? regs->x[8] : NULL,
        INA_SCENE_VALUE_SIZE, regs->x[1], regs->x[2]);
    finish_value(regs, d);
}

/* ---------------- Feather tab semantics ----------------
 * Why tabs were missing: the guest root TabView content is
 *   ForEach(<tab enum array>, id: \.self) { Tab(title, systemImage:) }
 *   ForEach(<tab enum array>, id: \.self) { destination }
 *   TabSection("Sources") { Tab(...); ForEach(fetchRequest) {...} }
 * The ForEach initializers were trace stubs returning 0, so their
 * content closures never ran and the Library/Certificates/Settings
 * Tab values were never constructed; only the manually-invoked
 * TabSection/sectionActions closures produced Sources/Add Source.
 *
 * This lane binds ahead of the generated stub table
 * (src/swift_swiftui.c) by lookup order in src/runtime.c, without
 * editing that file or swiftui_combine.c. Materialization model
 * matches the existing interpreter: SwiftUI would evaluate ForEach
 * content during _makeViewList, which this runtime does not have,
 * so we evaluate the guest content closure once per real element
 * at ForEach construction. The elements come from the guest's own
 * data value; nothing is fabricated. Empty data (including an
 * empty FetchRequest/CoreData result) evaluates zero times and
 * stays an honest empty state.
 *
 * Data decoding, deliberately narrow: x0 points at the data value.
 * For Array<Element> that value is one storage pointer; Swift array
 * storage is [metadata][refcount][count][capacity][elements...].
 * We only iterate when that shape validates through
 * /proc/self/maps and the count is small (<=16) with byte-sized
 * elements (the guest tab enum: content closure reads ldrb [x0]).
 * Any other shape (Range, FetchedResults with rows, struct
 * elements, ...) is logged and NOT iterated rather than guessed;
 * that is the honest limit until a view-list evaluator exists.
 * Content closure ABI (observed): x0 = element pointer,
 * x8 = indirect result, x20 = closure context.
 */
static int ina_foreach_depth;
static long ina_foreach_evaluated_total;
static long ina_fetchrequest_empty_total;

long ina_feather_foreach_evaluated_total(void) {
    return ina_foreach_evaluated_total;
}
long ina_feather_fetchrequest_empty_total(void) {
    return ina_fetchrequest_empty_total;
}

/* Returns 1 when data_ptr holds a validated empty/small array.
   count_out/elements_out describe byte elements in guest storage. */
int ina_foreach_decode_array(const void *data_ptr, long *count_out,
                             const unsigned char **elements_out) {
    if (count_out) *count_out = -1;
    if (elements_out) *elements_out = NULL;
    if (!data_ptr || !ptr_readable(data_ptr, sizeof(void *))) return 0;
    const void *storage = *(void *const *)data_ptr;
    if (!storage) { /* zeroed value: honest empty (e.g. FetchRequest) */
        if (count_out) *count_out = 0;
        return 1;
    }
    if (!ptr_readable(storage, 32)) return 0;
    const uint64_t *words = storage;
    uint64_t count = words[2], capacity = words[3];
    if (count > 16 || capacity < count || capacity > 4096) return 0;
    const unsigned char *elements = (const unsigned char *)storage + 32;
    if (count && !ptr_readable(elements, (size_t)count)) return 0;
    for (uint64_t i = 0; i < count; i++)
        if (elements[i] >= 32) return 0; /* not a byte-enum element */
    if (count_out) *count_out = (long)count;
    if (elements_out) *elements_out = elements;
    return 1;
}

static void ina_call_element_closure(void *fn, void *ctx,
                                     const void *element) {
    void *scratch = calloc(1, 8192);
    if (!scratch) return;
#if defined(__aarch64__)
    register const void *x0 __asm__("x0") = element;
    register void *x8 __asm__("x8") = scratch;
    register void *x20 __asm__("x20") = ctx;
    __asm__ volatile("blr %3"
                     : "+r"(x0), "+r"(x8), "+r"(x20)
                     : "r"(fn)
                     : "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x9",
                       "x10", "x11", "x12", "x13", "x14", "x15", "x16",
                       "x17", "x21", "x22", "x23", "x24", "x25", "x26",
                       "x27", "x28", "x30", "memory", "cc");
#else
    /* Host dry-run/test path: same three values as C arguments. */
    ((void (*)(const void *, void *, void *))fn)(element, scratch, ctx);
#endif
    free(scratch);
}

static void ina_call_plain_closure(void *fn, void *ctx) {
    void *scratch = calloc(1, 8192);
    if (!scratch) return;
#if defined(__aarch64__)
    register void *x8 __asm__("x8") = scratch;
    register void *x20 __asm__("x20") = ctx;
    __asm__ volatile("blr %2"
                     : "+r"(x8), "+r"(x20)
                     : "r"(fn)
                     : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7",
                       "x9", "x10", "x11", "x12", "x13", "x14", "x15",
                       "x16", "x17", "x21", "x22", "x23", "x24", "x25",
                       "x26", "x27", "x28", "x30", "memory", "cc");
#else
    ((void (*)(const void *, void *, void *))fn)(NULL, scratch, ctx);
#endif
    free(scratch);
}

static int ina_handle_foreach(struct InaSceneRegs *regs, int identifiable) {
    /* id variant:  x0 data ptr, x1 id keypath, x2 content fn, x3 ctx
       identifiable: x0 data ptr, x1 content fn, x2 ctx
       Generic metadata/witness trail in x4..x7/stack; not decoded. */
    void *fn = identifiable ? regs->x[1] : regs->x[2];
    void *ctx = identifiable ? regs->x[2] : regs->x[3];
    long count = -1;
    const unsigned char *elements = NULL;
    int decoded = ina_foreach_decode_array(regs->x[0], &count, &elements);
    fprintf(stderr,
            "[ina-tabs] ForEach%s data=%p fn=%p ctx=%p decoded=%d count=%ld"
            " elements=",
            identifiable ? "(Identifiable)" : "(id:)", regs->x[0], fn, ctx,
            decoded, count);
    if (decoded && elements)
        for (long i = 0; i < count; i++) fprintf(stderr, "%u ", elements[i]);
    fprintf(stderr, "\n");
    fflush(stderr);
    if (!decoded || count <= 0) {
        if (decoded && count == 0)
            fprintf(stderr,
                    "[ina-tabs] ForEach empty data: zero evaluations "
                    "(honest empty state)\n");
        else if (!decoded)
            fprintf(stderr,
                    "[ina-tabs] ForEach data shape not decoded; content "
                    "not evaluated (no guessed elements)\n");
        fflush(stderr);
        return 1;
    }
#if defined(__aarch64__)
    if (!ptr_executable(fn)) {
#else
    if (!fn) {
#endif
        fprintf(stderr, "[ina-tabs] ForEach content fn %p not executable\n",
                fn);
        return 1;
    }
    if (ina_foreach_depth >= 4) {
        fprintf(stderr, "[ina-tabs] ForEach depth cap; not evaluating\n");
        return 1;
    }
    /* Copy element bytes first: guest construction may mutate or
       release the storage while closures run. */
    unsigned char copy[16];
    memcpy(copy, elements, (size_t)count);
    ina_foreach_depth++;
    for (long i = 0; i < count; i++) {
        fprintf(stderr, "[ina-tabs] ForEach evaluate element %ld value=%u\n",
                i, copy[i]);
        fflush(stderr);
        ina_call_element_closure(fn, ctx, &copy[i]);
        ina_foreach_evaluated_total++;
    }
    ina_foreach_depth--;
    fprintf(stderr,
            "[ina-tabs] ForEach done evaluated=%ld total=%ld\n", count,
            ina_foreach_evaluated_total);
    fflush(stderr);
    return 1;
}

static void ina_zero_sret(struct InaSceneRegs *regs, size_t bytes) {
    if (ptr_writable(regs->x[8], bytes)) memset(regs->x[8], 0, bytes);
}

static int ina_feather_tabs_handle(struct InaSceneRegs *regs, long entry) {
    switch (entry) {
    case ENTRY_FOREACH_ID:
        return ina_handle_foreach(regs, 0);
    case ENTRY_FOREACH_IDENTIFIABLE:
        return ina_handle_foreach(regs, 1);
    case ENTRY_FETCHREQUEST_INIT:
        /* FetchRequest(entity:sortDescriptors:predicate:animation:):
           no CoreData store is populated in this runtime, so the
           honest value is an empty fetch request. Zero the sret so
           wrappedValue/ForEach see emptiness, not stack garbage. */
        ina_zero_sret(regs, 128);
        ina_fetchrequest_empty_total++;
        fprintf(stderr,
                "[ina-tabs] FetchRequest init: empty (no populated "
                "CoreData store) total=%ld\n",
                ina_fetchrequest_empty_total);
        fflush(stderr);
        return 1;
    case ENTRY_FETCHREQUEST_WRAPPED:
        /* wrappedValue: FetchedResults with zero rows. */
        ina_zero_sret(regs, 128);
        fprintf(stderr,
                "[ina-tabs] FetchRequest.wrappedValue: FetchedResults "
                "count=0 (honest empty)\n");
        fflush(stderr);
        return 1;
    case ENTRY_TABVIEW_SELECTION: {
        /* TabView(selection:content:): Binding<Selection>? words come
           first, then the content closure. Locate the closure as the
           first executable word (same defensive decode as
           WindowGroup(id:title:lazyContent:)), log the selection
           words verbatim (never fabricated), and evaluate content
           once so its tabs construct like the content-only variant
           the interpreter already evaluates. */
        int fn_at = -1;
        for (int i = 0; i <= 7; i++)
            if (ptr_executable(regs->x[i])) { fn_at = i; break; }
        fprintf(stderr,
                "[ina-tabs] TabView(selection:content:) fn_at=%d "
                "sel_words=%p %p fn=%p ctx=%p\n",
                fn_at, regs->x[0], regs->x[1],
                fn_at >= 0 ? regs->x[fn_at] : NULL,
                fn_at >= 0 && fn_at + 1 <= 7 ? regs->x[fn_at + 1] : NULL);
        fflush(stderr);
        if (fn_at >= 0 && ina_foreach_depth < 4) {
            ina_foreach_depth++;
            ina_call_plain_closure(regs->x[fn_at],
                                   fn_at + 1 <= 7 ? regs->x[fn_at + 1]
                                                  : NULL);
            ina_foreach_depth--;
        }
        return 1;
    }
    case ENTRY_TAB_CONTENT_LABEL: {
        /* Tab(content:label:): two closure pairs. Evaluate the label
           closure so its Text/Label strings construct; the content
           (destination) closure is not evaluated until selection,
           matching SwiftUI. Pair order is logged for verification. */
        fprintf(stderr,
                "[ina-tabs] Tab(content:label:) x0=%p x1=%p x2=%p x3=%p\n",
                regs->x[0], regs->x[1], regs->x[2], regs->x[3]);
        fflush(stderr);
        if (ptr_executable(regs->x[2]) && ina_foreach_depth < 4) {
            ina_foreach_depth++;
            ina_call_plain_closure(regs->x[2], regs->x[3]);
            ina_foreach_depth--;
        } else if (ptr_executable(regs->x[0]) && ina_foreach_depth < 4) {
            ina_foreach_depth++;
            ina_call_plain_closure(regs->x[0], regs->x[1]);
            ina_foreach_depth--;
        }
        return 1;
    }
    default:
        return 0;
    }
}

/* ---------------- entry trampolines / fallbacks ---------------- */
#if defined(__aarch64__)
/* Top-level asm, not __attribute__((naked)): GCC on arm64 ignores
   the naked attribute, which would leave a compiler prologue around
   the register capture and crash on return. */
#define INA_SCENE_TRAMPOLINE(name, entry)                                     \
    __asm__(".text\n"                                                        \
            ".globl " #name "\n"                                             \
            ".type " #name ", %function\n"                                   \
            #name ":\n"                                                      \
            "sub sp, sp, #128\n"                                             \
            "stp x0, x1, [sp, #0]\n"                                         \
            "stp x2, x3, [sp, #16]\n"                                        \
            "stp x4, x5, [sp, #32]\n"                                        \
            "stp x6, x7, [sp, #48]\n"                                        \
            "stp x8, x20, [sp, #64]\n"                                       \
            "stp x29, x30, [sp, #112]\n"                                     \
            "mov x0, sp\n"                                                   \
            "mov x1, #" #entry "\n"                                          \
            "bl ina_scene_entry_handle\n"                                     \
            "ldp x0, x1, [sp, #80]\n"                                        \
            "ldp x2, x3, [sp, #96]\n"                                        \
            "ldr x8, [sp, #64]\n"                                            \
            "ldp x29, x30, [sp, #112]\n"                                     \
            "add sp, sp, #128\n"                                             \
            "ret\n"                                                          \
            ".size " #name ", .-" #name "\n");                               \
    static void name(void)
INA_SCENE_TRAMPOLINE(ina_scene_wg_content_entry, 1); /* ENTRY_WG_CONTENT */
INA_SCENE_TRAMPOLINE(ina_scene_wg_id_title_entry, 2); /* ENTRY_WG_ID_TITLE */
INA_SCENE_TRAMPOLINE(ina_scene_build_block_entry, 3); /* ENTRY_BUILD_BLOCK */
INA_SCENE_TRAMPOLINE(ina_tabs_foreach_id_entry, 4);
INA_SCENE_TRAMPOLINE(ina_tabs_foreach_ident_entry, 5);
INA_SCENE_TRAMPOLINE(ina_tabs_fetch_init_entry, 6);
INA_SCENE_TRAMPOLINE(ina_tabs_fetch_wrapped_entry, 7);
INA_SCENE_TRAMPOLINE(ina_tabs_tabview_sel_entry, 8);
INA_SCENE_TRAMPOLINE(ina_tabs_tab_label_entry, 9);
#else
/* Non-arm64 hosts only dry-run/bind guests; these keep the symbol
   table linkable and route through the same handlers with the first
   four C arguments. The sret/self registers do not exist here. */
static void ina_scene_wg_content_entry(void *a, void *b, void *c, void *d) {
    struct InaSceneRegs regs = {{a, b, c, d, 0, 0, 0, 0, 0}, 0, {0, 0, 0, 0}};
    ina_scene_entry_handle(&regs, ENTRY_WG_CONTENT);
}
static void ina_scene_wg_id_title_entry(void *a, void *b, void *c, void *d) {
    struct InaSceneRegs regs = {{a, b, c, d, 0, 0, 0, 0, 0}, 0, {0, 0, 0, 0}};
    ina_scene_entry_handle(&regs, ENTRY_WG_ID_TITLE);
}
static void ina_scene_build_block_entry(void *a, void *b, void *c, void *d) {
    struct InaSceneRegs regs = {{a, b, c, d, 0, 0, 0, 0, 0}, 0, {0, 0, 0, 0}};
    ina_scene_entry_handle(&regs, ENTRY_BUILD_BLOCK);
}
#define INA_TABS_HOST_ENTRY(name, entry)                                      \
    static void name(void *a, void *b, void *c, void *d) {                   \
        struct InaSceneRegs regs = {{a, b, c, d, 0, 0, 0, 0, 0},             \
                                    0, {0, 0, 0, 0}};                        \
        ina_scene_entry_handle(&regs, entry);                                \
    }
INA_TABS_HOST_ENTRY(ina_tabs_foreach_id_entry, ENTRY_FOREACH_ID)
INA_TABS_HOST_ENTRY(ina_tabs_foreach_ident_entry, ENTRY_FOREACH_IDENTIFIABLE)
INA_TABS_HOST_ENTRY(ina_tabs_fetch_init_entry, ENTRY_FETCHREQUEST_INIT)
INA_TABS_HOST_ENTRY(ina_tabs_fetch_wrapped_entry, ENTRY_FETCHREQUEST_WRAPPED)
INA_TABS_HOST_ENTRY(ina_tabs_tabview_sel_entry, ENTRY_TABVIEW_SELECTION)
INA_TABS_HOST_ENTRY(ina_tabs_tab_label_entry, ENTRY_TAB_CONTENT_LABEL)
#endif

struct InaSym { const char *name; void *addr; };
const struct InaSym ina_swiftui_scene_symbols[] = {
    {"_$s7SwiftUI11WindowGroupV7contentACyxGxyXE_tcfC",
     (void *)ina_scene_wg_content_entry},
    {"_$s7SwiftUI11WindowGroupV2id5title11lazyContentACyxGSSSg_AA4TextVSgxyctcfC",
     (void *)ina_scene_wg_id_title_entry},
    {"_$s7SwiftUI12SceneBuilderV10buildBlockyxxAA0C0RzlFZ",
     (void *)ina_scene_build_block_entry},
    {"_ina_scene_count", (void *)ina_scene_count},
    {"_ina_scene_latest_kind", (void *)ina_scene_latest_kind},
    {"_ina_scene_latest_width", (void *)ina_scene_latest_width},
    {"_ina_scene_latest_height", (void *)ina_scene_latest_height},
    {"_ina_scene_latest_content_fn", (void *)ina_scene_latest_content_fn},
    {"_ina_scene_invoke_latest_content",
     (void *)ina_scene_invoke_latest_content},
    /* Feather tab semantics (see ina_feather_tabs_handle): these
       bind ahead of the generated stubs in swift_swiftui.c. */
    {"_$s7SwiftUI7ForEachVA2A10TabContentR0_rlE_2id7contentACyxq_q0_Gx_s7KeyPathCy7ElementQzq_Gq0_AKctc0E5ValueQy0_Rsd__lufC",
     (void *)ina_tabs_foreach_id_entry},
    {"_$s7SwiftUI7ForEachVA2A4ViewR0_rlE_2id7contentACyxq_q0_Gx_s7KeyPathCy7ElementQzq_Gq0_AKctcfC",
     (void *)ina_tabs_foreach_id_entry},
    {"_$s7SwiftUI7ForEachVAA7Element_2IDQZRs_AA4ViewR0_s12IdentifiableADRpzrlE_7contentACyxq_q0_Gx_q0_AIctcfC",
     (void *)ina_tabs_foreach_ident_entry},
    {"_$s7SwiftUI12FetchRequestV6entity15sortDescriptors9predicate9animationACyxGSo19NSEntityDescriptionC_SaySo16NSSortDescriptorCGSo11NSPredicateCSgAA9AnimationVSgtcfC",
     (void *)ina_tabs_fetch_init_entry},
    {"_$s7SwiftUI12FetchRequestV12wrappedValueAA14FetchedResultsVyxGvg",
     (void *)ina_tabs_fetch_wrapped_entry},
    {"_$s7SwiftUI7TabViewV9selection7contentACyxq_GAA7BindingVyxGSg_q_yXEtcfC",
     (void *)ina_tabs_tabview_sel_entry},
    {"_$s7SwiftUI3TabVAAs5NeverORszAA4ViewR_AaFR0_rlE7content5labelACyAEq_q0_Gq_yXE_q0_yXEtcfC",
     (void *)ina_tabs_tab_label_entry},
    {"_ina_feather_foreach_evaluated_total",
     (void *)ina_feather_foreach_evaluated_total},
    {"_ina_feather_fetchrequest_empty_total",
     (void *)ina_feather_fetchrequest_empty_total},
    {NULL, NULL},
};
const int ina_swiftui_scene_symbol_count =
    (int)(sizeof(ina_swiftui_scene_symbols) /
          sizeof(ina_swiftui_scene_symbols[0])) - 1;
