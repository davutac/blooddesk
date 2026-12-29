// macOS: getting a newer version, and putting it in the place of this one.
#import "../bd.h"
#import <Foundation/Foundation.h>
#import <Security/Security.h>
#import <stdatomic.h>

int32_t bd_update_can(void) { return [NSBundle.mainBundle.bundlePath hasSuffix:@".app"]; }

// The new one starts once this one has ended, so there is nobody to wait for.
void bd_update_done(uint32_t old) { (void)old; }

// ---------------------------------------------------------------- from the network

static _Atomic uint64_t arrived;
static _Atomic int stopped;

@interface BdFetch : NSObject <NSURLSessionDataDelegate> {
  @public
    uint8_t *out;
    size_t room, have;
    int64_t refused; // 0, or what to answer instead of the length
    BOOL posts;
    dispatch_semaphore_t done;
}
@end

@implementation BdFetch
- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t willPerformHTTPRedirection:(NSHTTPURLResponse *)r newRequest:(NSURLRequest *)next completionHandler:(void (^)(NSURLRequest *))go {
    (void)s, (void)t, (void)r;
    go(!posts && [next.URL.scheme isEqualToString:@"https"] ? next : nil);
}
- (void)URLSession:(NSURLSession *)s dataTask:(NSURLSessionDataTask *)t didReceiveResponse:(NSURLResponse *)r completionHandler:(void (^)(NSURLSessionResponseDisposition))go {
    (void)s, (void)t;
    NSInteger status = [r isKindOfClass:NSHTTPURLResponse.class] ? ((NSHTTPURLResponse *)r).statusCode : 1;
    if (status != 200) refused = -status;
    go(refused ? NSURLSessionResponseCancel : NSURLSessionResponseAllow);
}
- (void)URLSession:(NSURLSession *)s dataTask:(NSURLSessionDataTask *)t didReceiveData:(NSData *)data {
    (void)s;
    if (refused) return;
    if (data.length > room - have) {
        refused = -1;
        [t cancel];
        return;
    }
    [data getBytes:out + have length:data.length];
    have += data.length;
    if (!posts) arrived = have;
}
- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t didCompleteWithError:(NSError *)e {
    (void)s, (void)t;
    if (e && !refused) refused = -1;
    dispatch_semaphore_signal(done);
}
@end

// With `body` it posts that, else it gets what is there.
static int64_t ask(const uint8_t *url, size_t len, NSData *body, uint8_t *out, size_t room) {
    @autoreleasepool {
        NSURL *from = [NSURL URLWithString:[[NSString alloc] initWithBytes:url length:len encoding:NSUTF8StringEncoding] ?: @""];
        if (!from || stopped) return -1;
        NSURLSessionConfiguration *how = NSURLSessionConfiguration.ephemeralSessionConfiguration;
        how.timeoutIntervalForRequest = body ? 8 : 20; // without a single byte
        how.URLCache = nil;
        BdFetch *f = [BdFetch new];
        f->out = out, f->room = room, f->posts = body != nil, f->done = dispatch_semaphore_create(0);
        NSURLSession *session = [NSURLSession sessionWithConfiguration:how delegate:f delegateQueue:nil];
        NSMutableURLRequest *what = [NSMutableURLRequest requestWithURL:from];
        if (body) {
            what.HTTPMethod = @"POST";
            what.HTTPBody = body;
            [what setValue:@"application/octet-stream" forHTTPHeaderField:@"Content-Type"];
        }
        NSURLSessionDataTask *task = [session dataTaskWithRequest:what];
        [task resume];
        // It writes to `out` until it says that it is done, also after it was told to stop.
        while (dispatch_semaphore_wait(f->done, dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC)))
            if (stopped) [task cancel];
        [session finishTasksAndInvalidate];
        return f->refused ? f->refused : (int64_t)f->have;
    }
}

int64_t bd_fetch(const uint8_t *url, size_t len, uint8_t *out, size_t room) {
    arrived = 0;
    return ask(url, len, nil, out, room);
}

int64_t bd_post(const uint8_t *url, size_t len, const uint8_t *body, size_t body_len, uint8_t *out, size_t room) {
    @autoreleasepool {
        return ask(url, len, [NSData dataWithBytes:body length:body_len], out, room);
    }
}

uint64_t bd_fetched(void) { return arrived; }
void bd_fetch_stop(void) { stopped = 1; }

// ---------------------------------------------------------------- onto the disk

// Whole, and signed by whoever signed this one. macOS ties the permissions to that, so with any other
// signature they would be gone.
static OSStatus check(NSURL *app) {
    SecCodeRef me = NULL;
    SecStaticCodeRef my_file = NULL, it = NULL;
    SecRequirementRef rule = NULL;
    CFDictionaryRef about = NULL;
    OSStatus e = SecCodeCopySelf(kSecCSDefaultFlags, &me);
    if (!e) e = SecCodeCopyStaticCode(me, kSecCSDefaultFlags, &my_file);
    if (!e) e = SecCodeCopySigningInformation(my_file, kSecCSSigningInformation, &about);
    NSString *team = e ? nil : ((__bridge NSDictionary *)about)[(__bridge NSString *)kSecCodeInfoTeamIdentifier];
    // One built without a certificate has nothing to keep.
    NSString *same = team ? [NSString stringWithFormat:@"anchor apple generic and identifier \"app.blooddesk\" and certificate leaf[subject.OU] = \"%@\"", team] : @"identifier \"app.blooddesk\"";
    if (!e) e = SecRequirementCreateWithString((__bridge CFStringRef)same, kSecCSDefaultFlags, &rule);
    if (!e) e = SecStaticCodeCreateWithPath((__bridge CFURLRef)app, kSecCSDefaultFlags, &it);
    if (!e) e = SecStaticCodeCheckValidity(it, kSecCSStrictValidate | kSecCSCheckNestedCode | kSecCSCheckAllArchitectures, rule);
    if (it) CFRelease(it);
    if (rule) CFRelease(rule);
    if (about) CFRelease(about);
    if (my_file) CFRelease(my_file);
    if (me) CFRelease(me);
    return e;
}

static uint32_t code_of(NSError *e) { return e.code ? (uint32_t)labs(e.code) : 1; }

uint32_t bd_update_put(const uint8_t *file, size_t len) {
    @autoreleasepool {
        NSFileManager *files = NSFileManager.defaultManager;
        NSURL *app = NSBundle.mainBundle.bundleURL;
        NSError *e = nil;
        // On the disk the app is on, so that they can change places in a single step.
        NSURL *room = [files URLForDirectory:NSItemReplacementDirectory inDomain:NSUserDomainMask appropriateForURL:app create:YES error:&e];
        if (!room) return code_of(e);
        NSURL *zip = [room URLByAppendingPathComponent:@"new.zip"], *new = [room URLByAppendingPathComponent:@"BloodDesk.app"];
        uint32_t failed = 0;
        if (![[NSData dataWithBytesNoCopy:(void *)file length:len freeWhenDone:NO] writeToURL:zip options:0 error:&e]) failed = code_of(e);
        if (!failed) {
            NSTask *t = [NSTask new];
            t.executableURL = [NSURL fileURLWithPath:@"/usr/bin/ditto"];
            t.arguments = @[ @"-x", @"-k", zip.path, room.path ];
            t.standardInput = t.standardOutput = t.standardError = NSFileHandle.fileHandleWithNullDevice;
            if (![t launchAndReturnError:&e]) failed = code_of(e);
            else {
                [t waitUntilExit];
                failed = (uint32_t)t.terminationStatus;
            }
        }
        if (!failed) failed = (uint32_t)labs((long)check(new));
        if (!failed && ![files replaceItemAtURL:app withItemAtURL:new backupItemName:nil options:NSFileManagerItemReplacementUsingNewMetadataOnly resultingItemURL:nil error:&e]) failed = code_of(e);
        [files removeItemAtURL:room error:nil];
        return failed;
    }
}
