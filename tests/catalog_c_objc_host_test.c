/* Host test for the catalog C/ObjC common surface (catalog_c_objc.c):
   ObjC runtime weak/opt, generated classes, constants, CF, CMTime,
   CVPixelBuffer, CommonCrypto via OpenSSL, host forwards, archiving.
   Links every runtime source except loader.c (like the touch test). */
#include "../src/ina_internal.h"
#include <stdio.h>
#include <string.h>

extern void *ina_lookup_symbol(const char *name);

static int failures;
static void check(int cond, const char *what) {
    printf("%s %s\n", cond ? "ok  " : "FAIL", what);
    if (!cond) failures++;
}
static void *msg(void *obj, const char *sel) {
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    return imp ? imp(obj, (void *)sel) : NULL;
}
static void *msg1(void *obj, const char *sel, void *a) {
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    return imp ? ((void *(*)(void *, void *, void *))imp)(obj, (void *)sel, a)
               : NULL;
}

int main(void) {
    ina_runtime_init();

    /* symbols resolve */
    const char *names[] = {
        "_objc_opt_isKindOfClass", "_objc_storeWeak", "_OBJC_CLASS_$_NSUUID",
        "_OBJC_CLASS_$_UISwitch", "_OBJC_METACLASS_$_CIFilter",
        "_UIApplicationWillResignActiveNotification", "_CGRectZero",
        "_CFUUIDCreate", "_CMTimeMake", "_CVPixelBufferCreate",
        "_CC_MD5", "_sqlite3_libversion_number", "_dispatch_source_create",
        "__dispatch_main_q", "_kCFNull", NULL};
    for (int i = 0; names[i]; i++) {
        char buf[128];
        snprintf(buf, sizeof(buf), "symbol %s", names[i]);
        check(ina_lookup_symbol(names[i]) != NULL, buf);
    }

    /* NSUUID */
    InaClass *uuid_cls = ina_class_named("NSUUID");
    check(uuid_cls != NULL, "NSUUID class registered");
    void *uuid = msg(uuid_cls, "UUID");
    const char *uuid_str = ina_nsstring_utf8(msg(uuid, "UUIDString"));
    check(strlen(uuid_str) == 36 && uuid_str[8] == '-', "NSUUID UUIDString shape");

    /* generated UI class under public superclass */
    InaClass *switch_cls = ina_class_named("UISwitch");
    InaClass *control_cls = ina_class_named("UIControl");
    void *sw = msg(switch_cls, "new");
    int (*opt_is_kind)(void *, InaClass *) =
        ina_lookup_symbol("_objc_opt_isKindOfClass");
    check(opt_is_kind(sw, control_cls), "UISwitch isKindOfClass UIControl");
    check(opt_is_kind(sw, switch_cls), "UISwitch isKindOfClass UISwitch");

    /* weak refs */
    void *slot = NULL;
    void *(*store_weak)(void **, void *) = ina_lookup_symbol("_objc_storeWeak");
    void *(*load_weak)(void **) = ina_lookup_symbol("_objc_loadWeakRetained");
    store_weak(&slot, uuid);
    check(load_weak(&slot) == uuid, "weak store/load roundtrip");

    /* class_addMethod overlay */
    InaClass *locale_cls = ina_class_named("NSLocale");
    void *locale = msg(locale_cls, "currentLocale");
    check(strlen(ina_nsstring_utf8(msg(locale, "localeIdentifier"))) >= 2,
          "NSLocale identifier");
    int (*add_method)(InaClass *, const char *, void *, const char *) =
        ina_lookup_symbol("_class_addMethod");
    extern void *catalog_test_imp(void *, void *);
    check(add_method(locale_cls, "catalogTest", (void *)catalog_test_imp,
                     "@16@0:8") == 1,
          "class_addMethod accepted");
    check(msg(locale, "catalogTest") == locale, "overlay method dispatch");

    /* dynamic class */
    InaClass *(*allocate_pair)(InaClass *, const char *, size_t) =
        ina_lookup_symbol("_objc_allocateClassPair");
    InaClass *dyn = allocate_pair(ina_class_named("NSObject"),
                                  "CatalogDynamicClass", 0);
    check(dyn && ina_class_named("CatalogDynamicClass") == dyn,
          "objc_allocateClassPair registers class");
    check(msg(dyn, "new") != NULL, "dynamic class alloc/init");

    /* constants */
    void **notif = ina_lookup_symbol("_UIApplicationWillResignActiveNotification");
    check(notif && *notif &&
              !strcmp(ina_nsstring_utf8(*notif),
                      "UIApplicationWillResignActiveNotification"),
          "notification constant value");
    double *rect_zero = ina_lookup_symbol("_CGRectZero");
    check(rect_zero && rect_zero[0] == 0 && rect_zero[2] == 0, "CGRectZero");
    void **cfnull = ina_lookup_symbol("_kCFNull");
    check(cfnull && *cfnull != NULL, "kCFNull filled");

    /* CFUUID + CFArray mutable */
    void *(*cf_uuid_create)(void *) = ina_lookup_symbol("_CFUUIDCreate");
    void *cf_uuid = cf_uuid_create(NULL);
    check(cf_uuid && strlen(ina_nsstring_utf8(msg(cf_uuid, "UUIDString"))) == 36,
          "CFUUIDCreate");
    void *(*cf_array_create)(void *, long, const void *) =
        ina_lookup_symbol("_CFArrayCreateMutable");
    void (*cf_array_append)(void *, const void *) =
        ina_lookup_symbol("_CFArrayAppendValue");
    void *arr = cf_array_create(NULL, 0, NULL);
    cf_array_append(arr, uuid);
    cf_array_append(arr, locale);
    long (*cf_array_count)(void *) = ina_lookup_symbol("_CFArrayGetCount");
    check(cf_array_count && cf_array_count(arr) == 2, "CFArrayCreateMutable/Append");

    /* CMTime math */
    struct { long long value; int timescale; unsigned flags; long long epoch; }
        (*time_make)(long long, int) = ina_lookup_symbol("_CMTimeMake");
    double (*time_seconds)(__typeof__(time_make(0, 1))) =
        ina_lookup_symbol("_CMTimeGetSeconds");
    check(time_seconds(time_make(1500, 600)) == 2.5, "CMTimeMake/GetSeconds");

    /* CVPixelBuffer */
    long (*pb_create)(void *, long, long, unsigned, void *, void **) =
        ina_lookup_symbol("_CVPixelBufferCreate");
    void *pb = NULL;
    check(pb_create(NULL, 64, 32, 0x42475241, NULL, &pb) == 0 && pb,
          "CVPixelBufferCreate");
    long (*pb_width)(void *) = ina_lookup_symbol("_CVPixelBufferGetWidth");
    void *(*pb_base)(void *) = ina_lookup_symbol("_CVPixelBufferGetBaseAddress");
    check(pb_width(pb) == 64 && pb_base(pb) != NULL, "CVPixelBuffer geometry");

    /* CommonCrypto: MD5("abc") known vector + AES roundtrip */
    unsigned char *(*cc_md5)(const void *, unsigned long, unsigned char *) =
        ina_lookup_symbol("_CC_MD5");
    unsigned char digest[16];
    cc_md5("abc", 3, digest);
    static const unsigned char expect[16] = {
        0x90, 0x01, 0x50, 0x98, 0x3c, 0xd2, 0x4f, 0xb0,
        0xd6, 0x96, 0x3f, 0x7d, 0x28, 0xe1, 0x7f, 0x72};
    check(!memcmp(digest, expect, 16), "CC_MD5 known vector");
    long (*cc_crypt)(unsigned, unsigned, unsigned, const void *, unsigned long,
                     const void *, const void *, unsigned long, void *,
                     unsigned long, unsigned long *) =
        ina_lookup_symbol("_CCCrypt");
    unsigned char key[16] = {0}, iv[16] = {0}, cipher[64], plain[64];
    unsigned long moved = 0, moved2 = 0;
    long st = cc_crypt(0, 0, 1, key, 16, iv, "hello catalog!!", 16,
                       cipher, sizeof(cipher), &moved);
    check(st == 0 && moved == 32, "CCCrypt AES encrypt (PKCS7)");
    st = cc_crypt(1, 0, 1, key, 16, iv, cipher, moved,
                  plain, sizeof(plain), &moved2);
    check(st == 0 && moved2 == 16 && !memcmp(plain, "hello catalog!!", 16),
          "CCCrypt AES decrypt roundtrip");

    /* host forward: sqlite3 version */
    int (*sqlite_version)(void) = ina_lookup_symbol("_sqlite3_libversion_number");
    check(sqlite_version && sqlite_version() > 3000000,
          "host forward sqlite3_libversion_number");

    /* keyed archiving roundtrip (plist subset) */
    void *dict = msg(ina_class_named("NSMutableDictionary"), "new");
    InaIMP set_imp = (InaIMP)ina_lookup_imp(*(void **)dict, "setObject:forKey:");
    ((void (*)(void *, void *, void *, void *))set_imp)(
        dict, (void *)"setObject:forKey:", ina_nsstring_new("catalog", -1),
        ina_nsstring_new("lane", -1));
    InaClass *archiver = ina_class_named("NSKeyedArchiver");
    InaIMP arch_imp = (InaIMP)ina_lookup_imp(
        archiver->isa, "archivedDataWithRootObject:requiringSecureCoding:error:");
    void *error = NULL;
    void *data = ((void *(*)(void *, void *, void *, int, void **))arch_imp)(
        archiver, (void *)"archivedDataWithRootObject:requiringSecureCoding:error:",
        dict, 1, &error);
    check(data != NULL, "NSKeyedArchiver archivedData");
    InaClass *unarchiver = ina_class_named("NSKeyedUnarchiver");
    InaIMP unarch_imp = (InaIMP)ina_lookup_imp(
        unarchiver->isa, "unarchivedObjectOfClasses:fromData:error:");
    void *back = ((void *(*)(void *, void *, void *, void *, void **))unarch_imp)(
        unarchiver, (void *)"unarchivedObjectOfClasses:fromData:error:",
        NULL, data, &error);
    check(back && !strcmp(ina_nsstring_utf8(
                              msg1(back, "objectForKey:",
                                   ina_nsstring_new("lane", -1))),
                          "catalog"),
          "NSKeyedUnarchiver roundtrip");

    printf(failures ? "FAILURES %d\n" : "ALL OK\n", failures);
    return failures ? 1 : 0;
}
void *catalog_test_imp(void *self, void *sel) { (void)sel; return self; }
