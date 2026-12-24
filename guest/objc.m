/* Wave-1 guest: Objective-C class defined in the guest, Foundation core,
   chained fixups (default), TLS, constructor initializer, CoreGraphics.
   Compiled by us into an arm64 Mach-O; no Apple SDK/headers/libraries. */
#import "ina_foundation.h"

static int failures;
static void check(int cond, const char *what) {
    const char *mark = cond ? "ok   " : "FAIL ";
    write(1, mark, 5);
    unsigned long n = 0; while (what[n]) n++;
    write(1, what, n); write(1, "\n", 1);
    if (!cond) failures++;
}
static void out_str(id s) {
    const char *u = [s UTF8String];
    write(1, u, [s length]);
}

@interface Greeter : NSObject { long _count; }
- (id)greet:(id)name;
- (long)count;
@end
@implementation Greeter
- (id)greet:(id)name {
    _count++;
    return [@"halo " stringByAppendingString:name];
}
- (long)count { return _count; }
@end

static __thread long tls_counter = 41;
static __thread int tls_flag = 1;
__attribute__((constructor)) static void boot_init(void) { tls_counter++; }

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    write(1, "objc guest native, model=", 25);
    const char *model = ina_model();
    unsigned long mn = 0; while (model[mn]) mn++;
    write(1, model, mn); write(1, "\n", 1);

    Greeter *g = [[Greeter alloc] init];
    id greeting = [g greet:@"Nimda"];
    out_str(greeting); write(1, "\n", 1);
    check([greeting isEqualToString:@"halo Nimda"], "guest class + NSString append");
    check([g count] == 1, "ivar mutation");
    check([g isKindOfClass:[NSObject class]], "isKindOfClass NSObject");
    check([g respondsToSelector:@selector(greet:)], "respondsToSelector");

    id num = [NSNumber numberWithInt:42];
    check([num intValue] == 42, "NSNumber int");
    id dbl = [NSNumber numberWithDouble:2.5];
    check([dbl doubleValue] > 2.49 && [dbl doubleValue] < 2.51, "NSNumber double");

    id items[3] = {@"satu", @"dua", num};
    id arr = [NSArray arrayWithObjects:items count:3];
    check([arr count] == 3, "NSArray count");
    check([[arr objectAtIndex:1] isEqualToString:@"dua"], "NSArray objectAtIndex");
    id marr = [[NSMutableArray alloc] init];
    [marr addObject:@"x"];
    check([marr count] == 1, "NSMutableArray addObject");

    id keys[2] = {@"nama", @"skor"};
    id vals[2] = {@"Nimda", num};
    id dict = [NSDictionary dictionaryWithObjects:vals forKeys:keys count:2];
    check([[dict objectForKey:@"nama"] isEqualToString:@"Nimda"], "NSDictionary get");
    check([[dict objectForKey:@"skor"] intValue] == 42, "NSDictionary number");

    const char *json = "{\"kota\":\"Denpasar\",\"suhu\":31,\"list\":[1,2,3],\"ok\":true}";
    unsigned long jn = 0; while (json[jn]) jn++;
    id data = [NSData dataWithBytes:json length:jn];
    id err = nil;
    id parsed = [NSJSONSerialization JSONObjectWithData:data options:0 error:&err];
    check(parsed != nil, "JSON parse");
    check([[parsed objectForKey:@"kota"] isEqualToString:@"Denpasar"], "JSON string");
    check([[parsed objectForKey:@"suhu"] intValue] == 31, "JSON number");
    check([[parsed objectForKey:@"list"] count] == 3, "JSON array");
    id roundtrip = [NSJSONSerialization dataWithJSONObject:parsed options:0 error:&err];
    check(roundtrip != nil && [roundtrip length] > 10, "JSON serialize");

    id url = [NSURL URLWithString:@"https://example.com/jalur/tes"];
    check([[url scheme] isEqualToString:@"https"], "NSURL scheme");
    check([[url host] isEqualToString:@"example.com"], "NSURL host");
    check([[url path] isEqualToString:@"/jalur/tes"], "NSURL path");

    id defaults = [NSUserDefaults standardUserDefaults];
    [defaults setObject:@"tersimpan" forKey:@"ina-test"];
    check([defaults synchronize], "NSUserDefaults synchronize");
    check([[defaults objectForKey:@"ina-test"] isEqualToString:@"tersimpan"],
          "NSUserDefaults roundtrip");

    id fm = [NSFileManager defaultManager];
    id path = @"/tmp/ina-file-test.txt";
    id file_data = [NSData dataWithBytes:"isi-file" length:8];
    check([fm createFileAtPath:path contents:file_data attributes:nil],
          "NSFileManager create");
    check([fm fileExistsAtPath:path], "NSFileManager exists");
    id back = [fm contentsAtPath:path];
    check(back != nil && [back length] == 8, "NSFileManager contents");
    check([fm removeItemAtPath:path error:&err], "NSFileManager remove");

    CGRect r = CGRectMake(0, 0, 100, 50);
    check(CGRectGetWidth(r) == 100 && CGRectGetHeight(r) == 50, "CGRect size");
    check(CGRectContainsPoint(r, CGPointMake(10, 10)), "CGRectContainsPoint");
    CGRect inter = CGRectIntersection(r, CGRectMake(50, 25, 100, 50));
    check(inter.size.width == 50 && inter.size.height == 25, "CGRectIntersection");

    tls_counter += tls_flag;
    check(tls_counter == 43, "TLS + constructor initializer");

    if (failures == 0) write(1, "OBJC PASS\n", 10);
    return failures ? 9 : 0;
}
