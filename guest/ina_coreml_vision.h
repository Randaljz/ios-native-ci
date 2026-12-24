/* Clean-room declarations of the public CoreML + Vision API surface
   our runtime implements (src/coreml_vision.c). Written by us; no
   Apple headers. Ivar layouts are NOT promised here: do not subclass
   these classes expecting host ivar offsets, and do not access ivars
   directly.
 *
 * Honest subset limits (see src/coreml_vision.c):
 * - MLModel loads ONLY our local JSON linear-model format (below),
 *   never a real .mlmodel/.mlmodelc (those fail with an error). There
 *   is no ANE/GPU acceleration: prediction is plain CPU arithmetic,
 *   computeUnits is stored and otherwise ignored.
 * - VNClassifyImageRequest is NOT a trained classifier. It computes
 *   a real per-pixel colour histogram over raw RGB(A) bytes and
 *   reports colour-bin identifiers ("red", "green", ..., "black",
 *   "white", "gray") with confidence = fraction of pixels in the
 *   bin. No ImageNet labels, no face/text/object detection.
 * - Everything is synchronous: performRequests:error: runs the
 *   requests and their completion handlers before returning.
 * - NSSet does not exist in this runtime yet, so featureNames /
 *   knownClassifications... return NSArray where the real API
 *   returns NSSet. VNObservation has no NSUUID; -identifier here is
 *   our local NSString extension. */
#ifndef INA_COREML_VISION_H
#define INA_COREML_VISION_H
#import "ina_foundation.h"

/* ================= CoreML ================= */

/* MLFeatureType public values. */
typedef enum {
    MLFeatureTypeInvalid = 0,
    MLFeatureTypeInt64 = 1,
    MLFeatureTypeDouble = 2,
    MLFeatureTypeString = 3,
    MLFeatureTypeImage = 4,
    MLFeatureTypeMultiArray = 5,
    MLFeatureTypeDictionary = 6,
    MLFeatureTypeSequence = 7,
    MLFeatureTypeState = 8
} MLFeatureType;

/* MLMultiArrayDataType public values. Storage here is always
   double; the type is recorded and reported back. */
typedef enum {
    MLMultiArrayDataTypeFloat16 = 0x10010,
    MLMultiArrayDataTypeFloat32 = 0x10020,
    MLMultiArrayDataTypeDouble = 0x10040,
    MLMultiArrayDataTypeInt32 = 0x20020
} MLMultiArrayDataType;

/* MLComputeUnits public values; stored only, prediction is CPU. */
typedef enum {
    MLComputeUnitsCPUOnly = 0,
    MLComputeUnitsCPUAndGPU = 1,
    MLComputeUnitsAll = 2,
    MLComputeUnitsCPUAndNeuralEngine = 3
} MLComputeUnits;

extern NSString *MLModelErrorDomain;
/* Local error codes this subset produces (not a claim about the
   real framework's numbering). */
enum {
    MLModelErrorCodeGenericLocal = 0,
    MLModelErrorCodeInvalidModelLocal = 1,
    MLModelErrorCodeUnsupportedFormatLocal = 2,
    MLModelErrorCodeMissingFeatureLocal = 3,
    MLModelErrorCodeFeatureTypeLocal = 4
};

@class MLMultiArray, MLFeatureValue, MLModelDescription,
    MLModelConfiguration, MLPredictionOptions;

/* ---------------- MLMultiArray ---------------- */
@interface MLMultiArray : NSObject
/* shape: NSArray of NSNumber, each > 0. nil + error on bad shape
   or when the element count exceeds the local cap (1<<20). */
- (id)initWithShape:(NSArray *)shape
           dataType:(MLMultiArrayDataType)dataType
              error:(NSError **)error;
- (NSUInteger)count;
- (NSArray *)shape;    /* NSArray of NSNumber */
- (NSArray *)strides;  /* row-major, NSArray of NSNumber */
- (MLMultiArrayDataType)dataType;
/* NSNumber (double) or nil when index is out of range. */
- (NSNumber *)objectAtIndexedSubscript:(NSUInteger)index;
- (void)setObject:(NSNumber *)value atIndexedSubscript:(NSUInteger)index;
@end

/* ---------------- MLFeatureValue ---------------- */
@interface MLFeatureValue : NSObject
+ (id)featureValueWithDouble:(double)value;
+ (id)featureValueWithInt64:(long long)value;
+ (id)featureValueWithString:(NSString *)value;
+ (id)featureValueWithMultiArray:(MLMultiArray *)value;
/* value: NSDictionary of NSString -> NSNumber. */
+ (id)featureValueWithDictionary:(NSDictionary *)value;
- (MLFeatureType)type;
- (double)doubleValue;          /* 0 unless numeric */
- (long long)int64Value;        /* 0 unless numeric */
- (NSString *)stringValue;      /* nil unless string */
- (MLMultiArray *)multiArrayValue;   /* nil unless multi-array */
- (NSDictionary *)dictionaryValue;   /* nil unless dictionary */
@end

/* ---------------- feature provider ---------------- */
/* The real API is a protocol; guests here just pass an
   MLDictionaryFeatureProvider (or any object answering
   featureValueForName:). */
@interface MLDictionaryFeatureProvider : NSObject
/* dictionary: NSString -> MLFeatureValue (NSNumber values are also
   accepted and wrapped as double features). nil + error when the
   dictionary is nil or a value is neither. */
- (id)initWithDictionary:(NSDictionary *)dictionary
                   error:(NSError **)error;
- (MLFeatureValue *)featureValueForName:(NSString *)name;
- (NSArray *)featureNames; /* NSArray here; NSSet on the real API */
@end

/* ---------------- model description ---------------- */
@interface MLFeatureDescription : NSObject
- (NSString *)name;
- (MLFeatureType)type;
- (BOOL)isOptional;
@end

@interface MLModelDescription : NSObject
/* NSDictionary of NSString -> MLFeatureDescription. */
- (NSDictionary *)inputDescriptionsByName;
- (NSDictionary *)outputDescriptionsByName;
- (NSString *)predictedFeatureName;        /* nil when none */
- (NSString *)predictedProbabilitiesName;  /* nil when none */
- (NSDictionary *)metadata;
@end

@interface MLModelConfiguration : NSObject
- (MLComputeUnits)computeUnits;
- (void)setComputeUnits:(MLComputeUnits)units;
@end

@interface MLPredictionOptions : NSObject
@end

/* ---------------- MLModel ---------------- */
/* Local JSON linear model, loaded from a file URL (or a plain path
   in an NSURL, or a directory containing model.json). Format:
 *
 *   {
 *     "name": "demo",                          // optional
 *     "inputs": ["x", "y"],                    // or [{"name":"x",
 *                                              //  "type":"double"}]
 *     "outputs": ["score"],
 *     "weights": {"score": {"x": 2.0, "y": -1.0}},
 *     "bias": {"score": 0.5}
 *   }
 *
 * Single-output shorthand: "weights": {"x": 2.0}, "bias": 0.5,
 * "output": "score" (outputs may then be omitted).
 * A weight may also be an array of numbers, dotted with a
 * multi-array (or array) input of the same length.
 * Classifier form: add "labels": ["cat", "dog"] with weights/bias
 * keyed by label; prediction then also returns
 * predictedFeatureName (default "label", string, argmax) and
 * predictedProbabilitiesName (default "probabilities", dictionary
 * of softmax probabilities). Explicit "predictedFeatureName" /
 * "predictedProbabilitiesName" strings override those defaults.
 * Prediction is exactly sum(weight * input) + bias per output.
 * Missing/non-numeric inputs fail with an error; nothing is
 * silently substituted. */
@interface MLModel : NSObject
+ (id)modelWithContentsOfURL:(NSURL *)url error:(NSError **)error;
+ (id)modelWithContentsOfURL:(NSURL *)url
               configuration:(MLModelConfiguration *)configuration
                       error:(NSError **)error;
- (id)initWithContentsOfURL:(NSURL *)url error:(NSError **)error;
- (id)initWithContentsOfURL:(NSURL *)url
              configuration:(MLModelConfiguration *)configuration
                      error:(NSError **)error;
- (MLModelDescription *)modelDescription;
- (MLModelConfiguration *)configuration;
/* input: MLDictionaryFeatureProvider. Returns an
   MLDictionaryFeatureProvider of MLFeatureValue, or nil + error. */
- (MLDictionaryFeatureProvider *)predictionFromFeatures:(id)input
                                                  error:(NSError **)error;
- (MLDictionaryFeatureProvider *)predictionFromFeatures:(id)input
                                                options:(MLPredictionOptions *)options
                                                  error:(NSError **)error;
@end

/* ================= Vision ================= */

extern NSString *VNErrorDomain;
/* Local error codes this subset produces. */
enum {
    VNErrorCodeGenericLocal = 0,
    VNErrorCodeInvalidImageLocal = 1,
    VNErrorCodeUnsupportedRequestLocal = 2
};

@class VNRequest, VNObservation, VNClassificationObservation,
    VNCoreMLModel;

/* VNRequestCompletionHandler: (request, errorOrNil), called
   synchronously inside performRequests:error:. */
typedef void (^VNRequestCompletionHandler)(VNRequest *request,
                                           NSError *error);

@interface VNObservation : NSObject
- (float)confidence;
/* Local extension (the real API exposes an NSUUID instead):
   a stable per-observation NSString. */
- (NSString *)identifier;
@end

@interface VNClassificationObservation : VNObservation
/* Colour-bin identifier for VNClassifyImageRequest ("red", ...),
   or the model label for VNCoreMLRequest. */
- (NSString *)identifier;
@end

@interface VNRequest : NSObject
- (id)initWithCompletionHandler:(VNRequestCompletionHandler)handler;
- (NSArray *)results; /* nil until performed; NSArray of observations */
- (VNRequestCompletionHandler)completionHandler;
- (void)setCompletionHandler:(VNRequestCompletionHandler)handler;
- (void)cancel; /* marks the request; perform then fails it */
@end

@interface VNImageBasedRequest : VNRequest
@end

@interface VNClassifyImageRequest : VNImageBasedRequest
/* NSArray of the colour-bin identifiers this subset can report
   (NSSet on the real API). revision is ignored. */
- (NSArray *)knownClassificationsForRevision:(NSUInteger)revision
                                       error:(NSError **)error;
@end

/* VNCoreMLModel wraps an MLModel for VNCoreMLRequest. */
@interface VNCoreMLModel : NSObject
+ (id)modelForMLModel:(MLModel *)model error:(NSError **)error;
- (MLModel *)model;
@end

/* Runs the wrapped linear model on colour-histogram features:
   one double feature per colour bin named by the bin ("red", ...,
   value = pixel fraction) plus "meanRed"/"meanGreen"/"meanBlue"
   (0..1). Results are VNClassificationObservation sorted by
   descending confidence: from the model's probabilities dictionary
   when it has one, else from its numeric outputs clamped to 0..1. */
@interface VNCoreMLRequest : VNImageBasedRequest
- (id)initWithModel:(VNCoreMLModel *)model
    completionHandler:(VNRequestCompletionHandler)handler;
- (VNCoreMLModel *)model;
@end

/* Raw-pixel image handler. The data is NOT an encoded image
   (no JPEG/PNG decoding here): it is tightly packed RGB888 by
   default, RGBA8888 with bytesPerPixel 4 (alpha ignored), or
   8-bit gray with bytesPerPixel 1.
   Dimensions come from the local init below, or from options
   NSNumber values for keys @"inaPixelWidth", @"inaPixelHeight",
   @"inaBytesPerPixel", @"inaRowBytes". With no dimensions at all,
   a square image is assumed when the pixel count is a perfect
   square, otherwise a single row. initWithURL:options: reads the
   file's raw bytes the same way. */
@interface VNImageRequestHandler : NSObject
- (id)initWithData:(NSData *)data options:(NSDictionary *)options;
- (id)initWithURL:(NSURL *)url options:(NSDictionary *)options;
/* Local extension with explicit geometry. rowBytes 0 = tight. */
- (id)initWithData:(NSData *)data
        pixelWidth:(NSUInteger)width
       pixelHeight:(NSUInteger)height
     bytesPerPixel:(NSUInteger)bytesPerPixel
          rowBytes:(NSUInteger)rowBytes
           options:(NSDictionary *)options;
- (NSUInteger)pixelWidth;
- (NSUInteger)pixelHeight;
/* Synchronous. Sets each request's results and calls its
   completion handler. Returns NO + error on the first failing
   request (unsupported class, cancelled, bad image geometry);
   requests before it keep their results. */
- (BOOL)performRequests:(NSArray *)requests error:(NSError **)error;
@end

/* Host probes. */
int ina_coreml_vision_supported(void); /* always 1 */
long ina_vision_color_bin_count(void); /* number of colour bins */

#endif
