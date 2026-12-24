/* ina-loader: clean-room Mach-O 64 (arm64) loader for Linux/Android.
 *
 * Written from the public Mach-O file-format description. No Apple code,
 * headers, SDK, or binaries are used at build or run time.
 *
 * Scope (wave 1):
 *   - parse mach_header_64 + load commands + sections
 *   - map LC_SEGMENT_64 segments with a PIE slide, file-backed
 *   - LC_DYLD_INFO[_ONLY] rebase/bind opcode streams AND
 *     LC_DYLD_CHAINED_FIXUPS chain walking (pointer formats 64,
 *     64_OFFSET, ARM64E, ARM64E_USERLAND24; imports formats 1/2/3;
 *     multi-start pages; zlib symbol pool)
 *   - fat (universal) binaries: arm64 slice is selected in-loader
 *   - thread-local storage via __thread_data template + TLV descriptors
 *   - initializers: __mod_init_func and __init_offsets, run before main
 *   - Objective-C: register __objc_classlist with our clean-room runtime
 *   - resolve imported symbols against our own stub runtime registry
 *   - jump to the LC_MAIN entry point natively (arm64 host)
 * Not yet: dyld shared cache, code-signature enforcement, PAC/auth
 * chained pointers. See docs/FRAMEWORKS.md for waves and limits.
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <unistd.h>
#include <signal.h>
#include <ucontext.h>
#include <dlfcn.h>
#include <errno.h>
#include <stdarg.h>
#if defined(__ANDROID__)
#include <sys/syscall.h>
#include <malloc.h>
#ifndef M_BIONIC_SET_HEAP_TAGGING_LEVEL
#define M_BIONIC_SET_HEAP_TAGGING_LEVEL (-204)
#endif
#ifndef M_HEAP_TAGGING_LEVEL_NONE
#define M_HEAP_TAGGING_LEVEL_NONE 0
#endif
#endif
#include "runtime.h"
#include "ina_internal.h"

#define MH_MAGIC_64   0xfeedfacfu
#define CPU_TYPE_ARM64 0x0100000cu
#define LC_SEGMENT_64 0x19u
#define LC_SYMTAB     0x02u
#define LC_LOAD_DYLIB 0x0cu
#define LC_ID_DYLIB   0x0du
#define LC_LOAD_WEAK_DYLIB 0x80000018u
#define LC_REEXPORT_DYLIB 0x1fu
#define LC_LAZY_LOAD_DYLIB 0x20u
#define LC_LOAD_UPWARD_DYLIB 0x80000023u
#define LC_LOAD_DYLINKER 0x0eu
#define LC_DYLD_INFO_ONLY 0x80000022u
#define LC_DYLD_INFO      0x22u
#define LC_UNIXTHREAD     0x05u
#define LC_MAIN       0x80000028u
#define LC_BUILD_VERSION 0x32u
#define LC_DYLD_CHAINED_FIXUPS 0x80000034u

struct mach_header_64 { uint32_t magic, cputype, cpusubtype, filetype,
                        ncmds, sizeofcmds, flags, reserved; };
struct segment_command_64 { uint32_t cmd, cmdsize; char segname[16];
    uint64_t vmaddr, vmsize, fileoff, filesize;
    int32_t maxprot, initprot; uint32_t nsects, flags; };
struct dyld_info { uint32_t cmd, cmdsize, rebase_off, rebase_size,
    bind_off, bind_size, weak_bind_off, weak_bind_size,
    lazy_bind_off, lazy_bind_size, export_off, export_size; };
struct entry_point { uint32_t cmd, cmdsize; uint64_t entryoff, stacksize; };

static const uint8_t *file_base;
static size_t file_len;
static size_t slice_off, slice_len; /* arm64 slice inside a fat file */
static struct segment_command_64 *segs;
static int nsegs, segs_cap;
struct section_64 { char sectname[16]; char segname[16];
    uint64_t addr, size; uint32_t offset, align, reloff, nreloc,
    flags, reserved1, reserved2, reserved3; };
static struct section_64 *sects;
static int nsects, sects_cap;
static const struct section_64 *find_section(const char *seg, const char *sect) {
    for (int i = 0; i < nsects; i++)
        if (!strncmp(sects[i].segname, seg, 16) &&
            !strncmp(sects[i].sectname, sect, 16)) return &sects[i];
    return NULL;
}
static uint64_t slide;
static uint64_t image_base; /* lowest mapped vmaddr (__TEXT) */
static int dry_run, verbose;
static int missing_symbols;
static uint64_t diag_text_vmaddr, diag_entry;
static const char *diag_phase = "load";
static long diag_index = -1;


/* ina-trace/1 debug report (docs/TRACE-FORMAT.md): frameworks imported,
 * symbols resolved/missing, API surface, FairPlay/attestation/keychain/
 * private-service classification by public name only. Written to
 * $INA_TRACE_PATH when set; the missing list is the next-API work queue. */
#define LC_ENCRYPTION_INFO_64 0x2cu
/* Dynamic lists with hash dedup: the old fixed caps (64 frameworks,
   8192 symbols/missing, 512-char names) silently truncated the trace
   of large apps (Provenance), hiding the real missing-symbol queue. */
struct trace_list { char **items; int n, cap; int *hash; int hash_cap; };
static struct trace_list trace_frameworks_l, trace_symbols_l, trace_missing_l;
static int trace_cryptid, trace_encrypted;
static const char *trace_guest_path;
static unsigned trace_hash_str(const char *s) {
    unsigned h = 2166136261u;
    for (; *s; s++) { h ^= (unsigned char)*s; h *= 16777619u; }
    return h;
}
static int trace_list_contains(struct trace_list *l, const char *s) {
    if (!l->hash_cap) return 0;
    unsigned mask = (unsigned)l->hash_cap - 1;
    unsigned i = trace_hash_str(s) & mask;
    while (l->hash[i]) {
        if (!strcmp(l->items[l->hash[i] - 1], s)) return 1;
        i = (i + 1) & mask;
    }
    return 0;
}
static void trace_list_rehash(struct trace_list *l, int new_cap) {
    int *hash = calloc((size_t)new_cap, sizeof(int));
    if (!hash) { fprintf(stderr, "ina-loader: out of memory (trace)\n"); exit(65); }
    unsigned mask = (unsigned)new_cap - 1;
    for (int j = 0; j < l->n; j++) {
        unsigned i = trace_hash_str(l->items[j]) & mask;
        while (hash[i]) i = (i + 1) & mask;
        hash[i] = j + 1;
    }
    free(l->hash); l->hash = hash; l->hash_cap = new_cap;
}
/* Returns 1 when the string was newly added. */
static int trace_list_add(struct trace_list *l, const char *s) {
    if (!s || !*s) return 0;
    if (trace_list_contains(l, s)) return 0;
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 256;
        l->items = realloc(l->items, (size_t)l->cap * sizeof(char *));
        if (!l->items) { fprintf(stderr, "ina-loader: out of memory (trace)\n"); exit(65); }
    }
    if ((l->n + 1) * 10 >= l->hash_cap * 7)
        trace_list_rehash(l, l->hash_cap ? l->hash_cap * 2 : 1024);
    char *copy = strdup(s);
    if (!copy) { fprintf(stderr, "ina-loader: out of memory (trace)\n"); exit(65); }
    l->items[l->n] = copy;
    unsigned mask = (unsigned)l->hash_cap - 1;
    unsigned i = trace_hash_str(copy) & mask;
    while (l->hash[i]) i = (i + 1) & mask;
    l->hash[i] = l->n + 1;
    l->n++;
    return 1;
}
static void trace_symbol(const char *s, int resolved) {
    trace_list_add(&trace_symbols_l, s);
    if (!resolved) trace_list_add(&trace_missing_l, s);
}
static void trace_framework(const char *path) {
    trace_list_add(&trace_frameworks_l, path);
}
static void trace_json_escape(FILE *f, const char *s) {
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') fprintf(f, "\\%c", *s);
        else if ((unsigned char)*s < 0x20) fprintf(f, "\\u%04x", *s);
        else fputc(*s, f);
    }
}
static int trace_has(const char *needle) {
    for (int i = 0; i < trace_symbols_l.n; i++)
        if (strstr(trace_symbols_l.items[i], needle)) return 1;
    for (int i = 0; i < trace_frameworks_l.n; i++)
        if (strstr(trace_frameworks_l.items[i], needle)) return 1;
    return 0;
}
static void trace_write(void) {
    const char *path = getenv("INA_TRACE_PATH");
    if (!path || !*path) return;
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "{\n  \"format\": \"ina-trace/1\",\n"
               "  \"source\": \"ios-native-android-loader\",\n"
               "  \"generated_at\": \"\",\n"
               "  \"app\": {\"name\": \"\", \"bundle_id\": \"\", \"path\": \"");
    trace_json_escape(f, trace_guest_path ? trace_guest_path : "");
    fprintf(f, "\"},\n  \"device\": {\"model\": \"iPhone19,7\", \"os\": \"27.2.1\"},\n"
               "  \"segments\": [],\n  \"files\": [{\"path\": \"");
    trace_json_escape(f, trace_guest_path ? trace_guest_path : "");
    fprintf(f, "\", \"opens\": 1}],\n  \"daemons\": [],\n  \"frameworks\": [");
    for (int i = 0; i < trace_frameworks_l.n; i++) {
        const char *base = strrchr(trace_frameworks_l.items[i], '/');
        base = base ? base + 1 : trace_frameworks_l.items[i];
        fprintf(f, "%s{\"name\": \"", i ? ", " : "");
        trace_json_escape(f, base);
        fprintf(f, "\", \"path\": \"");
        trace_json_escape(f, trace_frameworks_l.items[i]);
        fprintf(f, "\"}");
    }
    fprintf(f, "],\n  \"symbols\": [");
    for (int i = 0; i < trace_symbols_l.n; i++) {
        int missing = trace_list_contains(&trace_missing_l,
                                          trace_symbols_l.items[i]);
        fprintf(f, "%s{\"name\": \"", i ? ", " : "");
        trace_json_escape(f, trace_symbols_l.items[i]);
        fprintf(f, "\", \"resolved\": %s}", missing ? "false" : "true");
    }
    fprintf(f, "],\n  \"api_calls\": [");
    for (int i = 0; i < trace_symbols_l.n; i++) {
        fprintf(f, "%s{\"name\": \"", i ? ", " : "");
        trace_json_escape(f, trace_symbols_l.items[i]);
        fprintf(f, "\", \"calls\": 1}");
    }
    fprintf(f, "],\n  \"protection\": {\"fairplay\": %s, \"cryptid\": %d, "
               "\"encrypted_mach_o\": %d},\n",
            trace_cryptid ? "true" : "false", trace_cryptid, trace_encrypted);
    fprintf(f, "  \"attestation\": {\"app_attest\": %s, \"device_check\": %s, "
               "\"secure_enclave\": %s},\n",
            trace_has("DCAppAttest") ? "true" : "false",
            trace_has("DCDevice") ? "true" : "false",
            trace_has("SecureEnclave") ? "true" : "false");
    fprintf(f, "  \"keychain\": {\"used\": %s, \"access_groups\": []},\n",
            (trace_has("SecItem") || trace_has("SecKey")) ? "true" : "false");
    fprintf(f, "  \"private_services\": [");
    int first = 1;
    for (int i = 0; i < trace_symbols_l.n; i++) {
        if (!strstr(trace_symbols_l.items[i], ".private.")) continue;
        fprintf(f, "%s{\"name\": \"", first ? "" : ", "); first = 0;
        trace_json_escape(f, trace_symbols_l.items[i]);
        fprintf(f, "\", \"kind\": \"entitlement\", \"calls\": 1}");
    }
    fprintf(f, "],\n  \"missing\": [");
    for (int i = 0; i < trace_missing_l.n; i++) {
        fprintf(f, "%s{\"kind\": \"symbol\", \"name\": \"", i ? ", " : "");
        trace_json_escape(f, trace_missing_l.items[i]);
        fprintf(f, "\"}");
    }
    fprintf(f, "],\n  \"totals\": {\"fetched_bytes\": 0, \"segments\": 0, "
               "\"files\": 1, \"daemons\": 0, \"frameworks\": %d, "
               "\"symbols\": %d, \"missing\": %d}\n}\n",
            trace_frameworks_l.n, trace_symbols_l.n, trace_missing_l.n);
    fclose(f);
}

static void die(const char *msg) { fprintf(stderr, "ina-loader: %s\n", msg); exit(65); }
static void dief(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void dief(const char *fmt, ...) {
    char buf[1024]; va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap);
    die(buf);
}
static void crash_handler(int sig, siginfo_t *info, void *ctx) {
    unsigned long long pc=0, lr=0, sp=0, x0=0, x1=0, x8=0;
#if defined(__aarch64__)
    if (ctx) { ucontext_t *uc = ctx;
        pc = uc->uc_mcontext.pc; lr = uc->uc_mcontext.regs[30];
        sp = uc->uc_mcontext.sp; x0 = uc->uc_mcontext.regs[0];
        x1 = uc->uc_mcontext.regs[1]; x8 = uc->uc_mcontext.regs[8]; }
#else
    (void)ctx;
#endif
    fprintf(stderr,
      "ina-loader: CRASH signal=%d fault=%p phase=%s index=%ld pc=%#llx "
      "pc_guest_off=%#llx lr=%#llx lr_guest_off=%#llx sp=%#llx "
      "x0=%#llx x1=%#llx x8=%#llx slide=%#llx entry=%#llx\n",
      sig, info ? info->si_addr : NULL, diag_phase, diag_index, pc,
      pc && slide ? pc - slide - diag_text_vmaddr : 0, lr,
      lr && slide ? lr - slide - diag_text_vmaddr : 0, sp, x0, x1, x8,
      (unsigned long long)slide, (unsigned long long)diag_entry);
    Dl_info di;
    if (pc && dladdr((void *)(uintptr_t)pc, &di) && di.dli_fbase)
        fprintf(stderr, "ina-loader: crash pc loader_off=%#llx file=%s\n",
                (unsigned long long)(pc - (uintptr_t)di.dli_fbase),
                di.dli_fname ? di.dli_fname : "?");
    if (pc && dladdr((void *)(uintptr_t)pc, &di) && di.dli_sname)
        fprintf(stderr, "ina-loader: crash pc symbol %s+%#llx\n",
                di.dli_sname,
                (unsigned long long)(pc - (uintptr_t)di.dli_saddr));
    if (lr && dladdr((void *)(uintptr_t)lr, &di) && di.dli_sname)
        fprintf(stderr, "ina-loader: crash lr symbol %s+%#llx\n",
                di.dli_sname,
                (unsigned long long)(lr - (uintptr_t)di.dli_saddr));
    fflush(stderr);
    _exit(139);
}

static uint64_t read_uleb(const uint8_t **p, const uint8_t *end) {
    uint64_t result = 0; int shift = 0;
    while (*p < end) {
        uint8_t byte = *(*p)++;
        result |= (uint64_t)(byte & 0x7f) << shift;
        if (!(byte & 0x80)) return result;
        shift += 7;
        if (shift >= 64) die("uleb128 overflow");
    }
    die("truncated uleb128"); return 0;
}
static int64_t read_sleb(const uint8_t **p, const uint8_t *end) {
    int64_t result = 0; int shift = 0; uint8_t byte = 0;
    while (*p < end) {
        byte = *(*p)++;
        result |= (int64_t)(byte & 0x7f) << shift; shift += 7;
        if (!(byte & 0x80)) break;
    }
    if (shift < 64 && (byte & 0x40)) result |= -(1LL << shift);
    return result;
}

/* Bounds-checked fixup slot. A malformed or mis-decoded stream must
   die with a diagnostic here, never write through a wild pointer
   (Moonlight used to SIGSEGV in phase=load this way). */
static void *seg_slot(int seg_index, uint64_t seg_offset, size_t width,
                      const char *what) {
    if (seg_index < 0 || seg_index >= nsegs)
        dief("%s: segment index %d out of range (%d segments)",
             what, seg_index, nsegs);
    if (seg_offset > segs[seg_index].vmsize ||
        width > segs[seg_index].vmsize - seg_offset)
        dief("%s: offset %#llx+%zu past segment %.16s vmsize %#llx",
             what, (unsigned long long)seg_offset, width,
             segs[seg_index].segname,
             (unsigned long long)segs[seg_index].vmsize);
    return (void *)(uintptr_t)(segs[seg_index].vmaddr + slide + seg_offset);
}

/* Rebase types: 1 pointer, 2 text-absolute32, 3 text-pcrel32.
   Type 3 stores a PC-relative displacement, which a uniform slide
   does not change. Types 2/3 are legacy text fixups; accepting them
   costs nothing and old binaries do carry them. */
static void apply_rebase(int type, int seg_index, uint64_t seg_offset) {
    if (type == 1) {
        uint64_t *slot = seg_slot(seg_index, seg_offset, 8, "rebase");
        *slot += slide;
    } else if (type == 2) {
        uint32_t *slot = seg_slot(seg_index, seg_offset, 4, "rebase");
        *slot += (uint32_t)slide;
    } else if (type == 3) {
        (void)seg_slot(seg_index, seg_offset, 4, "rebase");
    } else {
        dief("unsupported rebase type %d", type);
    }
}

static void do_rebase(uint32_t off, uint32_t size) {
    if (!size) return;
    if ((uint64_t)off + size > slice_len) die("rebase stream past EOF");
    const uint8_t *p = file_base + slice_off + off, *end = p + size;
    int type = 0, seg_index = 0; uint64_t seg_offset = 0;
    long count = 0;
    while (p < end) {
        uint8_t op = *p++, imm = op & 0x0f;
        switch (op & 0xf0) {
        case 0x00: if (!imm) goto done; break;                 /* DONE */
        case 0x10: type = imm; break;                          /* SET_TYPE */
        case 0x20: seg_index = imm; seg_offset = read_uleb(&p, end); break;
        case 0x30: seg_offset += read_uleb(&p, end); break;    /* ADD_ADDR_ULEB */
        case 0x40: seg_offset += imm * 8; break;               /* ADD_ADDR_IMM_SCALED */
        case 0x50:                                             /* DO_REBASE_IMM_TIMES */
            for (int i = 0; i < imm; i++) {
                apply_rebase(type, seg_index, seg_offset);
                seg_offset += 8; count++;
            } break;
        case 0x60: { uint64_t n = read_uleb(&p, end);          /* DO_REBASE_ULEB_TIMES */
            for (uint64_t i = 0; i < n; i++) {
                apply_rebase(type, seg_index, seg_offset);
                seg_offset += 8; count++;
            } break; }
        case 0x70:                                             /* DO_REBASE_ADD_ADDR_ULEB:
                                                                  ONE rebase, then advance.
                                                                  (Was decoded as count+skip,
                                                                  desyncing the whole stream:
                                                                  VLC/Kodi "unsupported type",
                                                                  Brave/RetroArch "unknown
                                                                  opcode", Moonlight wild
                                                                  write SIGSEGV.) */
            apply_rebase(type, seg_index, seg_offset); count++;
            seg_offset += read_uleb(&p, end) + 8;
            break;
        case 0x80: { uint64_t n = read_uleb(&p, end);          /* DO_REBASE_ULEB_TIMES_SKIPPING */
            uint64_t skip = read_uleb(&p, end);
            for (uint64_t i = 0; i < n; i++) {
                apply_rebase(type, seg_index, seg_offset);
                seg_offset += skip + 8; count++;
            } break; }
        default: dief("unknown rebase opcode %#04x at stream offset %ld",
                      op, (long)(p - 1 - (file_base + slice_off + off)));
        }
    }
done:
    if (verbose) fprintf(stderr, "rebase: %ld fixups\n", count);
}

/* Bind types: 1 pointer, 2 text-absolute32, 3 text-pcrel32
   (value + addend - slot address; addend usually encodes -4). */
static void apply_bind(int type, int seg_index, uint64_t seg_offset,
                       const char *symbol, int64_t addend, int weak,
                       const char *kind) {
    void *addr = symbol ? ina_lookup_symbol(symbol) : NULL;
    int newly_missing = !addr && symbol &&
                        !trace_list_contains(&trace_missing_l, symbol);
    trace_symbol(symbol, addr != NULL);
    if (!addr) {
        if (weak) { /* weak import: null is the defined result */
            if (type == 1)
                *(uint64_t *)seg_slot(seg_index, seg_offset, 8, kind) = 0;
            else if (type == 2 || type == 3)
                *(uint32_t *)seg_slot(seg_index, seg_offset, 4, kind) = 0;
            else dief("unsupported bind type %d", type);
            return;
        }
        if (newly_missing) {
            fprintf(stderr, "ina-loader: unimplemented symbol %s (%s)\n",
                    symbol ? symbol : "?", kind);
            missing_symbols++;
        }
        return;
    }
    uint64_t value = (uint64_t)(uintptr_t)addr + (uint64_t)addend;
    if (type == 1) {
        *(uint64_t *)seg_slot(seg_index, seg_offset, 8, kind) = value;
    } else if (type == 2) {
        *(uint32_t *)seg_slot(seg_index, seg_offset, 4, kind) = (uint32_t)value;
    } else if (type == 3) {
        void *slot = seg_slot(seg_index, seg_offset, 4, kind);
        *(uint32_t *)slot = (uint32_t)(value - (uint64_t)(uintptr_t)slot);
    } else {
        dief("unsupported bind type %d", type);
    }
    if (verbose) fprintf(stderr, "bind %s -> %p\n", symbol, addr);
}

static void do_bind(uint32_t off, uint32_t size, const char *kind) {
    if (!size) return;
    if ((uint64_t)off + size > slice_len) dief("%s stream past EOF", kind);
    const uint8_t *p = file_base + slice_off + off, *end = p + size;
    int type = 1, seg_index = 0, lib_ordinal = 0, weak = 0;
    uint64_t seg_offset = 0; int64_t addend = 0;
    const char *symbol = NULL;
    int stream_weak = !strcmp(kind, "weak-bind");
    while (p < end) {
        uint8_t op = *p++, imm = op & 0x0f;
        switch (op & 0xf0) {
        case 0x00: /* DONE: ends bind stream; in lazy-bind it only
                      separates per-stub entries, keep parsing. */
            if (!imm && strcmp(kind, "lazy-bind")) return;
            break;
        case 0x10: lib_ordinal = imm; break;                   /* SET_DYLIB_ORDINAL_IMM */
        case 0x20: lib_ordinal = (int)read_uleb(&p, end); break;
        case 0x30: lib_ordinal = imm ? -(int)imm : 0; break;   /* SET_DYLIB_SPECIAL_IMM */
        case 0x40: symbol = (const char *)p;                   /* SET_SYMBOL_TRAILING_FLAGS_IMM:
                                                                  imm bit0 = weak import */
                   weak = stream_weak || (imm & 1);
                   while (p < end && *p) p++;
                   if (p >= end) dief("%s: unterminated symbol name", kind);
                   p++;
                   if (verbose) fprintf(stderr, "%s symbol %s\n", kind, symbol);
                   break;
        case 0x50: type = imm; break;                          /* SET_TYPE_IMM */
        case 0x60: addend = read_sleb(&p, end); break;         /* SET_ADDEND_SLEB */
        case 0x70: seg_index = imm; seg_offset = read_uleb(&p, end); break;
        case 0x80: seg_offset += read_uleb(&p, end); break;    /* ADD_ADDR_ULEB */
        case 0x90:                                             /* DO_BIND */
            apply_bind(type, seg_index, seg_offset, symbol, addend, weak, kind);
            seg_offset += 8; break;
        case 0xa0:                                             /* DO_BIND_ADD_ADDR_ULEB:
                                                                  ONE bind, then advance
                                                                  (was decoded as the 0xc0
                                                                  count+skip form). */
            apply_bind(type, seg_index, seg_offset, symbol, addend, weak, kind);
            seg_offset += read_uleb(&p, end) + 8;
            break;
        case 0xb0:                                             /* DO_BIND_ADD_ADDR_IMM_SCALED */
            apply_bind(type, seg_index, seg_offset, symbol, addend, weak, kind);
            seg_offset += imm * 8 + 8; break;
        case 0xc0: { uint64_t n = read_uleb(&p, end);          /* DO_BIND_ULEB_TIMES_SKIPPING */
            uint64_t skip = read_uleb(&p, end);
            for (uint64_t i = 0; i < n; i++) {
                apply_bind(type, seg_index, seg_offset, symbol, addend, weak, kind);
                seg_offset += skip + 8;
            } break; }
        case 0xd0:                                             /* THREADED (old arm64e) */
            dief("unsupported threaded bind opcode (sub-opcode %d); "
                 "binary predates chained fixups", imm);
        default: dief("unknown bind opcode %#04x (%s)", op, kind);
        }
        (void)lib_ordinal;
    }
}

/* LC_DYLD_CHAINED_FIXUPS.
   Imports formats: 1 = {lib:8, weak:1, name_off:23} u32;
   2 = format 1 + s32 addend (8-byte entries);
   3 = {lib:16, weak:1, reserved:15, name_off:32} u64 + u64 addend
   (16-byte entries). The import addend adds to the inline addend.
   (Spotube/Streamyfin died on format 2.)
   Symbols format 1 is a zlib-compressed name pool.
   Pointer formats: 2 (64) and 6 (64_OFFSET): bit63 bind,
   bits51-62 next in 4-byte units; bind ordinal:24 + s8 addend;
   rebase target:36 (vmaddr for 2, image offset for 6) + high8.
   1 (ARM64E) and 12 (ARM64E_USERLAND24): bit63 auth, bit62 bind,
   bits51-61 next in 8-byte units, ordinal 16/24 bits; auth slots
   are written as plain pointers (guest auth instructions are NOPs
   without PAC, and no signing key exists on this host anyway).
   A page_start with bit15 set (and not 0xffff) indexes the overflow
   chain-start array after page_start[]; entries there end with the
   entry whose bit15 (START_LAST) is set. */
static const char *chained_symbol_pool(const uint8_t *base, uint32_t datasize,
                                       uint32_t symbols_off,
                                       uint32_t symbols_format,
                                       char **owned, size_t *pool_len) {
    *owned = NULL;
    if (symbols_off > datasize) die("chained symbols offset past blob");
    if (symbols_format == 0) {
        *pool_len = datasize - symbols_off;
        return (const char *)base + symbols_off;
    }
    if (symbols_format != 1)
        dief("unsupported chained symbols format %u", symbols_format);
    /* zlib pool: dlopen libz so no new link dependency (Android
       build links only -lm -ldl). uncompress() with a growing
       buffer; the pool size is not stored in the blob. */
    typedef int (*uncompress_fn)(uint8_t *, unsigned long *,
                                 const uint8_t *, unsigned long);
    void *lib = dlopen("libz.so.1", RTLD_NOW);
    if (!lib) lib = dlopen("libz.so", RTLD_NOW);
    if (!lib) die("chained symbols are zlib-compressed but libz is unavailable");
    uncompress_fn uncompress_ = (uncompress_fn)dlsym(lib, "uncompress");
    if (!uncompress_) die("libz without uncompress()");
    size_t cap = 1 << 20;
    for (;;) {
        char *buf = malloc(cap);
        if (!buf) die("out of memory (chained symbols)");
        unsigned long out_len = cap;
        int rc = uncompress_((uint8_t *)buf, &out_len,
                             base + symbols_off, datasize - symbols_off);
        if (rc == 0) { *owned = buf; *pool_len = out_len; return buf; }
        free(buf);
        if (rc != -5 /* Z_BUF_ERROR */ || cap > (256u << 20))
            dief("chained symbols zlib decompress failed rc=%d", rc);
        cap *= 2;
    }
}

static void do_chained_fixups(uint32_t dataoff, uint32_t datasize) {
    if ((uint64_t)dataoff + datasize > slice_len || datasize < 28)
        die("bad chained fixups blob");
    const uint8_t *base = file_base + slice_off + dataoff;
    uint32_t version, starts_off, imports_off, symbols_off,
             imports_count, imports_format, symbols_format;
    memcpy(&version, base, 4); memcpy(&starts_off, base + 4, 4);
    memcpy(&imports_off, base + 8, 4); memcpy(&symbols_off, base + 12, 4);
    memcpy(&imports_count, base + 16, 4);
    memcpy(&imports_format, base + 20, 4);
    memcpy(&symbols_format, base + 24, 4);
    (void)version;
    if (imports_format < 1 || imports_format > 3)
        dief("unsupported chained imports format %u", imports_format);
    size_t entry_size = imports_format == 1 ? 4 : imports_format == 2 ? 8 : 16;
    if (imports_off > datasize ||
        (uint64_t)imports_count * entry_size > datasize - imports_off)
        die("chained imports table past blob");
    char *owned_pool = NULL; size_t pool_len = 0;
    const char *pool = chained_symbol_pool(base, datasize, symbols_off,
                                           symbols_format, &owned_pool,
                                           &pool_len);
    const char **names = calloc(imports_count ? imports_count : 1, sizeof(char *));
    int *weak = calloc(imports_count ? imports_count : 1, sizeof(int));
    int64_t *import_addend = calloc(imports_count ? imports_count : 1,
                                    sizeof(int64_t));
    if (!names || !weak || !import_addend) die("out of memory (chained imports)");
    for (uint32_t i = 0; i < imports_count; i++) {
        const uint8_t *e = base + imports_off + (size_t)i * entry_size;
        uint32_t name_off;
        if (imports_format == 3) {
            uint64_t v, a;
            memcpy(&v, e, 8); memcpy(&a, e + 8, 8);
            weak[i] = (int)((v >> 16) & 1);
            name_off = (uint32_t)(v >> 32);
            import_addend[i] = (int64_t)a;
        } else {
            uint32_t v; memcpy(&v, e, 4);
            weak[i] = (int)((v >> 8) & 1);
            name_off = v >> 9;
            if (imports_format == 2) {
                int32_t a; memcpy(&a, e + 4, 4);
                import_addend[i] = a;
            }
        }
        if (name_off >= pool_len ||
            !memchr(pool + name_off, 0, pool_len - name_off))
            dief("chained import %u name offset %u outside symbol pool",
                 i, name_off);
        names[i] = pool + name_off;
        if (verbose) fprintf(stderr, "chained import %u %s%s addend=%lld\n",
                             i, names[i], weak[i] ? " (weak)" : "",
                             (long long)import_addend[i]);
    }
    long nbind = 0, nrebase = 0;
    if (starts_off > datasize || datasize - starts_off < 4)
        die("chained starts offset past blob");
    const uint8_t *starts = base + starts_off;
    uint32_t seg_count; memcpy(&seg_count, starts, 4);
    if (seg_count > 4096 ||
        (uint64_t)starts_off + 4 + (uint64_t)seg_count * 4 > datasize)
        die("chained seg_count past blob");
    for (uint32_t s = 0; s < seg_count && s < (uint32_t)nsegs; s++) {
        uint32_t seg_info_off;
        memcpy(&seg_info_off, starts + 4 + s * 4, 4);
        if (!seg_info_off) continue;
        if ((uint64_t)starts_off + seg_info_off + 22 > datasize)
            die("chained segment info past blob");
        const uint8_t *info = starts + seg_info_off;
        uint32_t size; uint16_t page_size, pointer_format;
        uint64_t segment_offset; uint32_t max_valid; uint16_t page_count;
        memcpy(&size, info, 4); memcpy(&page_size, info + 4, 2);
        memcpy(&pointer_format, info + 6, 2);
        memcpy(&segment_offset, info + 8, 8);
        memcpy(&max_valid, info + 16, 4);
        memcpy(&page_count, info + 20, 2);
        (void)segment_offset; (void)max_valid;
        if (!page_size) die("chained page_size is zero");
        if (size < 22u + (uint32_t)page_count * 2 ||
            (uint64_t)starts_off + seg_info_off + size > datasize)
            die("chained page_start array past blob");
        int arm64e = pointer_format == 1 || pointer_format == 12;
        if (!arm64e && pointer_format != 2 && pointer_format != 6)
            dief("unsupported chained pointer format %u "
                 "(supported: 1, 2, 6, 12)", pointer_format);
        /* Overflow chain starts live after page_start[]. */
        const uint8_t *extras = info + 22 + (size_t)page_count * 2;
        size_t n_extras = (size - 22 - (size_t)page_count * 2) / 2;
        for (uint16_t page = 0; page < page_count; page++) {
            uint16_t page_start;
            memcpy(&page_start, info + 22 + page * 2, 2);
            if (page_start == 0xffff) continue; /* START_NONE */
            /* Collect this page's chain heads (usually one). */
            uint16_t heads[64]; int n_heads = 0;
            if (page_start & 0x8000) { /* START_MULTI: overflow index */
                size_t idx = page_start & 0x7fff;
                for (;;) {
                    if (idx >= n_extras)
                        die("chained multi-start index past segment info");
                    uint16_t v; memcpy(&v, extras + idx * 2, 2);
                    if (n_heads >= 64) die("too many chained starts on page");
                    heads[n_heads++] = v & 0x7fff;
                    idx++;
                    if (v & 0x8000) break; /* START_LAST */
                }
            } else {
                heads[n_heads++] = page_start;
            }
            for (int h = 0; h < n_heads; h++) {
                uint64_t seg_off = (uint64_t)page * page_size + heads[h];
                uint64_t guard = segs[s].vmsize / 4 + 2;
                for (;;) {
                    if (!guard--) die("chained fixup chain does not terminate");
                    uint64_t *slot = seg_slot((int)s, seg_off, 8, "chained");
                    uint64_t raw = *slot;
                    uint64_t next;
                    int is_bind, is_auth = 0;
                    if (arm64e) {
                        next = ((raw >> 51) & 0x7ff) * 8;
                        is_bind = (int)((raw >> 62) & 1);
                        is_auth = (int)(raw >> 63);
                    } else {
                        next = ((raw >> 51) & 0xfff) * 4;
                        is_bind = (int)(raw >> 63);
                    }
                    if (is_bind) { nbind++;
                        uint32_t ordinal = pointer_format == 12
                            ? (uint32_t)(raw & 0xffffff)
                            : pointer_format == 1
                                ? (uint32_t)(raw & 0xffff)
                                : (uint32_t)(raw & 0xffffff);
                        int64_t inline_addend = 0;
                        if (!is_auth) {
                            int shift = pointer_format == 1 ? 16 : 24;
                            inline_addend = (int64_t)((raw >> shift) & 0xff);
                            if (inline_addend & 0x80) inline_addend -= 0x100;
                        }
                        if (ordinal >= imports_count)
                            dief("chained bind ordinal %u >= imports %u",
                                 ordinal, imports_count);
                        void *addr = ina_lookup_symbol(names[ordinal]);
                        int newly_missing = !addr &&
                            !trace_list_contains(&trace_missing_l, names[ordinal]);
                        trace_symbol(names[ordinal], addr != NULL);
                        if (!addr) {
                            if (!weak[ordinal] && newly_missing) {
                                fprintf(stderr, "ina-loader: unimplemented "
                                        "symbol %s (chained)\n", names[ordinal]);
                                missing_symbols++;
                            }
                            *slot = 0;
                        } else {
                            *slot = (uint64_t)(uintptr_t)addr +
                                    (uint64_t)(import_addend[ordinal] +
                                               inline_addend);
                        }
                    } else { nrebase++;
                        uint64_t target;
                        if (arm64e && is_auth) {
                            /* auth rebase: 32-bit image offset */
                            target = image_base + (raw & 0xffffffffULL);
                        } else if (arm64e) {
                            uint64_t t = raw & ((1ULL << 43) - 1);
                            uint64_t high = (raw >> 43) & 0xff;
                            /* vmaddr if it lands inside the image,
                               else an image offset */
                            target = (t >= image_base) ? t : image_base + t;
                            target += high << 56;
                        } else {
                            uint64_t t = raw & ((1ULL << 36) - 1);
                            uint64_t high = (raw >> 36) & 0xff;
                            target = (pointer_format == 6 ? image_base : 0) + t;
                            target += high << 56;
                        }
                        *slot = target + slide;
                    }
                    if (!next) break;
                    seg_off += next;
                }
            }
        }
    }
    fprintf(stderr, "chained fixups: %ld bind, %ld rebase, %u imports "
            "(imports_format %u)\n",
            nbind, nrebase, imports_count, imports_format);
    free(names); free(weak); free(import_addend); free(owned_pool);
}

int main(int argc, char **argv) {
#if defined(__ANDROID__)
    /* Android heap tagging (TBI/MTE) returns calloc pointers with a
       0xb4 top byte (seen on device: 0xb400007...), while Linux CI
       returns canonical pointers. Swift guest code owns the top byte
       (tagged/bridged pointers, small strings) and our plausible-
       pointer checks assume canonical addresses, so tagged host
       pointers diverged on device: Feather crashed rc=139 in
       swift_getWitnessTable with generic_args=-16 after
       StateObject/ObservedObject, while CI rendered Sources.
       Disable heap tagging before any guest-visible allocation so
       host pointers match the CI/Linux semantics. */
    {
        int rc = mallopt(M_BIONIC_SET_HEAP_TAGGING_LEVEL,
                         M_HEAP_TAGGING_LEVEL_NONE);
        fprintf(stderr, "[ina] heap tagging off rc=%d\n", rc);
        fflush(stderr);
    }
#endif
    const char *path = NULL;
    int guest_argc = 0; char **guest_argv = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dry-run")) dry_run = 1;
        else if (!strcmp(argv[i], "-v")) verbose = 1;
        else if (!path) { path = argv[i]; guest_argc = argc - i; guest_argv = argv + i; break; }
        else die("usage: ina-loader [--dry-run] [-v] <mach-o> [args...]");
    }
    if (!path) die("usage: ina-loader [--dry-run] [-v] <mach-o> [args...]");
    trace_guest_path = path;
    ina_runtime_init();
    {
        struct sigaction sa = {0};
        sa.sa_sigaction = crash_handler;
        sa.sa_flags = SA_SIGINFO;
        sigaction(SIGSEGV, &sa, NULL);
        sigaction(SIGBUS, &sa, NULL);
        sigaction(SIGABRT, &sa, NULL);
        sigaction(SIGILL, &sa, NULL);
        sigaction(SIGFPE, &sa, NULL);
        sigaction(SIGTRAP, &sa, NULL);
    }

    int fd = open(path, O_RDONLY);
    if (fd < 0) die("cannot open guest");
    struct stat st; if (fstat(fd, &st)) die("cannot stat guest");
    file_len = (size_t)st.st_size;
    file_base = mmap(NULL, file_len, PROT_READ, MAP_PRIVATE, fd, 0);
    if (file_base == MAP_FAILED) die("cannot mmap guest");
    if (file_len < sizeof(struct mach_header_64)) die("file too small");
    /* Fat (universal) binary: pick the arm64 slice. All load-command
       file offsets are relative to the slice, hence slice_off. */
    slice_off = 0; slice_len = file_len;
    {
        uint32_t magic_be; memcpy(&magic_be, file_base, 4);
        magic_be = __builtin_bswap32(magic_be);
        if (magic_be == 0xcafebabeu || magic_be == 0xcafebabfu) {
            int wide = magic_be == 0xcafebabfu;
            uint32_t narch; memcpy(&narch, file_base + 4, 4);
            narch = __builtin_bswap32(narch);
            int found = 0;
            for (uint32_t i = 0; i < narch; i++) {
                size_t ent = 8 + (size_t)i * (wide ? 32 : 20);
                if (ent + (wide ? 32 : 20) > file_len) die("bad fat header");
                uint32_t cputype; memcpy(&cputype, file_base + ent, 4);
                cputype = __builtin_bswap32(cputype);
                uint64_t off, size;
                if (wide) {
                    memcpy(&off, file_base + ent + 8, 8);
                    memcpy(&size, file_base + ent + 16, 8);
                    off = __builtin_bswap64(off); size = __builtin_bswap64(size);
                } else {
                    uint32_t o, z;
                    memcpy(&o, file_base + ent + 8, 4);
                    memcpy(&z, file_base + ent + 12, 4);
                    off = __builtin_bswap32(o); size = __builtin_bswap32(z);
                }
                if (cputype == CPU_TYPE_ARM64) {
                    if (off > file_len || size > file_len - off)
                        die("fat arm64 slice past EOF");
                    slice_off = (size_t)off; slice_len = (size_t)size;
                    found = 1;
                }
            }
            if (!found) die("fat binary without an arm64 slice");
            if (verbose) fprintf(stderr, "fat: arm64 slice at %#zx size %zu\n",
                                 slice_off, slice_len);
        }
    }
    if (slice_len < sizeof(struct mach_header_64)) die("file too small");
    const struct mach_header_64 *hdr =
        (const void *)(file_base + slice_off);
    if (hdr->magic != MH_MAGIC_64) die("not a Mach-O 64 file");
    if (hdr->cputype != CPU_TYPE_ARM64) die("not an arm64 Mach-O");
    if (sizeof(*hdr) + hdr->sizeofcmds > slice_len)
        die("load commands past EOF");

    struct dyld_info *info = NULL;
    uint32_t chained_off = 0, chained_size = 0;
    uint64_t entryoff = 0; int have_entry = 0;
    uint64_t unixthread_pc = 0;
    uint64_t text_vmaddr = 0;
    const uint8_t *cmd = file_base + slice_off + sizeof(*hdr);
    const uint8_t *cmds_end = cmd + hdr->sizeofcmds;
    for (uint32_t i = 0; i < hdr->ncmds; i++) {
        if (cmd + 8 > cmds_end) die("bad load command");
        uint32_t type, cmdsize;
        memcpy(&type, cmd, 4); memcpy(&cmdsize, cmd + 4, 4);
        if (cmdsize < 8 || cmd + cmdsize > cmds_end) die("bad load command");
        if (type == LC_SEGMENT_64) {
            if (cmdsize < sizeof(struct segment_command_64))
                die("short LC_SEGMENT_64");
            if (nsegs == segs_cap) {
                segs_cap = segs_cap ? segs_cap * 2 : 16;
                segs = realloc(segs, (size_t)segs_cap * sizeof(*segs));
                if (!segs) die("out of memory (segments)");
            }
            memcpy(&segs[nsegs], cmd, sizeof(segs[0]));
            if (!strncmp(segs[nsegs].segname, "__TEXT", 16)) text_vmaddr = segs[nsegs].vmaddr;
            uint32_t seg_nsects; memcpy(&seg_nsects, cmd + 64, 4);
            if (sizeof(struct segment_command_64) +
                    (uint64_t)seg_nsects * sizeof(struct section_64) > cmdsize)
                die("segment sections past load command");
            for (uint32_t si = 0; si < seg_nsects; si++) {
                if (nsects == sects_cap) {
                    sects_cap = sects_cap ? sects_cap * 2 : 64;
                    sects = realloc(sects, (size_t)sects_cap * sizeof(*sects));
                    if (!sects) die("out of memory (sections)");
                }
                memcpy(&sects[nsects],
                       cmd + sizeof(struct segment_command_64) +
                           si * sizeof(struct section_64),
                       sizeof(struct section_64));
                nsects++;
            }
            nsegs++;
        } else if (type == LC_DYLD_INFO_ONLY || type == LC_DYLD_INFO) {
            if (cmdsize < sizeof(struct dyld_info)) die("short LC_DYLD_INFO");
            info = malloc(sizeof(*info)); memcpy(info, cmd, sizeof(*info));
        } else if (type == LC_DYLD_CHAINED_FIXUPS) {
            if (cmdsize < 16) die("short LC_DYLD_CHAINED_FIXUPS");
            memcpy(&chained_off, cmd + 8, 4);
            memcpy(&chained_size, cmd + 12, 4);
        } else if (type == LC_MAIN) {
            if (cmdsize < sizeof(struct entry_point)) die("short LC_MAIN");
            struct entry_point ep; memcpy(&ep, cmd, sizeof(ep));
            entryoff = ep.entryoff; have_entry = 1;
        } else if (type == LC_UNIXTHREAD) {
            /* arm64 thread state: x[29], fp, lr, sp, pc, ... */
            if (cmdsize >= 16 + 33 * 8) {
                uint32_t flavor; memcpy(&flavor, cmd + 8, 4);
                if (flavor == 6 /* ARM_THREAD_STATE64 */)
                    memcpy(&unixthread_pc, cmd + 16 + 32 * 8, 8);
            }
        } else if (type == LC_ENCRYPTION_INFO_64) {
            if (cmdsize >= 20) {
                uint32_t cryptid; memcpy(&cryptid, cmd + 16, 4);
                trace_cryptid = (int)cryptid;
                if (cryptid) trace_encrypted++;
            }
        } else if (type == LC_LOAD_DYLIB || type == LC_ID_DYLIB ||
                   type == LC_LOAD_WEAK_DYLIB || type == LC_REEXPORT_DYLIB ||
                   type == LC_LAZY_LOAD_DYLIB || type == LC_LOAD_UPWARD_DYLIB ||
                   type == LC_LOAD_DYLINKER) {
            uint32_t name_off; memcpy(&name_off, cmd + 8, 4);
            if (name_off < cmdsize &&
                memchr(cmd + name_off, 0, cmdsize - name_off)) {
                trace_framework((const char *)cmd + name_off);
                if (verbose)
                    fprintf(stderr, "dylib: %s (served by clean-room registry)\n",
                            cmd + name_off);
            }
        }
        cmd += cmdsize;
    }
    if (!have_entry && unixthread_pc) {
        if (unixthread_pc < text_vmaddr)
            die("LC_UNIXTHREAD pc before __TEXT");
        entryoff = unixthread_pc - text_vmaddr;
        have_entry = 1;
    }
    if (!have_entry) die("no LC_MAIN/LC_UNIXTHREAD entry point");

    /* Reserve the whole image span, then map each segment into it. */
    uint64_t lo = UINT64_MAX, hi = 0;
    for (int i = 0; i < nsegs; i++) {
        if (!segs[i].vmsize || !segs[i].initprot) continue; /* skip __PAGEZERO */
        if (segs[i].vmaddr < lo) lo = segs[i].vmaddr;
        if (segs[i].vmaddr + segs[i].vmsize > hi) hi = segs[i].vmaddr + segs[i].vmsize;
    }
    if (lo == UINT64_MAX || hi <= lo || hi - lo > (16ULL << 30))
        die("bad image span");
    size_t span = (size_t)(hi - lo);
    uint8_t *reserve = mmap(NULL, span, PROT_NONE,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (reserve == MAP_FAILED) die("cannot reserve image span");
    image_base = lo;
    slide = (uint64_t)(uintptr_t)reserve - lo;

    for (int i = 0; i < nsegs; i++) {
        if (!segs[i].vmsize || !segs[i].initprot) continue;
        void *at = (void *)(uintptr_t)(segs[i].vmaddr + slide);
        if (segs[i].fileoff + segs[i].filesize > slice_len) die("segment past EOF");
        /* File-backed mapping first (clean pages are evictable under
           memory pressure on a 4 GB phone; binds copy-on-write only the
           pages they touch). Anonymous only for the zero-fill tail. */
        long ps = sysconf(_SC_PAGESIZE);
        size_t file_part = 0;
#if defined(__ANDROID__)
        /* Android W^X/SELinux: a file-backed mapping from app data
           cannot be mprotect()ed PROT_EXEC (rc=65 "mprotect failed"
           on device, while Linux CI passes). Map anonymous and copy;
           the memcpy below fills the whole segment. */
        (void)ps;
#else
        if (segs[i].filesize && (slice_off + segs[i].fileoff) % (uint64_t)ps == 0) {
            file_part = (size_t)((segs[i].filesize + ps - 1) & ~(uint64_t)(ps - 1));
            if (file_part > segs[i].vmsize) file_part = (size_t)segs[i].vmsize;
            void *m = mmap(at, file_part, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_FIXED, fd, (off_t)(slice_off + segs[i].fileoff));
            if (m == MAP_FAILED) die("cannot map segment file-backed");
        }
#endif
        if (file_part < segs[i].vmsize) {
            void *m = mmap((char *)at + file_part,
                           (size_t)segs[i].vmsize - file_part,
                           PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
            if (m == MAP_FAILED) die("cannot map segment tail");
            if (!file_part && segs[i].filesize)
                memcpy(at, file_base + slice_off + segs[i].fileoff, (size_t)segs[i].filesize);
        }
        if (verbose) fprintf(stderr, "segment %-16s vmaddr=%#llx vmsize=%#llx prot=%d\n",
                             segs[i].segname, (unsigned long long)segs[i].vmaddr,
                             (unsigned long long)segs[i].vmsize, segs[i].initprot);
    }

    /* Chained fixups supersede dyld-info opcodes when present: applying
       dyld-info rebases first would corrupt the encoded chain pointers. */
    if (chained_size) {
        do_chained_fixups(chained_off, chained_size);
    } else if (info) {
        do_rebase(info->rebase_off, info->rebase_size);
        do_bind(info->bind_off, info->bind_size, "bind");
        do_bind(info->weak_bind_off, info->weak_bind_size, "weak-bind");
        do_bind(info->lazy_bind_off, info->lazy_bind_size, "lazy-bind");
    }
    {
        const struct section_64 *classlist =
            find_section("__DATA_CONST", "__objc_classlist");
        if (!classlist) classlist = find_section("__DATA", "__objc_classlist");
        if (classlist)
            ina_objc_register_image(
                (void **)(uintptr_t)(classlist->addr + slide),
                (size_t)(classlist->size / 8));
        const struct section_64 *tdata =
            find_section("__DATA", "__thread_data");
        const struct section_64 *tbss =
            find_section("__DATA", "__thread_bss");
        size_t tls_size = 0;
        if (tdata) tls_size += (size_t)tdata->size;
        if (tbss) tls_size += (size_t)tbss->size;
        if (tls_size)
            ina_tls_register(tdata
                ? (const void *)(uintptr_t)(tdata->addr + slide) : NULL,
                tls_size);
        if (verbose && tls_size)
            fprintf(stderr, "tls template %zu bytes\n", tls_size);
    }
    if (missing_symbols) {
        trace_write();
        fprintf(stderr, "ina-loader: %d unimplemented symbol(s); guest not started\n",
                missing_symbols);
        return 65;
    }

    for (int i = 0; i < nsegs; i++) {
        if (!segs[i].vmsize || !segs[i].initprot) continue;
        int prot = 0;
        if (segs[i].initprot & 1) prot |= PROT_READ;
        if (segs[i].initprot & 2) prot |= PROT_WRITE;
        if (segs[i].initprot & 4) prot |= PROT_EXEC;
        void *at = (void *)(uintptr_t)(segs[i].vmaddr + slide);
        if (mprotect(at, (size_t)segs[i].vmsize, prot)) {
            int saved = errno, recovered = 0;
#if defined(__ANDROID__)
            /* Fallback: executable memfd (JIT-style) if anonymous
               PROT_EXEC is also denied. Copy the fixed-up segment,
               then map it back RX at the same address. */
            if (prot & PROT_EXEC) {
                int mfd = (int)syscall(SYS_memfd_create, "ina-guest", 0);
                if (mfd >= 0 && !ftruncate(mfd, (off_t)segs[i].vmsize) &&
                    pwrite(mfd, at, (size_t)segs[i].vmsize, 0) ==
                        (ssize_t)segs[i].vmsize &&
                    mmap(at, (size_t)segs[i].vmsize, prot,
                         MAP_SHARED | MAP_FIXED, mfd, 0) != MAP_FAILED)
                    recovered = 1;
                if (mfd >= 0) close(mfd);
            }
#endif
            if (!recovered) {
                fprintf(stderr, "ina-loader: mprotect %.16s prot=%d: %s\n",
                        segs[i].segname, prot, strerror(saved));
                die("mprotect failed");
            }
            fprintf(stderr, "ina-loader: %.16s exec via memfd fallback\n",
                    segs[i].segname);
        }
    }
#if defined(__aarch64__)
    __builtin___clear_cache((char *)reserve, (char *)reserve + span);
#endif
    uint64_t entry = text_vmaddr + entryoff + slide;
    diag_text_vmaddr = text_vmaddr; diag_entry = entry;
    if (verbose || dry_run)
        fprintf(stderr, "slide=%#llx entry=%#llx dry_run=%d\n",
                (unsigned long long)slide, (unsigned long long)entry, dry_run);
    if (dry_run) { trace_write(); struct rusage ru; getrusage(RUSAGE_SELF, &ru);
                   fprintf(stderr, "peak_rss_kb=%ld\n", ru.ru_maxrss);
                   printf("dry-run ok: %d segments, entry %#llx\n",
                          nsegs, (unsigned long long)entry); return 0; }
    trace_write();
#if !defined(__aarch64__)
    die("guest is arm64; this host is not. Use --dry-run here, run on arm64.");
#else
    diag_phase = "initializers"; fprintf(stderr, "phase: initializers\n"); fflush(stderr);
    /* initializers: __mod_init_func pointers, then __init_offsets */
    {
        const struct section_64 *mod_init =
            find_section("__DATA_CONST", "__mod_init_func");
        if (!mod_init) mod_init = find_section("__DATA", "__mod_init_func");
        if (mod_init) {
            void (**fns)(void) = (void (**)(void))(uintptr_t)(mod_init->addr + slide);
            fprintf(stderr, "mod_init count=%llu\n", (unsigned long long)(mod_init->size/8));
            for (uint64_t i = 0; i < mod_init->size / 8; i++) {
                diag_phase = "mod_init"; diag_index = (long)i;
                fprintf(stderr, "mod_init[%llu]=%p guest_off=%#llx\n",
                                     (unsigned long long)i, (void *)fns[i],
                                     (unsigned long long)((uintptr_t)fns[i]-slide-text_vmaddr)); fflush(stderr);
                fns[i]();
            }
        }
        const struct section_64 *init_off =
            find_section("__TEXT", "__init_offsets");
        if (init_off) {
            const uint32_t *offs =
                (const uint32_t *)(uintptr_t)(init_off->addr + slide);
            fprintf(stderr, "init_offsets count=%llu\n", (unsigned long long)(init_off->size/4));
            for (uint64_t i = 0; i < init_off->size / 4; i++) {
                diag_phase = "init_offsets"; diag_index = (long)i;
                void (*fn)(void) = (void (*)(void))(uintptr_t)
                    (text_vmaddr + offs[i] + slide);
                fprintf(stderr, "initializer[%llu] %#x -> %p\n",
                                     (unsigned long long)i, offs[i], (void *)fn); fflush(stderr);
                fn();
            }
        }
    }
    diag_phase = "main"; diag_index = -1;
    fprintf(stderr, "phase: main entry=%#llx guest_off=%#llx\n",
                         (unsigned long long)entry, (unsigned long long)entryoff); fflush(stderr);
    typedef int (*guest_main)(int, char **, char **, char **);
    const char *host_home = getenv("HOME");
    const char *host_tmp = getenv("TMPDIR");
    char home_env[1024], tmp_env[1024];
    snprintf(home_env, sizeof(home_env), "HOME=%s",
             host_home && *host_home ? host_home : "/tmp/ina-home");
    snprintf(tmp_env, sizeof(tmp_env), "TMPDIR=%s",
             host_tmp && *host_tmp ? host_tmp : "/tmp");
    char *envp[] = {"INA_DEVICE=iPhone19,7", home_env, tmp_env, "USER=mobile", NULL};
    char *apple[] = {"executable_path=ina-guest", NULL};
    int rc = ((guest_main)(uintptr_t)entry)(guest_argc, guest_argv, envp, apple);
    struct rusage ru; getrusage(RUSAGE_SELF, &ru);
    fprintf(stderr, "guest main returned rc=%d\npeak_rss_kb=%ld\n", rc, ru.ru_maxrss);
    fflush(NULL);
    /* Guest initializers may have registered host atexit destructors
       (forwarded __cxa_atexit) that hang on exit; a real app main
       (UIApplicationMain/App.main) does not return. Exit directly. */
    _exit(rc);
#endif
}
