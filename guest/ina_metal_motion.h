/* Clean-room declarations of the public Metal / CoreMotion API
   surface our runtime implements (src/metal_motion.c). Written by us;
   no Apple headers. Ivar layouts are NOT promised here: do not
   subclass these classes expecting host ivar offsets.
 *
 * Honest subset, not a GPU: the "device" is a CPU implementation.
 * A render pass records its color attachments; on -commit the clear
 * color of every attachment whose loadAction is MTLLoadActionClear is
 * really written into the texture's CPU pixels (readable back with
 * -getBytes:...). There is no shader compiler, no pipeline state, and
 * no draw call in this subset: declaring one would fake success, so
 * those selectors are absent and fail loudly instead. Depth/stencil
 * attachment descriptors are stored but never rendered.
 *
 * CoreMotion data comes only from a real source the host provides:
 * the file named by INA_MOTION_FILE (lines "accel x y z" in g and
 * "gyro x y z" in rad/s, last line per sensor wins, re-read on every
 * sample) or the INA_ACCELEROMETER / INA_GYROSCOPE environment
 * variables ("x,y,z"). With no parseable source the sensors report
 * unavailable, data is nil, and handlers are never called: no sample
 * is ever invented. */
#ifndef INA_METAL_MOTION_H
#define INA_METAL_MOTION_H
#import "ina_foundation.h"

typedef double NSTimeInterval;

/* NSObject as a protocol, so id<MTLDevice> etc. type-check the way
   they do against the public API. (The runtime has no protocol
   objects yet: @protocol(MTLDevice) / conformsToProtocol: are not
   supported, only message dispatch is.) */
@protocol NSObject
- (id)retain;
- (void)release;
- (id)autorelease;
- (NSUInteger)retainCount;
- (Class)class;
- (Class)superclass;
- (BOOL)isKindOfClass:(Class)cls;
- (BOOL)respondsToSelector:(SEL)sel;
- (BOOL)isEqual:(id)other;
- (NSUInteger)hash;
- (id)description;
@end

/* ---------------- Metal value types ---------------- */
typedef struct { double red, green, blue, alpha; } MTLClearColor;
static inline MTLClearColor MTLClearColorMake(double r, double g,
                                              double b, double a) {
    MTLClearColor c; c.red = r; c.green = g; c.blue = b; c.alpha = a;
    return c;
}
typedef struct { NSUInteger x, y, z; } MTLOrigin;
typedef struct { NSUInteger width, height, depth; } MTLSize;
typedef struct { MTLOrigin origin; MTLSize size; } MTLRegion;
static inline MTLOrigin MTLOriginMake(NSUInteger x, NSUInteger y,
                                      NSUInteger z) {
    MTLOrigin o; o.x = x; o.y = y; o.z = z; return o;
}
static inline MTLSize MTLSizeMake(NSUInteger w, NSUInteger h,
                                  NSUInteger d) {
    MTLSize s; s.width = w; s.height = h; s.depth = d; return s;
}
static inline MTLRegion MTLRegionMake2D(NSUInteger x, NSUInteger y,
                                        NSUInteger w, NSUInteger h) {
    MTLRegion r;
    r.origin = MTLOriginMake(x, y, 0);
    r.size = MTLSizeMake(w, h, 1);
    return r;
}

/* Public API numbering. Only the pixel formats below can be created;
   any other format makes -newTextureWithDescriptor: return nil. */
typedef enum {
    MTLPixelFormatInvalid = 0,
    MTLPixelFormatR8Unorm = 10,
    MTLPixelFormatRGBA8Unorm = 70,
    MTLPixelFormatRGBA8Unorm_sRGB = 71,
    MTLPixelFormatBGRA8Unorm = 80,
    MTLPixelFormatBGRA8Unorm_sRGB = 81
} MTLPixelFormat;

typedef enum {
    MTLTextureType1D = 0,
    MTLTextureType1DArray = 1,
    MTLTextureType2D = 2,
    MTLTextureType2DArray = 3,
    MTLTextureType2DMultisample = 4,
    MTLTextureTypeCube = 5,
    MTLTextureTypeCubeArray = 6,
    MTLTextureType3D = 7
} MTLTextureType; /* only 2D textures can be created */

typedef enum {
    MTLTextureUsageUnknown = 0,
    MTLTextureUsageShaderRead = 1,
    MTLTextureUsageShaderWrite = 2,
    MTLTextureUsageRenderTarget = 4,
    MTLTextureUsagePixelFormatView = 8
} MTLTextureUsage;

typedef enum {
    MTLStorageModeShared = 0,
    MTLStorageModeManaged = 1,
    MTLStorageModePrivate = 2,
    MTLStorageModeMemoryless = 3
} MTLStorageMode; /* CPU pixels exist regardless; see header note */

typedef enum {
    MTLResourceCPUCacheModeDefaultCache = 0,
    MTLResourceCPUCacheModeWriteCombined = 1,
    MTLResourceStorageModeShared = 0,
    MTLResourceStorageModeManaged = 16,
    MTLResourceStorageModePrivate = 32,
    MTLResourceStorageModeMemoryless = 48
} MTLResourceOptions;

typedef enum {
    MTLLoadActionDontCare = 0,
    MTLLoadActionLoad = 1,
    MTLLoadActionClear = 2
} MTLLoadAction; /* DontCare/Load leave CPU pixels untouched */

typedef enum {
    MTLStoreActionDontCare = 0,
    MTLStoreActionStore = 1,
    MTLStoreActionMultisampleResolve = 2,
    MTLStoreActionStoreAndMultisampleResolve = 3,
    MTLStoreActionUnknown = 4
} MTLStoreAction; /* CPU texture is always stored; value is kept */

typedef enum {
    MTLCommandBufferStatusNotEnqueued = 0,
    MTLCommandBufferStatusEnqueued = 1,
    MTLCommandBufferStatusCommitted = 2,
    MTLCommandBufferStatusScheduled = 3,
    MTLCommandBufferStatusCompleted = 4,
    MTLCommandBufferStatusError = 5
} MTLCommandBufferStatus;

typedef long MTLGPUFamily;

/* ---------------- Metal protocols ---------------- */
@protocol MTLDevice;
@protocol MTLCommandQueue;
@protocol MTLCommandBuffer;
@protocol MTLRenderCommandEncoder;
@protocol MTLTexture;
@protocol MTLBuffer;
@class MTLTextureDescriptor;
@class MTLRenderPassDescriptor;

@protocol MTLResource <NSObject>
- (id<MTLDevice>)device;
- (NSString *)label;
- (void)setLabel:(NSString *)label;
@end

@protocol MTLTexture <MTLResource>
- (MTLPixelFormat)pixelFormat;
- (MTLTextureType)textureType;
- (NSUInteger)width;
- (NSUInteger)height;
- (NSUInteger)depth;           /* always 1 */
- (NSUInteger)mipmapLevelCount;
- (NSUInteger)sampleCount;     /* always 1 */
- (NSUInteger)arrayLength;     /* always 1 */
- (MTLTextureUsage)usage;
- (MTLStorageMode)storageMode;
/* Row-major copy of one mip level; bytesPerRow must be at least
   region.size.width * bytesPerPixel, region must fit the level,
   otherwise the call does nothing. */
- (void)getBytes:(void *)bytes
     bytesPerRow:(NSUInteger)bytesPerRow
      fromRegion:(MTLRegion)region
     mipmapLevel:(NSUInteger)level;
- (void)replaceRegion:(MTLRegion)region
          mipmapLevel:(NSUInteger)level
            withBytes:(const void *)bytes
          bytesPerRow:(NSUInteger)bytesPerRow;
@end

@protocol MTLBuffer <MTLResource>
- (NSUInteger)length;
- (void *)contents; /* always a real CPU pointer in this subset */
@end

@protocol MTLRenderCommandEncoder <NSObject>
- (id<MTLDevice>)device;
- (NSString *)label;
- (void)setLabel:(NSString *)label;
/* Seals the recorded pass. A command buffer committed with an
   un-ended encoder finishes with status Error and renders nothing. */
- (void)endEncoding;
@end

@protocol MTLCommandBuffer <NSObject>
- (id<MTLDevice>)device;
- (NSString *)label;
- (void)setLabel:(NSString *)label;
- (MTLCommandBufferStatus)status;
- (NSError *)error; /* nil unless status is Error */
/* Snapshots the descriptor's color attachments now; the clear runs
   on -commit, in encoder creation order. */
- (id<MTLRenderCommandEncoder>)renderCommandEncoderWithDescriptor:
    (MTLRenderPassDescriptor *)descriptor;
/* Handlers run synchronously on the thread that calls -commit:
   scheduled handlers first, then the passes execute, then completed
   handlers. A handler added after completion runs immediately. */
- (void)addScheduledHandler:(void (^)(id<MTLCommandBuffer>))handler;
- (void)addCompletedHandler:(void (^)(id<MTLCommandBuffer>))handler;
- (void)enqueue;
- (void)commit;            /* second commit is a no-op */
- (void)waitUntilScheduled; /* no-op: execution is synchronous */
- (void)waitUntilCompleted; /* no-op unless already committed */
@end

@protocol MTLCommandQueue <NSObject>
- (id<MTLDevice>)device;
- (NSString *)label;
- (void)setLabel:(NSString *)label;
- (id<MTLCommandBuffer>)commandBuffer;
- (id<MTLCommandBuffer>)commandBufferWithUnretainedReferences;
@end

@protocol MTLDevice <NSObject>
- (NSString *)name; /* names the CPU implementation honestly */
- (id<MTLCommandQueue>)newCommandQueue;
- (id<MTLCommandQueue>)newCommandQueueWithMaxCommandBufferCount:
    (NSUInteger)maxCount; /* count stored, not enforced */
/* nil for unsupported pixel format, non-2D type, sampleCount or
   arrayLength other than 1, or a size over the CPU caps
   (16384 per dimension, 128 MiB per texture). Pixels start zeroed. */
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)descriptor;
/* nil when length is 0 or over 256 MiB. Options are stored;
   storageMode is derived from them. */
- (id<MTLBuffer>)newBufferWithLength:(NSUInteger)length
                             options:(MTLResourceOptions)options;
- (BOOL)supportsFamily:(MTLGPUFamily)family; /* always NO: no GPU */
- (BOOL)supportsTextureSampleCount:(NSUInteger)sampleCount; /* 1 only */
- (NSUInteger)maxBufferLength;
@end

/* Singleton CPU device, retained (+1) on every call. Never nil. */
id<MTLDevice> MTLCreateSystemDefaultDevice(void);
/* NSArray with the one CPU device, retained (+1). */
NSArray *MTLCopyAllDevices(void);

/* ---------------- Metal descriptor classes ---------------- */
@interface MTLTextureDescriptor : NSObject
+ (id)texture2DDescriptorWithPixelFormat:(MTLPixelFormat)pixelFormat
                                   width:(NSUInteger)width
                                  height:(NSUInteger)height
                               mipmapped:(BOOL)mipmapped;
- (MTLPixelFormat)pixelFormat;
- (void)setPixelFormat:(MTLPixelFormat)format;
- (NSUInteger)width;
- (void)setWidth:(NSUInteger)width;
- (NSUInteger)height;
- (void)setHeight:(NSUInteger)height;
- (NSUInteger)depth;
- (void)setDepth:(NSUInteger)depth;
- (NSUInteger)mipmapLevelCount;
- (void)setMipmapLevelCount:(NSUInteger)count;
- (NSUInteger)sampleCount;
- (void)setSampleCount:(NSUInteger)count;
- (NSUInteger)arrayLength;
- (void)setArrayLength:(NSUInteger)length;
- (MTLTextureType)textureType;
- (void)setTextureType:(MTLTextureType)type;
- (MTLTextureUsage)usage;
- (void)setUsage:(MTLTextureUsage)usage;
- (MTLStorageMode)storageMode;
- (void)setStorageMode:(MTLStorageMode)mode;
@end

@interface MTLRenderPassAttachmentDescriptor : NSObject
- (id<MTLTexture>)texture;
- (void)setTexture:(id<MTLTexture>)texture; /* foreign objects: nil */
- (NSUInteger)level;
- (void)setLevel:(NSUInteger)level;
- (NSUInteger)slice;
- (void)setSlice:(NSUInteger)slice;
- (MTLLoadAction)loadAction;
- (void)setLoadAction:(MTLLoadAction)action;
- (MTLStoreAction)storeAction;
- (void)setStoreAction:(MTLStoreAction)action;
@end

@interface MTLRenderPassColorAttachmentDescriptor
    : MTLRenderPassAttachmentDescriptor
- (MTLClearColor)clearColor;
- (void)setClearColor:(MTLClearColor)color;
@end

/* Stored only: depth/stencil clears are not rendered. */
@interface MTLRenderPassDepthAttachmentDescriptor
    : MTLRenderPassAttachmentDescriptor
- (double)clearDepth;
- (void)setClearDepth:(double)depth;
@end

@interface MTLRenderPassStencilAttachmentDescriptor
    : MTLRenderPassAttachmentDescriptor
- (unsigned int)clearStencil;
- (void)setClearStencil:(unsigned int)stencil;
@end

@interface MTLRenderPassColorAttachmentDescriptorArray : NSObject
/* Lazily creates the descriptor; index must be < 8, else nil. */
- (MTLRenderPassColorAttachmentDescriptor *)objectAtIndexedSubscript:
    (NSUInteger)index;
- (void)setObject:(MTLRenderPassColorAttachmentDescriptor *)descriptor
    atIndexedSubscript:(NSUInteger)index;
@end

@interface MTLRenderPassDescriptor : NSObject
+ (id)renderPassDescriptor;
- (MTLRenderPassColorAttachmentDescriptorArray *)colorAttachments;
- (MTLRenderPassDepthAttachmentDescriptor *)depthAttachment;
- (MTLRenderPassStencilAttachmentDescriptor *)stencilAttachment;
@end

/* ---------------- CoreMotion ---------------- */
typedef struct { double x, y, z; } CMAcceleration;   /* in g */
typedef struct { double x, y, z; } CMRotationRate;   /* in rad/s */

@interface CMLogItem : NSObject
- (NSTimeInterval)timestamp; /* monotonic clock seconds */
@end

@interface CMAccelerometerData : CMLogItem
- (CMAcceleration)acceleration;
@end

@interface CMGyroData : CMLogItem
- (CMRotationRate)rotationRate;
@end

@class NSOperationQueue; /* stored, not retained, never messaged */
typedef void (^CMAccelerometerHandler)(CMAccelerometerData *data,
                                       NSError *error);
typedef void (^CMGyroHandler)(CMGyroData *data, NSError *error);

@interface CMMotionManager : NSObject
/* Availability is re-probed from the file/env source on every call. */
- (BOOL)isAccelerometerAvailable;
- (BOOL)isGyroAvailable;
- (BOOL)isMagnetometerAvailable;  /* always NO in this subset */
- (BOOL)isDeviceMotionAvailable;  /* always NO: no sensor fusion */
- (BOOL)isAccelerometerActive;
- (BOOL)isGyroActive;
- (NSTimeInterval)accelerometerUpdateInterval;
- (void)setAccelerometerUpdateInterval:(NSTimeInterval)interval;
- (NSTimeInterval)gyroUpdateInterval;
- (void)setGyroUpdateInterval:(NSTimeInterval)interval;
/* Starting an unavailable sensor does nothing and stays inactive.
   Interval 0 means 1/60 s; the effective interval is clamped to
   [0.001, 10] s. */
- (void)startAccelerometerUpdates;
- (void)startGyroUpdates;
/* Handler runs on an internal thread (the queue is stored, not
   retained, and ignored: there is no NSOperationQueue yet), first
   sample immediately, then once per interval. A tick whose source
   has vanished is skipped, never filled with invented data. */
- (void)startAccelerometerUpdatesToQueue:(NSOperationQueue *)queue
                             withHandler:(CMAccelerometerHandler)handler;
- (void)startGyroUpdatesToQueue:(NSOperationQueue *)queue
                    withHandler:(CMGyroHandler)handler;
- (void)stopAccelerometerUpdates;
- (void)stopGyroUpdates;
/* Fresh sample read from the source, or nil when the sensor is not
   active or the source currently yields nothing. */
- (CMAccelerometerData *)accelerometerData;
- (CMGyroData *)gyroData;
@end

/* Host probe: 1 when INA_MOTION_FILE / INA_ACCELEROMETER /
   INA_GYROSCOPE currently yield at least one parseable sample. */
int ina_motion_source_available(void);

#endif
