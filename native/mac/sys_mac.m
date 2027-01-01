// macOS: privacy permissions, sharing in the background, network interfaces, clipboard.
#import "../bd_queue.h"
#import "bd_mac.h"
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <Security/Security.h>
#import <ServiceManagement/ServiceManagement.h>
#import <SystemConfiguration/SystemConfiguration.h>
#import <arpa/inet.h>
#import <fcntl.h>
#import <ifaddrs.h>
#import <net/if.h>
#import <net/if_dl.h>
#import <netinet/in.h>
#import <netinet/ip.h>
#import <netinet6/in6_var.h>
#import <pthread.h>
#import <signal.h>
#import <sys/file.h>
#import <sys/ioctl.h>
#import <sys/mount.h>
#import <sys/socket.h>
#import <sys/stat.h>
#import <sys/xattr.h>

uint32_t bd_access(void) {
    return (CGPreflightScreenCaptureAccess() ? BD_CAN_CAPTURE : 0) | (CGPreflightPostEventAccess() ? BD_CAN_CONTROL : 0);
}

uint32_t bd_wall_open(void) { return 0; }

void bd_ask_access(uint32_t what) {
    // The system asks once. After that the switch is only in System Settings, so open it too.
    BOOL capture = what == BD_CAN_CAPTURE;
    BOOL granted = capture ? CGRequestScreenCaptureAccess() : CGRequestPostEventAccess();
    if (granted) return;
    NSString *pane = capture ? @"x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture" : @"x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility";
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:pane]];
    });
}

void bd_open_link(const uint8_t *url, size_t len) {
    NSString *text = [[NSString alloc] initWithBytes:url length:len encoding:NSUTF8StringEncoding];
    NSURL *to = text ? [NSURL URLWithString:text] : nil;
    if (to) [NSWorkspace.sharedWorkspace openURL:to];
}

int32_t bd_reopen(void) {
    NSBundle *b = NSBundle.mainBundle;
    NSString *path = [b.bundlePath hasSuffix:@".app"] ? b.bundlePath : b.executablePath;
    NSTask *t = [NSTask new];
    t.executableURL = [NSURL fileURLWithPath:@"/bin/sh"];
    // Not before we are gone: the ports are ours until then. And a new one, because `open` would otherwise ask
    // the one in the background, which is still of the version before.
    t.arguments = @[ @"-c", @"while kill -0 \"$1\"; do sleep 0.1; done; exec open -n \"$2\"", @"sh", @(getpid()).stringValue, path ];
    t.standardInput = t.standardOutput = t.standardError = NSFileHandle.fileHandleWithNullDevice;
    return [t launchAndReturnError:nil];
}

void bd_leave(uint32_t status) { _exit((int)status); }

// ---------------------------------------------------------------- in the background

#define AGENT @"app.blooddesk.background.plist" // in the app, see scripts/package-mac.sh

static SMAppService *agent(void) { return [SMAppService agentServiceWithPlistName:AGENT]; }

static BOOL has_agent(void) {
    static BOOL has;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        NSString *plist = [NSBundle.mainBundle.bundlePath stringByAppendingPathComponent:@"Contents/Library/LaunchAgents/" AGENT];
        has = [NSFileManager.defaultManager fileExistsAtPath:plist];
    });
    return has;
}

// macOS starts only the very program it was told about when the agent was registered. To another one, such as a
// newer version in the same place, it may say no, over and over, and still call the agent enabled. So this
// writes down which program that was.
#define KNOWN @"BackgroundProgram"

// The program that is on the disk now. After an update that is not the one that asks.
static NSDictionary *program(void) {
    SecStaticCodeRef it = NULL;
    CFDictionaryRef about = NULL;
    NSURL *app = NSBundle.mainBundle.bundleURL;
    if (!SecStaticCodeCreateWithPath((__bridge CFURLRef)app, kSecCSDefaultFlags, &it)) SecCodeCopySigningInformation(it, kSecCSDefaultFlags, &about);
    NSData *hash = about ? ((__bridge NSDictionary *)about)[(__bridge NSString *)kSecCodeInfoUnique] : nil;
    if (about) CFRelease(about);
    if (it) CFRelease(it);
    return hash ? @{@"path" : app.path, @"hash" : hash} : nil;
}

static BOOL is_known(void) {
    CFPreferencesAppSynchronize(kCFPreferencesCurrentApplication); // another BloodDesk may have written it
    NSDictionary *known = [NSUserDefaults.standardUserDefaults dictionaryForKey:KNOWN], *now = program();
    if (!now) return YES;
    // Versions up to 0.5.0 did not write it down.
    if (!known) return NO;
    // A second copy leaves the first one alone.
    if (![known[@"path"] isEqual:now[@"path"]]) return [NSFileManager.defaultManager fileExistsAtPath:known[@"path"]];
    return [known[@"hash"] isEqual:now[@"hash"]];
}

uint32_t bd_service_state(void) {
    if (!has_agent()) return BD_SERVICE_NONE;
    SMAppServiceStatus s = agent().status;
    if (s == SMAppServiceStatusEnabled) return is_known() ? BD_SERVICE_READY : BD_SERVICE_OLD;
    return s == SMAppServiceStatusRequiresApproval ? BD_SERVICE_BLOCKED : BD_SERVICE_OFFERED;
}

static _Atomic int renewing;

// macOS keeps it running for as long as it is enabled. It stays ours while it makes way for a newer version.
int32_t bd_service_on(void) { return has_agent() && (renewing || agent().status == SMAppServiceStatusEnabled); }

static uint32_t enable(void) {
    NSError *e = nil;
    BOOL on = [agent() registerAndReturnError:&e], asks = !on && agent().status == SMAppServiceStatusRequiresApproval;
    if (!on && !asks) return e.code ? (uint32_t)labs(e.code) : 1;
    [NSUserDefaults.standardUserDefaults setObject:program() forKey:KNOWN];
    CFPreferencesAppSynchronize(kCFPreferencesCurrentApplication);
    if (asks) [SMAppService openSystemSettingsLoginItems];
    return 0;
}

// Ends the one in the background, and has macOS start the program that is on the disk now.
static uint32_t enable_again(void) {
    dispatch_semaphore_t gone = dispatch_semaphore_create(0);
    uint32_t failed = 0;
    renewing = 1;
    [agent() unregisterWithCompletionHandler:^(NSError *e) {
        (void)e; // whatever is in the way of this is in the way of the rest
        dispatch_semaphore_signal(gone);
    }];
    // It says goodbye to its visitors first.
    dispatch_semaphore_wait(gone, dispatch_time(DISPATCH_TIME_NOW, 15 * NSEC_PER_SEC));
    // For a moment after that macOS may still refuse. Without this nobody would share the computer any more.
    for (int i = 0; i < 20 && (failed = enable()); i++) usleep(250 * 1000);
    renewing = 0;
    return failed;
}

uint32_t bd_service_setup(uint32_t on, const uint8_t *owner, size_t owner_len, const uint8_t *home, size_t home_len) {
    (void)owner, (void)owner_len, (void)home, (void)home_len;
    if (!has_agent()) return 1;
    NSError *e = nil;
    if (on) return agent().status == SMAppServiceStatusEnabled ? enable_again() : enable();
    if ([agent() unregisterAndReturnError:&e]) return 0;
    return e.code ? (uint32_t)labs(e.code) : 1;
}

// It is this very app, so there is no copy to ask or to replace.
uint32_t bd_program_path(uint8_t *buf, size_t len) {
    (void)buf, (void)len;
    return 0;
}

uint32_t bd_renew(void) {
    // The window and `blooddesk update` may both get here. The second one finds nothing left to do.
    int turn = open(NSBundle.mainBundle.executablePath.fileSystemRepresentation, O_RDONLY | O_CLOEXEC);
    if (turn >= 0) flock(turn, LOCK_EX);
    uint32_t failed = bd_service_state() == BD_SERVICE_OLD ? enable_again() : 0;
    if (turn >= 0) close(turn);
    return failed;
}

uint32_t bd_service_run(const uint8_t *owner, size_t owner_len, const uint8_t *home, size_t home_len) {
    (void)owner, (void)owner_len, (void)home, (void)home_len;
    return 1;
}

static volatile sig_atomic_t told_to_end;

static void on_end(int unused) {
    (void)unused;
    told_to_end = 1;
}

uint32_t bd_service_wish(const uint8_t *owner, size_t len) {
    (void)owner, (void)len;
    static BOOL listens;
    if (!listens) signal(SIGTERM, on_end); // a visitor should hear that it is over
    listens = YES;
    // After an update it goes on as it is. If it ended by itself, macOS might not start the new version, see
    // KNOWN. bd_renew ends it, and sees to that.
    return told_to_end ? BD_END : BD_GO_ON;
}

// The BloodDesk that has a window, if one is open.
static NSRunningApplication *the_window(void) {
    for (NSRunningApplication *a in [NSRunningApplication runningApplicationsWithBundleIdentifier:NSBundle.mainBundle.bundleIdentifier ?: @""])
        if (a.processIdentifier != getpid() && a.activationPolicy == NSApplicationActivationPolicyRegular) return a;
    return nil;
}

static NSWorkspaceOpenConfiguration *new_window(void) {
    NSWorkspaceOpenConfiguration *how = [NSWorkspaceOpenConfiguration configuration];
    how.addsToRecentItems = NO;
    how.createsNewApplicationInstance = YES; // this one, which has no window, would do otherwise
    return how;
}

void bd_open_window(void) {
    NSRunningApplication *window = the_window();
    if (window) [window activateWithOptions:NSApplicationActivateAllWindows];
    else [NSWorkspace.sharedWorkspace openApplicationAtURL:NSBundle.mainBundle.bundleURL configuration:new_window() completionHandler:nil];
}

// With something in the menu bar, macOS counts this program as a running BloodDesk, and asks it when someone
// opens BloodDesk.
@interface BdHidden : NSObject <NSApplicationDelegate>
@end

@implementation BdHidden
- (BOOL)applicationShouldHandleReopen:(NSApplication *)app hasVisibleWindows:(BOOL)any {
    (void)any;
    // Being opened put it into the Dock and to the front. On its way back macOS brings up whatever was in front
    // before, so the window comes after that.
    [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 150 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        bd_open_window();
    });
    return NO;
}
@end

static _Atomic int hidden, wanted, is_app;

int bd_be_app(void) {
    if (!hidden && !is_app) is_app = NSApplicationLoad();
    wanted = 1;
    return is_app;
}

void bd_stay_hidden(uint32_t ms) {
    static BdHidden *it;
    @autoreleasepool {
        if (!hidden) {
            // Read when it becomes an app. Changing that afterwards would show it in the Dock for a moment.
            ((NSMutableDictionary *)NSBundle.mainBundle.infoDictionary)[@"LSUIElement"] = @"1";
            hidden = 1;
        }
        if (!wanted || !pthread_main_np()) {
            usleep(ms * 1000);
            return;
        }
        if (!it) {
            it = [BdHidden new];
            NSApplication.sharedApplication.delegate = it;
            [NSApp finishLaunching];
            is_app = 1;
        }
        NSDate *end = [NSDate dateWithTimeIntervalSinceNow:ms / 1000.0];
        for (NSEvent *e; (e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:end inMode:NSDefaultRunLoopMode dequeue:YES]);) [NSApp sendEvent:e];
    }
}

int32_t bd_is_person(void) { return geteuid() != 0; }

void bd_keep_private(const uint8_t *folder, size_t len) {
    @autoreleasepool {
        NSString *path = [[NSString alloc] initWithBytes:folder length:len encoding:NSUTF8StringEncoding];
        if (path.length) chmod(path.fileSystemRepresentation, 0700);
    }
}

// ---------------------------------------------------------------- the rest

uint32_t bd_name(uint8_t *buf, size_t len) {
    NSString *name = CFBridgingRelease(SCDynamicStoreCopyComputerName(NULL, NULL));
    NSUInteger n = 0;
    [name getBytes:buf maxLength:len usedLength:&n encoding:NSUTF8StringEncoding options:0 range:NSMakeRange(0, name.length) remainingRange:NULL];
    return (uint32_t)n;
}

int32_t bd_is_calm(void) { return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion; }

int32_t bd_is_on_link(uint32_t ip) {
    struct ifaddrs *all = NULL;
    if ((ip >> 24) == 127) return 1;
    if (getifaddrs(&all)) return 0;
    int32_t found = 0;
    for (struct ifaddrs *i = all; i && !found; i = i->ifa_next) {
        if (!i->ifa_addr || !i->ifa_netmask || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP)) continue;
        // Tunnels reach far beyond this network, so they do not count as local.
        if (i->ifa_flags & (IFF_POINTOPOINT | IFF_LOOPBACK)) continue;
        uint32_t mine = ntohl(((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr);
        uint32_t mask = ntohl(((struct sockaddr_in *)i->ifa_netmask)->sin_addr.s_addr);
        found = mask != 0 && (mine & mask) == (ip & mask);
    }
    freeifaddrs(all);
    return found;
}

// Tailscale's addresses are all in 100.64.0.0/10. Some providers give those out too, but not to a tunnel.
uint32_t bd_tailnet(void) {
    struct ifaddrs *all = NULL;
    uint32_t found = 0;
    if (getifaddrs(&all)) return 0;
    for (struct ifaddrs *i = all; i && !found; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP) || !(i->ifa_flags & IFF_POINTOPOINT)) continue;
        uint32_t mine = ntohl(((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr);
        if (mine >> 22 == 0x191) found = mine;
    }
    freeifaddrs(all);
    return found;
}

// Another VPN may use the same addresses, and a network can hand out one that is already ours.
uint32_t bd_tunnel(uint32_t at) {
    struct ifaddrs *all = NULL;
    uint32_t found = 0, same = 0, others = 0;
    if (getifaddrs(&all)) return 0;
    for (struct ifaddrs *i = all; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP)) continue;
        uint32_t mine = ntohl(((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr);
        BOOL tunnel = (i->ifa_flags & IFF_POINTOPOINT) != 0;
        if (mine == at) {
            same++;
            if (tunnel) found = if_nametoindex(i->ifa_name);
        } else if (tunnel && mine >> 22 == 0x191) others++;
    }
    freeifaddrs(all);
    return same == 1 && !others ? found : 0;
}

uint32_t bd_programs(uint8_t *buf, size_t len) {
    (void)buf, (void)len;
    return 0;
}

int32_t bd_receive(uint64_t s, uint8_t *buf, size_t len, BdSender *out) {
    struct sockaddr_in from = {0};
    _Alignas(struct cmsghdr) uint8_t more[256];
    struct iovec to = {.iov_base = buf, .iov_len = len};
    struct msghdr m = {.msg_name = &from, .msg_namelen = sizeof from, .msg_iov = &to, .msg_iovlen = 1, .msg_control = more, .msg_controllen = sizeof more};
    *out = (BdSender){0};
    ssize_t n = recvmsg((int)s, &m, 0);
    if (n < 0) return -1;
    // Nothing of ours is that long.
    if (m.msg_flags & MSG_TRUNC) return 0;
    out->ipv4 = ntohl(from.sin_addr.s_addr), out->port = ntohs(from.sin_port);
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) {
        struct in_pktinfo info;
        if (c->cmsg_level != IPPROTO_IP || c->cmsg_type != IP_PKTINFO || c->cmsg_len < CMSG_LEN(sizeof info)) continue;
        memcpy(&info, CMSG_DATA(c), sizeof info);
        out->through = info.ipi_ifindex;
    }
    return (int32_t)n;
}

void bd_network(BdNetwork *out) {
    *out = (BdNetwork){0};
    @autoreleasepool {
        NSDictionary *v4 = CFBridgingRelease(SCDynamicStoreCopyValue(NULL, CFSTR("State:/Network/Global/IPv4")));
        NSDictionary *v6 = CFBridgingRelease(SCDynamicStoreCopyValue(NULL, CFSTR("State:/Network/Global/IPv6")));
        NSString *primary4 = v4[@"PrimaryInterface"], *primary6 = v6[@"PrimaryInterface"];
        NSString *router = v4[@"Router"];
        struct in_addr gateway = {0};
        if (router.length) inet_pton(AF_INET, router.UTF8String, &gateway);
        struct ifaddrs *all = NULL;
        if (getifaddrs(&all)) return;
        int fd = socket(AF_INET6, SOCK_DGRAM, 0);
        BOOL temporary = NO;
        for (struct ifaddrs *i = all; i; i = i->ifa_next) {
            if (!i->ifa_addr || !(i->ifa_flags & IFF_UP) || (i->ifa_flags & (IFF_POINTOPOINT | IFF_LOOPBACK))) continue;
            if (i->ifa_addr->sa_family == AF_INET && primary4.length && !strcmp(primary4.UTF8String, i->ifa_name) && i->ifa_netmask) {
                uint32_t mine = ntohl(((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr);
                uint32_t mask = ntohl(((struct sockaddr_in *)i->ifa_netmask)->sin_addr.s_addr);
                uint32_t gw = ntohl(gateway.s_addr);
                if (!out->ipv4) out->ipv4 = mine;
                if (mask && (mine & mask) == (gw & mask) && mine != gw && (gw & ~mask) && (gw | mask) != UINT32_MAX) {
                    out->ipv4 = mine;
                    out->gateway = gw;
                }
            }
            if (i->ifa_addr->sa_family != AF_INET6 || !primary6.length || strcmp(primary6.UTF8String, i->ifa_name) || temporary) continue;
            struct sockaddr_in6 addr = *(struct sockaddr_in6 *)i->ifa_addr;
            if ((addr.sin6_addr.s6_addr[0] & 0xe0) != 0x20) continue;
            // Prefer a privacy address to the persistent interface identifier.
            struct in6_ifreq req = {0};
            strlcpy(req.ifr_name, i->ifa_name, sizeof req.ifr_name);
            req.ifr_ifru.ifru_addr = addr;
            if (fd < 0 || ioctl(fd, SIOCGIFAFLAG_IN6, &req)) continue;
            int flags = req.ifr_ifru.ifru_flags6;
            if (flags & (IN6_IFF_NOTREADY | IN6_IFF_DEPRECATED | IN6_IFF_DETACHED | IN6_IFF_ANYCAST)) continue;
            temporary = (flags & IN6_IFF_TEMPORARY) != 0;
            memcpy(out->ipv6, addr.sin6_addr.s6_addr, sizeof out->ipv6);
        }
        if (fd >= 0) close(fd);
        freeifaddrs(all);
    }
}

void bd_tune_socket(uint64_t s) {
    int fd = (int)s;
    // Room for a whole key frame, and Wi-Fi's low delay queue.
    for (int size = 8 << 20; size >= 1 << 18; size /= 2)
        if (!setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &size, sizeof size)) break;
    for (int size = 4 << 20; size >= 1 << 18; size /= 2)
        if (!setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &size, sizeof size)) break;
    // For `bd_receive`.
    int on = 1;
    setsockopt(fd, IPPROTO_IP, IP_RECVPKTINFO, &on, sizeof on);
    int service = NET_SERVICE_TYPE_RV;
    setsockopt(fd, SOL_SOCKET, SO_NET_SERVICE_TYPE, &service, sizeof service);
    // Visitors come while our window is hidden, which is when macOS slows a program down.
    static id<NSObject> quick;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        quick = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep reason:@"Sharing this computer"];
    });
}

void bd_multicast_from(uint64_t s, uint32_t ip) {
    struct in_addr a = {htonl(ip)};
    setsockopt((int)s, IPPROTO_IP, IP_MULTICAST_IF, &a, sizeof a);
}

// macOS reaches the computers around it directly, whatever a VPN offers.
void bd_aim(uint64_t s, uint32_t ip) { (void)s, (void)ip; }

// macOS calls the real ones en0, en1 and so on. Bridges to virtual machines have addresses too, but wake nobody.
uint32_t bd_cards(uint8_t *out, size_t room) {
    struct ifaddrs *all = NULL;
    size_t n = 0;
    if (getifaddrs(&all)) return 0;
    for (struct ifaddrs *i = all; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_LINK || !(i->ifa_flags & IFF_UP) || strncmp(i->ifa_name, "en", 2)) continue;
        const struct sockaddr_dl *card = (const struct sockaddr_dl *)i->ifa_addr;
        BOOL used = NO;
        for (struct ifaddrs *k = all; k && !used; k = k->ifa_next)
            used = k->ifa_addr && k->ifa_addr->sa_family == AF_INET && !strcmp(k->ifa_name, i->ifa_name);
        if (!used || card->sdl_alen != 6 || room - n < 6) continue;
        memcpy(out + n, LLADDR(card), 6);
        n += 6;
    }
    freeifaddrs(all);
    return (uint32_t)n;
}

uint32_t bd_broadcast(uint64_t s, uint32_t port, const uint8_t *data, size_t len) {
    struct ifaddrs *all = NULL;
    uint32_t sent = 0;
    int on = 1;
    if (setsockopt((int)s, SOL_SOCKET, SO_BROADCAST, &on, sizeof on) || getifaddrs(&all)) return 0;
    for (struct ifaddrs *i = all; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP) || !(i->ifa_flags & IFF_BROADCAST) || !i->ifa_broadaddr) continue;
        struct sockaddr_in to = *(struct sockaddr_in *)i->ifa_broadaddr;
        to.sin_port = htons((uint16_t)port);
        if (sendto((int)s, data, len, 0, (struct sockaddr *)&to, sizeof to) == (ssize_t)len) sent++;
    }
    freeifaddrs(all);
    return sent;
}

// ---------------------------------------------------------------- clipboard

BOOL bd_view_in_front(uint32_t view); // view_mac.m, main thread

static dispatch_source_t watchers[BD_VIEWS + 1];
static NSInteger seen[BD_VIEWS + 1];
static pthread_mutex_t clip_lock = PTHREAD_MUTEX_INITIALIZER;
#define CLIP_MAX (4u << 20)
#define PICTURE_MAX (16u << 20) // as in src/picture.blood

static BOOL is_private(NSPasteboard *p) {
    // Password managers mark what they copy. That never leaves this computer.
    for (NSString *t in @[ @"org.nspasteboard.ConcealedType", @"org.nspasteboard.TransientType" ])
        if ([p.types containsObject:t]) return YES;
    return NO;
}

// Programs that offer no PNG offer TIFF. A large one takes a moment to convert, and views look on the main thread.
static void send_tiff(uint32_t side, dispatch_source_t whose, NSInteger now, NSData *tiff) {
    static dispatch_queue_t slow;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        slow = dispatch_queue_create("app.blooddesk.picture", DISPATCH_QUEUE_SERIAL);
    });
    dispatch_async(slow, ^{
        @autoreleasepool {
            // It may hold the same picture for ordinary screens too.
            NSBitmapImageRep *best = nil;
            for (NSImageRep *r in [NSBitmapImageRep imageRepsWithData:tiff])
                if ([r isKindOfClass:NSBitmapImageRep.class] && r.pixelsWide > best.pixelsWide) best = (NSBitmapImageRep *)r;
            NSData *png = [best representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
            pthread_mutex_lock(&clip_lock);
            // By now something else may have been copied, or this visit may be over and the next one to someone else.
            BOOL still = whose && watchers[side] == whose && seen[side] == now && NSPasteboard.generalPasteboard.changeCount == now;
            if (still && png.length && png.length <= PICTURE_MAX) bd_push(&bd_queues[side], (BdEvent){.kind = BD_PICTURE}, png.bytes, png.length);
            pthread_mutex_unlock(&clip_lock);
        }
    });
}

static void look(uint32_t side) {
    if (side != BD_HOST && !bd_view_in_front(side)) return;
    NSPasteboard *p = NSPasteboard.generalPasteboard;
    // The host looks from another thread than the views, and a pasteboard only bears one at a time.
    pthread_mutex_lock(&clip_lock);
    NSInteger now = p.changeCount;
    // Whoever copies empties it first, and a large picture may take a while to follow. That does not count as
    // another change, so it is not seen yet.
    BOOL fresh = now != seen[side] && p.types.count;
    if (fresh) seen[side] = now;
    dispatch_source_t whose = watchers[side];
    NSData *text = nil, *png = nil, *tiff = nil;
    if (fresh && !is_private(p)) {
        NSString *words = [p stringForType:NSPasteboardTypeString];
        text = [words dataUsingEncoding:NSUTF8StringEncoding];
        // Text comes first: cells of a table have a picture of themselves with them, and files their icon. Only
        // Safari does it the other way round, and puts the address of a copied picture next to it.
        if (!text.length || [words isEqualToString:[NSURL URLFromPasteboard:p].absoluteString]) {
            png = [p dataForType:NSPasteboardTypePNG];
            if (!png.length) tiff = [p dataForType:NSPasteboardTypeTIFF];
        }
        // Something else may have been copied since the first look, and that may be private. The next look sees it.
        if (p.changeCount != now || is_private(p)) text = png = tiff = nil;
    }
    pthread_mutex_unlock(&clip_lock);
    if (png.length && png.length <= PICTURE_MAX) bd_push(&bd_queues[side], (BdEvent){.kind = BD_PICTURE}, png.bytes, png.length);
    else if (tiff.length) send_tiff(side, whose, now, tiff);
    else if (text.length && text.length <= CLIP_MAX) bd_push(&bd_queues[side], (BdEvent){.kind = BD_CLIPBOARD}, text.bytes, text.length);
}

void bd_clipboard_watch(uint32_t side, uint32_t on) {
    if (side > BD_VIEWS) return;
    pthread_mutex_lock(&clip_lock);
    BOOL running = watchers[side] != nil;
    if (on && !running) {
        // Only direct visits to a computer that is known offer clipboard contents from before the connection.
        seen[side] = side != BD_HOST && on != BD_CLIP_CHANGES_ONLY ? -1 : NSPasteboard.generalPasteboard.changeCount;
        dispatch_source_t t = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, side != BD_HOST ? dispatch_get_main_queue() : dispatch_get_global_queue(QOS_CLASS_UTILITY, 0));
        dispatch_source_set_timer(t, DISPATCH_TIME_NOW, 250 * NSEC_PER_MSEC, 50 * NSEC_PER_MSEC);
        dispatch_source_set_event_handler(t, ^{
            @autoreleasepool {
                look(side);
            }
        });
        dispatch_resume(t);
        watchers[side] = t;
    } else if (!on && running) {
        dispatch_source_cancel(watchers[side]);
        watchers[side] = nil;
    }
    pthread_mutex_unlock(&clip_lock);
}

void bd_clipboard_set(uint32_t side, const uint8_t *text, size_t len) {
    if (side > BD_VIEWS) return;
    @autoreleasepool {
        NSString *s = [[NSString alloc] initWithBytes:text length:len encoding:NSUTF8StringEncoding];
        NSPasteboard *p = NSPasteboard.generalPasteboard;
        if (!s) return;
        pthread_mutex_lock(&clip_lock);
        // The same text again is not a change. Without this, two computers that visit each other
        // would pass it back and forth forever.
        if (![[p stringForType:NSPasteboardTypeString] isEqualToString:s]) {
            [p clearContents];
            [p setString:s forType:NSPasteboardTypeString];
        }
        // What came from this side is not news to it. To the others it is.
        seen[side] = p.changeCount;
        pthread_mutex_unlock(&clip_lock);
    }
}

// The programs here read the PNG themselves.
void bd_clipboard_picture(uint32_t side, const uint8_t *png, size_t len, const uint8_t *rgba, size_t size, uint32_t w, uint32_t h) {
    (void)rgba, (void)size, (void)w, (void)h;
    if (side > BD_VIEWS || !len || len > PICTURE_MAX) return;
    @autoreleasepool {
        NSData *d = [NSData dataWithBytes:png length:len];
        NSPasteboard *p = NSPasteboard.generalPasteboard;
        pthread_mutex_lock(&clip_lock);
        // As with text, the same again is not a change.
        if (![[p dataForType:NSPasteboardTypePNG] isEqualToData:d]) {
            [p clearContents];
            [p setData:d forType:NSPasteboardTypePNG];
        }
        seen[side] = p.changeCount;
        pthread_mutex_unlock(&clip_lock);
    }
}

// Whoever has it typed somewhere means what they copied, also out of a password manager.
uint32_t bd_clipboard_text(uint8_t *out, size_t room) {
    @autoreleasepool {
        pthread_mutex_lock(&clip_lock);
        NSData *text = [[NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString] dataUsingEncoding:NSUTF8StringEncoding];
        pthread_mutex_unlock(&clip_lock);
        if (text.length <= room) [text getBytes:out length:room];
        return (uint32_t)MIN(text.length, UINT32_MAX);
    }
}

NSData *bd_file_paths(NSPasteboard *of) {
    NSMutableData *all = [NSMutableData new];
    for (NSURL *u in [of readObjectsForClasses:@[ NSURL.class ] options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}]) {
        const char *path = u.path.fileSystemRepresentation;
        if (path) [all appendBytes:path length:strlen(path) + 1];
    }
    return all;
}

#define STANDS_IN @"app.blooddesk.stands-in" // marks what is no file of anyone here

// Only the kinds of what is there. macOS says nothing to anyone about that.
uint32_t bd_clipboard_has_files(void) {
    @autoreleasepool {
        pthread_mutex_lock(&clip_lock);
        NSArray *types = NSPasteboard.generalPasteboard.types;
        pthread_mutex_unlock(&clip_lock);
        // The window of this program and the one that shares this computer in the background are not the same. Without the mark,
        // two computers that visit each other would copy the same files back and forth forever.
        return [types containsObject:NSPasteboardTypeFileURL] && ![types containsObject:STANDS_IN];
    }
}

uint32_t bd_clipboard_files(uint8_t *out, size_t room) {
    @autoreleasepool {
        pthread_mutex_lock(&clip_lock);
        NSData *paths = bd_file_paths(NSPasteboard.generalPasteboard);
        pthread_mutex_unlock(&clip_lock);
        if (paths.length <= room) [paths getBytes:out length:room];
        return (uint32_t)MIN(paths.length, UINT32_MAX);
    }
}

// ---------------------------------------------------------------- files that were copied on the other computer

// A file that stands in for them, and whoever hears of new files.
typedef struct {
    uint32_t side, whose, which;
    char path[PATH_MAX];
    FSEventStreamRef hears;
} Stand;

#define LINGER 3.0    // what was pasted just before something else was copied
#define STANDS_MAX 16 // that many of them at once. Whoever copies that often does it to do harm

// All guarded by clip_lock: the one that is on the clipboard, which one that is, and how many there are with those before it.
static Stand *stand;
static NSInteger stand_is;
static int stands;
static dispatch_queue_t landing_turn; // where it is heard

// Nobody can paste it from now on. What was pasted a moment ago is still heard of.
static void drop_stand_in(void) {
    Stand *old = stand;
    stand = NULL;
    if (!old) return;
    unlink(old->path);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(LINGER * NSEC_PER_SEC)), landing_turn, ^{
        FSEventStreamStop(old->hears);
        FSEventStreamInvalidate(old->hears);
        FSEventStreamRelease(old->hears);
        free(old);
        pthread_mutex_lock(&clip_lock);
        stands--;
        pthread_mutex_unlock(&clip_lock);
    });
}

// Nobody is to see the empty file where it was pasted, before the real ones are there. A dot in front hides it on every disk, but
// not where Finder shows hidden files. It never shows a name that starts with "._", which some network disks refuse.
static const char *unseen(void) {
    CFPreferencesAppSynchronize(CFSTR("com.apple.finder"));
    return CFPreferencesGetAppBooleanValue(CFSTR("AppleShowAllFiles"), CFSTR("com.apple.finder"), NULL) ? "._" : ".";
}

// The mark that hides it is needed for the name, too: on memory sticks, Finder refuses to paste one with "._" that has no mark.
static int make_unseen(const char *path, int how) {
    int f = open(path, O_CREAT | O_WRONLY | O_CLOEXEC | how, 0600);
    const uint8_t hidden[32] = {[8] = 0x40}; // kIsInvisible of FinderInfo
    if (f >= 0) fsetxattr(f, XATTR_FINDERINFO_NAME, hidden, sizeof hidden, 0, 0);
    return f;
}

// Whether someone else who uses this computer put it there, as whoever knows the name could have the files come to them. Finder
// can also do it as the administrator. Other computers have their own idea of who is who.
static BOOL is_of_others(const char *path, const struct stat *about) {
    struct statfs on;
    return about->st_uid && about->st_uid != getuid() && !statfs(path, &on) && on.f_flags & MNT_LOCAL;
}

// macOS names every file on this computer that changes, whoever does that. Only the name of ours means something here, which
// no other file has.
static void on_changes(ConstFSEventStreamRef stream, void *its, size_t n, void *paths, const FSEventStreamEventFlags *what, const FSEventStreamEventId *ids) {
    (void)stream, (void)ids;
    char *const *all = paths;
    const Stand *s = its;
    const char *name = strrchr(s->path, '/');
    BOOL landed = NO;
    if (!name) return;
    for (size_t i = 0; i < n; i++) {
        const char *last = strrchr(all[i], '/');
        if (!last || strcmp(last, name) || !strcmp(all[i], s->path) || !(what[i] & (kFSEventStreamEventFlagItemCreated | kFSEventStreamEventFlagItemRenamed))) continue;
        struct stat about;
        if (lstat(all[i], &about)) continue; // it is told several times, also that it has gone
        if (is_of_others(all[i], &about)) continue;
        size_t len = (size_t)(last - all[i]);
        // First this, as macOS may ask the owner whether that file can be removed.
        bd_push(&bd_queues[s->side], (BdEvent){.kind = BD_PARCEL, .a = s->whose, .b = BD_PARCEL_LANDED, .c = s->which}, len ? all[i] : "/", len ? len : 1);
        unlink(all[i]);
        landed = YES;
    }
    pthread_mutex_lock(&clip_lock);
    // Something else was copied. Nobody pastes this one any more.
    if (s == stand && NSPasteboard.generalPasteboard.changeCount != stand_is) drop_stand_in();
    // Finder can also move it there. It can be pasted again all the same.
    int f = landed && s == stand ? make_unseen(s->path, 0) : -1;
    if (f >= 0) close(f);
    pthread_mutex_unlock(&clip_lock);
}

// One that hears of new files, and is not on any clipboard yet. With the lock held.
static Stand *new_stand_in(uint32_t side, uint32_t whose, uint32_t which) {
    Stand *s = stands < STANDS_MAX ? calloc(1, sizeof *s) : NULL;
    if (!s) return NULL;
    s->side = side, s->whose = whose, s->which = which;
    NSString *folder = [NSTemporaryDirectory() stringByAppendingPathComponent:@"BloodDesk"];
    [NSFileManager.defaultManager createDirectoryAtPath:folder withIntermediateDirectories:YES attributes:nil error:NULL];
    // As macOS names it when it changes.
    char real[PATH_MAX];
    int f = realpath(folder.fileSystemRepresentation, real) && snprintf(s->path, sizeof s->path, "%s/%sBloodDesk %08x", real, unseen(), arc4random()) < (int)sizeof s->path ? make_unseen(s->path, O_EXCL) : -1;
    if (f >= 0) {
        close(f);
        FSEventStreamContext about = {.info = s};
        s->hears = FSEventStreamCreate(NULL, on_changes, &about, (__bridge CFArrayRef)@[ @"/" ], kFSEventStreamEventIdSinceNow, 0.1, kFSEventStreamCreateFlagFileEvents | kFSEventStreamCreateFlagNoDefer);
        if (s->hears) {
            FSEventStreamSetDispatchQueue(s->hears, landing_turn);
            if (FSEventStreamStart(s->hears)) return s;
            FSEventStreamInvalidate(s->hears);
            FSEventStreamRelease(s->hears);
        }
        unlink(s->path);
    }
    free(s);
    return NULL;
}

uint64_t bd_clipboard_offer(uint32_t side, uint32_t whose, uint32_t which) {
    if (side != BD_FETCH && !bd_is_shared()) return 0;
    @autoreleasepool {
        static dispatch_once_t once;
        dispatch_once(&once, ^{ landing_turn = dispatch_queue_create("app.blooddesk.landings", DISPATCH_QUEUE_SERIAL); });
        pthread_mutex_lock(&clip_lock);
        BOOL was = stand && NSPasteboard.generalPasteboard.changeCount == stand_is;
        drop_stand_in();
        uint64_t now = 0;
        if ((stand = new_stand_in(side, whose, which))) {
            stands++;
            NSPasteboardItem *item = [NSPasteboardItem new];
            [item setString:[NSURL fileURLWithPath:@(stand->path)].absoluteString forType:NSPasteboardTypeFileURL];
            [item setString:@"" forType:STANDS_IN];
            [item setString:@"" forType:@"org.nspasteboard.TransientType"]; // for programs that keep what was copied
            NSPasteboard *p = NSPasteboard.generalPasteboard;
            [p prepareForNewContentsWithOptions:NSPasteboardContentsCurrentHostOnly];
            BOOL ok = [p writeObjects:@[ item ]];
            stand_is = p.changeCount;
            if (ok) now = (uint64_t)(seen[BD_HOST] = stand_is);
            else drop_stand_in();
        } else if (was) [NSPasteboard.generalPasteboard clearContents]; // what is there is not what was copied last
        pthread_mutex_unlock(&clip_lock);
        return now;
    }
}

void bd_clipboard_withdraw(void) {
    @autoreleasepool {
        pthread_mutex_lock(&clip_lock);
        NSPasteboard *p = NSPasteboard.generalPasteboard;
        if (stand && p.changeCount == stand_is) [p clearContents];
        drop_stand_in();
        pthread_mutex_unlock(&clip_lock);
    }
}

uint32_t bd_files_in_front(void) {
    if (!bd_be_app()) return 0; // only an app hears which one is in front
    @autoreleasepool {
        return [NSWorkspace.sharedWorkspace.frontmostApplication.bundleIdentifier isEqualToString:@"com.apple.finder"];
    }
}

uint64_t bd_clipboard_revision(void) { return (uint64_t)NSPasteboard.generalPasteboard.changeCount; }

// An invite may have taken a few seconds. Leave anything copied in the meantime alone.
uint32_t bd_clipboard_private(uint64_t revision, const uint8_t *text, size_t len) {
    @autoreleasepool {
        if (!len || len > 512) return 0;
        NSString *s = [[NSString alloc] initWithBytes:text length:len encoding:NSUTF8StringEncoding];
        NSPasteboardItem *item = [[NSPasteboardItem alloc] init];
        if (!s || ![item setString:s forType:NSPasteboardTypeString] ||
            ![item setData:NSData.data forType:@"org.nspasteboard.ConcealedType"] ||
            ![item setData:NSData.data forType:@"org.nspasteboard.TransientType"]) return 0;
        NSPasteboard *p = NSPasteboard.generalPasteboard;
        pthread_mutex_lock(&clip_lock);
        BOOL copied = NO;
        if ((uint64_t)p.changeCount == revision) {
            [p prepareForNewContentsWithOptions:NSPasteboardContentsCurrentHostOnly];
            copied = [p writeObjects:@[item]];
        }
        pthread_mutex_unlock(&clip_lock);
        return copied ? 1 : 0;
    }
}

static NSMutableDictionary *secret(const uint8_t *name, size_t len) {
    NSString *whom = [[NSString alloc] initWithBytes:name length:len encoding:NSUTF8StringEncoding];
    if (!whom.length) return nil;
    return [@{(id)kSecClass : (id)kSecClassGenericPassword, (id)kSecAttrService : @"BloodDesk", (id)kSecAttrAccount : whom} mutableCopy];
}

int32_t bd_secret_forget(const uint8_t *name, size_t name_len) {
    @autoreleasepool {
        NSDictionary *which = secret(name, name_len);
        return which && SecItemDelete((__bridge CFDictionaryRef)which) == errSecSuccess;
    }
}

int32_t bd_secret_keep(const uint8_t *name, size_t name_len, const uint8_t *bytes, size_t len) {
    @autoreleasepool {
        NSMutableDictionary *new = secret(name, name_len);
        if (!new) return 0;
        // A new one belongs to this build. Changing one that another build made would have macOS ask.
        bd_secret_forget(name, name_len);
        new[(id)kSecValueData] = [NSData dataWithBytes:bytes length:len];
        return SecItemAdd((__bridge CFDictionaryRef)new, NULL) == errSecSuccess;
    }
}

int32_t bd_secret_find(const uint8_t *name, size_t name_len, uint8_t *out, size_t out_len) {
    @autoreleasepool {
        NSMutableDictionary *which = secret(name, name_len);
        CFTypeRef found = NULL;
        if (!which) return 0;
        which[(id)kSecReturnData] = @YES;
        if (SecItemCopyMatching((__bridge CFDictionaryRef)which, &found) != errSecSuccess) return 0;
        NSData *data = CFBridgingRelease(found);
        if (data.length != out_len) return 0;
        [data getBytes:out length:out_len];
        return 1;
    }
}
