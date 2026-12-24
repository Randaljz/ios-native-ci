/* Clean-room declarations of the public Foundation/CoreGraphics API
   surface our runtime implements. Written by us; no Apple headers. */
#ifndef INA_FOUNDATION_H
#define INA_FOUNDATION_H

typedef unsigned long NSUInteger;
typedef long NSInteger;
typedef unsigned char BOOL;
#define YES 1
#define NO 0
#ifndef nil
#define nil ((id)0)
#endif

@interface NSObject { Class isa; }
+ (id)alloc;
+ (id)new;
- (id)init;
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

@interface NSString : NSObject
+ (id)stringWithUTF8String:(const char *)s;
- (id)initWithUTF8String:(const char *)s;
- (const char *)UTF8String;
- (NSUInteger)length;
- (BOOL)isEqualToString:(id)other;
- (id)stringByAppendingString:(id)other;
- (BOOL)hasPrefix:(id)prefix;
- (BOOL)hasSuffix:(id)suffix;
@end

@interface NSMutableString : NSString
- (void)appendString:(id)other;
@end

@interface NSNumber : NSObject
+ (id)numberWithInt:(int)v;
+ (id)numberWithLong:(long)v;
+ (id)numberWithDouble:(double)v;
+ (id)numberWithBool:(BOOL)v;
- (int)intValue;
- (long)longValue;
- (double)doubleValue;
- (BOOL)boolValue;
- (id)stringValue;
@end

@interface NSArray : NSObject
+ (id)arrayWithObjects:(const id *)items count:(NSUInteger)count;
+ (id)array;
- (NSUInteger)count;
- (id)objectAtIndex:(NSUInteger)i;
- (id)firstObject;
- (id)lastObject;
- (BOOL)containsObject:(id)obj;
@end

@interface NSMutableArray : NSArray
- (void)addObject:(id)obj;
@end

@interface NSDictionary : NSObject
+ (id)dictionaryWithObjects:(const id *)vals forKeys:(const id *)keys
                      count:(NSUInteger)count;
+ (id)dictionary;
- (NSUInteger)count;
- (id)objectForKey:(id)key;
- (id)allKeys;
@end

@interface NSMutableDictionary : NSDictionary
- (void)setObject:(id)val forKey:(id)key;
@end

@interface NSData : NSObject
+ (id)dataWithBytes:(const void *)bytes length:(NSUInteger)len;
- (const void *)bytes;
- (NSUInteger)length;
@end

@interface NSMutableData : NSData
- (void)appendBytes:(const void *)bytes length:(NSUInteger)len;
@end

@interface NSURL : NSObject
+ (id)URLWithString:(id)str;
- (id)absoluteString;
- (id)scheme;
- (id)host;
- (id)path;
@end

@interface NSError : NSObject
+ (id)errorWithDomain:(id)domain code:(NSInteger)code userInfo:(id)info;
- (id)domain;
- (NSInteger)code;
@end

@interface NSNull : NSObject
+ (id)null;
@end

@interface NSJSONSerialization : NSObject
+ (id)JSONObjectWithData:(id)data options:(NSUInteger)options error:(id *)error;
+ (id)dataWithJSONObject:(id)obj options:(NSUInteger)options error:(id *)error;
@end

@interface NSUserDefaults : NSObject
+ (id)standardUserDefaults;
- (id)objectForKey:(id)key;
- (void)setObject:(id)val forKey:(id)key;
- (BOOL)synchronize;
@end

@interface NSFileManager : NSObject
+ (id)defaultManager;
- (BOOL)fileExistsAtPath:(id)path;
- (id)contentsAtPath:(id)path;
- (BOOL)createFileAtPath:(id)path contents:(id)data attributes:(id)attrs;
- (BOOL)removeItemAtPath:(id)path error:(id *)error;
@end

/* CoreGraphics geometry */
typedef struct { double x, y; } CGPoint;
typedef struct { double width, height; } CGSize;
typedef struct { CGPoint origin; CGSize size; } CGRect;
CGPoint CGPointMake(double x, double y);
CGSize CGSizeMake(double w, double h);
CGRect CGRectMake(double x, double y, double w, double h);
double CGRectGetWidth(CGRect r);
double CGRectGetHeight(CGRect r);
BOOL CGRectContainsPoint(CGRect r, CGPoint p);
BOOL CGRectIntersectsRect(CGRect a, CGRect b);
CGRect CGRectIntersection(CGRect a, CGRect b);
CGRect CGRectUnion(CGRect a, CGRect b);

extern long write(int fd, const void *buf, unsigned long n);
extern const char *ina_model(void);
extern const char *ina_device_name(void);

#endif
