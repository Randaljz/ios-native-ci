/* Wave 3 guest: AVFoundation/Photos, CoreLocation/MapKit,
   CoreData/WebKit, Metal/CoreMotion, Notifications/BackgroundTasks.
   Own-compiled; no Apple code. */
#import "ina_uikit.h"
#import "ina_avphotos.h"
#import "ina_locmap.h"
#import "ina_dataweb.h"
#import "ina_metal_motion.h"
#import "ina_notify_bg.h"

static int failures;
static void check(int cond, const char *what) {
    const char *mark = cond ? "ok   " : "FAIL ";
    write(1, mark, 5);
    unsigned long n = 0; while (what[n]) n++;
    write(1, what, n); write(1, "\n", 1);
    if (!cond) failures++;
}

int main(void) {
    /* AVFoundation: tiny WAV built by us, parse + play state */
    unsigned char wav[44 + 800];
    for (int i = 0; i < (int)sizeof(wav); i++) wav[i] = 0;
    __builtin_memcpy(wav, "RIFF", 4); __builtin_memcpy(wav + 8, "WAVEfmt ", 8);
    wav[16] = 16; wav[20] = 1; wav[22] = 1;
    wav[24] = 0x40; wav[25] = 0x1f; /* 8000 Hz */
    wav[28] = 0x80; wav[29] = 0x3e; /* byte rate 16000 */
    wav[32] = 2; wav[34] = 16;
    __builtin_memcpy(wav + 36, "data", 4);
    wav[40] = 0x20; wav[41] = 0x03; /* 800 bytes = 0.05 s */
    id wavData = [NSData dataWithBytes:wav length:sizeof(wav)];
    id player = [[AVAudioPlayer alloc] initWithData:wavData error:(void *)0];
    check(player != nil && [player duration] > 0.04 && [player duration] < 0.06,
          "AVAudioPlayer WAV parse duration");
    check([player play] && [player isPlaying], "AVAudioPlayer play state");
    [player pause];
    check(![player isPlaying], "AVAudioPlayer pause state");

    /* Photos: fixture dir from INA_PHOTOS_DIR */
    id assets = [PHAsset fetchAssetsWithOptions:(id)0];
    check([assets count] >= 1, "Photos fetch fixture assets");

    /* CoreLocation + MapKit */
    id jkt = [[CLLocation alloc] initWithLatitude:-6.2 longitude:106.8];
    id bdg = [[CLLocation alloc] initWithLatitude:-6.9 longitude:107.6];
    double dist = [jkt distanceFromLocation:bdg];
    check(dist > 100000 && dist < 140000, "CLLocation distance haversine");
    id map = [[MKMapView alloc] initWithFrame:CGRectMake(0, 0, 390, 500)];
    id pin = [[MKPointAnnotation alloc] init];
    [pin setCoordinate:CLLocationCoordinate2DMake(-6.2, 106.8)];
    [pin setTitle:@"Jakarta"];
    [map addAnnotation:pin];
    check([[map annotations] count] == 1, "MKMapView annotation");

    /* CoreData on SQLite */
    id container = [[NSPersistentContainer alloc] initWithName:@"wave3"];
    __block int loaded = 0;
    [container loadPersistentStoresWithCompletionHandler:^(id store, id err) {
        if (store && !err) loaded = 1;
    }];
    id ctx = [container viewContext];
    id obj = [NSEntityDescription insertNewObjectForEntityForName:@"Person"
                                           inManagedObjectContext:ctx];
    [obj setValue:@"Nimda" forKey:@"name"];
    check(loaded && [ctx save:(void *)0], "CoreData save");
    id req = [NSFetchRequest fetchRequestWithEntityName:@"Person"];
    id rows = [ctx executeFetchRequest:req error:(void *)0];
    check([rows count] >= 1, "CoreData fetch rows");

    /* WebKit */
    id web = [[WKWebView alloc] initWithFrame:CGRectMake(0, 0, 390, 500)];
    [web loadHTMLString:@"<html><head><title>Halo Wave3</title></head><body>x</body></html>"
                baseURL:(id)0];
    check([[web title] isEqualToString:@"Halo Wave3"], "WKWebView title parse");
    __block id jsResult = nil;
    [web evaluateJavaScript:@"1+2" completionHandler:^(id r, id e) { jsResult = r; }];
    check(jsResult && [jsResult intValue] == 3, "WKWebView evaluateJavaScript");

    /* Metal CPU clear */
    id device = MTLCreateSystemDefaultDevice();
    check(device != nil, "Metal device");
    id desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:80
                                                                 width:4 height:4
                                                             mipmapped:NO];
    id tex = [device newTextureWithDescriptor:desc];
    check(tex != nil, "Metal texture");

    /* CoreMotion from env */
    id motion = [[CMMotionManager alloc] init];
    [motion startAccelerometerUpdates];
    id sample = [motion accelerometerData];
    check(sample != nil, "CoreMotion accelerometer sample");

    /* UserNotifications */
    id center = [UNUserNotificationCenter currentNotificationCenter];
    __block int granted = 0;
    [center requestAuthorizationWithOptions:7
                          completionHandler:^(BOOL g, id e) { granted = g; }];
    id content = [[UNMutableNotificationContent alloc] init];
    [content setTitle:@"Halo"];
    id nreq = [UNNotificationRequest requestWithIdentifier:@"w3"
                                                        content:content
                                                        trigger:(id)0];
    [center addNotificationRequest:nreq withCompletionHandler:^(id e) {}];
    __block unsigned long pending = 0;
    [center getPendingNotificationRequestsWithCompletionHandler:^(id r) {
        pending = [r count];
    }];
    check(granted && pending == 1, "UserNotifications pending");

    /* BackgroundTasks */
    id sched = [BGTaskScheduler sharedScheduler];
    int reg = [sched registerForTaskWithIdentifier:@"com.wave3.refresh"
                                        usingQueue:(id)0
                                     launchHandler:^(id task) {}];
    id bgreq = [[BGAppRefreshTaskRequest alloc] initWithIdentifier:@"com.wave3.refresh"];
    check(reg && [sched submitTaskRequest:bgreq error:(void *)0],
          "BackgroundTasks register+submit recorded");

    if (failures == 0) {
        const char *msg = "WAVE3 PASS\n";
        write(1, msg, 11);
        return 0;
    }
    const char *msg = "WAVE3 FAIL\n";
    write(1, msg, 11);
    return 1;
}
