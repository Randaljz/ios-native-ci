/* Clean-room Security keychain subset + SystemConfiguration
   reachability subset.
   Keychain: generic-password items only (SecItemAdd/CopyMatching/
   Update/Delete). Items persist in a JSON file (array of flat objects,
   value data base64) at $INA_KEYCHAIN_PATH, default
   /tmp/ina-keychain.json, written atomically (tmp+rename) with mode
   0600 under an flock. HONEST LIMIT: this is a local development
   store -- base64 is not encryption and there is no access control,
   entitlement, or Secure Enclave. Do not treat it as a real keychain.
   SideStore lane: every kSecAttr/kSecUse/kSecValue constant the
   guest imports gets real CFString storage whose value is the constant
   name itself (self-consistent as dictionary keys/values inside the
   guest; NOT Apple's four-character codes, so items written with them
   do not interchange with a real keychain). SecAccessControl/SecPolicy/
   SecKey creation return opaque dummy objects; SecCertificateCopyData/
   CopySerialNumberData return empty data; shared-web-credential calls
   complete with an unimplemented error; SecTrustEvaluateWithError
   always fails (never fakes trust) with an INAERR01-layout error that
   CFErrorGetCode/GetDomain/CopyUserInfo in objc_c_surface.c read.
   Reachability: GetFlags does a real DNS resolution (getaddrinfo,
   cached 5s); reachable means the name resolved. No callback/run-loop
   scheduling (SetCallback returns NO). No Apple code. */
#define _GNU_SOURCE
#include "ina_internal.h"
#include "runtime.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ---- layouts owned by sibling files (must stay in sync) ---- */
/* corefoundation.c: InaCF {int type; long refcount; union{...}} */
enum { CF_STRING = 1, CF_NUMBER, CF_ARRAY, CF_DICT, CF_DATA, CF_BOOL,
       CF_ATTRSTR };
typedef struct {
    int type;
    long refcount;
    union {
        struct { char *utf8; long len; } str;
        struct { double d; long long ll; } num;
        struct { void **items; long count; } arr;
        struct { void **keys; void **vals; long count; } dict;
        struct { unsigned char *bytes; long len; } data;
        struct { int value; } boolean;
        struct { void *string; void *attrs; } attr;
        char _pad[24];
    } u;
} InaCFLayout;
/* foundation.c: InaDict {isa, keys, vals, count, cap} */
typedef struct {
    void *isa;
    void **keys;
    void **vals;
    long count;
    long cap;
} InaNSDictLayout;
extern int ina_cf_type(void *o);
extern const char *ina_cf_string_utf8(void *o);

/* kSec* constants: static CFString objects, symbol address is
   &variable (same pattern as kCFBooleanTrue in corefoundation.c).
   String values are the public Security framework values. */
#define CFSTR_CONST(name, value)                                            \
    static InaCFLayout ina_const_##name = {                                 \
        CF_STRING, 1000000, .u.str = {(char *)(value), sizeof(value) - 1}}; \
    void *name = &ina_const_##name
CFSTR_CONST(kSecClass, "class");
CFSTR_CONST(kSecClassGenericPassword, "genp");
CFSTR_CONST(kSecClassInternetPassword, "inet");
CFSTR_CONST(kSecAttrService, "svce");
CFSTR_CONST(kSecAttrAccount, "acct");
CFSTR_CONST(kSecAttrGeneric, "gena");
CFSTR_CONST(kSecAttrLabel, "labl");
CFSTR_CONST(kSecAttrAccessGroup, "agrp");
CFSTR_CONST(kSecAttrAccessible, "pdmn");
CFSTR_CONST(kSecAttrAccessibleWhenUnlocked, "ak");
CFSTR_CONST(kSecAttrAccessibleAfterFirstUnlock, "ck");
CFSTR_CONST(kSecAttrAccessibleAlways, "dk");
CFSTR_CONST(kSecAttrSynchronizable, "sync");
CFSTR_CONST(kSecValueData, "v_Data");
CFSTR_CONST(kSecReturnData, "r_Data");
CFSTR_CONST(kSecReturnAttributes, "r_Attributes");
CFSTR_CONST(kSecReturnRef, "r_Ref");
CFSTR_CONST(kSecMatchLimit, "m_Limit");
CFSTR_CONST(kSecMatchLimitOne, "m_LimitOne");
CFSTR_CONST(kSecMatchLimitAll, "m_LimitAll");
CFSTR_CONST(kSecUseDataProtectionKeychain, "u_dp");

/* SideStore lane kSec* constants (value = constant name). */
CFSTR_CONST(kSecAttrAccessControl, "kSecAttrAccessControl");
CFSTR_CONST(kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly, "kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly");
CFSTR_CONST(kSecAttrAccessibleAlwaysThisDeviceOnly, "kSecAttrAccessibleAlwaysThisDeviceOnly");
CFSTR_CONST(kSecAttrAccessibleWhenPasscodeSetThisDeviceOnly, "kSecAttrAccessibleWhenPasscodeSetThisDeviceOnly");
CFSTR_CONST(kSecAttrAccessibleWhenUnlockedThisDeviceOnly, "kSecAttrAccessibleWhenUnlockedThisDeviceOnly");
CFSTR_CONST(kSecAttrAuthenticationType, "kSecAttrAuthenticationType");
CFSTR_CONST(kSecAttrAuthenticationTypeDPA, "kSecAttrAuthenticationTypeDPA");
CFSTR_CONST(kSecAttrAuthenticationTypeDefault, "kSecAttrAuthenticationTypeDefault");
CFSTR_CONST(kSecAttrAuthenticationTypeHTMLForm, "kSecAttrAuthenticationTypeHTMLForm");
CFSTR_CONST(kSecAttrAuthenticationTypeHTTPBasic, "kSecAttrAuthenticationTypeHTTPBasic");
CFSTR_CONST(kSecAttrAuthenticationTypeHTTPDigest, "kSecAttrAuthenticationTypeHTTPDigest");
CFSTR_CONST(kSecAttrAuthenticationTypeMSN, "kSecAttrAuthenticationTypeMSN");
CFSTR_CONST(kSecAttrAuthenticationTypeNTLM, "kSecAttrAuthenticationTypeNTLM");
CFSTR_CONST(kSecAttrAuthenticationTypeRPA, "kSecAttrAuthenticationTypeRPA");
CFSTR_CONST(kSecAttrComment, "kSecAttrComment");
CFSTR_CONST(kSecAttrCreationDate, "kSecAttrCreationDate");
CFSTR_CONST(kSecAttrCreator, "kSecAttrCreator");
CFSTR_CONST(kSecAttrDescription, "kSecAttrDescription");
CFSTR_CONST(kSecAttrIsInvisible, "kSecAttrIsInvisible");
CFSTR_CONST(kSecAttrIsNegative, "kSecAttrIsNegative");
CFSTR_CONST(kSecAttrKeyClass, "kSecAttrKeyClass");
CFSTR_CONST(kSecAttrKeyClassPrivate, "kSecAttrKeyClassPrivate");
CFSTR_CONST(kSecAttrKeyType, "kSecAttrKeyType");
CFSTR_CONST(kSecAttrKeyTypeEC, "kSecAttrKeyTypeEC");
CFSTR_CONST(kSecAttrKeyTypeRSA, "kSecAttrKeyTypeRSA");
CFSTR_CONST(kSecAttrModificationDate, "kSecAttrModificationDate");
CFSTR_CONST(kSecAttrPath, "kSecAttrPath");
CFSTR_CONST(kSecAttrPort, "kSecAttrPort");
CFSTR_CONST(kSecAttrProtocol, "kSecAttrProtocol");
CFSTR_CONST(kSecAttrProtocolAFP, "kSecAttrProtocolAFP");
CFSTR_CONST(kSecAttrProtocolAppleTalk, "kSecAttrProtocolAppleTalk");
CFSTR_CONST(kSecAttrProtocolDAAP, "kSecAttrProtocolDAAP");
CFSTR_CONST(kSecAttrProtocolEPPC, "kSecAttrProtocolEPPC");
CFSTR_CONST(kSecAttrProtocolFTP, "kSecAttrProtocolFTP");
CFSTR_CONST(kSecAttrProtocolFTPAccount, "kSecAttrProtocolFTPAccount");
CFSTR_CONST(kSecAttrProtocolFTPProxy, "kSecAttrProtocolFTPProxy");
CFSTR_CONST(kSecAttrProtocolFTPS, "kSecAttrProtocolFTPS");
CFSTR_CONST(kSecAttrProtocolHTTP, "kSecAttrProtocolHTTP");
CFSTR_CONST(kSecAttrProtocolHTTPProxy, "kSecAttrProtocolHTTPProxy");
CFSTR_CONST(kSecAttrProtocolHTTPS, "kSecAttrProtocolHTTPS");
CFSTR_CONST(kSecAttrProtocolHTTPSProxy, "kSecAttrProtocolHTTPSProxy");
CFSTR_CONST(kSecAttrProtocolIMAP, "kSecAttrProtocolIMAP");
CFSTR_CONST(kSecAttrProtocolIMAPS, "kSecAttrProtocolIMAPS");
CFSTR_CONST(kSecAttrProtocolIPP, "kSecAttrProtocolIPP");
CFSTR_CONST(kSecAttrProtocolIRC, "kSecAttrProtocolIRC");
CFSTR_CONST(kSecAttrProtocolIRCS, "kSecAttrProtocolIRCS");
CFSTR_CONST(kSecAttrProtocolLDAP, "kSecAttrProtocolLDAP");
CFSTR_CONST(kSecAttrProtocolLDAPS, "kSecAttrProtocolLDAPS");
CFSTR_CONST(kSecAttrProtocolNNTP, "kSecAttrProtocolNNTP");
CFSTR_CONST(kSecAttrProtocolNNTPS, "kSecAttrProtocolNNTPS");
CFSTR_CONST(kSecAttrProtocolPOP3, "kSecAttrProtocolPOP3");
CFSTR_CONST(kSecAttrProtocolPOP3S, "kSecAttrProtocolPOP3S");
CFSTR_CONST(kSecAttrProtocolRTSP, "kSecAttrProtocolRTSP");
CFSTR_CONST(kSecAttrProtocolRTSPProxy, "kSecAttrProtocolRTSPProxy");
CFSTR_CONST(kSecAttrProtocolSMB, "kSecAttrProtocolSMB");
CFSTR_CONST(kSecAttrProtocolSMTP, "kSecAttrProtocolSMTP");
CFSTR_CONST(kSecAttrProtocolSOCKS, "kSecAttrProtocolSOCKS");
CFSTR_CONST(kSecAttrProtocolSSH, "kSecAttrProtocolSSH");
CFSTR_CONST(kSecAttrProtocolTelnet, "kSecAttrProtocolTelnet");
CFSTR_CONST(kSecAttrProtocolTelnetS, "kSecAttrProtocolTelnetS");
CFSTR_CONST(kSecAttrSecurityDomain, "kSecAttrSecurityDomain");
CFSTR_CONST(kSecAttrServer, "kSecAttrServer");
CFSTR_CONST(kSecAttrSynchronizableAny, "kSecAttrSynchronizableAny");
CFSTR_CONST(kSecAttrType, "kSecAttrType");
void *kSecRandomDefault = NULL; /* default RNG sentinel */
CFSTR_CONST(kSecReturnPersistentRef, "kSecReturnPersistentRef");
CFSTR_CONST(kSecSharedPassword, "kSecSharedPassword");
CFSTR_CONST(kSecUseAuthenticationContext, "kSecUseAuthenticationContext");
CFSTR_CONST(kSecUseAuthenticationUI, "kSecUseAuthenticationUI");
CFSTR_CONST(kSecUseAuthenticationUIAllow, "kSecUseAuthenticationUIAllow");
CFSTR_CONST(kSecUseAuthenticationUIFail, "kSecUseAuthenticationUIFail");
CFSTR_CONST(kSecUseAuthenticationUISkip, "kSecUseAuthenticationUISkip");
CFSTR_CONST(kSecUseOperationPrompt, "kSecUseOperationPrompt");
CFSTR_CONST(kSecValuePersistentRef, "kSecValuePersistentRef");
CFSTR_CONST(kSecValueRef, "kSecValueRef");

enum {
    errSecSuccess = 0,
    errSecUnimplemented = -4,
    errSecIO = -36,
    errSecParam = -50,
    errSecAllocate = -108,
    errSecDuplicateItem = -25299,
    errSecItemNotFound = -25300
};

/* ---- generic CF/NS value extraction ---- */
static int is_cf(void *o) {
    /* CF objects start with a small type tag; NS objects start with
       an isa pointer. Without this, isa low bits alias a CF type. */
    if (!o || *(uintptr_t *)o > (uintptr_t)CF_ATTRSTR) return 0;
    int t = ina_cf_type(o);
    return t >= CF_STRING && t <= CF_ATTRSTR;
}
static const char *string_utf8(void *o) {
    if (!o) return NULL;
    if (is_cf(o)) {
        InaCFLayout *c = o;
        if (c->type != CF_STRING && c->type != CF_ATTRSTR) return NULL;
        return ina_cf_string_utf8(o);
    }
    if ((uintptr_t)*(void **)o < 4096) return NULL;
    if (!ina_lookup_imp(*(void **)o, "UTF8String")) return NULL;
    return ina_nsstring_utf8(o);
}
static const unsigned char *data_bytes(void *o, long *len_out) {
    if (!o) return NULL;
    if (is_cf(o)) {
        InaCFLayout *c = o;
        if (c->type != CF_DATA) return NULL;
        *len_out = c->u.data.len;
        return c->u.data.bytes;
    }
    if ((uintptr_t)*(void **)o < 4096) return NULL;
    InaIMP b = (InaIMP)ina_lookup_imp(*(void **)o, "bytes");
    InaIMP l = (InaIMP)ina_lookup_imp(*(void **)o, "length");
    if (!b || !l) return NULL;
    *len_out = (long)(uintptr_t)l(o, (void *)"length");
    return (const unsigned char *)b(o, (void *)"bytes");
}
static int bool_value(void *o, int dflt) {
    if (!o) return dflt;
    if (is_cf(o)) {
        InaCFLayout *c = o;
        if (c->type == CF_BOOL) return c->u.boolean.value;
        if (c->type == CF_NUMBER) return c->u.num.ll != 0;
        return dflt;
    }
    if ((uintptr_t)*(void **)o < 4096) return dflt;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)o, "boolValue");
    if (imp) return (int)(uintptr_t)imp(o, (void *)"boolValue") & 0xff;
    return dflt;
}
/* Dictionary lookup by key string value. Iterates entries directly so
   CFDictionary/NSDictionary and CFString/NSString keys all mix safely
   (NSDictionary objectForKey: would message a CF key object). */
static void *dict_get(void *dict, const char *key) {
    if (!dict) return NULL;
    void **keys, **vals;
    long count;
    if (is_cf(dict)) {
        InaCFLayout *c = dict;
        if (c->type != CF_DICT) return NULL;
        keys = c->u.dict.keys;
        vals = c->u.dict.vals;
        count = c->u.dict.count;
    } else {
        if ((uintptr_t)*(void **)dict < 4096) return NULL;
        InaNSDictLayout *d = dict;
        keys = d->keys;
        vals = d->vals;
        count = d->count;
        if (count < 0 || count > 100000) return NULL;
    }
    for (long i = 0; i < count; i++) {
        const char *k = string_utf8(keys[i]);
        if (k && !strcmp(k, key)) return vals[i];
    }
    return NULL;
}
/* create CF objects through the registry; NS fallback if CF absent */
static void *make_cf_data(const void *bytes, long len) {
    /* NSData: toll-free for CFData callers and messageable by ObjC
       guests ([found length]/[found bytes]); a raw CFData object has
       no isa and crashes guest messaging. */
    return ina_nsdata_new(bytes, len);
}
static void *make_cf_string(const char *s) {
    void *(*fn)(void *, const char *, unsigned) =
        (void *(*)(void *, const char *, unsigned))
            ina_lookup_symbol("_CFStringCreateWithCString");
    if (fn) return fn(NULL, s, 0x08000100u);
    return ina_nsstring_new(s, -1);
}
static void *make_cf_array(void **items, long count) {
    void *(*fn)(void *, const void **, long, const void *) =
        (void *(*)(void *, const void **, long, const void *))
            ina_lookup_symbol("_CFArrayCreate");
    if (fn) return fn(NULL, (const void **)items, count, NULL);
    return ina_nsarray_new(items, count);
}
static void *make_cf_dict(void **keys, void **vals, long count) {
    void *(*fn)(void *, const void **, const void **, long, const void *,
                const void *) =
        (void *(*)(void *, const void **, const void **, long, const void *,
                   const void *))ina_lookup_symbol("_CFDictionaryCreate");
    if (fn) return fn(NULL, (const void **)keys, (const void **)vals, count,
                      NULL, NULL);
    return ina_nsdictionary_new(keys, vals, count);
}

/* ---- keychain store: JSON file of flat string objects ---- */
typedef struct {
    char *service, *account, *generic, *label, *access_group, *accessible;
    unsigned char *data;
    long data_len;
} KcItem;
typedef struct { KcItem *items; long count, cap; } KcStore;

static const char *kc_path(void) {
    const char *p = getenv("INA_KEYCHAIN_PATH");
    return p && *p ? p : "/tmp/ina-keychain.json";
}
static char *xstrdup(const char *s) { return strdup(s ? s : ""); }
static void kc_item_clear(KcItem *it) {
    free(it->service); free(it->account); free(it->generic);
    free(it->label); free(it->access_group); free(it->accessible);
    free(it->data);
    memset(it, 0, sizeof(*it));
}
static void kc_store_free(KcStore *st) {
    for (long i = 0; i < st->count; i++) kc_item_clear(&st->items[i]);
    free(st->items);
    memset(st, 0, sizeof(*st));
}
static int kc_store_push(KcStore *st, KcItem *it) {
    if (st->count == st->cap) {
        long cap = st->cap ? st->cap * 2 : 8;
        KcItem *nb = realloc(st->items, sizeof(KcItem) * (size_t)cap);
        if (!nb) return 0;
        st->items = nb;
        st->cap = cap;
    }
    st->items[st->count++] = *it;
    return 1;
}
/* base64 */
static const char b64_alphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static char *b64_encode(const unsigned char *in, long len) {
    char *out = malloc((size_t)((len + 2) / 3) * 4 + 1);
    if (!out) return NULL;
    long o = 0;
    for (long i = 0; i < len; i += 3) {
        int rem = (int)(len - i > 3 ? 3 : len - i);
        uint32_t v = (uint32_t)in[i] << 16;
        if (rem > 1) v |= (uint32_t)in[i + 1] << 8;
        if (rem > 2) v |= in[i + 2];
        out[o++] = b64_alphabet[(v >> 18) & 63];
        out[o++] = b64_alphabet[(v >> 12) & 63];
        out[o++] = rem > 1 ? b64_alphabet[(v >> 6) & 63] : '=';
        out[o++] = rem > 2 ? b64_alphabet[v & 63] : '=';
    }
    out[o] = 0;
    return out;
}
static int b64_val(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}
static unsigned char *b64_decode(const char *in, long *len_out) {
    size_t n = strlen(in);
    unsigned char *out = malloc(n * 3 / 4 + 3);
    if (!out) return NULL;
    long o = 0;
    int acc = 0, acc_bits = 0;
    for (size_t i = 0; i < n; i++) {
        if (in[i] == '=' || isspace((unsigned char)in[i])) continue;
        int v = b64_val((unsigned char)in[i]);
        if (v < 0) { free(out); return NULL; }
        acc = (acc << 6) | v;
        acc_bits += 6;
        if (acc_bits >= 8) {
            acc_bits -= 8;
            out[o++] = (unsigned char)(acc >> acc_bits);
        }
    }
    *len_out = o;
    return out;
}
/* minimal JSON writer/parser for our own flat format */
static void json_escape(FILE *f, const char *s) {
    fputc('"', f);
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '"' || *p == '\\') fprintf(f, "\\%c", *p);
        else if (*p < 0x20) fprintf(f, "\\u%04x", *p);
        else fputc(*p, f);
    }
    fputc('"', f);
}
typedef struct { const char *p, *end; int failed; } JsonP;
static void json_skip(JsonP *j) {
    while (j->p < j->end && isspace((unsigned char)*j->p)) j->p++;
}
static int json_expect(JsonP *j, char c) {
    json_skip(j);
    if (j->p < j->end && *j->p == c) { j->p++; return 1; }
    j->failed = 1;
    return 0;
}
static char *json_string(JsonP *j) {
    json_skip(j);
    if (j->p >= j->end || *j->p != '"') { j->failed = 1; return NULL; }
    j->p++;
    size_t cap = 64, len = 0;
    char *buf = malloc(cap);
    if (!buf) { j->failed = 1; return NULL; }
    while (j->p < j->end && *j->p != '"') {
        unsigned char ch = (unsigned char)*j->p++;
        char tmp[4];
        int tn = 0;
        if (ch == '\\' && j->p < j->end) {
            char esc = *j->p++;
            switch (esc) {
            case 'n': tmp[tn++] = '\n'; break;
            case 't': tmp[tn++] = '\t'; break;
            case 'r': tmp[tn++] = '\r'; break;
            case 'b': tmp[tn++] = '\b'; break;
            case 'f': tmp[tn++] = '\f'; break;
            case 'u': {
                if (j->end - j->p < 4) { j->failed = 1; free(buf); return NULL; }
                unsigned code = 0;
                for (int i = 0; i < 4; i++) {
                    char hc = *j->p++;
                    code <<= 4;
                    code += isdigit((unsigned char)hc)
                                ? (unsigned)(hc - '0')
                                : (unsigned)(tolower((unsigned char)hc) - 'a' + 10);
                }
                if (code < 0x80) tmp[tn++] = (char)code;
                else if (code < 0x800) {
                    tmp[tn++] = (char)(0xc0 | (code >> 6));
                    tmp[tn++] = (char)(0x80 | (code & 0x3f));
                } else {
                    tmp[tn++] = (char)(0xe0 | (code >> 12));
                    tmp[tn++] = (char)(0x80 | ((code >> 6) & 0x3f));
                    tmp[tn++] = (char)(0x80 | (code & 0x3f));
                }
                break;
            }
            default: tmp[tn++] = esc; break;
            }
        } else {
            tmp[tn++] = (char)ch;
        }
        for (int i = 0; i < tn; i++) {
            if (len + 2 > cap) { cap *= 2; buf = realloc(buf, cap); }
            buf[len++] = tmp[i];
        }
    }
    if (j->p >= j->end) { j->failed = 1; free(buf); return NULL; }
    j->p++;
    buf[len] = 0;
    return buf;
}
static int kc_load(KcStore *st) {
    memset(st, 0, sizeof(*st));
    FILE *f = fopen(kc_path(), "rb");
    if (!f) return errno == ENOENT; /* no store yet: empty */
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > 64 * 1024 * 1024) { fclose(f); return 0; }
    char *buf = malloc((size_t)n + 1);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf); fclose(f); return 0;
    }
    fclose(f);
    buf[n] = 0;
    JsonP j = {buf, buf + n, 0};
    json_skip(&j);
    if (j.p == j.end) { free(buf); return 1; } /* empty file */
    if (!json_expect(&j, '[')) { free(buf); return 0; }
    json_skip(&j);
    if (j.p < j.end && *j.p == ']') { free(buf); return 1; }
    for (;;) {
        KcItem it;
        memset(&it, 0, sizeof(it));
        it.service = xstrdup(""); it.account = xstrdup("");
        it.generic = xstrdup(""); it.label = xstrdup("");
        it.access_group = xstrdup(""); it.accessible = xstrdup("");
        char *data_b64 = NULL;
        if (!json_expect(&j, '{')) { kc_item_clear(&it); free(buf); return 0; }
        json_skip(&j);
        if (!(j.p < j.end && *j.p == '}')) {
            for (;;) {
                char *key = json_string(&j);
                if (!key || !json_expect(&j, ':')) {
                    free(key); kc_item_clear(&it); free(data_b64);
                    free(buf); return 0;
                }
                char *val = json_string(&j);
                if (!val) {
                    free(key); kc_item_clear(&it); free(data_b64);
                    free(buf); return 0;
                }
                char **slot = !strcmp(key, "service") ? &it.service
                              : !strcmp(key, "account") ? &it.account
                              : !strcmp(key, "generic") ? &it.generic
                              : !strcmp(key, "label") ? &it.label
                              : !strcmp(key, "accessGroup") ? &it.access_group
                              : !strcmp(key, "accessible") ? &it.accessible
                              : !strcmp(key, "data") ? &data_b64 : NULL;
                if (slot) { free(*slot); *slot = val; } else free(val);
                free(key);
                json_skip(&j);
                if (j.p < j.end && *j.p == ',') { j.p++; continue; }
                break;
            }
        }
        if (!json_expect(&j, '}')) {
            kc_item_clear(&it); free(data_b64); free(buf); return 0;
        }
        it.data = b64_decode(data_b64 ? data_b64 : "", &it.data_len);
        free(data_b64);
        if (!it.data || !kc_store_push(st, &it)) {
            kc_item_clear(&it); free(buf); return 0;
        }
        json_skip(&j);
        if (j.p < j.end && *j.p == ',') { j.p++; continue; }
        break;
    }
    int ok = json_expect(&j, ']') && !j.failed;
    free(buf);
    return ok;
}
static int kc_save(KcStore *st) {
    const char *path = kc_path();
    char *tmp = malloc(strlen(path) + 16);
    if (!tmp) return 0;
    sprintf(tmp, "%s.tmp%ld", path, (long)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) { free(tmp); return 0; }
    fchmod(fd, 0600);
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); unlink(tmp); free(tmp); return 0; }
    fputs("[\n", f);
    for (long i = 0; i < st->count; i++) {
        KcItem *it = &st->items[i];
        char *data_b64 = b64_encode(it->data, it->data_len);
        fputs("{\"class\":\"genp\",\"service\":", f);
        json_escape(f, it->service);
        fputs(",\"account\":", f); json_escape(f, it->account);
        fputs(",\"generic\":", f); json_escape(f, it->generic);
        fputs(",\"label\":", f); json_escape(f, it->label);
        fputs(",\"accessGroup\":", f); json_escape(f, it->access_group);
        fputs(",\"accessible\":", f); json_escape(f, it->accessible);
        fputs(",\"data\":", f); json_escape(f, data_b64 ? data_b64 : "");
        fprintf(f, "}%s\n", i + 1 < st->count ? "," : "");
        free(data_b64);
    }
    fputs("]\n", f);
    int ok = fclose(f) == 0 && rename(tmp, path) == 0;
    if (!ok) unlink(tmp);
    free(tmp);
    return ok;
}
/* run fn(store) under an exclusive lock on <path>.lock; fn returns
   OSStatus and sets *dirty when the store must be saved */
typedef int (*KcOp)(KcStore *st, void *ctx, int *dirty);
static int kc_with_store(KcOp op, void *ctx) {
    const char *path = kc_path();
    char *lock_path = malloc(strlen(path) + 6);
    if (!lock_path) return errSecAllocate;
    sprintf(lock_path, "%s.lock", path);
    int lfd = open(lock_path, O_RDWR | O_CREAT, 0600);
    free(lock_path);
    if (lfd >= 0) flock(lfd, LOCK_EX);
    KcStore st;
    int status;
    if (!kc_load(&st)) {
        status = errSecIO;
    } else {
        int dirty = 0;
        status = op(&st, ctx, &dirty);
        if (dirty && status == errSecSuccess && !kc_save(&st))
            status = errSecIO;
        kc_store_free(&st);
    }
    if (lfd >= 0) { flock(lfd, LOCK_UN); close(lfd); }
    return status;
}

/* ---- SecItem ---- */
typedef struct {
    const char *service, *account, *generic, *label, *access_group,
        *accessible;
    int has_service, has_account, has_generic, has_access_group;
    const unsigned char *data;
    long data_len;
    int has_data;
    int return_data, return_attributes, match_all;
} KcQuery;
/* returns OSStatus; class must be genp when present */
static int kc_parse_query(void *dict, KcQuery *q, int for_add) {
    memset(q, 0, sizeof(*q));
    if (!dict) return errSecParam;
    const char *cls = string_utf8(dict_get(dict, "class"));
    if (cls && strcmp(cls, "genp")) return errSecUnimplemented;
    if (for_add && !cls) return errSecParam;
    struct { const char *key; const char **slot; int *has; } fields[] = {
        {"svce", &q->service, &q->has_service},
        {"acct", &q->account, &q->has_account},
        {"gena", &q->generic, &q->has_generic},
        {"labl", &q->label, NULL},
        {"agrp", &q->access_group, &q->has_access_group},
        {"pdmn", &q->accessible, NULL},
    };
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        void *v = dict_get(dict, fields[i].key);
        if (!v) continue;
        const char *s = string_utf8(v);
        if (!s) {
            /* kSecAttrGeneric may be NSData in real code; accept bytes
               as a NUL-terminated string when it has no interior NUL */
            long len = 0;
            const unsigned char *b = data_bytes(v, &len);
            if (b && len >= 0 && !memchr(b, 0, (size_t)len))
                s = (const char *)b;
            else
                return errSecParam;
        }
        *fields[i].slot = s;
        if (fields[i].has) *fields[i].has = 1;
    }
    void *vdata = dict_get(dict, "v_Data");
    if (vdata) {
        q->data = data_bytes(vdata, &q->data_len);
        if (!q->data && q->data_len != 0) return errSecParam;
        if (!q->data) { q->data = (const unsigned char *)""; q->data_len = 0; }
        q->has_data = 1;
    }
    q->return_data = bool_value(dict_get(dict, "r_Data"), 0);
    q->return_attributes = bool_value(dict_get(dict, "r_Attributes"), 0);
    const char *limit = string_utf8(dict_get(dict, "m_Limit"));
    q->match_all = limit && !strcmp(limit, "m_LimitAll");
    return errSecSuccess;
}
static int kc_identity_equal(KcItem *it, KcQuery *q) {
    return !strcmp(it->service, q->service ? q->service : "") &&
           !strcmp(it->account, q->account ? q->account : "") &&
           !strcmp(it->generic, q->generic ? q->generic : "") &&
           !strcmp(it->access_group,
                   q->access_group ? q->access_group : "");
}
static int kc_matches(KcItem *it, KcQuery *q) {
    if (q->has_service && strcmp(it->service, q->service)) return 0;
    if (q->has_account && strcmp(it->account, q->account)) return 0;
    if (q->has_generic && strcmp(it->generic, q->generic)) return 0;
    if (q->has_access_group && strcmp(it->access_group, q->access_group))
        return 0;
    return 1;
}
static void *kc_item_result(KcItem *it, KcQuery *q) {
    if (q->return_attributes) {
        void *keys[8], *vals[8];
        long n = 0;
        keys[n] = kSecClass; vals[n++] = kSecClassGenericPassword;
        keys[n] = kSecAttrService; vals[n++] = make_cf_string(it->service);
        keys[n] = kSecAttrAccount; vals[n++] = make_cf_string(it->account);
        if (it->generic[0]) {
            keys[n] = kSecAttrGeneric;
            vals[n++] = make_cf_string(it->generic);
        }
        if (it->label[0]) {
            keys[n] = kSecAttrLabel;
            vals[n++] = make_cf_string(it->label);
        }
        if (it->access_group[0]) {
            keys[n] = kSecAttrAccessGroup;
            vals[n++] = make_cf_string(it->access_group);
        }
        if (q->return_data) {
            keys[n] = kSecValueData;
            vals[n++] = make_cf_data(it->data, it->data_len);
        }
        return make_cf_dict(keys, vals, n);
    }
    /* return_data, or neither flag set (deviation: real SecItem wants an
       explicit return type; returning the data helps simple callers) */
    return make_cf_data(it->data, it->data_len);
}
typedef struct { KcQuery *q; void **result; } KcCtx;
static int kc_op_add(KcStore *st, void *ctx_v, int *dirty) {
    KcCtx *ctx = ctx_v;
    KcQuery *q = ctx->q;
    if (!q->has_data) return errSecParam;
    for (long i = 0; i < st->count; i++)
        if (kc_identity_equal(&st->items[i], q)) return errSecDuplicateItem;
    KcItem it;
    memset(&it, 0, sizeof(it));
    it.service = xstrdup(q->service);
    it.account = xstrdup(q->account);
    it.generic = xstrdup(q->generic);
    it.label = xstrdup(q->label);
    it.access_group = xstrdup(q->access_group);
    it.accessible = xstrdup(q->accessible);
    it.data = malloc((size_t)(q->data_len > 0 ? q->data_len : 1));
    if (!it.data) { kc_item_clear(&it); return errSecAllocate; }
    memcpy(it.data, q->data, (size_t)q->data_len);
    it.data_len = q->data_len;
    if (!kc_store_push(st, &it)) {
        kc_item_clear(&it);
        return errSecAllocate;
    }
    *dirty = 1;
    if (ctx->result)
        *ctx->result = (q->return_data || q->return_attributes)
                           ? kc_item_result(&st->items[st->count - 1], q)
                           : NULL;
    return errSecSuccess;
}
static int kc_op_copy(KcStore *st, void *ctx_v, int *dirty) {
    (void)dirty;
    KcCtx *ctx = ctx_v;
    KcQuery *q = ctx->q;
    void **found = NULL;
    long nfound = 0, cap = 0;
    for (long i = 0; i < st->count; i++) {
        if (!kc_matches(&st->items[i], q)) continue;
        if (!q->match_all) {
            if (ctx->result) *ctx->result = kc_item_result(&st->items[i], q);
            return errSecSuccess;
        }
        if (nfound == cap) {
            cap = cap ? cap * 2 : 8;
            found = realloc(found, sizeof(void *) * (size_t)cap);
            if (!found) return errSecAllocate;
        }
        found[nfound++] = kc_item_result(&st->items[i], q);
    }
    if (!nfound) {
        free(found);
        if (ctx->result) *ctx->result = NULL;
        return errSecItemNotFound;
    }
    if (ctx->result) *ctx->result = make_cf_array(found, nfound);
    free(found);
    return errSecSuccess;
}
typedef struct { KcQuery *q; KcQuery *update; } KcUpdateCtx;
static int kc_op_update(KcStore *st, void *ctx_v, int *dirty) {
    KcUpdateCtx *ctx = ctx_v;
    long changed = 0;
    for (long i = 0; i < st->count; i++) {
        KcItem *it = &st->items[i];
        if (!kc_matches(it, ctx->q)) continue;
        if (ctx->update->has_data) {
            unsigned char *nb =
                malloc((size_t)(ctx->update->data_len > 0
                                    ? ctx->update->data_len : 1));
            if (!nb) return errSecAllocate;
            memcpy(nb, ctx->update->data, (size_t)ctx->update->data_len);
            free(it->data);
            it->data = nb;
            it->data_len = ctx->update->data_len;
        }
        if (ctx->update->label) {
            free(it->label);
            it->label = xstrdup(ctx->update->label);
        }
        if (ctx->update->accessible) {
            free(it->accessible);
            it->accessible = xstrdup(ctx->update->accessible);
        }
        changed++;
    }
    if (!changed) return errSecItemNotFound;
    *dirty = 1;
    return errSecSuccess;
}
static int kc_op_delete(KcStore *st, void *ctx_v, int *dirty) {
    KcCtx *ctx = ctx_v;
    long kept = 0, removed = 0;
    for (long i = 0; i < st->count; i++) {
        if (kc_matches(&st->items[i], ctx->q)) {
            kc_item_clear(&st->items[i]);
            removed++;
        } else {
            st->items[kept++] = st->items[i];
        }
    }
    st->count = kept;
    if (!removed) return errSecItemNotFound;
    *dirty = 1;
    return errSecSuccess;
}
static int sec_item_add(void *attrs, void **result) {
    KcQuery q;
    int st = kc_parse_query(attrs, &q, 1);
    if (st != errSecSuccess) return st;
    KcCtx ctx = {&q, result};
    return kc_with_store(kc_op_add, &ctx);
}
static int sec_item_copy_matching(void *query, void **result) {
    KcQuery q;
    int st = kc_parse_query(query, &q, 0);
    if (st != errSecSuccess) return st;
    if (result) *result = NULL;
    KcCtx ctx = {&q, result};
    return kc_with_store(kc_op_copy, &ctx);
}
static int sec_item_update(void *query, void *attrs) {
    KcQuery q, update;
    int st = kc_parse_query(query, &q, 0);
    if (st != errSecSuccess) return st;
    st = kc_parse_query(attrs, &update, 0);
    if (st != errSecSuccess) return st;
    KcUpdateCtx ctx = {&q, &update};
    return kc_with_store(kc_op_update, &ctx);
}
static int sec_item_delete(void *query) {
    KcQuery q;
    int st = kc_parse_query(query, &q, 0);
    if (st != errSecSuccess) return st;
    KcCtx ctx = {&q, NULL};
    return kc_with_store(kc_op_delete, &ctx);
}
static void *sec_copy_error_message(int status, void *reserved) {
    (void)reserved;
    const char *msg;
    switch (status) {
    case 0: msg = "success"; break;
    case -4: msg = "unimplemented"; break;
    case -36: msg = "I/O error (keychain store)"; break;
    case -50: msg = "invalid parameter"; break;
    case -108: msg = "allocation failure"; break;
    case -25299: msg = "item already exists"; break;
    case -25300: msg = "item not found"; break;
    default: msg = "unknown Security error"; break;
    }
    return make_cf_string(msg);
}
static int sec_random_copy_bytes(const void *rnd, unsigned long count,
                                 void *bytes) {
    (void)rnd;
    if (!bytes && count) return errSecParam;
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return errSecIO;
    unsigned char *p = bytes;
    unsigned long left = count;
    while (left) {
        ssize_t n = read(fd, p, left);
        if (n <= 0) { close(fd); return errSecIO; }
        p += n;
        left -= (unsigned long)n;
    }
    close(fd);
    return errSecSuccess;
}

/* ---- SCNetworkReachability (real DNS resolve) ---- */
#define INA_REACH_MAGIC 0x53435245 /* 'SCRE' */
enum {
    kReachTransient = 1u << 0,
    kReachReachable = 1u << 1,
    kReachConnectionRequired = 1u << 2,
    kReachIsLocal = 1u << 16,
    kReachIsDirect = 1u << 17
};
typedef struct {
    int magic;
    long refcount;
    char *name;         /* hostname or IP literal */
    int is_ip_literal;
    unsigned cached_flags;
    time_t cached_at;
} InaReachability;
static InaReachability *reach_new(const char *name) {
    if (!name || !*name) return NULL;
    InaReachability *r = calloc(1, sizeof(*r));
    if (!r) return NULL;
    r->name = strdup(name);
    if (!r->name) { free(r); return NULL; }
    struct in_addr a4;
    struct in6_addr a6;
    r->is_ip_literal = inet_pton(AF_INET, name, &a4) == 1 ||
                       inet_pton(AF_INET6, name, &a6) == 1;
    r->magic = INA_REACH_MAGIC;
    r->refcount = 1;
    return r;
}
static void *reach_create_with_name(void *alloc, const char *name) {
    (void)alloc;
    return reach_new(name);
}
static void *reach_create_with_address(void *alloc, const void *address) {
    (void)alloc;
    if (!address) return NULL;
    const struct sockaddr *sa = address;
    char buf[INET6_ADDRSTRLEN];
    const void *src = NULL;
    if (sa->sa_family == AF_INET)
        src = &((const struct sockaddr_in *)sa)->sin_addr;
    else if (sa->sa_family == AF_INET6)
        src = &((const struct sockaddr_in6 *)sa)->sin6_addr;
    else
        return NULL;
    if (!inet_ntop(sa->sa_family, src, buf, sizeof(buf))) return NULL;
    return reach_new(buf);
}
static int addr_is_local(const struct sockaddr *sa) {
    if (sa->sa_family == AF_INET) {
        uint32_t a = ntohl(((const struct sockaddr_in *)sa)->sin_addr.s_addr);
        return (a >> 24) == 127 || (a >> 24) == 10 ||
               (a >> 20) == (172 << 4 | 1) /* 172.16/12: top 12 bits */ ||
               (a >> 16) == (192 << 8 | 168) || (a >> 16) == (169 << 8 | 254);
    }
    if (sa->sa_family == AF_INET6) {
        const unsigned char *b =
            ((const struct sockaddr_in6 *)sa)->sin6_addr.s6_addr;
        int loopback = 1;
        for (int i = 0; i < 15; i++) if (b[i]) loopback = 0;
        return (loopback && b[15] == 1) || (b[0] & 0xfe) == 0xfc ||
               (b[0] == 0xfe && (b[1] & 0xc0) == 0x80);
    }
    return 0;
}
static int reach_get_flags(void *o, unsigned *flags_out) {
    if (!flags_out) return 0;
    *flags_out = 0;
    if (!o || ((InaReachability *)o)->magic != INA_REACH_MAGIC) return 0;
    InaReachability *r = o;
    time_t now = time(NULL);
    if (r->cached_at && now - r->cached_at < 5) {
        *flags_out = r->cached_flags;
        return 1;
    }
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    unsigned flags = 0;
    if (getaddrinfo(r->name, NULL, &hints, &res) == 0 && res) {
        flags |= kReachReachable;
        if (r->is_ip_literal) flags |= kReachIsDirect;
        for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
            if (addr_is_local(ai->ai_addr)) {
                flags |= kReachIsLocal | kReachIsDirect;
                break;
            }
        }
        /* DNS resolved, so a connection path exists; we do not claim
           ConnectionRequired/WWAN -- we cannot know the interface. */
        freeaddrinfo(res);
    }
    r->cached_flags = flags;
    r->cached_at = now;
    *flags_out = flags;
    return 1;
}
static int reach_set_callback(void *o, void *cb, void *ctx) {
    (void)o; (void)cb; (void)ctx;
    fprintf(stderr, "[ina] SCNetworkReachabilitySetCallback: callbacks "
                    "not implemented, poll GetFlags instead\n");
    return 0;
}
static int reach_schedule(void *o, void *run_loop, void *mode) {
    (void)o; (void)run_loop; (void)mode;
    return 0;
}
static void *reach_retain(void *o) {
    if (o && ((InaReachability *)o)->magic == INA_REACH_MAGIC)
        ((InaReachability *)o)->refcount++;
    return o;
}
static void reach_release(void *o) {
    if (!o || ((InaReachability *)o)->magic != INA_REACH_MAGIC) return;
    InaReachability *r = o;
    if (--r->refcount <= 0) { free(r->name); free(r); }
}


/* ---- SideStore lane: Sec* functions beyond the keychain subset ---- */
/* Error object layout shared with objc_c_surface.c (keep in sync). */
#define INA_SEC_ERROR_MAGIC 0x494e414552523031ull /* 'INAERR01' */
typedef struct { uint64_t magic; long code; char domain[64]; void *userinfo; }
    InaSecError;
static void *sec_make_error(long code) {
    InaSecError *e = calloc(1, sizeof(*e));
    if (!e) return NULL;
    e->magic = INA_SEC_ERROR_MAGIC;
    e->code = code;
    snprintf(e->domain, sizeof(e->domain), "NSOSStatusErrorDomain");
    return e;
}
static void *sec_dummy_object(void) { return calloc(1, 64); }
static void *sec_access_control_create(void *alloc, void *protection,
                                       unsigned long flags, void **error) {
    (void)alloc; (void)protection; (void)flags;
    if (error) *error = NULL;
    return sec_dummy_object();
}
static void *sec_policy_create_basic_x509(void) { return sec_dummy_object(); }
static void *sec_policy_create_revocation(void *options) {
    (void)options; return sec_dummy_object();
}
static void *sec_key_create_with_data(void *alloc, void *key_data,
                                      void *attributes, void **error) {
    (void)alloc; (void)key_data; (void)attributes;
    if (error) *error = NULL;
    return sec_dummy_object();
}
static void *sec_certificate_copy_data(void *cert) {
    (void)cert; return ina_nsdata_new(NULL, 0);
}
static void *sec_certificate_copy_serial(void *cert, void **error) {
    (void)cert;
    if (error) *error = NULL;
    return ina_nsdata_new(NULL, 0);
}
static int sec_trust_evaluate_with_error(void *trust, void **error) {
    (void)trust;
    /* Never fake trust: evaluation is unimplemented, say so. */
    if (error) *error = sec_make_error(errSecUnimplemented);
    return 0;
}
static int sec_trust_set_policies(void *trust, void *policies) {
    (void)trust; (void)policies; return errSecSuccess;
}
static int sec_trust_set_network_fetch(void *trust, int allowed) {
    (void)trust; (void)allowed; return errSecSuccess;
}
static void *sec_create_shared_password(void) {
    return make_cf_string("ina-shared-credential-password");
}
/* Completion blocks: {isa, flags, reserved, invoke, descriptor}. */
struct InaSecBlock { void *isa; int flags; int reserved; void *invoke;
                     void *descriptor; };
static void sec_invoke_error_block(void *block, void *error) {
    if (!block) return;
    struct InaSecBlock *b = block;
    void (*fn)(void *, void *);
    *(void **)&fn = b->invoke;
    if (fn) fn(b, error);
}
static void sec_add_shared_credential(void *domain, void *account,
                                      void *password, void *completion) {
    (void)domain; (void)account; (void)password;
    sec_invoke_error_block(completion, sec_make_error(errSecUnimplemented));
}
static void sec_request_shared_credential(void *domain, void *account,
                                          void *completion) {
    (void)domain; (void)account;
    if (!completion) return;
    struct InaSecBlock *b = completion;
    void (*fn)(void *, void *, void *);
    *(void **)&fn = b->invoke;
    if (fn) fn(b, NULL, sec_make_error(errSecUnimplemented));
}

struct InaSym { const char *name; void *addr; };
const struct InaSym ina_security_symbols[] = {
    {"_SecItemAdd", (void *)sec_item_add},
    {"_SecItemCopyMatching", (void *)sec_item_copy_matching},
    {"_SecItemUpdate", (void *)sec_item_update},
    {"_SecItemDelete", (void *)sec_item_delete},
    {"_SecCopyErrorMessageString", (void *)sec_copy_error_message},
    {"_SecRandomCopyBytes", (void *)sec_random_copy_bytes},
    {"_kSecClass", &kSecClass},
    {"_kSecClassGenericPassword", &kSecClassGenericPassword},
    {"_kSecClassInternetPassword", &kSecClassInternetPassword},
    {"_kSecAttrService", &kSecAttrService},
    {"_kSecAttrAccount", &kSecAttrAccount},
    {"_kSecAttrGeneric", &kSecAttrGeneric},
    {"_kSecAttrLabel", &kSecAttrLabel},
    {"_kSecAttrAccessGroup", &kSecAttrAccessGroup},
    {"_kSecAttrAccessible", &kSecAttrAccessible},
    {"_kSecAttrAccessibleWhenUnlocked", &kSecAttrAccessibleWhenUnlocked},
    {"_kSecAttrAccessibleAfterFirstUnlock",
     &kSecAttrAccessibleAfterFirstUnlock},
    {"_kSecAttrAccessibleAlways", &kSecAttrAccessibleAlways},
    {"_kSecAttrSynchronizable", &kSecAttrSynchronizable},
    {"_kSecValueData", &kSecValueData},
    {"_kSecReturnData", &kSecReturnData},
    {"_kSecReturnAttributes", &kSecReturnAttributes},
    {"_kSecReturnRef", &kSecReturnRef},
    {"_kSecMatchLimit", &kSecMatchLimit},
    {"_kSecMatchLimitOne", &kSecMatchLimitOne},
    {"_kSecMatchLimitAll", &kSecMatchLimitAll},
    {"_kSecUseDataProtectionKeychain", &kSecUseDataProtectionKeychain},
    {"_SCNetworkReachabilityCreateWithName",
     (void *)reach_create_with_name},
    {"_SCNetworkReachabilityCreateWithAddress",
     (void *)reach_create_with_address},
    {"_SCNetworkReachabilityGetFlags", (void *)reach_get_flags},
    {"_SCNetworkReachabilitySetCallback", (void *)reach_set_callback},
    {"_SCNetworkReachabilityScheduleWithRunLoop", (void *)reach_schedule},
    {"_SCNetworkReachabilityUnscheduleFromRunLoop", (void *)reach_schedule},
    {"_SCNetworkReachabilityRetain", (void *)reach_retain},
    {"_SCNetworkReachabilityRelease", (void *)reach_release},
    {"_SecAccessControlCreateWithFlags", (void *)sec_access_control_create},
    {"_SecAddSharedWebCredential", (void *)sec_add_shared_credential},
    {"_SecCertificateCopyData", (void *)sec_certificate_copy_data},
    {"_SecCertificateCopySerialNumberData", (void *)sec_certificate_copy_serial},
    {"_SecCreateSharedWebCredentialPassword", (void *)sec_create_shared_password},
    {"_SecKeyCreateWithData", (void *)sec_key_create_with_data},
    {"_SecPolicyCreateBasicX509", (void *)sec_policy_create_basic_x509},
    {"_SecPolicyCreateRevocation", (void *)sec_policy_create_revocation},
    {"_SecRequestSharedWebCredential", (void *)sec_request_shared_credential},
    {"_SecTrustEvaluateWithError", (void *)sec_trust_evaluate_with_error},
    {"_SecTrustSetNetworkFetchAllowed", (void *)sec_trust_set_network_fetch},
    {"_SecTrustSetPolicies", (void *)sec_trust_set_policies},
    {"_kSecAttrAccessControl", &kSecAttrAccessControl},
    {"_kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly", &kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly},
    {"_kSecAttrAccessibleAlwaysThisDeviceOnly", &kSecAttrAccessibleAlwaysThisDeviceOnly},
    {"_kSecAttrAccessibleWhenPasscodeSetThisDeviceOnly", &kSecAttrAccessibleWhenPasscodeSetThisDeviceOnly},
    {"_kSecAttrAccessibleWhenUnlockedThisDeviceOnly", &kSecAttrAccessibleWhenUnlockedThisDeviceOnly},
    {"_kSecAttrAuthenticationType", &kSecAttrAuthenticationType},
    {"_kSecAttrAuthenticationTypeDPA", &kSecAttrAuthenticationTypeDPA},
    {"_kSecAttrAuthenticationTypeDefault", &kSecAttrAuthenticationTypeDefault},
    {"_kSecAttrAuthenticationTypeHTMLForm", &kSecAttrAuthenticationTypeHTMLForm},
    {"_kSecAttrAuthenticationTypeHTTPBasic", &kSecAttrAuthenticationTypeHTTPBasic},
    {"_kSecAttrAuthenticationTypeHTTPDigest", &kSecAttrAuthenticationTypeHTTPDigest},
    {"_kSecAttrAuthenticationTypeMSN", &kSecAttrAuthenticationTypeMSN},
    {"_kSecAttrAuthenticationTypeNTLM", &kSecAttrAuthenticationTypeNTLM},
    {"_kSecAttrAuthenticationTypeRPA", &kSecAttrAuthenticationTypeRPA},
    {"_kSecAttrComment", &kSecAttrComment},
    {"_kSecAttrCreationDate", &kSecAttrCreationDate},
    {"_kSecAttrCreator", &kSecAttrCreator},
    {"_kSecAttrDescription", &kSecAttrDescription},
    {"_kSecAttrIsInvisible", &kSecAttrIsInvisible},
    {"_kSecAttrIsNegative", &kSecAttrIsNegative},
    {"_kSecAttrKeyClass", &kSecAttrKeyClass},
    {"_kSecAttrKeyClassPrivate", &kSecAttrKeyClassPrivate},
    {"_kSecAttrKeyType", &kSecAttrKeyType},
    {"_kSecAttrKeyTypeEC", &kSecAttrKeyTypeEC},
    {"_kSecAttrKeyTypeRSA", &kSecAttrKeyTypeRSA},
    {"_kSecAttrModificationDate", &kSecAttrModificationDate},
    {"_kSecAttrPath", &kSecAttrPath},
    {"_kSecAttrPort", &kSecAttrPort},
    {"_kSecAttrProtocol", &kSecAttrProtocol},
    {"_kSecAttrProtocolAFP", &kSecAttrProtocolAFP},
    {"_kSecAttrProtocolAppleTalk", &kSecAttrProtocolAppleTalk},
    {"_kSecAttrProtocolDAAP", &kSecAttrProtocolDAAP},
    {"_kSecAttrProtocolEPPC", &kSecAttrProtocolEPPC},
    {"_kSecAttrProtocolFTP", &kSecAttrProtocolFTP},
    {"_kSecAttrProtocolFTPAccount", &kSecAttrProtocolFTPAccount},
    {"_kSecAttrProtocolFTPProxy", &kSecAttrProtocolFTPProxy},
    {"_kSecAttrProtocolFTPS", &kSecAttrProtocolFTPS},
    {"_kSecAttrProtocolHTTP", &kSecAttrProtocolHTTP},
    {"_kSecAttrProtocolHTTPProxy", &kSecAttrProtocolHTTPProxy},
    {"_kSecAttrProtocolHTTPS", &kSecAttrProtocolHTTPS},
    {"_kSecAttrProtocolHTTPSProxy", &kSecAttrProtocolHTTPSProxy},
    {"_kSecAttrProtocolIMAP", &kSecAttrProtocolIMAP},
    {"_kSecAttrProtocolIMAPS", &kSecAttrProtocolIMAPS},
    {"_kSecAttrProtocolIPP", &kSecAttrProtocolIPP},
    {"_kSecAttrProtocolIRC", &kSecAttrProtocolIRC},
    {"_kSecAttrProtocolIRCS", &kSecAttrProtocolIRCS},
    {"_kSecAttrProtocolLDAP", &kSecAttrProtocolLDAP},
    {"_kSecAttrProtocolLDAPS", &kSecAttrProtocolLDAPS},
    {"_kSecAttrProtocolNNTP", &kSecAttrProtocolNNTP},
    {"_kSecAttrProtocolNNTPS", &kSecAttrProtocolNNTPS},
    {"_kSecAttrProtocolPOP3", &kSecAttrProtocolPOP3},
    {"_kSecAttrProtocolPOP3S", &kSecAttrProtocolPOP3S},
    {"_kSecAttrProtocolRTSP", &kSecAttrProtocolRTSP},
    {"_kSecAttrProtocolRTSPProxy", &kSecAttrProtocolRTSPProxy},
    {"_kSecAttrProtocolSMB", &kSecAttrProtocolSMB},
    {"_kSecAttrProtocolSMTP", &kSecAttrProtocolSMTP},
    {"_kSecAttrProtocolSOCKS", &kSecAttrProtocolSOCKS},
    {"_kSecAttrProtocolSSH", &kSecAttrProtocolSSH},
    {"_kSecAttrProtocolTelnet", &kSecAttrProtocolTelnet},
    {"_kSecAttrProtocolTelnetS", &kSecAttrProtocolTelnetS},
    {"_kSecAttrSecurityDomain", &kSecAttrSecurityDomain},
    {"_kSecAttrServer", &kSecAttrServer},
    {"_kSecAttrSynchronizableAny", &kSecAttrSynchronizableAny},
    {"_kSecAttrType", &kSecAttrType},
    {"_kSecRandomDefault", &kSecRandomDefault},
    {"_kSecReturnPersistentRef", &kSecReturnPersistentRef},
    {"_kSecSharedPassword", &kSecSharedPassword},
    {"_kSecUseAuthenticationContext", &kSecUseAuthenticationContext},
    {"_kSecUseAuthenticationUI", &kSecUseAuthenticationUI},
    {"_kSecUseAuthenticationUIAllow", &kSecUseAuthenticationUIAllow},
    {"_kSecUseAuthenticationUIFail", &kSecUseAuthenticationUIFail},
    {"_kSecUseAuthenticationUISkip", &kSecUseAuthenticationUISkip},
    {"_kSecUseOperationPrompt", &kSecUseOperationPrompt},
    {"_kSecValuePersistentRef", &kSecValuePersistentRef},
    {"_kSecValueRef", &kSecValueRef},
    {NULL, NULL},
};
const int ina_security_symbol_count =
    (int)(sizeof(ina_security_symbols) / sizeof(ina_security_symbols[0])) - 1;
const int ina_security_count =
    (int)(sizeof(ina_security_symbols) / sizeof(ina_security_symbols[0])) - 1;
