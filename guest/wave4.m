/* Wave 4 guest: SwiftUI/Combine, CoreML/Vision, ARKit/Bluetooth,
   HealthKit/StoreKit, GameKit/PencilKit. Own-compiled; no Apple code. */
#import "ina_uikit.h"
#import "ina_swiftui_combine.h"
#import "ina_coreml_vision.h"
#import "ina_ar_bluetooth.h"
#import "ina_health_store.h"
#import "ina_game_pencil.h"

static int failures;
static void check(int cond, const char *what) {
    const char *mark = cond ? "ok   " : "FAIL ";
    write(1, mark, 5);
    unsigned long n = 0; while (what[n]) n++;
    write(1, what, n); write(1, "\n", 1);
    if (!cond) failures++;
}

int main(void) {
    /* SwiftUI proxy -> UIKit + Combine */
    id text = [INASwiftUIText textWithString:@"Halo Wave4"];
    id stack = [INASwiftUIVStack stackWithChildren:
        [NSArray arrayWithObjects:(const id[]){text} count:1]];
    id host = [[UIHostingController alloc] initWithRootView:stack];
    check(host && [host rootView] == stack, "SwiftUI hosting root view");
    /* view-tree model: proxy -> internal tree -> deterministic dump */
    id row = [INASwiftUIHStack stackWithChildren:
        [NSArray arrayWithObjects:(const id[]){
            [INASwiftUIText textWithString:@"Kiri"],
            [INASwiftUISpacer spacer]} count:2]];
    [row setSpacing:4];
    id tree_root = [INASwiftUIVStack stackWithChildren:
        [NSArray arrayWithObjects:(const id[]){text, row} count:2]];
    [tree_root padding:12];
    const char *dump = ina_swiftui_dump_proxy_tree(tree_root);
    check(dump && dump[0] != 0, "view-tree dump non-empty");
    /* exact shape: nodes=5 depth=3, padding modifier on the root */
    const char *want = "ina-swiftui-tree/1 nodes=5 depth=3\n"
        "VStack spacing=8 mods=[padding(12)] children=2\n";
    unsigned long wi = 0;
    while (want[wi] && dump[wi] == want[wi]) wi++;
    check(want[wi] == 0, "view-tree dump header+root exact");
    id subject = [[CurrentValueSubject alloc]
        initWithValue:[NSNumber numberWithInt:1]];
    __block int seen = 0;
    id sub = [subject sink:^(id v) { seen = [v intValue]; }];
    [subject send:[NSNumber numberWithInt:42]];
    check(seen == 42 && [[subject value] intValue] == 42,
          "Combine CurrentValueSubject sink");
    [sub cancel];
    check([sub isCancelled], "Combine AnyCancellable cancel");

    /* CoreML linear JSON model written by the test harness env path */
    id modelURL = [NSURL URLWithString:@"/tmp/ina-wave4-model.json"];
    id err = nil;
    id model = [MLModel modelWithContentsOfURL:modelURL error:&err];
    check(model != nil, "CoreML JSON model load");
    id dict = [[NSMutableDictionary alloc] init];
    id fv = [MLFeatureValue featureValueWithDouble:3];
    check(fv != nil, "CoreML feature value");
    [dict setObject:fv forKey:[NSString stringWithUTF8String:"x"]];
    check([dict count] == 1, "CoreML input dictionary");
    id input = [[MLDictionaryFeatureProvider alloc]
        initWithDictionary:dict error:&err];
    check(input != nil, "CoreML feature provider");
    id out = [model predictionFromFeatures:input error:&err];
    check(out != nil, "CoreML prediction returned");
    double score = [[out featureValueForName:@"score"] doubleValue];
    check(score > 6.4 && score < 6.6, "CoreML linear prediction 2x+0.5");

    /* Vision colour histogram: all-red 2x2 RGB */
    unsigned char px[12] = {255,0,0, 255,0,0, 255,0,0, 255,0,0};
    id req = [[VNClassifyImageRequest alloc]
        initWithCompletionHandler:^(id r, id e) {}];
    id handler = [[VNImageRequestHandler alloc]
        initWithData:[NSData dataWithBytes:px length:12]
        pixelWidth:2 pixelHeight:2 bytesPerPixel:3 rowBytes:0 options:nil];
    BOOL ok = [handler performRequests:
        [NSArray arrayWithObjects:(const id[]){req} count:1] error:&err];
    id top = [[req results] firstObject];
    check(ok && [[top identifier] isEqualToString:@"red"] &&
          [top confidence] > 0.9, "Vision classify red histogram");

    /* ARKit session/anchor + Bluetooth recorded scan */
    id session = [[ARSession alloc] init];
    [session runWithConfiguration:
        [[ARWorldTrackingConfiguration alloc] init]];
    id anchor = [[ARAnchor alloc]
        initWithTransform:ina_simd_float4x4_identity()];
    [session addAnchor:anchor];
    check([session currentFrame] &&
          [[[session currentFrame] anchors] count] == 1,
          "ARKit session frame anchor");
    [session pause];
    check([session currentFrame] == nil, "ARKit pause no frame");
    id central = [[CBCentralManager alloc] initWithDelegate:nil queue:nil];
    [central scanForPeripheralsWithServices:nil options:nil];
    check([central state] == 5 && [central isScanning],
          "Bluetooth central poweredOn scanning recorded");
    [central stopScan];

    /* HealthKit save/fetch + StoreKit honest failure */
    id store = [[HKHealthStore alloc] init];
    id type = [HKObjectType quantityTypeForIdentifier:
        HKQuantityTypeIdentifierStepCount];
    [store requestAuthorizationToShareTypes:
        [NSArray arrayWithObjects:(const id[]){type} count:1]
        readTypes:[NSArray arrayWithObjects:(const id[]){type} count:1]
        completion:^(BOOL ok, id e) {}];
    id sample = [HKQuantitySample quantitySampleWithType:type
        quantity:[HKQuantity quantityWithUnit:[HKUnit countUnit]
                                  doubleValue:1234]
        startDate:nil endDate:nil];
    __block int saved = 0;
    [store saveObject:sample
        withCompletion:^(BOOL s, id e) { saved = s; }];
    __block unsigned long rows = 0;
    id query = [[HKSampleQuery alloc] initWithSampleType:type
        predicate:nil limit:10 sortDescriptors:nil
        resultsHandler:^(id q, id r, id e) { rows = [r count]; }];
    [store executeQuery:query];
    check(saved && rows >= 1, "HealthKit step sample save fetch");
    check(![SKPaymentQueue canMakePayments],
          "StoreKit canMakePayments honest NO");

    /* GameKit recorded score + PencilKit stroke bounds */
    [[GKLocalPlayer localPlayer] setAuthenticateHandler:
        ^(id vc, id e) {}];
    __block int reported = 1;
    [GKLeaderboard submitScore:777 context:0 player:[GKLocalPlayer localPlayer]
        leaderboardIdentifier:@"wave4"
        completionHandler:^(id e) { reported = (e == nil); }];
    id board = [[GKLeaderboard alloc] initWithIdentifier:@"wave4"];
    check(reported && [[board localPlayerScore] value] == 777,
          "GameKit score recorded local");
    id p1 = [[PKStrokePoint alloc] initWithLocation:CGPointMake(10, 20)
        timeOffset:0 size:CGSizeMake(2, 2) opacity:1 force:1 azimuth:0
        altitude:0];
    id p2 = [[PKStrokePoint alloc] initWithLocation:CGPointMake(110, 70)
        timeOffset:1 size:CGSizeMake(2, 2) opacity:1 force:1 azimuth:0
        altitude:0];
    id path = [[PKStrokePath alloc] initWithControlPoints:
        [NSArray arrayWithObjects:(const id[]){p1, p2} count:2]
        creationDate:nil];
    id stroke = [[PKStroke alloc] initWithInk:nil path:path
        transform:(CGAffineTransform){1,0,0,1,0,0} mask:nil];
    id drawing = [[PKDrawing alloc] initWithStrokes:
        [NSArray arrayWithObjects:(const id[]){stroke} count:1]];
    CGRect b = [drawing bounds];
    check([[drawing strokes] count] == 1 && b.size.width > 100 && b.size.height > 50,
          "PencilKit drawing bounds");

    const char *msg = failures ? "WAVE4 FAIL\n" : "WAVE4 PASS\n";
    write(1, msg, 11);
    return failures ? 1 : 0;
}
