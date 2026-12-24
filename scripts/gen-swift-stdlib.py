#!/usr/bin/env python3
"""Generate src/swift_stdlib.c from a missing-symbol list.

Clean-room: every implementation below is our own, written against the
public Swift runtime entry-point names. No Apple code or bytes.

Usage:
    python3 scripts/gen-swift-stdlib.py [--input /tmp/feather/miss-stdlib.txt]
                                        [--output src/swift_stdlib.c]

Classification (each input name lands in exactly one bucket):
  real     - individually mapped implementation: _swift runtime entry
             points, type-metadata accessors (suffix Ma, each returning
             its own static descriptor), value-witness tables (suffix
             WV, basic trivial/object/function witnesses), and a small
             set of safe String/Array/Dictionary/Bool/Hasher/Encoding
             helpers listed in HELPER_IMPLS.
  metadata - data symbols (protocol/nominal/conformance/witness-table
             descriptors: suffixes Mp Tl Tb Tn Mn Mf ML Mc WP VN TL ON
             Mo, plus the _swift_async_extendedFramePointerFlags data
             word). Each gets its own zeroed static descriptor, so
             addresses are unique per symbol. Contents are NOT a real
             descriptor layout; that limitation is documented in the
             generated file.
  default  - every other Swift function: one shared handler returning
             a zeroed two-word result (0/NULL). No semantics claimed.
"""
import argparse
import pathlib
import sys

# --------------------------------------------------------------------------
# _swift runtime entry points -> implementation function in the C template.
# --------------------------------------------------------------------------
SWIFT_IMPLS = {
    "_swift_allocBox": "ina_stdlib_alloc_box",
    "_swift_allocEmptyBox": "ina_stdlib_alloc_box",
    "_swift_allocError": "ina_stdlib_alloc_error",
    "_swift_allocateGenericClassMetadata": "ina_stdlib_alloc_generic_class_metadata",
    "_swift_allocateGenericValueMetadata": "ina_stdlib_alloc_generic_value_metadata",
    "_swift_arrayDestroy": "ina_stdlib_array_noop",
    "_swift_arrayInitWithCopy": "ina_stdlib_array_init_noop",
    "_swift_arrayInitWithTakeBackToFront": "ina_stdlib_array_init_noop",
    "_swift_arrayInitWithTakeFrontToBack": "ina_stdlib_array_init_noop",
    "_swift_beginAccess": "ina_stdlib_noop",
    "_swift_bridgeObjectRelease_n": "ina_stdlib_bridge_release_n",
    "_swift_bridgeObjectRetain_n": "ina_stdlib_bridge_retain_n",
    "_swift_bufferAllocate": "ina_stdlib_buffer_allocate",
    "_swift_checkMetadataState": "ina_stdlib_check_metadata_state",
    "_swift_conformsToProtocol": "ina_stdlib_conforms_to_protocol",
    "_swift_coroFrameAlloc": "ina_stdlib_coro_frame_alloc",
    "_swift_deallocClassInstance": "ina_stdlib_dealloc_instance",
    "_swift_deallocPartialClassInstance": "ina_stdlib_dealloc_instance",
    "_swift_dynamicCast": "ina_stdlib_dynamic_cast",
    "_swift_dynamicCastClass": "ina_stdlib_dynamic_cast_class",
    "_swift_dynamicCastClassUnconditional": "ina_stdlib_dynamic_cast_class",
    "_swift_dynamicCastMetatype": "ina_stdlib_dynamic_cast_metatype",
    "_swift_dynamicCastObjCClass": "ina_stdlib_dynamic_cast_class",
    "_swift_dynamicCastObjCClassUnconditional": "ina_stdlib_dynamic_cast_class",
    "_swift_dynamicCastObjCProtocolConditional": "ina_stdlib_dynamic_cast_protocol",
    "_swift_dynamicCastObjCProtocolUnconditional": "ina_stdlib_dynamic_cast_protocol",
    "_swift_endAccess": "ina_stdlib_noop",
    "_swift_errorRelease": "ina_stdlib_release_one",
    "_swift_errorRetain": "ina_stdlib_retain_one",
    "_swift_getAssociatedConformanceWitness": "ina_stdlib_return_null",
    "_swift_getAssociatedTypeWitness": "ina_stdlib_return_null",
    "_swift_getAtKeyPath": "ina_stdlib_return_null",
    "_swift_getDynamicType": "ina_stdlib_get_dynamic_type",
    "_swift_getEnumCaseMultiPayload": "ina_stdlib_enum_tag_zero",
    "_swift_getEnumTagSinglePayloadGeneric": "ina_stdlib_enum_tag_zero",
    "_swift_getErrorValue": "ina_stdlib_get_error_value",
    "_swift_getExistentialTypeMetadata": "ina_stdlib_get_existential_metadata",
    "_swift_getExtendedExistentialTypeMetadata": "ina_stdlib_get_existential_metadata",
    "_swift_getForeignTypeMetadata": "ina_stdlib_get_foreign_metadata",
    "_swift_getFunctionReplacement": "ina_stdlib_get_function_replacement",
    "_swift_getFunctionTypeMetadata": "ina_stdlib_get_function_metadata",
    "_swift_getFunctionTypeMetadata0": "ina_stdlib_get_function_metadata0",
    "_swift_getFunctionTypeMetadata1": "ina_stdlib_get_function_metadata1",
    "_swift_getFunctionTypeMetadata2": "ina_stdlib_get_function_metadata2",
    "_swift_getGenericMetadata": "ina_stdlib_get_generic_metadata",
    "_swift_getInitializedObjCClass": "ina_stdlib_identity",
    "_swift_getKeyPath": "ina_stdlib_get_key_path",
    "_swift_getMetatypeMetadata": "ina_stdlib_get_metatype_metadata",
    "_swift_getObjCClassFromMetadata": "ina_stdlib_get_objc_class_from_metadata",
    "_swift_getObjCClassMetadata": "ina_stdlib_get_objc_class_metadata",
    "_swift_getObjectType": "ina_stdlib_get_object_type",
    "_swift_getOpaqueTypeConformance": "ina_stdlib_return_null",
    "_swift_getOpaqueTypeMetadata": "ina_stdlib_get_opaque_metadata",
    "_swift_getSingletonMetadata": "ina_stdlib_get_singleton_metadata",
    "_swift_getTupleTypeLayout": "ina_stdlib_get_tuple_metadata",
    "_swift_getTupleTypeLayout2": "ina_stdlib_get_tuple_metadata2",
    "_swift_getTupleTypeLayout3": "ina_stdlib_get_tuple_metadata3",
    "_swift_getTupleTypeMetadata": "ina_stdlib_get_tuple_metadata",
    "_swift_getTupleTypeMetadata2": "ina_stdlib_get_tuple_metadata2",
    "_swift_getTupleTypeMetadata3": "ina_stdlib_get_tuple_metadata3",
    "_swift_getTypeByMangledNameInContext": "ina_stdlib_type_by_mangled_name",
    "_swift_getTypeByMangledNameInContextInMetadataState": "ina_stdlib_type_by_mangled_name",
    "_swift_getWitnessTable": "ina_stdlib_get_witness_table",
    "_swift_initClassMetadata2": "ina_stdlib_init_metadata",
    "_swift_initEnumMetadataMultiPayload": "ina_stdlib_init_metadata",
    "_swift_initEnumMetadataSingleCase": "ina_stdlib_init_metadata",
    "_swift_initEnumMetadataSinglePayload": "ina_stdlib_init_metadata",
    "_swift_initStackObject": "ina_stdlib_init_static_object",
    "_swift_initStaticObject": "ina_stdlib_init_static_object",
    "_swift_initStructMetadata": "ina_stdlib_init_metadata",
    "_swift_isClassType": "ina_stdlib_is_class_type",
    "_swift_isEscapingClosureAtFileLocation": "ina_stdlib_return_zero",
    "_swift_isUniquelyReferencedNonObjC_nonNull": "ina_stdlib_is_unique_direct",
    "_swift_isUniquelyReferencedNonObjC_nonNull_bridgeObject": "ina_stdlib_is_unique_direct",
    "_swift_isUniquelyReferenced_native": "ina_stdlib_is_unique_direct",
    "_swift_isUniquelyReferenced_nonNull_bridgeObject": "ina_stdlib_is_unique_direct",
    "_swift_isUniquelyReferenced_nonNull_native": "ina_stdlib_is_unique_direct",
    "_swift_makeBoxUnique": "ina_stdlib_make_box_unique",
    "_swift_modifyAtWritableKeyPath": "ina_stdlib_modify_key_path",
    "_swift_projectBox": "ina_stdlib_project_box",
    "_swift_release_n": "ina_stdlib_release_n",
    "_swift_retain_n": "ina_stdlib_retain_n",
    "_swift_setAtWritableKeyPath": "ina_stdlib_noop",
    "_swift_setDeallocating": "ina_stdlib_set_deallocating",
    "_swift_slowAlloc": "ina_stdlib_slow_alloc",
    "_swift_slowDealloc": "ina_stdlib_slow_dealloc",
    "_swift_stdlib_isStackAllocationSafe": "ina_stdlib_is_stack_allocation_safe",
    "_swift_stdlib_random": "ina_stdlib_random",
    "_swift_storeEnumTagMultiPayload": "ina_stdlib_noop",
    "_swift_storeEnumTagSinglePayloadGeneric": "ina_stdlib_noop",
    "_swift_unexpectedError": "ina_stdlib_noop",
    "_swift_unknownObjectRelease_n": "ina_stdlib_bridge_release_n",
    "_swift_unknownObjectRetain_n": "ina_stdlib_bridge_retain_n",
    "_swift_unknownObjectWeakAssign": "ina_stdlib_weak_assign",
    "_swift_unknownObjectWeakCopyAssign": "ina_stdlib_weak_copy",
    "_swift_unknownObjectWeakCopyInit": "ina_stdlib_weak_copy",
    "_swift_unknownObjectWeakDestroy": "ina_stdlib_weak_destroy",
    "_swift_unknownObjectWeakInit": "ina_stdlib_weak_init",
    "_swift_unknownObjectWeakLoadStrong": "ina_stdlib_weak_load_strong",
    "_swift_unknownObjectWeakTakeAssign": "ina_stdlib_weak_take",
    "_swift_unknownObjectWeakTakeInit": "ina_stdlib_weak_take",
    "_swift_unownedRelease": "ina_stdlib_release_one",
    "_swift_unownedRetain": "ina_stdlib_retain_one",
    "_swift_unownedRetainStrong": "ina_stdlib_retain_one",
    "_swift_updateClassMetadata2": "ina_stdlib_init_metadata",
    "_swift_weakAssign": "ina_stdlib_weak_assign",
    "_swift_weakDestroy": "ina_stdlib_weak_destroy",
    "_swift_weakInit": "ina_stdlib_weak_init",
    "_swift_weakLoadStrong": "ina_stdlib_weak_load_strong",
    "_swift_willThrow": "ina_stdlib_noop",
    "_swift_willThrowTypedImpl": "ina_stdlib_noop",
    "_swift_continuation_await": "ina_stdlib_continuation_await",
    "_swift_continuation_init": "ina_stdlib_continuation_init",
    "_swift_continuation_throwingResume": "ina_stdlib_continuation_resume",
    "_swift_continuation_throwingResumeWithError": "ina_stdlib_continuation_resume_error",
    "_swift_defaultActor_deallocate": "ina_stdlib_dealloc_instance",
    "_swift_defaultActor_destroy": "ina_stdlib_noop",
    "_swift_defaultActor_initialize": "ina_stdlib_identity",
    "_swift_job_run": "ina_stdlib_noop",
    "_swift_taskGroup_destroy": "ina_stdlib_noop",
    "_swift_taskGroup_initialize": "ina_stdlib_task_group_init",
    "_swift_taskGroup_wait_next_throwing": "ina_stdlib_task_group_wait_next",
    "_swift_task_addCancellationHandler": "ina_stdlib_task_add_cancellation_handler",
    "_swift_task_alloc": "ina_stdlib_task_alloc",
    "_swift_task_create": "ina_stdlib_task_create",
    "_swift_task_dealloc": "ina_stdlib_task_dealloc",
    "_swift_task_isCurrentExecutor": "ina_stdlib_return_zero",
    "_swift_task_removeCancellationHandler": "ina_stdlib_task_remove_cancellation_handler",
    "_swift_task_reportUnexpectedExecutor": "ina_stdlib_noop",
    "_swift_task_switch": "ina_stdlib_noop",
    "_swift_deletedMethodError": "ina_stdlib_noop",
    "_swift_deletedAsyncMethodErrorTu": "ina_stdlib_noop",
}

# Data word, not a function.
SWIFT_DATA = {"_swift_async_extendedFramePointerFlags"}

# Safe String/Array/Dictionary/Bool/Hasher/Encoding helpers.
# Semantics and limits are documented in the C template; in short, only
# behaviour that is exact for our own empty representation (NULL storage
# / zeroed pair), a capacity hint, a constant/identity hash, or a known
# raw value is claimed. Bridging to Objective-C produces an empty
# NSString/NSArray/NSDictionary (content is not transferred).
HELPER_IMPLS = {
    "_$sSS10FoundationE19_bridgeToObjectiveCSo8NSStringCyF": "ina_stdlib_bridge_string",
    "_$sSa10FoundationE19_bridgeToObjectiveCSo7NSArrayCyF": "ina_stdlib_bridge_array",
    "_$sSD10FoundationE19_bridgeToObjectiveCSo12NSDictionaryCyF": "ina_stdlib_bridge_dictionary",
    "_$sSb10FoundationE19_bridgeToObjectiveCSo8NSNumberCyF": "ina_stdlib_bridge_bool",
    "_$sSq19_bridgeToObjectiveCyXlyF": "ina_stdlib_identity",
    "_$sSS10FoundationE36_unconditionallyBridgeFromObjectiveCySSSo8NSStringCSgFZ": "ina_stdlib_unbridge_string",
    "_$sSa10FoundationE36_unconditionallyBridgeFromObjectiveCySayxGSo7NSArrayCSgFZ": "ina_stdlib_unbridge_storage",
    "_$sSD10FoundationE36_unconditionallyBridgeFromObjectiveCySDyxq_GSo12NSDictionaryCSgFZ": "ina_stdlib_unbridge_storage",
    "_$sSS10FoundationE34_conditionallyBridgeFromObjectiveC_6resultSbSo8NSStringC_SSSgztFZ": "ina_stdlib_cond_bridge_string",
    "_$sSD10FoundationE34_conditionallyBridgeFromObjectiveC_6resultSbSo12NSDictionaryC_SDyxq_GSgztFZ": "ina_stdlib_cond_bridge_dictionary",
    "_$sSS10FoundationE26_forceBridgeFromObjectiveC_6resultySo8NSStringC_SSSgztFZ": "ina_stdlib_force_bridge_string",
    "_$ss26_forceBridgeFromObjectiveCyxyXl_xmtlF": "ina_stdlib_force_bridge_word",
    "_$sSD5countSivg": "ina_stdlib_count_zero",
    "_$sSS5countSivg": "ina_stdlib_count_zero",
    "_$sSa5countSivg": "ina_stdlib_count_zero",
    "_$sSh5countSivg": "ina_stdlib_count_zero",
    "_$sSD7isEmptySbvg": "ina_stdlib_is_empty",
    "_$sSh7isEmptySbvg": "ina_stdlib_is_empty",
    "_$sSD15reserveCapacityyySiF": "ina_stdlib_noop",
    "_$sSS15reserveCapacityyySiF": "ina_stdlib_noop",
    "_$sSa15reserveCapacityyySiF": "ina_stdlib_noop",
    "_$sSh15reserveCapacityyySiF": "ina_stdlib_noop",
    "_$ss15ContiguousArrayV15reserveCapacityyySiF": "ina_stdlib_noop",
    "_$sSi9hashValueSivg": "ina_stdlib_identity_long",
    "_$sSO9hashValueSivg": "ina_stdlib_object_identifier_hash",
    "_$ss6HasherV8_combineyySuF": "ina_stdlib_noop",
    "_$ss6HasherV8_combineyys5UInt8VF": "ina_stdlib_noop",
    "_$ss6HasherV8_combineyys6UInt16VF": "ina_stdlib_noop",
    "_$ss6HasherV8_combineyys6UInt32VF": "ina_stdlib_noop",
    "_$ss6HasherV8_combineyys6UInt64VF": "ina_stdlib_noop",
    "_$sSS10FoundationE8EncodingV5asciiACvgZ": "ina_stdlib_encoding_ascii",
    "_$sSS10FoundationE8EncodingV4utf8ACvgZ": "ina_stdlib_encoding_utf8",
    "_$sSS10FoundationE8EncodingV9isoLatin1ACvgZ": "ina_stdlib_encoding_iso_latin1",
    "_$sSS10FoundationE8EncodingV17utf16LittleEndianACvgZ": "ina_stdlib_encoding_utf16le",
    "_$sSS10FoundationE8EncodingV8rawValueACSu_tcfC": "ina_stdlib_encoding_from_raw",
    # SideStore wave: exact for our empty/identity representations.
    "_$ss6UInt64V9hashValueSivg": "ina_stdlib_identity_long",
    "_$sSTsE19underestimatedCountSivg": "ina_stdlib_count_zero",
    "_$ss10__CocoaSetV5countSivg": "ina_stdlib_count_zero",
    "_$ss10__CocoaSetV8containsySbyXlF": "ina_stdlib_count_zero",
    "_$sSo13os_log_type_ta0A0E7defaultABvgZ": "ina_stdlib_os_log_default",
}

# Descriptor/data suffixes: zeroed static descriptor, unique per symbol.
METADATA_SUFFIXES = (
    "Mp", "Tl", "Tb", "Tn", "Mn", "Mf", "ML",   # named in the task
    "Mc", "WP", "VN", "TL", "ON", "Mo", "WN", "pMV",  # conformance / witness
                                                 # table / nominal desc.
)

# Value-witness tables: (size, stride, kind) kind in trivial/object/function.
WV_SPECS = {
    "_$sBOWV": (8, 8, "trivial"),       # Builtin.Optional-like word
    "_$sBbWV": (1, 1, "trivial"),       # Bool
    "_$sBi8_WV": (1, 1, "trivial"),
    "_$sBi16_WV": (2, 2, "trivial"),
    "_$sBi32_WV": (4, 4, "trivial"),
    "_$sBi64_WV": (8, 8, "trivial"),
    "_$sBi128_WV": (16, 16, "trivial"),
    "_$sBoWV": (8, 8, "object"),        # Builtin.NativeObject
    "_$sBomWV": (8, 8, "object"),       # Builtin.UnknownObject
    "_$sBpWV": (8, 8, "trivial"),       # Builtin.RawPointer
    "_$syycWV": (16, 16, "function"),   # () -> () : fn + context
    "_$sytWV": (0, 1, "trivial"),       # () empty tuple
}

C_TEMPLATE = r'''
/* Clean-room Swift standard-library / runtime surface generated by
   scripts/gen-swift-stdlib.py from a missing-symbol list. No Apple code
   or bytes; implementations are our own against public entry-point
   names, using this repo's refcount-header object convention
   (see src/swift.c / src/objc.c).

   Honest scope, by bucket (counts at the table below):
   - real: _swift runtime entry points with the semantics noted per
     function (retain/release variants, alloc/dealloc, weak references
     without a side table, metadata cache/accessors, conformance and
     mangled-name lookup returning NULL, basic value witnesses, safe
     String/Array/Dictionary bridging helpers). Several are deliberately
     conservative: no deinitializer dispatch, no exclusivity checking,
     no task scheduling, no protocol conformance registry.
   - metadata: zeroed static descriptors, unique address per symbol.
     Contents are not a real descriptor layout.
   - default: shared handler returning a zeroed two-word result
     (0/NULL). No Swift semantics are claimed for these; inout results
     are not initialised and multi-word values are zeroed only. */
#define _POSIX_C_SOURCE 200809L
#include "ina_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>

/* Same magic as src/swift.c / src/objc.c object headers:
   [refcount][magic][isa/metadata][payload...] */
#define INA_STDLIB_MAGIC 0x696e614f626a21L

struct InaStdlibPair { void *first; void *second; };

static int ina_stdlib_tagged(const void *obj) {
    return obj && ((uintptr_t)obj & (uintptr_t)1);
}
static int ina_stdlib_has_header(const void *obj) {
    return obj && !ina_stdlib_tagged(obj) && !((uintptr_t)obj & 7) &&
           (uintptr_t)obj >= 0x10000 &&
           (uintptr_t)obj < ((uintptr_t)1 << 48) &&
           ((const long *)obj)[-1] == INA_STDLIB_MAGIC;
}
static void *ina_stdlib_alloc(void *metadata, unsigned long size) {
    if (size < sizeof(void *)) size = sizeof(void *);
    long *header = calloc(1, 16 + size);
    if (!header) return NULL;
    header[0] = 1;
    header[1] = INA_STDLIB_MAGIC;
    void **obj = (void **)(header + 2);
    obj[0] = metadata;
    return obj;
}

/* ---- retain / release variants ------------------------------------ */
/* Only header-carrying objects are counted; tagged pointers and foreign
   objects pass through unchanged. Release frees the allocation at zero
   but does not dispatch a deinitializer (no real metadata to do so). */
static void *ina_stdlib_retain_n(void *obj, long n) {
    if (ina_stdlib_has_header(obj) && n > 0)
        ina_set_refcount(obj, ina_refcount(obj) + n);
    return obj;
}
static void ina_stdlib_release_n(void *obj, long n) {
    if (!ina_stdlib_has_header(obj) || n <= 0) return;
    long count = ina_refcount(obj) - n;
    ina_set_refcount(obj, count);
    if (count <= 0) free(((char *)obj) - 16);
}
static void *ina_stdlib_bridge_retain_n(void *obj, long n) {
    return ina_stdlib_retain_n(obj, n);
}
static void ina_stdlib_bridge_release_n(void *obj, long n) {
    ina_stdlib_release_n(obj, n);
}
static void *ina_stdlib_retain_one(void *obj) {
    return ina_stdlib_retain_n(obj, 1);
}
static void ina_stdlib_release_one(void *obj) {
    ina_stdlib_release_n(obj, 1);
}
static void ina_stdlib_set_deallocating(void *obj) {
    if (ina_stdlib_has_header(obj)) ina_set_refcount(obj, 0);
}
static long ina_stdlib_is_unique_direct(void *obj) {
    if (!obj || ina_stdlib_tagged(obj)) return 0;
    return ina_refcount(obj) == 1;
}

/* ---- weak references (no side table) ------------------------------- */
/* A weak slot is one word holding the object pointer. Load-strong
   verifies our header/refcount before retaining; it cannot detect a
   foreign object that has already been freed. */
static void *ina_stdlib_weak_init(void **ref, void *obj) {
    if (ref) *ref = obj;
    return ref;
}
static void *ina_stdlib_weak_assign(void **ref, void *obj) {
    if (ref) *ref = obj;
    return obj;
}
static void ina_stdlib_weak_destroy(void **ref) {
    if (ref) *ref = NULL;
}
static void *ina_stdlib_weak_load_strong(void **ref) {
    if (!ref || !*ref) return NULL;
    void *obj = *ref;
    if (ina_stdlib_tagged(obj)) return obj;
    if (ina_stdlib_has_header(obj)) {
        if (ina_refcount(obj) <= 0) { *ref = NULL; return NULL; }
        return ina_stdlib_retain_n(obj, 1);
    }
    return obj; /* foreign object: liveness cannot be verified */
}
static void *ina_stdlib_weak_copy(void **dest, void **src) {
    if (dest) *dest = src ? *src : NULL;
    return dest;
}
static void *ina_stdlib_weak_take(void **dest, void **src) {
    if (dest) *dest = src ? *src : NULL;
    if (src) *src = NULL;
    return dest;
}

/* ---- allocation ---------------------------------------------------- */
static struct InaStdlibPair ina_stdlib_alloc_box(void *metadata) {
    /* Box payload is a fixed 64-byte area; the projected buffer starts
       one word into the payload (after the metadata word). The real
       payload size comes from type metadata we do not have. */
    void *box = ina_stdlib_alloc(metadata, 64);
    struct InaStdlibPair r = { box, box ? (char *)box + 16 : NULL };
    return r;
}
static void *ina_stdlib_project_box(void *box) {
    return box ? (char *)box + 16 : NULL;
}
static struct InaStdlibPair ina_stdlib_make_box_unique(
        void *box, void *metadata, unsigned long align_mask) {
    (void)align_mask;
    if (!box || ina_stdlib_is_unique_direct(box)) {
        struct InaStdlibPair r = { box, ina_stdlib_project_box(box) };
        return r;
    }
    void *copy = ina_stdlib_alloc(metadata, 64);
    if (copy) memcpy(copy, box, 64);
    ina_stdlib_release_n(box, 1);
    struct InaStdlibPair r = { copy, ina_stdlib_project_box(copy) };
    return r;
}
static void *ina_stdlib_alloc_error(void *metadata, void *conformance,
                                    void *value, long is_take) {
    void **box = ina_stdlib_alloc(metadata, 64);
    if (!box) return NULL;
    box[1] = conformance;
    box[2] = value;
    box[3] = (void *)(uintptr_t)(is_take != 0);
    return box;
}
static void *ina_stdlib_get_error_value(void *error) {
    if (!ina_stdlib_has_header(error)) return NULL;
    return &((void **)error)[2];
}
static void *ina_stdlib_buffer_allocate(void *type, unsigned long size,
                                        unsigned long align_mask) {
    (void)align_mask;
    return ina_stdlib_alloc(type, size < 32 ? 32 : size);
}
static void *ina_stdlib_coro_frame_alloc(unsigned long size) {
    return calloc(1, size ? size : 16);
}
static void *ina_stdlib_slow_alloc(unsigned long size,
                                   unsigned long align_mask) {
    unsigned long alignment = align_mask + 1;
    if (alignment < sizeof(void *) ||
        (alignment & (alignment - 1)) != 0)
        return malloc(size ? size : 1);
    void *ptr = NULL;
    if (posix_memalign(&ptr, alignment, size ? size : alignment) != 0)
        return NULL;
    return ptr;
}
static void ina_stdlib_slow_dealloc(void *ptr, unsigned long size,
                                    unsigned long align_mask) {
    (void)size; (void)align_mask;
    free(ptr);
}
static void ina_stdlib_dealloc_instance(void *obj) {
    if (ina_stdlib_has_header(obj)) free(((char *)obj) - 16);
}
static void *ina_stdlib_init_static_object(void *metadata, void *obj) {
    if (obj) *(void **)obj = metadata;
    return obj;
}
static long ina_stdlib_is_stack_allocation_safe(unsigned long size) {
    return size <= 65536;
}
static void ina_stdlib_random(void *buf, unsigned long nbytes) {
    unsigned char *p = buf;
    while (p && nbytes > 0) {
        ssize_t got = getrandom(p, nbytes, 0);
        if (got <= 0) { /* fall back to a local LCG, never leave unset */
            static unsigned long state = 0x9e3779b97f4a7c15UL;
            for (unsigned long i = 0; i < nbytes; i++) {
                state = state * 6364136223846793005UL + 1442695040888963407UL;
                p[i] = (unsigned char)(state >> 33);
            }
            return;
        }
        p += got;
        nbytes -= (unsigned long)got;
    }
}

/* ---- value witnesses ----------------------------------------------- */
/* Public value-witness-table shape: eight function pointers, then
   size/stride/flags/extra-inhabitant count. Basic witnesses only:
   trivial = memcpy/no-op destroy; object = retain on copy, release on
   destroy; function = retain/release the context word. */
struct InaValueWitnessTable {
    void *initialize_buffer_with_copy_of_buffer;
    void *destroy;
    void *initialize_with_copy;
    void *assign_with_copy;
    void *initialize_with_take;
    void *assign_with_take;
    void *get_enum_tag_single_payload;
    void *store_enum_tag_single_payload;
    unsigned long size;
    unsigned long stride;
    unsigned long flags;
    unsigned long extra_inhabitant_count;
};
static void *ina_vw_init_buffer_copy(void *dest, void *src, void *type) {
    (void)type;
    if (dest && src) memcpy(dest, src, sizeof(void *));
    return dest;
}
static void ina_vw_destroy_trivial(void *value, void *type) {
    (void)value; (void)type;
}
static void *ina_vw_init_with_copy_word(void *dest, void *src, void *type) {
    /* Copy the whole value when the type metadata carries a sane VWT
       size (metadata[-1] -> VWT, size at +0x40); else one word. */
    unsigned long size = sizeof(void *);
    if (type && !((uintptr_t)type & 7)) {
        const struct InaValueWitnessTable *vwt =
            ((const struct InaValueWitnessTable *const *)type)[-1];
        if (vwt && !((uintptr_t)vwt & 7) &&
            vwt->size >= 8 && vwt->size <= 4096)
            size = vwt->size;
    }
    if (dest && src && dest != src) memcpy(dest, src, size);
    return dest;
}
static void *ina_vw_assign_with_copy_word(void *dest, void *src, void *type) {
    return ina_vw_init_with_copy_word(dest, src, type);
}
static void *ina_vw_init_with_take_word(void *dest, void *src, void *type) {
    return ina_vw_init_with_copy_word(dest, src, type);
}
static void *ina_vw_assign_with_take_word(void *dest, void *src, void *type) {
    return ina_vw_init_with_copy_word(dest, src, type);
}
static void ina_vw_destroy_object(void *value, void *type) {
    (void)type;
    if (value) ina_stdlib_release_n(*(void **)value, 1);
}
static void *ina_vw_init_with_copy_object(void *dest, void *src, void *type) {
    (void)type;
    if (dest && src) {
        *(void **)dest = ina_stdlib_retain_n(*(void **)src, 1);
    }
    return dest;
}
static void *ina_vw_assign_with_copy_object(void *dest, void *src, void *type) {
    (void)type;
    if (dest && src && dest != src) {
        void *old = *(void **)dest;
        *(void **)dest = ina_stdlib_retain_n(*(void **)src, 1);
        ina_stdlib_release_n(old, 1);
    }
    return dest;
}
static void ina_vw_destroy_function(void *value, void *type) {
    (void)type;
    if (value) ina_stdlib_release_n(((void **)value)[1], 1);
}
static void *ina_vw_init_with_copy_function(void *dest, void *src, void *type) {
    (void)type;
    if (dest && src) {
        memcpy(dest, src, 2 * sizeof(void *));
        ina_stdlib_retain_n(((void **)dest)[1], 1);
    }
    return dest;
}
static void *ina_vw_assign_with_copy_function(void *dest, void *src, void *type) {
    (void)type;
    if (dest && src && dest != src) {
        void *old = ((void **)dest)[1];
        memcpy(dest, src, 2 * sizeof(void *));
        ina_stdlib_retain_n(((void **)dest)[1], 1);
        ina_stdlib_release_n(old, 1);
    }
    return dest;
}
static long ina_vw_get_enum_tag(void *value, unsigned long empty_cases,
                                void *type) {
    (void)value; (void)empty_cases; (void)type;
    return 0; /* payload case */
}
static void ina_vw_store_enum_tag(void *value, long tag,
                                  unsigned long empty_cases, void *type) {
    (void)value; (void)tag; (void)empty_cases; (void)type;
}
#define INA_VWT_TRIVIAL(SIZE, STRIDE) { \
    (void *)ina_vw_init_buffer_copy, (void *)ina_vw_destroy_trivial, \
    (void *)ina_vw_init_with_copy_word, (void *)ina_vw_assign_with_copy_word, \
    (void *)ina_vw_init_with_take_word, (void *)ina_vw_assign_with_take_word, \
    (void *)ina_vw_get_enum_tag, (void *)ina_vw_store_enum_tag, \
    (SIZE), (STRIDE), ((STRIDE) ? ((STRIDE) - 1) : 0) & 0xffUL, 0 }
#define INA_VWT_OBJECT(SIZE, STRIDE) { \
    (void *)ina_vw_init_buffer_copy, (void *)ina_vw_destroy_object, \
    (void *)ina_vw_init_with_copy_object, \
    (void *)ina_vw_assign_with_copy_object, \
    (void *)ina_vw_init_with_take_word, (void *)ina_vw_assign_with_take_word, \
    (void *)ina_vw_get_enum_tag, (void *)ina_vw_store_enum_tag, \
    (SIZE), (STRIDE), ((STRIDE) - 1) & 0xffUL, 0 }
#define INA_VWT_FUNCTION(SIZE, STRIDE) { \
    (void *)ina_vw_init_buffer_copy, (void *)ina_vw_destroy_function, \
    (void *)ina_vw_init_with_copy_function, \
    (void *)ina_vw_assign_with_copy_function, \
    (void *)ina_vw_init_with_take_word, (void *)ina_vw_assign_with_take_word, \
    (void *)ina_vw_get_enum_tag, (void *)ina_vw_store_enum_tag, \
    (SIZE), (STRIDE), ((STRIDE) - 1) & 0xffUL, 0 }
static const struct InaValueWitnessTable ina_stdlib_generic_vwt =
    INA_VWT_TRIVIAL(8, 8);

/* ---- metadata ------------------------------------------------------ */
/* A metadata pointer here addresses the kind word; the word before it
   is the value-witness-table pointer, matching the public layout
   convention. Kinds use the public metadata-kind numbering
   (class 0, struct 0x200, enum 0x201, foreign class 0x203,
   opaque 0x300, tuple 0x301, function 0x302, existential 0x303,
   metatype 0x304, ObjC class wrapper 0x305). Remaining words hold the
   cache keys; they are not a real descriptor layout. */
struct InaStdlibMetadata {
    const void *vwt;
    long kind;
    void *key1;
    void *key2;
    long reserved[60];
};
static struct {
    long kind;
    void *key1;
    void *key2;
    void *metadata;
} ina_stdlib_metadata_cache[256];
static volatile int ina_stdlib_metadata_lock;
static void ina_stdlib_lock(void) {
    while (__sync_lock_test_and_set(&ina_stdlib_metadata_lock, 1)) { }
}
static void ina_stdlib_unlock(void) {
    __sync_lock_release(&ina_stdlib_metadata_lock);
}
static void *ina_stdlib_metadata_cached(long kind, void *key1, void *key2,
                                        int *created) {
    if (created) *created = 0;
    ina_stdlib_lock();
    for (int i = 0; i < 256; i++) {
        if (ina_stdlib_metadata_cache[i].metadata &&
            ina_stdlib_metadata_cache[i].kind == kind &&
            ina_stdlib_metadata_cache[i].key1 == key1 &&
            ina_stdlib_metadata_cache[i].key2 == key2) {
            void *hit = ina_stdlib_metadata_cache[i].metadata;
            ina_stdlib_unlock();
            return hit;
        }
    }
    struct InaStdlibMetadata *desc = calloc(1, sizeof(*desc));
    if (!desc) { ina_stdlib_unlock(); return NULL; }
    desc->vwt = &ina_stdlib_generic_vwt;
    desc->kind = kind;
    desc->key1 = key1;
    desc->key2 = key2;
    void *metadata = &desc->kind;
    for (int i = 0; i < 256; i++) {
        if (!ina_stdlib_metadata_cache[i].metadata) {
            ina_stdlib_metadata_cache[i].kind = kind;
            ina_stdlib_metadata_cache[i].key1 = key1;
            ina_stdlib_metadata_cache[i].key2 = key2;
            ina_stdlib_metadata_cache[i].metadata = metadata;
            break;
        }
    }
    if (created) *created = 1;
    ina_stdlib_unlock();
    return metadata;
}

/* Fake metadata factory for metadata accessors (Ma) in sibling files.
   Guest code dereferences metadata[-1] (VWT) and VWT size at +0x40
   immediately (Feather URL accessor crash), so a descriptor token or
   NULL is not enough. Size 64 covers most value types' inline storage
   in our buffers; kind from mangling suffix (C=class, O=enum). */
static const struct InaValueWitnessTable ina_stdlib_vwt64 =
    INA_VWT_TRIVIAL(64, 64);
void *ina_fake_metadata(const char *name) {
    static struct { const char *name; void *metadata; } cache[512];
    if (!name) name = "?";
    for (int i = 0; i < 512; i++)
        if (cache[i].name && !strcmp(cache[i].name, name))
            return cache[i].metadata;
    struct InaStdlibMetadata *desc = calloc(1, sizeof(*desc));
    if (!desc) return NULL;
    desc->vwt = &ina_stdlib_vwt64;
    size_t len = strlen(name);
    desc->kind = (len >= 3 && !strcmp(name + len - 3, "CMa")) ? 0
               : (len >= 3 && !strcmp(name + len - 3, "OMa")) ? 0x201
               : 0x200;
    desc->key1 = (void *)name;
    void *metadata = &desc->kind;
    unsigned *offsets = (unsigned *)((char *)metadata + 16);
    for (int i = 0; i < 8; i++) offsets[i] = (unsigned)(i * 32);
    for (int i = 0; i < 512; i++)
        if (!cache[i].name) {
            cache[i].name = name; cache[i].metadata = metadata; break;
        }
    return metadata;
}

static struct InaStdlibPair ina_stdlib_metadata_response(void *metadata) {
    struct InaStdlibPair r = { metadata, NULL }; /* state 0: complete */
    return r;
}
static struct InaStdlibPair ina_stdlib_check_metadata_state(
        long state, void *metadata) {
    (void)state;
    return ina_stdlib_metadata_response(metadata);
}
static struct InaStdlibPair ina_stdlib_init_metadata(void *metadata) {
    /* Field layout is not recorded; only the completion response. */
    return ina_stdlib_metadata_response(metadata);
}
static struct InaStdlibPair ina_stdlib_get_singleton_metadata(
        long request, void *descriptor) {
    /* Real ABI is (request, descriptor): there is no completion
       argument. Reading a third register and calling it crashed
       Feather main (garbage x2). Our fake metadata needs no guest
       completion call. */
    (void)request;
    int created = 0;
    void *metadata = ina_stdlib_metadata_cached(0x200, descriptor, NULL,
                                                &created);
    if (created && descriptor) {
        /* Nominal descriptor: numFields at +0x14, fieldOffsetVectorOffset
           (in words) at +0x18. FeatherApp: 4 fields, offset vector at
           metadata+16. Give each field a 32-byte slot and a VWT whose
           size covers them, so guest init/body copies do not overlap. */
        const int *desc = descriptor;
        int num_fields = desc[5];
        int fov_words = desc[6];
        if (num_fields > 0 && num_fields <= 64 &&
            fov_words > 0 && fov_words <= 16) {
            unsigned *offsets = (unsigned *)((char *)metadata +
                                             fov_words * 8);
            for (int i = 0; i < num_fields; i++)
                offsets[i] = (unsigned)(i * 32);
            struct InaValueWitnessTable *vwt = malloc(sizeof(*vwt));
            if (vwt) {
                *vwt = ina_stdlib_generic_vwt;
                vwt->size = (unsigned long)num_fields * 32;
                vwt->stride = vwt->size;
                vwt->flags = (vwt->stride - 1) & 0xffUL;
                ((void **)metadata)[-1] = vwt;
            }
            fprintf(stderr, "[ina] singleton metadata %p fields=%d "
                            "fov_words=%d vwt_size=%d\n",
                    metadata, num_fields, fov_words, num_fields * 32);
            fflush(stderr);
        }
    }
    return ina_stdlib_metadata_response(metadata);
}
static struct InaStdlibPair ina_stdlib_get_generic_metadata(
        long request, void *arguments, void *descriptor) {
    /* Real ABI is (request, arguments, descriptor), no completion. */
    (void)request;
    return ina_stdlib_metadata_response(
        ina_stdlib_metadata_cached(0x200, descriptor, arguments, NULL));
}
static void *ina_stdlib_alloc_generic_metadata(
        long kind, void *descriptor, void *arguments, void *template_desc,
        unsigned long extra_size) {
    unsigned long size = sizeof(struct InaStdlibMetadata) + extra_size;
    struct InaStdlibMetadata *desc = calloc(1, size);
    if (!desc) return NULL;
    if (template_desc)
        memcpy(&desc->kind, template_desc, 64);
    desc->vwt = &ina_stdlib_generic_vwt;
    desc->kind = kind;
    desc->key1 = descriptor;
    desc->key2 = arguments;
    return &desc->kind;
}
static void *ina_stdlib_alloc_generic_class_metadata(
        void *descriptor, void *arguments, void *template_desc,
        unsigned long extra_size) {
    return ina_stdlib_alloc_generic_metadata(0, descriptor, arguments,
                                             template_desc, extra_size);
}
static void *ina_stdlib_alloc_generic_value_metadata(
        void *descriptor, void *arguments, void *template_desc,
        unsigned long extra_size) {
    return ina_stdlib_alloc_generic_metadata(0x200, descriptor, arguments,
                                             template_desc, extra_size);
}
static struct InaStdlibPair ina_stdlib_get_existential_metadata(
        void *shape, void *arguments) {
    return ina_stdlib_metadata_response(
        ina_stdlib_metadata_cached(0x303, shape, arguments, NULL));
}
static struct InaStdlibPair ina_stdlib_get_foreign_metadata(
        long unique, void *descriptor) {
    return ina_stdlib_metadata_response(ina_stdlib_metadata_cached(
        0x203, descriptor, (void *)(uintptr_t)unique, NULL));
}
static struct InaStdlibPair ina_stdlib_get_metatype_metadata(void *instance) {
    return ina_stdlib_metadata_response(
        ina_stdlib_metadata_cached(0x304, instance, NULL, NULL));
}
static struct InaStdlibPair ina_stdlib_get_objc_class_metadata(void *cls) {
    return ina_stdlib_metadata_response(
        ina_stdlib_metadata_cached(0x305, cls, cls, NULL));
}
static void *ina_stdlib_get_objc_class_from_metadata(void *metadata) {
    if (!metadata) return NULL;
    long kind = ((long *)metadata)[0];
    if (kind == 0) return metadata;
    if (kind == 0x305) return ((void **)metadata)[2];
    return NULL;
}
static struct InaStdlibPair ina_stdlib_get_opaque_metadata(
        void *descriptor, void *arguments, long index) {
    (void)arguments;
    return ina_stdlib_metadata_response(ina_stdlib_metadata_cached(
        0x300, descriptor, (void *)(uintptr_t)index, NULL));
}
static struct InaStdlibPair ina_stdlib_get_function_metadata0(long flags) {
    return ina_stdlib_metadata_response(ina_stdlib_metadata_cached(
        0x302, (void *)(uintptr_t)flags, NULL, NULL));
}
static struct InaStdlibPair ina_stdlib_get_function_metadata1(
        long flags, void *arg0) {
    return ina_stdlib_metadata_response(ina_stdlib_metadata_cached(
        0x302, (void *)(uintptr_t)flags, arg0, NULL));
}
static struct InaStdlibPair ina_stdlib_get_function_metadata2(
        long flags, void *arg0, void *arg1) {
    (void)arg1;
    return ina_stdlib_get_function_metadata1(flags, arg0);
}
static struct InaStdlibPair ina_stdlib_get_function_metadata(
        long flags, void *arguments) {
    return ina_stdlib_metadata_response(ina_stdlib_metadata_cached(
        0x302, (void *)(uintptr_t)flags, arguments, NULL));
}
static struct InaStdlibPair ina_stdlib_get_tuple_metadata(
        long request, long count, void *elements, void *labels,
        void *witnesses) {
    (void)request; (void)labels; (void)witnesses;
    return ina_stdlib_metadata_response(ina_stdlib_metadata_cached(
        0x301, elements, (void *)(uintptr_t)count, NULL));
}
static struct InaStdlibPair ina_stdlib_get_tuple_metadata2(
        long request, void *elt0, void *elt1, void *labels, void *witnesses) {
    (void)request; (void)labels; (void)witnesses;
    return ina_stdlib_metadata_response(
        ina_stdlib_metadata_cached(0x301, elt0, elt1, NULL));
}
static struct InaStdlibPair ina_stdlib_get_tuple_metadata3(
        long request, void *elt0, void *elt1, void *elt2, void *labels,
        void *witnesses) {
    (void)elt2;
    return ina_stdlib_get_tuple_metadata2(request, elt0, elt1, labels,
                                          witnesses);
}
static struct InaStdlibPair ina_stdlib_type_by_mangled_name(
        const char *name, unsigned long length, void *context,
        void *generic_args) {
    /* No mangled-name registry, but returning NULL crashes guest
       metadata accessors that dereference metadata[-1] (VWT) at once
       (Feather tuple type). Return fake metadata keyed by name. */
    (void)context; (void)generic_args;
    int created = 0;
    void *metadata = ina_stdlib_metadata_cached(
        0x200, (void *)name, (void *)(uintptr_t)length, &created);
    if (created && metadata) {
        ((void **)metadata)[-1] = (void *)&ina_stdlib_vwt64;
        unsigned *offsets = (unsigned *)((char *)metadata + 16);
        for (int i = 0; i < 8; i++) offsets[i] = (unsigned)(i * 32);
    }
    return ina_stdlib_metadata_response(metadata);
}
static struct InaStdlibPair ina_stdlib_type_by_mangled_name_state(
        long request, const char *name, unsigned long length,
        void *context, void *generic_args) {
    (void)request;
    return ina_stdlib_type_by_mangled_name(name, length, context,
                                           generic_args);
}
static void *ina_stdlib_conforms_to_protocol(void *metadata, void *protocol) {
    (void)metadata; (void)protocol;
    return NULL; /* no conformance registry */
}
static long ina_stdlib_is_class_type(void *metadata) {
    return metadata && ((long *)metadata)[0] == 0;
}
static void *ina_stdlib_get_object_type(void *obj) {
    if (!obj || ina_stdlib_tagged(obj)) return NULL;
    return *(void **)obj;
}
static void *ina_stdlib_get_dynamic_type(void *obj, void *self_type,
                                         long is_existential) {
    (void)is_existential;
    void *type = ina_stdlib_get_object_type(obj);
    return type ? type : self_type;
}

/* ---- casts --------------------------------------------------------- */
static void *ina_stdlib_dynamic_cast_class(void *obj, void *target_class) {
    if (!obj || ina_stdlib_tagged(obj) || !target_class) return NULL;
    void *cls = *(void **)obj;
    for (int depth = 0; cls && depth < 128; depth++) {
        if (cls == target_class) return obj;
        cls = ((InaClass *)cls)->superclass;
    }
    return NULL; /* unconditional variants also return NULL, never trap */
}
static long ina_stdlib_dynamic_cast(void *dest, void *src, void *src_type,
                                    void *target_type, long flags) {
    (void)dest; (void)src; (void)src_type; (void)target_type; (void)flags;
    return 0; /* cast failure; dest is left untouched */
}
static void *ina_stdlib_dynamic_cast_metatype(void *src, void *target) {
    return src == target ? src : NULL;
}
static void *ina_stdlib_dynamic_cast_protocol(void *obj, void *protocol) {
    (void)obj; (void)protocol;
    return NULL; /* no protocol conformance registry */
}

/* ---- key paths, exclusivity, arrays, enums ------------------------- */
static void *ina_stdlib_get_key_path(void *pattern, void *arguments) {
    void **key_path = ina_stdlib_alloc(NULL, 64);
    if (!key_path) return NULL;
    key_path[1] = pattern;
    key_path[2] = arguments;
    return key_path;
}
static struct InaStdlibPair ina_stdlib_modify_key_path(void *obj,
                                                       void *key_path) {
    (void)obj; (void)key_path;
    struct InaStdlibPair r = { NULL, NULL }; /* cannot evaluate key path */
    return r;
}

/* swift_getWitnessTable(conformance, metadata): build a witness table
   from the conformance descriptor's resilient-witness entries.
   Descriptor layout (public Swift ABI): protocol (relative indirectable),
   nominal type descriptor (relative), witness-table pattern (relative,
   may be null for resilient conformances), flags, then resilient
   witness pairs (requirement relative indirectable, witness relative).
   Relative indirectable: odd offset -> dereference target-1.
   Our table layout: [conformance, metadata, witness0, witness1, ...]
   with witnesses resolved to absolute pointers (guest functions for
   method requirements, mangled-name pointers for associated types).
   Feather App: 4 entries (Body assoc conformance, Body assoc witness,
   body getter, init). */
static void *ina_stdlib_resolve_relative(const int *field) {
    int rel = *field;
    if (!rel) return NULL;
    const char *target = (const char *)field + rel;
    if (rel & 1) return *(void *const *)(target - 1);
    return (void *)target;
}
extern void *ina_desc_modified_content[];
extern void *ina_desc_subscription_view[];
extern void *ina_desc_window_group[];
extern void *ina_desc_env_key_writing[];
struct InaWitnessInfo { void *table; const int *conf; void *metadata;
                        void **generic_args; int count; };
static struct InaWitnessInfo ina_witness_registry[128];
int ina_witness_lookup(void *table, const int **conf, void **metadata,
                       void ***generic_args, int *count) {
    for (int i = 0; i < 128; i++) {
        if (ina_witness_registry[i].table == table) {
            if (conf) *conf = ina_witness_registry[i].conf;
            if (metadata) *metadata = ina_witness_registry[i].metadata;
            if (generic_args) *generic_args = ina_witness_registry[i].generic_args;
            if (count) *count = ina_witness_registry[i].count;
            return 1;
        }
    }
    return 0;
}
static void *ina_stdlib_get_witness_table(const int *conformance,
                                          void *metadata,
                                          void **generic_args) {
    static struct { const int *conf; void *meta; void **args; void *table; } cache[64];
    if (!conformance) return NULL;
    /* Device crash rc=139: generic_args arrived as -16 for the
       _EnvironmentKeyWritingModifier wrapper and ldp [generic_args]
       faulted at 0xffff...f0. Never dereference an implausible
       generic-args pointer (small/negative/unaligned); treat it as
       absent so construction continues with inner/outer NULL.
       Top-byte tags are stripped for the range check only. */
    if (generic_args) {
        uintptr_t ga = (uintptr_t)generic_args & ~(uintptr_t)0xff00000000000000ULL;
        if ((ga & 7) || ga < 0x10000 || ga >= ((uintptr_t)1 << 48)) {
            fprintf(stderr, "[ina] witness generic_args invalid %p conf=%p meta=%p\n",
                    (void *)generic_args, (void *)conformance, metadata);
            fflush(stderr);
            generic_args = NULL;
        }
    }
    for (int i = 0; i < 64; i++)
        if (cache[i].conf == conformance && cache[i].meta == metadata &&
            cache[i].args == generic_args) return cache[i].table;
    void **table = calloc(64, sizeof(void *));
    if (!table) return NULL;
    table[0] = (void *)conformance;
    table[1] = metadata;
    /* Generic SwiftUI wrapper conformances (ModifiedContent,
       SubscriptionView, WindowGroup, EnvironmentKeyWritingModifier):
       descriptor storage is ours (swiftui_combine.c), so identity is
       known; witnesses are the two generic-argument witness tables,
       which lets the Scene interpreter unwrap to the guest view. */
    if ((void *)conformance == (void *)ina_desc_modified_content ||
        (void *)conformance == (void *)ina_desc_subscription_view ||
        (void *)conformance == (void *)ina_desc_window_group ||
        (void *)conformance == (void *)ina_desc_env_key_writing) {
        int count = 0;
        if (generic_args) {
            table[2] = generic_args[0];
            table[3] = generic_args[1];
            count = 2;
        }
        fprintf(stderr, "[ina] witness generic-wrapper conf=%p meta=%p args=%p inner=%p outer=%p\n",
                (void *)conformance, metadata, (void *)generic_args,
                table[2], table[3]);
        fflush(stderr);
        for (int i = 0; i < 128; i++)
            if (!ina_witness_registry[i].table) {
                ina_witness_registry[i] = (struct InaWitnessInfo){
                    table, conformance, metadata, generic_args, count};
                break;
            }
        for (int i = 0; i < 64; i++)
            if (!cache[i].conf) {
                cache[i].conf = conformance; cache[i].meta = metadata;
                cache[i].args = generic_args; cache[i].table = table;
                break;
            }
        return table;
    }
    /* Resilient witness count is not in a fixed header field we trust;
       scan pairs while the requirement resolves to a non-null pointer
       and the witness relative offset is non-zero, capped at 16.
       Feather App descriptor has exactly 4 pairs then a new descriptor
       whose first word would also resolve -- so cap by flags: bits
       16-23 of flags held 3 in Feather (0x00030000) and entries = 4.
       Use flags>>16 + 1 when that is in 1..16, else scan. */
    unsigned flags = (unsigned)conformance[3];
    /* Trailing layout: [retroactive ctx if bit6]
       [conditional requirements: ((flags>>8)&0xff) * 12 bytes]
       [resilient: u32 count + count * 8-byte pairs, if bit16]
       [generic witness table 12 bytes, if bit17].
       Feather App flags=0x00030000: count at +0x10 (=4), pairs +0x14. */
    const int *trailing = &conformance[4];
    if (flags & (1u << 6)) trailing += 1;
    trailing += (int)((flags >> 8) & 0xff) * 3;
    int count = 0;
    const int *pairs = trailing;
    if (flags & (1u << 16)) {
        count = trailing[0];
        pairs = trailing + 1;
    }
    if (count < 0 || count > 64) count = 0;
    for (int i = 0; i < count; i++) {
        const int *req = &pairs[i * 2];
        const int *wit = &pairs[i * 2 + 1];
        void *r = ina_stdlib_resolve_relative(req);
        void *w = ina_stdlib_resolve_relative(wit);
        table[2 + i] = w;
        fprintf(stderr, "[ina] witness[%d] requirement=%p witness=%p\n",
                i, r, w);
    }
    fflush(stderr);
    for (int i = 0; i < 128; i++)
        if (!ina_witness_registry[i].table) {
            ina_witness_registry[i] = (struct InaWitnessInfo){
                table, conformance, metadata, generic_args, count};
            break;
        }
    for (int i = 0; i < 64; i++)
        if (!cache[i].conf) {
            cache[i].conf = conformance; cache[i].meta = metadata;
            cache[i].args = generic_args; cache[i].table = table;
            break;
        }
    return table;
}

static void *ina_stdlib_identity(void *value) { return value; }
static void *ina_stdlib_return_null(void) { return NULL; }
static long ina_stdlib_return_zero(void) { return 0; }
static long ina_stdlib_noop(void) { return 0; }
static void *ina_stdlib_get_function_replacement(void *replacement,
                                                 void *original) {
    return original ? original : replacement;
}
static long ina_stdlib_enum_tag_zero(void) { return 0; }
static void *ina_stdlib_array_init_noop(void *dest, void *src,
                                        void *witness) {
    /* Element layout/count are not known without real storage metadata;
       destroying or copying elements here would be unsafe. */
    (void)src; (void)witness;
    return dest;
}
static long ina_stdlib_array_noop(void *array, void *witness) {
    (void)array; (void)witness;
    return 0;
}

/* ---- concurrency (no scheduler) ------------------------------------ */
/* Tasks/jobs are allocated and recorded but never scheduled or run;
   continuations record their resume value and awaiting returns it
   immediately instead of suspending. */
static void *ina_stdlib_continuation_init(void *continuation, long flags) {
    if (continuation) {
        ((void **)continuation)[0] = (void *)(uintptr_t)flags;
        ((void **)continuation)[1] = NULL;
        ((void **)continuation)[2] = NULL;
    }
    return continuation;
}
static void *ina_stdlib_continuation_await(void *continuation) {
    return continuation ? ((void **)continuation)[1] : NULL;
}
static long ina_stdlib_continuation_resume(void *continuation, void *result) {
    if (continuation) ((void **)continuation)[1] = result;
    return 0;
}
static long ina_stdlib_continuation_resume_error(void *continuation,
                                                 void *error) {
    if (continuation) ((void **)continuation)[2] = error;
    return 0;
}
static void *ina_stdlib_task_alloc(unsigned long size) {
    long *header = calloc(1, 16 + (size ? size : 16));
    if (!header) return NULL;
    header[0] = 1;
    header[1] = INA_STDLIB_MAGIC;
    return header + 2;
}
static void ina_stdlib_task_dealloc(void *ptr) {
    if (ina_stdlib_has_header(ptr)) free(((char *)ptr) - 16);
}
static struct InaStdlibPair ina_stdlib_task_create(
        long flags, void *parent, void *options, void *function,
        void *context) {
    void **task = ina_stdlib_alloc(NULL, 128);
    if (task) {
        task[1] = (void *)(uintptr_t)flags;
        task[2] = parent;
        task[3] = options;
        task[4] = function;
        task[5] = context;
    }
    struct InaStdlibPair r = { task, task ? (char *)task + 64 : NULL };
    return r;
}
static void *ina_stdlib_task_add_cancellation_handler(void *handler,
                                                      void *context) {
    void **record = calloc(1, 32);
    if (!record) return NULL;
    record[0] = handler;
    record[1] = context;
    return record;
}
static void ina_stdlib_task_remove_cancellation_handler(void *record) {
    free(record);
}
static void *ina_stdlib_task_group_init(void *group, long flags) {
    if (group) {
        ((void **)group)[0] = (void *)(uintptr_t)flags;
        ((void **)group)[1] = NULL;
    }
    return group;
}
static struct InaStdlibPair ina_stdlib_task_group_wait_next(void *group,
                                                            void *isolation) {
    (void)group; (void)isolation;
    struct InaStdlibPair r = { NULL, NULL }; /* no child task results */
    return r;
}

/* ---- String/Array/Dictionary/Bool/Hasher/Encoding helpers ---------- */
/* Bridging produces empty Objective-C containers; Swift-side content
   is not transferred. Our empty Swift representation is NULL storage
   (Array/Dictionary/Set) or a zeroed pair (String), and count/isEmpty
   are exact only for that representation: unknown storage reports 0 /
   true rather than reading a layout we do not have, so guests never
   iterate out of bounds. reserveCapacity is a hint, so ignoring it is
   semantically valid. Hasher combine is a no-op (hash quality only). */
static void *ina_stdlib_bridge_string(void) {
    return ina_nsstring_new("", 0);
}
static void *ina_stdlib_bridge_array(void) {
    return ina_nsarray_new(NULL, 0);
}
static void *ina_stdlib_bridge_dictionary(void) {
    return ina_nsdictionary_new(NULL, NULL, 0);
}
static void *ina_stdlib_bridge_bool(long value) {
    return ina_nsnumber_new_longlong(value ? 1 : 0);
}
static struct InaStdlibPair ina_stdlib_unbridge_string(void *source) {
    (void)source;
    /* Empty small string: discriminator with small-string tag. */
    struct InaStdlibPair r = { NULL,
        (void *)(uintptr_t)0xE000000000000000ULL };
    return r;
}
static void *ina_stdlib_unbridge_storage(void *source) {
    /* Swift Array/Dictionary storage must be a real heap object even
       when empty: guest inline code reads count at storage+0x10
       (Feather bridging persistentStoreDescriptions crashed on NULL).
       Layout: [isa][refcount][count][capacity][elements...].
       If source is our NSArray, copy its elements. */
    long count = 0;
    void **items = NULL;
    if (source) {
        const char *cls = ina_class_name(*(InaClass **)source);
        if (cls && (!strcmp(cls, "NSArray") ||
                    !strcmp(cls, "NSMutableArray"))) {
            items = ((void **)source)[1];
            count = ((long *)source)[2];
            if (count < 0 || count > 100000) { count = 0; items = NULL; }
        }
    }
    long *header = calloc(2 + 4 + (size_t)(count > 0 ? count : 1),
                          sizeof(void *));
    if (!header) return NULL;
    header[0] = 1000000; /* refcount: effectively immortal storage */
    header[1] = INA_STDLIB_MAGIC;
    void **storage = (void **)(header + 2);
    ((long *)storage)[2] = count;
    ((long *)storage)[3] = count;
    for (long i = 0; i < count; i++) storage[4 + i] = items[i];
    return storage;
}
static long ina_stdlib_cond_bridge_string(void *source, void *result) {
    if (!source) return 0;
    if (result) memset(result, 0, 16);
    return 1;
}
static long ina_stdlib_cond_bridge_dictionary(void *source, void *result) {
    if (!source) return 0;
    if (result) memset(result, 0, sizeof(void *));
    return 1;
}
static void ina_stdlib_force_bridge_string(void *source, void *result) {
    (void)source;
    if (result) memset(result, 0, 16);
}
static void ina_stdlib_force_bridge_word(void *source, void *result) {
    (void)source;
    if (result) memset(result, 0, sizeof(void *));
}
static long ina_stdlib_count_zero(void) { return 0; }
static long ina_stdlib_is_empty(void) { return 1; }
static long ina_stdlib_identity_long(long value) { return value; }
static long ina_stdlib_object_identifier_hash(void *value) {
    return (long)((uintptr_t)value >> 4);
}
/* String.Encoding raw values (NSStringEncoding numbering). */
static long ina_stdlib_encoding_ascii(void) { return 1; }
static long ina_stdlib_encoding_utf8(void) { return 4; }
static long ina_stdlib_encoding_iso_latin1(void) { return 5; }
static long ina_stdlib_encoding_utf16le(void) { return 0x94000100L; }
static long ina_stdlib_os_log_default(void) { return 0x10; }
static struct InaStdlibPair ina_stdlib_encoding_from_raw(long raw) {
    struct InaStdlibPair r = { (void *)(uintptr_t)raw, NULL };
    return r;
}

/* Shared handler for Swift functions with no implementation here:
   returns a zeroed two-word result (0/NULL). No semantics claimed. */
static struct InaStdlibPair ina_stdlib_default(void) {
    struct InaStdlibPair r = { NULL, NULL };
    return r;
}

static long ina_swift_async_extended_frame_pointer_flags;
'''


def classify(name):
    """Return (bucket, addr_expr, extra_decl_or_None)."""
    if name in SWIFT_IMPLS:
        return "real", f"(void *){SWIFT_IMPLS[name]}", None
    if name in SWIFT_DATA:
        return ("metadata",
                "(void *)&ina_swift_async_extended_frame_pointer_flags", None)
    if name in HELPER_IMPLS:
        return "real", f"(void *){HELPER_IMPLS[name]}", None
    if name in WV_SPECS:
        size, stride, kind = WV_SPECS[name]
        macro = {"trivial": "INA_VWT_TRIVIAL", "object": "INA_VWT_OBJECT",
                 "function": "INA_VWT_FUNCTION"}[kind]
        return "real", None, ("vwt", size, stride, macro)
    if name.endswith("Ma") and name.startswith("_$s"):
        # Class accessors (...CMa) get kind 0, enum (...OMa) 0x201,
        # everything else is treated as a struct-like value type.
        if name.endswith("CMa"):
            kind = "0"
        elif name.endswith("OMa"):
            kind = "0x201"
        else:
            kind = "0x200"
        return "real", None, ("accessor", kind)
    if name.endswith(METADATA_SUFFIXES):
        return "metadata", None, ("descriptor",)
    return "default", "(void *)ina_stdlib_default", None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", default="/tmp/feather/miss-stdlib.txt")
    parser.add_argument("--output", default=None,
                        help="default: src/swift_stdlib.c next to this repo")
    args = parser.parse_args()

    names = [line.strip() for line in
             pathlib.Path(args.input).read_text().splitlines() if line.strip()]
    if not names:
        sys.exit(f"no symbols in {args.input}")
    if len(set(names)) != len(names):
        dupes = sorted({n for n in names if names.count(n) > 1})
        sys.exit(f"duplicate symbols in {args.input}: {dupes}")

    output = (pathlib.Path(args.output) if args.output else
              pathlib.Path(__file__).resolve().parent.parent
              / "src" / "swift_stdlib.c")

    counts = {"real": 0, "metadata": 0, "default": 0}
    decls = []
    entries = []
    for index, name in enumerate(names):
        bucket, addr, extra = classify(name)
        counts[bucket] += 1
        if extra is not None:
            if extra[0] == "descriptor":
                var = f"ina_stdlib_desc_{index}"
                decls.append(
                    f"/* {name} */\n"
                    f"static struct {{ long words[16]; }} {var};")
                addr = f"(void *)&{var}"
            elif extra[0] == "vwt":
                _, size, stride, macro = extra
                var = f"ina_stdlib_vwt_{index}"
                decls.append(
                    f"/* {name} */\n"
                    f"static const struct InaValueWitnessTable {var} =\n"
                    f"    {macro}({size}, {stride});")
                addr = f"(void *)&{var}"
            elif extra[0] == "accessor":
                kind = extra[1]
                var = f"ina_stdlib_meta_{index}"
                fn = f"ina_stdlib_accessor_{index}"
                decls.append(
                    f"/* {name}: generic arguments, if any, are ignored;\n"
                    f"   one descriptor per accessor symbol. */\n"
                    f"static struct InaStdlibMetadata {var} = {{\n"
                    f"    &ina_stdlib_generic_vwt, {kind}, NULL, NULL, {{0}}\n"
                    f"}};\n"
                    f"static void *{fn}(void) {{ return &{var}.kind; }}")
                addr = f"(void *){fn}"
        entries.append(f'    {{"{name}", {addr}}},')

    text = []
    text.append(
        f"/* Generated by scripts/gen-swift-stdlib.py from "
        f"{pathlib.Path(args.input).name}: {len(names)} symbols "
        f"(real {counts['real']}, metadata {counts['metadata']}, "
        f"default {counts['default']}). Do not edit by hand. */")
    text.append(C_TEMPLATE.strip())
    text.append("")
    text.append("/* Per-symbol descriptors, witness tables and metadata "
                "accessors. */")
    text.extend(decls)
    text.append("")
    text.append("struct InaSym { const char *name; void *addr; };")
    text.append("const struct InaSym ina_swift_stdlib_symbols[] = {")
    text.extend(entries)
    text.append("    {NULL, NULL},")
    text.append("};")
    text.append(
        "const int ina_swift_stdlib_symbol_count =\n"
        "    (int)(sizeof(ina_swift_stdlib_symbols) /\n"
        "          sizeof(ina_swift_stdlib_symbols[0])) - 1;")
    text.append(f"const int ina_swift_stdlib_real_count = {counts['real']};")
    text.append(
        f"const int ina_swift_stdlib_metadata_count = {counts['metadata']};")
    text.append(
        f"const int ina_swift_stdlib_default_count = {counts['default']};")
    output.write_text("\n".join(text) + "\n")
    print(f"{output}: {len(names)} symbols "
          f"(real {counts['real']}, metadata {counts['metadata']}, "
          f"default {counts['default']})")


if __name__ == "__main__":
    main()
