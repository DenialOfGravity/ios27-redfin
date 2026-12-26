/*
 * sweet_mescal_shim.m — Minimal iOS 27.3 App Store / Mescal / Keychain shim (USR-13).
 *
 * Adapted from ios-redfin phone/store/sapd/libmescal.m and HakiOS inject_mescal.m (APSL-2.0).
 * Pure ObjC runtime lookup + type-encoding checks; zero hardcoded offsets.
 *
 * Toggle flags under /var/local/scratch/sapd/:
 *   no_mescal       — disable sapd Mescal signing proxy
 *   no_kc_downgrade — disable akpu/SecAccessControl -> cku downgrade
 *   no_ua_fix       — disable iTunes/12.6.5 UA consistency for MZAuth/buy
 *   no_sf_fix       — disable ,32 -> ,29 storefront normalization
 *   no_pat_fix      — disable Private Access Token 30s timeout bypass
 *   no_cansave      — disable AAAccountNotificationPlugin canSaveAccount -> YES
 *   no_auto_promote — disable automatic idms <-> AppleAccount promote & sign-out cleanup
 *   auth_ua         — override User-Agent string
 */
#import <Foundation/Foundation.h>
#import <Security/Security.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <os/lock.h>
#include <os/log.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

#define SAPD_DEFAULT_URL "http://127.0.0.1:8099/sign"
#define DEFAULT_STORE_UA @"Configurator/2.21 (Macintosh; OS X 27.0.1; 26A434) AppleWebKit/0625.2.5.11.6"
#define DEFAULT_GUID     @"021122334455"

static os_unfair_lock g_hook_lock = OS_UNFAIR_LOCK_INIT;
static const char *g_prog = "?";
static bool g_enabled = false;

static uint32_t
fnv1a32(NSData *d)
{
    if (![d isKindOfClass:[NSData class]]) return 0;
    const uint8_t *p = (const uint8_t *)d.bytes;
    NSUInteger n = d.length;
    uint32_t h = 2166136261u;
    for (NSUInteger i = 0; i < n; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

static void
shim_logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static void
shim_logf(const char *fmt, ...)
{
    if (access("/var/local/scratch/sapd/debug_log", F_OK) != 0) return;
    FILE *f = fopen("/var/local/scratch/sapd/shim.log", "a");
    if (!f) return;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    fprintf(f, "[%ld.%03ld %s:%d] ", (long)ts.tv_sec, (long)(ts.tv_nsec / 1000000), g_prog, (int)getpid());
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static bool flag_on(const char *path) { return access(path, F_OK) == 0; }
static bool mescal_enabled(void) {
    if (flag_on("/var/local/scratch/sapd/no_mescal")) return false;
    if (strcmp(g_prog, "accountsd") == 0 && flag_on("/var/local/scratch/sapd/no_mescal_accountsd")) return false;
    return true;
}
static bool kc_downgrade_enabled(void) { return !flag_on("/var/local/scratch/sapd/no_kc_downgrade"); }
static bool ua_fix_enabled(void) { return !flag_on("/var/local/scratch/sapd/no_ua_fix"); }
static bool sf_fix_enabled(void) { return !flag_on("/var/local/scratch/sapd/no_sf_fix"); }
static bool amd_fix_enabled(void) { return flag_on("/var/local/scratch/sapd/force_amd_slot2"); }
static bool cansave_enabled(void) { return !flag_on("/var/local/scratch/sapd/no_cansave"); }
static bool pat_fix_enabled(void) { return !flag_on("/var/local/scratch/sapd/no_pat_fix"); }
static bool auto_promote_enabled(void) { return !flag_on("/var/local/scratch/sapd/no_auto_promote"); }

/* --- sapd HTTP client --- */
static NSURL *
sapd_url(void)
{
    static NSURL *url;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        const char *env = getenv("SWEET_SAPD_URL");
        NSString *s = (env != NULL && env[0] != '\0')
            ? [NSString stringWithUTF8String:env]
            : @SAPD_DEFAULT_URL;
        url = [NSURL URLWithString:s];
    });
    return url;
}

static NSURLSession *
sapd_session(void)
{
    static NSURLSession *session;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        NSURLSessionConfiguration *cfg = [NSURLSessionConfiguration ephemeralSessionConfiguration];
        cfg.connectionProxyDictionary = @{};
        cfg.URLCache = nil;
        cfg.HTTPCookieStorage = nil;
        cfg.HTTPMaximumConnectionsPerHost = 16;
        cfg.timeoutIntervalForRequest = 25.0;
        cfg.timeoutIntervalForResource = 25.0;
        session = [NSURLSession sessionWithConfiguration:cfg];
    });
    return session;
}

static void
sapd_sign_async(NSData *data, NSTimeInterval timeout, void (^completion)(NSData *sig, NSError *err))
{
    if (![data isKindOfClass:[NSData class]]) {
        completion(nil, [NSError errorWithDomain:@"SweetMescalErrorDomain" code:-2
                                        userInfo:@{NSLocalizedDescriptionKey: @"invalid data"}]);
        return;
    }
    NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:sapd_url()];
    req.HTTPMethod = @"POST";
    req.timeoutInterval = timeout;
    req.HTTPBody = [data copy];
    [req setValue:@"application/octet-stream" forHTTPHeaderField:@"Content-Type"];

    [[sapd_session() dataTaskWithRequest:req
                       completionHandler:^(NSData *body, NSURLResponse *resp, NSError *error) {
        long status = [resp isKindOfClass:[NSHTTPURLResponse class]]
            ? (long)((NSHTTPURLResponse *)resp).statusCode
            : 0;
        if (status == 200 && body.length > 0) {
            completion([body copy], nil);
        } else {
            NSError *outErr = error ?: [NSError errorWithDomain:@"SweetMescalErrorDomain"
                                                           code:(status > 0 ? status : -1)
                                                       userInfo:@{NSLocalizedDescriptionKey: @"sapd unavailable"}];
            completion(nil, outErr);
        }
    }] resume];
}

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool done;
    int refs;
} sapd_wait_t;

static void
sapd_wait_release(sapd_wait_t *w)
{
    bool destroy = false;
    pthread_mutex_lock(&w->mu);
    if (--w->refs == 0) destroy = true;
    pthread_mutex_unlock(&w->mu);
    if (destroy) {
        pthread_cond_destroy(&w->cv);
        pthread_mutex_destroy(&w->mu);
        free(w);
    }
}

static NSData *
sapd_sign_sync(NSData *data, NSError *__autoreleasing *errOut)
{
    __block NSData *result = nil;
    __block NSError *resultErr = nil;

    sapd_wait_t *w = (sapd_wait_t *)calloc(1, sizeof(*w));
    if (w == NULL) return nil;
    pthread_mutex_init(&w->mu, NULL);
    pthread_cond_init(&w->cv, NULL);
    w->refs = 2;

    sapd_sign_async(data, 20.0, ^(NSData *sig, NSError *err) {
        pthread_mutex_lock(&w->mu);
        result = sig;
        resultErr = err;
        w->done = true;
        pthread_cond_signal(&w->cv);
        pthread_mutex_unlock(&w->mu);
        sapd_wait_release(w);
    });

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 22;

    pthread_mutex_lock(&w->mu);
    while (!w->done) {
        if (pthread_cond_timedwait(&w->cv, &w->mu, &ts) != 0) break;
    }
    NSData *sig = result;
    NSError *err = resultErr;
    pthread_mutex_unlock(&w->mu);
    sapd_wait_release(w);

    if (sig == nil && errOut != NULL) {
        *errOut = err ?: [NSError errorWithDomain:@"SweetMescalErrorDomain" code:-3
                                         userInfo:@{NSLocalizedDescriptionKey: @"sapd timeout"}];
    }
    return sig;
}

static id
make_ams_promise(NSData *sig)
{
    Class cls = objc_getClass("AMSPromise");
    if (cls == Nil || sig.length == 0) return nil;
    return ((id (*)(id, SEL, id))objc_msgSend)((id)cls, sel_registerName("promiseWithResult:"), sig);
}

/* --- Mescal hooks --- */
static bool g_h_ams_sig_promise = false;
static bool g_h_ams_sig_sync = false;
static bool g_h_ams_sess_async = false;
static bool g_h_ams_sess_sync = false;
static bool g_h_ams_fp_sign = false;
static bool g_h_ssv_sig = false;
static bool g_h_ssv_async = false;

static id (*orig_ams_sig_promise)(id, SEL, id, NSInteger, id);
static id (*orig_ams_sig_sync)(id, SEL, id, NSInteger, id, NSError *__autoreleasing *);
static id (*orig_ams_sess_async)(id, SEL, id, id);
static id (*orig_ams_sess_sync)(id, SEL, id, id, NSError *__autoreleasing *);
static id (*orig_ams_fp_sign)(id, SEL, id, NSError *__autoreleasing *);
static id (*orig_ssv_sig)(id, SEL, id, NSError *__autoreleasing *);
static void (*orig_ssv_async)(id, SEL, id, void (^)(NSData *, NSError *));

static id
hook_ams_sig_promise(id self, SEL _cmd, id data, NSInteger type, id bag)
{
    if (mescal_enabled() && [data isKindOfClass:[NSData class]]) {
        NSError *err = nil;
        NSData *sig = sapd_sign_sync((NSData *)data, &err);
        id p = make_ams_promise(sig);
        if (p != nil) {
            os_log(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: +AMSMescal signaturePromise(type=%ld) %lu B -> sapd %lu B",
                   g_prog, (long)type, (unsigned long)((NSData *)data).length, (unsigned long)sig.length);
            shim_logf("+AMSMescal signaturePromise(type=%ld) %lu B -> sapd %lu B",
                      (long)type, (unsigned long)((NSData *)data).length, (unsigned long)sig.length);
            return p;
        }
        os_log_error(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: +AMSMescal signaturePromise failed (%{public}@), fallback",
                     g_prog, err);
    }
    return orig_ams_sig_promise(self, _cmd, data, type, bag);
}

static id
hook_ams_sig_sync(id self, SEL _cmd, id data, NSInteger type, id bag, NSError *__autoreleasing *error)
{
    if (mescal_enabled() && [data isKindOfClass:[NSData class]]) {
        NSError *err = nil;
        NSData *sig = sapd_sign_sync((NSData *)data, &err);
        if (sig.length > 0) {
            os_log(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: +AMSMescal signatureFromData(type=%ld) %lu B -> sapd %lu B",
                   g_prog, (long)type, (unsigned long)((NSData *)data).length, (unsigned long)sig.length);
            if (error) *error = nil;
            return sig;
        }
        os_log_error(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: +AMSMescal signatureFromData failed (%{public}@), fallback",
                     g_prog, err);
    }
    return orig_ams_sig_sync(self, _cmd, data, type, bag, error);
}

static id
hook_ams_sess_async(id self, SEL _cmd, id data, id bag)
{
    if (mescal_enabled() && [data isKindOfClass:[NSData class]]) {
        NSError *err = nil;
        NSData *sig = sapd_sign_sync((NSData *)data, &err);
        id p = make_ams_promise(sig);
        if (p != nil) {
            os_log(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: -AMSMescalSession signData:bag: %lu B -> sapd %lu B",
                   g_prog, (unsigned long)((NSData *)data).length, (unsigned long)sig.length);
            shim_logf("-AMSMescalSession signData:bag: %lu B hash=0x%08x -> sapd %lu B",
                      (unsigned long)((NSData *)data).length, fnv1a32((NSData *)data), (unsigned long)sig.length);
            return p;
        }
        os_log_error(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: -AMSMescalSession signData:bag: failed (%{public}@), fallback",
                     g_prog, err);
    }
    return orig_ams_sess_async(self, _cmd, data, bag);
}

static id
hook_ams_sess_sync(id self, SEL _cmd, id data, id bag, NSError *__autoreleasing *error)
{
    if (mescal_enabled() && [data isKindOfClass:[NSData class]]) {
        NSError *err = nil;
        NSData *sig = sapd_sign_sync((NSData *)data, &err);
        if (sig.length > 0) {
            os_log(OS_LOG_DEFAULT, "sweet-mescal[%s]: -AMSMescalSession signData:bag:error: %lu B -> sapd %lu B",
                   g_prog, (unsigned long)((NSData *)data).length, (unsigned long)sig.length);
            if (error) *error = nil;
            return sig;
        }
    }
    return orig_ams_sess_sync(self, _cmd, data, bag, error);
}

static id
hook_ams_fp_sign(id self, SEL _cmd, id data, NSError *__autoreleasing *error)
{
    if (mescal_enabled() && [data isKindOfClass:[NSData class]]) {
        NSError *err = nil;
        NSData *sig = sapd_sign_sync((NSData *)data, &err);
        if (sig.length > 0) {
            os_log(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: -AMSMescalFairPlay signData: %lu B -> sapd %lu B",
                   g_prog, (unsigned long)((NSData *)data).length, (unsigned long)sig.length);
            shim_logf("-AMSMescalFairPlay signData: %lu B -> sapd %lu B",
                      (unsigned long)((NSData *)data).length, (unsigned long)sig.length);
            if (error) *error = nil;
            return sig;
        }
    }
    NSError *origErr = nil;
    id origRes = orig_ams_fp_sign(self, _cmd, data, &origErr);
    os_log(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: -AMSMescalFairPlay NATIVE signData %lu B -> %lu B err=%{public}@",
           g_prog,
           (unsigned long)([data isKindOfClass:[NSData class]] ? ((NSData *)data).length : 0),
           (unsigned long)([origRes isKindOfClass:[NSData class]] ? ((NSData *)origRes).length : 0),
           origErr ?: @"nil");
    if (error) *error = origErr;
    return origRes;
}

static id
hook_ssv_sig(id self, SEL _cmd, id data, NSError *__autoreleasing *error)
{
    if (mescal_enabled() && [data isKindOfClass:[NSData class]]) {
        NSError *err = nil;
        NSData *sig = sapd_sign_sync((NSData *)data, &err);
        if (sig.length > 0) {
            os_log(OS_LOG_DEFAULT, "sweet-mescal[%s]: -SSVFairPlaySAPSession sig %lu B -> sapd %lu B",
                   g_prog, (unsigned long)((NSData *)data).length, (unsigned long)sig.length);
            if (error) *error = nil;
            return sig;
        }
    }
    return orig_ssv_sig(self, _cmd, data, error);
}

static void
hook_ssv_async(id self, SEL _cmd, id data, void (^completionBlock)(NSData *, NSError *))
{
    if (mescal_enabled() && [data isKindOfClass:[NSData class]]) {
        NSUInteger inLen = ((NSData *)data).length;
        sapd_sign_async((NSData *)data, 20.0, ^(NSData *sig, NSError *err) {
            if (sig.length > 0) {
                os_log(OS_LOG_DEFAULT, "sweet-mescal[%s]: -SSVFairPlaySAPSession async %lu B -> sapd %lu B",
                       g_prog, (unsigned long)inLen, (unsigned long)sig.length);
                if (completionBlock) completionBlock(sig, nil);
            } else {
                os_log_error(OS_LOG_DEFAULT, "sweet-mescal[%s]: -SSVFairPlaySAPSession async failed (%{public}@), fallback",
                             g_prog, err);
                orig_ssv_async(self, _cmd, data, completionBlock);
            }
        });
        return;
    }
    orig_ssv_async(self, _cmd, data, completionBlock);
}

/* --- Keychain akpu / SecAccessControl -> cku downgrade --- */
static bool g_h_acd_add = false;
static bool g_h_acd_upd = false;
static bool g_h_acdm_add = false;
static bool g_h_acdm_set = false;

static void (*orig_acd_add)(id, SEL, id, id, id, id, id, NSError *__autoreleasing *);
static void (*orig_acd_upd)(id, SEL, id, id, id, id, id, NSError *__autoreleasing *);
static void (*orig_acdm_add)(id, SEL, id, id, id, id, id, BOOL, BOOL, NSError *__autoreleasing *);
static void (*orig_acdm_set)(id, SEL, id, id, id, id, id, BOOL, BOOL, id, NSError *__autoreleasing *);

static CFDictionaryRef
downgrade_kc_attrs(CFDictionaryRef attrs)
{
    if (!attrs) return NULL;
    bool hasAcl = CFDictionaryGetValue(attrs, kSecAttrAccessControl) != NULL;
    CFTypeRef acc = CFDictionaryGetValue(attrs, kSecAttrAccessible);
    bool isAkpu = (acc != NULL && CFGetTypeID(acc) == CFStringGetTypeID() &&
                   CFEqual(acc, kSecAttrAccessibleWhenPasscodeSetThisDeviceOnly));
    if (!hasAcl && !isAkpu) return NULL;
    CFMutableDictionaryRef copy = CFDictionaryCreateMutableCopy(kCFAllocatorDefault, 0, attrs);
    if (!copy) return NULL;
    if (hasAcl) CFDictionaryRemoveValue(copy, kSecAttrAccessControl);
    CFDictionarySetValue(copy, kSecAttrAccessible, kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly);
    return copy;
}

static id
downgrade_dict(id d)
{
    if (!kc_downgrade_enabled() || ![d isKindOfClass:[NSDictionary class]]) return d;
    CFDictionaryRef fixed = downgrade_kc_attrs((__bridge CFDictionaryRef)d);
    return fixed ? CFBridgingRelease(fixed) : d;
}

static id
downgrade_acc(id a)
{
    if (!kc_downgrade_enabled() || ![a isKindOfClass:[NSString class]]) return a;
    if (CFEqual((__bridge CFTypeRef)a, kSecAttrAccessibleWhenPasscodeSetThisDeviceOnly)) {
        return (__bridge id)kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly;
    }
    return a;
}

static void
hook_acd_add(id self, SEL _cmd, id svc, id user, id grp, id pwd, id opts, NSError *__autoreleasing *err)
{
    orig_acd_add(self, _cmd, svc, user, grp, pwd, downgrade_dict(opts), err);
}

static void
hook_acd_upd(id self, SEL _cmd, id svc, id user, id grp, id vals, id opts, NSError *__autoreleasing *err)
{
    orig_acd_upd(self, _cmd, svc, user, grp, downgrade_dict(vals), downgrade_dict(opts), err);
}

static void
hook_acdm_add(id self, SEL _cmd, id item, id svc, id user, id grp, id acc, BOOL sync, BOOL touchID, NSError *__autoreleasing *err)
{
    BOOL tid = kc_downgrade_enabled() ? NO : touchID;
    orig_acdm_add(self, _cmd, item, svc, user, grp, downgrade_acc(acc), sync, tid, err);
}

static void
hook_acdm_set(id self, SEL _cmd, id item, id svc, id user, id grp, id acc, BOOL sync, BOOL touchID, id opts, NSError *__autoreleasing *err)
{
    BOOL tid = kc_downgrade_enabled() ? NO : touchID;
    orig_acdm_set(self, _cmd, item, svc, user, grp, downgrade_acc(acc), sync, tid, downgrade_dict(opts), err);
}

/* --- UA consistency & storefront normalization & safe response diagnostics --- */
static bool g_h_ams_dt_sp = false;
static bool g_h_ams_dt_ch = false;
static bool g_h_ams_dt = false;
static bool g_h_ams_prep = false;
static bool g_h_ams_task_from = false;
static bool g_h_ams_create_dt = false;
static bool g_h_ac_set_sf_mt = false;
static bool g_h_ac_set_sf = false;
static bool g_h_http_val_hdr = false;
static bool g_h_http_all_hdrs = false;
static bool g_h_proto_decode = false;
static bool g_h_proto_decode_async = false;
static bool g_h_did_recv_resp = false;
static bool g_h_hw_platform = false;
static bool g_h_device_guid = false;
static bool g_h_anisette_acct_id = false;
static bool g_h_revpush_get = false;
static bool g_h_revpush_set = false;
static bool g_h_pat_get = false;
static bool g_h_pat_ids = false;
static bool g_h_pat_chals = false;

static id (*orig_ams_dt_sp)(id, SEL, id, unsigned long long, id);
static id (*orig_ams_dt_ch)(id, SEL, id, id);
static id (*orig_ams_dt)(id, SEL, id);
static id (*orig_ams_prep)(id, SEL, id, id);
static id (*orig_ams_task_from)(id, SEL, id, id, id);
static void (*orig_ams_create_dt)(id, SEL, id, unsigned long long, id, id, id);
static void (*orig_ac_set_sf_mt)(id, SEL, id, id);
static void (*orig_ac_set_sf)(id, SEL, id);
static id (*orig_http_val_hdr)(id, SEL, id);
static id (*orig_http_all_hdrs)(id, SEL);
static id (*orig_proto_decode)(id, SEL, id, id, NSError *__autoreleasing *);
static void (*orig_proto_decode_async)(id, SEL, id, id, void (^)(id, NSError *));
static void (*orig_did_recv_resp)(id, SEL, id, id, id, id);
static id (*orig_hw_platform)(id, SEL);
static id (*orig_device_guid)(id, SEL);
static unsigned long long (*orig_anisette_acct_id)(id, SEL, long long, id);
static long long (*orig_revpush_get)(id, SEL);
static void (*orig_revpush_set)(id, SEL, long long);
static id (*orig_pat_get)(id, SEL, id);
static id (*orig_pat_ids)(id, SEL);
static id (*orig_pat_chals)(id, SEL);

static NSString *read_text_file(const char *path);

static id
hook_hw_platform(id self, SEL _cmd)
{
    id v = orig_hw_platform(self, _cmd);
    if (v != nil) return v;
    return @"t8030";
}

static id
hook_device_guid(id self, SEL _cmd)
{
    if (!flag_on("/var/local/scratch/sapd/no_guid_override") &&
        (strcmp(g_prog, "accountsd") == 0 || strcmp(g_prog, "appstored") == 0 ||
         strcmp(g_prog, "amsaccountsd") == 0 || strcmp(g_prog, "itunesstored") == 0)) {
        NSString *ov = read_text_file("/var/local/scratch/sapd/guid_override") ?: DEFAULT_GUID;
        if (ov.length > 0) {
            return ov;
        }
    }
    return orig_device_guid(self, _cmd);
}

static long long
hook_revpush_get(id self, SEL _cmd)
{
    if (!flag_on("/var/local/scratch/sapd/no_revpush_fix") &&
        (strcmp(g_prog, "appstored") == 0 || strcmp(g_prog, "itunesstored") == 0)) {
        return 2; /* 24C69: reversePushType 1 or 2 forces reverse-push OFF */
    }
    return orig_revpush_get(self, _cmd);
}

static void
hook_revpush_set(id self, SEL _cmd, long long val)
{
    if (!flag_on("/var/local/scratch/sapd/no_revpush_fix") &&
        (strcmp(g_prog, "appstored") == 0 || strcmp(g_prog, "itunesstored") == 0)) {
        orig_revpush_set(self, _cmd, 2);
        return;
    }
    orig_revpush_set(self, _cmd, val);
}

/*
 * Pixel 5 has no SEP BAA attestation, so AMSMediaTokenService's Private Access Token (PAT)
 * fetch hangs for ~30s ("Promise Timed Out") on every App Store search/page load before falling
 * back to sf-api-token-service/apiToken (~150ms). Returning nil challenges and an immediate
 * error promise skips the 30s stall and lets the regular [appstore] keychain token cache work.
 */
static id
hook_pat_get(id self, SEL _cmd, id challenge)
{
    if (pat_fix_enabled()) {
        Class cls = objc_getClass("AMSPromise");
        if (cls != Nil) {
            NSError *e = [NSError errorWithDomain:@"AMSErrorDomain" code:12
                                         userInfo:@{NSLocalizedDescriptionKey: @"PAT unavailable"}];
            id p = ((id (*)(id, SEL, id))objc_msgSend)((id)cls, sel_registerName("promiseWithError:"), e);
            if (p != nil) return p;
        }
    }
    return orig_pat_get(self, _cmd, challenge);
}

static id
hook_pat_ids(id self, SEL _cmd)
{
    if (pat_fix_enabled()) return nil;
    return orig_pat_ids(self, _cmd);
}

static id
hook_pat_chals(id self, SEL _cmd)
{
    if (pat_fix_enabled()) return nil;
    return orig_pat_chals(self, _cmd);
}

static unsigned long long
hook_anisette_acct_id(id self, SEL _cmd, long long type, id account)
{
    if (amd_fix_enabled() && type == 2) {
        os_log(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: AMSAnisette _accountIDForType:2 -> -2 (adid slot)", g_prog);
        return 0xfffffffffffffffeULL;
    }
    return orig_anisette_acct_id(self, _cmd, type, account);
}

static NSString *
read_text_file(const char *path)
{
    NSString *s = [NSString stringWithContentsOfFile:[NSString stringWithUTF8String:path]
                                            encoding:NSUTF8StringEncoding error:nil];
    if (!s) return nil;
    NSString *t = [s stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    return t.length > 0 ? t : nil;
}

static NSData *
gunzip_if_needed(NSData *src)
{
    if (![src isKindOfClass:[NSData class]] || src.length < 2) return src;
    const uint8_t *b = (const uint8_t *)src.bytes;
    if (b[0] != 0x1f || b[1] != 0x8b) return src;
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    zs.next_in = (Bytef *)b;
    zs.avail_in = (uInt)src.length;
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) return src;
    NSMutableData *out = [NSMutableData dataWithLength:src.length * 4 + 4096];
    int rc = Z_OK;
    while (rc != Z_STREAM_END) {
        if (zs.total_out >= out.length) {
            if (out.length >= 2 * 1024 * 1024) { inflateEnd(&zs); return src; }
            [out setLength:out.length * 2];
        }
        zs.next_out = (Bytef *)out.mutableBytes + zs.total_out;
        zs.avail_out = (uInt)(out.length - zs.total_out);
        rc = inflate(&zs, Z_NO_FLUSH);
        if (rc == Z_STREAM_END) break;
        if (rc != Z_OK) { inflateEnd(&zs); return src; }
    }
    NSUInteger n = (NSUInteger)zs.total_out;
    inflateEnd(&zs);
    [out setLength:n];
    return out;
}

static NSString *
clean_ext_vrs_id(id val)
{
    if (!val || val == [NSNull null]) return nil;
    NSString *s = [[val description] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    if (s.length == 0 || [s isEqualToString:@"0"]) return nil;
    return s;
}

static id
maybe_rewrite_store_req(id req)
{
    if (![req isKindOfClass:[NSURLRequest class]]) return req;
    NSURLRequest *r = (NSURLRequest *)req;
    NSString *host = r.URL.host;
    NSString *path = r.URL.path;
    if (!host) return req;

    bool isAuth = ([host isEqualToString:@"auth.itunes.apple.com"] && [path hasPrefix:@"/auth/v1/native"]);
    bool isBuy = ([host isEqualToString:@"buy.itunes.apple.com"] ||
                  [host hasSuffix:@"-buy.itunes.apple.com"] ||
                  [path containsString:@"buyProduct"] ||
                  [path containsString:@"volumeStoreDownloadProduct"]);
    bool wantUA = isAuth || isBuy ||
                  [host isEqualToString:@"pd.itunes.apple.com"] ||
                  [host isEqualToString:@"entitlements.itunes.apple.com"] ||
                  [host isEqualToString:@"speedysub.itunes.apple.com"] ||
                  [host isEqualToString:@"se-edge.itunes.apple.com"] ||
                  [host isEqualToString:@"ts.itunes.apple.com"];
    if (!wantUA) return req;

    NSString *curUA = [r valueForHTTPHeaderField:@"User-Agent"] ?: @"(nil)";
    if (isAuth && amd_fix_enabled() && [r valueForHTTPHeaderField:@"X-Apple-AMD"].length == 0) {
        NSString *imd = [r valueForHTTPHeaderField:@"X-Apple-I-MD"];
        NSString *imdm = [r valueForHTTPHeaderField:@"X-Apple-I-MD-M"];
        if (imd.length > 0 && imdm.length > 0) {
            NSMutableURLRequest *m = [req isKindOfClass:[NSMutableURLRequest class]]
                ? (NSMutableURLRequest *)req
                : [r mutableCopy];
            [m setValue:imd forHTTPHeaderField:@"X-Apple-AMD"];
            [m setValue:imdm forHTTPHeaderField:@"X-Apple-AMD-M"];
            req = m;
            r = m;
            os_log(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: copied X-Apple-I-MD/M -> X-Apple-AMD/M on auth/v1/native", g_prog);
        }
    }
    if (isAuth && flag_on("/var/local/scratch/sapd/strip_imd")) {
        NSMutableURLRequest *m = [req isKindOfClass:[NSMutableURLRequest class]]
            ? (NSMutableURLRequest *)req
            : [r mutableCopy];
        [m setValue:nil forHTTPHeaderField:@"X-Apple-I-MD"];
        [m setValue:nil forHTTPHeaderField:@"X-Apple-I-MD-M"];
        req = m;
        r = m;
    }

    NSString *targetUA = ua_fix_enabled()
        ? (read_text_file("/var/local/scratch/sapd/auth_ua") ?: DEFAULT_STORE_UA)
        : nil;

    if (isBuy && [path containsString:@"MZBuy.woa/wa/buyProduct"] &&
        !flag_on("/var/local/scratch/sapd/no_vol_rewrite")) {
        NSString *ce = [r valueForHTTPHeaderField:@"Content-Encoding"] ?: @"(nil)";
        NSString *ct = [r valueForHTTPHeaderField:@"Content-Type"] ?: @"(nil)";
        NSData *rawBody = r.HTTPBody;
        NSData *plainBody = gunzip_if_needed(rawBody);
        unsigned m0 = (rawBody.length >= 1) ? ((const uint8_t *)rawBody.bytes)[0] : 0;
        unsigned m1 = (rawBody.length >= 2) ? ((const uint8_t *)rawBody.bytes)[1] : 0;
        id bp = (plainBody.length > 0)
            ? [NSPropertyListSerialization propertyListWithData:plainBody options:0 format:NULL error:nil]
            : nil;
        if (![bp isKindOfClass:[NSDictionary class]]) {
            shim_logf("buyProduct unparsed host=%s ct=%s ce=%s rawLen=%lu plainLen=%lu magic=%02x%02x hasStream=%d",
                      host.UTF8String, ct.UTF8String, ce.UTF8String,
                      (unsigned long)rawBody.length, (unsigned long)plainBody.length, m0, m1,
                      r.HTTPBodyStream != nil ? 1 : 0);
        } else {
            NSDictionary *bd = (NSDictionary *)bp;
            NSString *pp = [bd[@"pricingParameters"] description];
            NSString *adamId = [bd[@"salableAdamId"] description];
            NSString *guid = [bd[@"guid"] description] ?: DEFAULT_GUID;
            NSString *appExtVrsId = clean_ext_vrs_id(bd[@"appExtVrsId"]);
            NSString *priceStr = bd[@"price"] ? [[bd[@"price"] description] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]] : nil;
            bool isIAP = (bd[@"offerName"] != nil);
            bool isFreePrice = (!priceStr || priceStr.length == 0 ||
                                [priceStr isEqualToString:@"0"] || [priceStr isEqualToString:@"0.0"] ||
                                [priceStr isEqualToString:@"0.00"]);
            NSUInteger xTokLen = [r valueForHTTPHeaderField:@"X-Token"].length;
            NSUInteger sigLen = [r valueForHTTPHeaderField:@"X-Apple-ActionSignature"].length;
            NSUInteger xDsidLen = [r valueForHTTPHeaderField:@"X-Dsid"].length;
            NSUInteger cookieLen = [r valueForHTTPHeaderField:@"Cookie"].length;
            shim_logf("buyProduct req host=%s ce=%s pp=%s adamId=%s guidLen=%lu extVrs=%s price=%s iap=%d raw=%lu plain=%lu xTok=%lu sig=%lu xDsid=%lu ck=%lu",
                      host.UTF8String, ce.UTF8String, (pp ?: @"?").UTF8String, (adamId ?: @"?").UTF8String,
                      (unsigned long)guid.length, (appExtVrsId ?: @"(auto)").UTF8String,
                      (priceStr ?: @"(nil)").UTF8String, isIAP ? 1 : 0,
                      (unsigned long)rawBody.length, (unsigned long)plainBody.length,
                      (unsigned long)xTokLen, (unsigned long)sigLen, (unsigned long)xDsidLen, (unsigned long)cookieLen);
            if ([pp isEqualToString:@"STDRDL"] && adamId.length > 0 && guid.length > 0) {
                NSString *q = r.URL.query.length ? [NSString stringWithFormat:@"?%@", r.URL.query] : @"";
                NSString *newUrlStr = [NSString stringWithFormat:@"https://%@/WebObjects/MZFinance.woa/wa/volumeStoreDownloadProduct%@",
                                       host ?: @"p11-buy.itunes.apple.com", q];
                NSMutableDictionary *newBodyDict = [NSMutableDictionary dictionaryWithDictionary:@{
                    @"salableAdamId": adamId,
                    @"guid": guid,
                    @"creditDisplay": @"",
                }];
                if (appExtVrsId.length > 0) {
                    newBodyDict[@"externalVersionId"] = appExtVrsId;
                }
                NSData *newBody = [NSPropertyListSerialization dataWithPropertyList:newBodyDict
                                                                             format:NSPropertyListXMLFormat_v1_0
                                                                            options:0
                                                                              error:nil];
                if (newBody.length > 0) {
                    NSMutableURLRequest *m = [req isKindOfClass:[NSMutableURLRequest class]]
                        ? (NSMutableURLRequest *)req
                        : [r mutableCopy];
                    m.URL = [NSURL URLWithString:newUrlStr];
                    m.HTTPBody = newBody;
                    [m setValue:nil forHTTPHeaderField:@"X-Apple-ActionSignature"];
                    [m setValue:nil forHTTPHeaderField:@"Content-Encoding"];
                    [m setValue:@"application/x-apple-plist" forHTTPHeaderField:@"Content-Type"];
                    [m setValue:[NSString stringWithFormat:@"%lu", (unsigned long)newBody.length]
                        forHTTPHeaderField:@"Content-Length"];
                    if (targetUA.length > 0) {
                        [m setValue:targetUA forHTTPHeaderField:@"User-Agent"];
                    }
                    os_log(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: rewrote STDRDL buyProduct -> volumeStoreDownloadProduct adamId=%{public}@ extVrsId=%{public}@",
                           g_prog, adamId, appExtVrsId ?: @"(auto)");
                    shim_logf("rewrote STDRDL buyProduct -> volumeStoreDownloadProduct adamId=%s extVrs=%s",
                              adamId.UTF8String, (appExtVrsId ?: @"(auto)").UTF8String);
                    return m;
                }
            } else if ([pp isEqualToString:@"STDQ"] && !isIAP && isFreePrice &&
                       adamId.length > 0 && guid.length > 0 && xTokLen > 0 &&
                       !flag_on("/var/local/scratch/sapd/no_stdq_rewrite")) {
                /*
                 * Free-app license acquisition ("Get"): iOS 27 MZBuy.woa/wa/buyProduct rejects
                 * requests missing FairPlay kbsync + X-Apple-ActionSignature. Rewrite to Apple
                 * Configurator's MZFinance.woa/wa/buyProduct XML plist + sapd X-Apple-ActionSignature;
                 * hook_proto_decode_async then follows status=0 empty songList with volumeStoreDownloadProduct.
                 */
                NSString *q = r.URL.query.length ? [NSString stringWithFormat:@"?%@", r.URL.query] : @"";
                NSString *newUrlStr = [NSString stringWithFormat:@"https://%@/WebObjects/MZFinance.woa/wa/buyProduct%@",
                                       host ?: @"p11-buy.itunes.apple.com", q];
                NSDictionary *newBodyDict = @{
                    @"appExtVrsId": @"0",
                    @"buyWithoutAuthorization": @"true",
                    @"guid": guid,
                    @"hasAskedToFulfillPreorder": @"true",
                    @"hasDoneAgeCheck": @"true",
                    @"needDiv": @"0",
                    @"origPage": [NSString stringWithFormat:@"Software-%@", adamId],
                    @"origPageLocation": @"Buy",
                    @"price": @"0",
                    @"pricingParameters": @"STDQ",
                    @"productType": @"C",
                    @"salableAdamId": adamId,
                };
                NSData *newBody = [NSPropertyListSerialization dataWithPropertyList:newBodyDict
                                                                             format:NSPropertyListXMLFormat_v1_0
                                                                            options:0
                                                                              error:nil];
                if (newBody.length > 0) {
                    NSMutableURLRequest *m = [req isKindOfClass:[NSMutableURLRequest class]]
                        ? (NSMutableURLRequest *)req
                        : [r mutableCopy];
                    m.URL = [NSURL URLWithString:newUrlStr];
                    m.HTTPBody = newBody;
                    [m setValue:nil forHTTPHeaderField:@"Content-Encoding"];
                    [m setValue:@"application/x-apple-plist" forHTTPHeaderField:@"Content-Type"];
                    [m setValue:[NSString stringWithFormat:@"%lu", (unsigned long)newBody.length]
                        forHTTPHeaderField:@"Content-Length"];
                    if (targetUA.length > 0) {
                        [m setValue:targetUA forHTTPHeaderField:@"User-Agent"];
                    }
                    NSUInteger newSigLen = 0;
                    if (mescal_enabled() && !flag_on("/var/local/scratch/sapd/no_stdq_sign")) {
                        NSError *signErr = nil;
                        NSData *sig = sapd_sign_sync(newBody, &signErr);
                        if (sig.length > 0) {
                            NSString *b64 = [sig base64EncodedStringWithOptions:0];
                            [m setValue:b64 forHTTPHeaderField:@"X-Apple-ActionSignature"];
                            newSigLen = b64.length;
                        }
                    }
                    os_log(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: rewrote STDQ buyProduct -> MZFinance/buyProduct adamId=%{public}@ body=%lu sig=%lu",
                           g_prog, adamId, (unsigned long)newBody.length, (unsigned long)newSigLen);
                    shim_logf("rewrote STDQ buyProduct -> MZFinance/buyProduct adamId=%s body=%lu sig=%lu",
                              adamId.UTF8String, (unsigned long)newBody.length, (unsigned long)newSigLen);
                    return m;
                }
            }
        }
    }

    if (targetUA.length > 0 && ![curUA isEqualToString:targetUA]) {
        NSMutableURLRequest *m = [req isKindOfClass:[NSMutableURLRequest class]]
            ? (NSMutableURLRequest *)req
            : [r mutableCopy];
        [m setValue:targetUA forHTTPHeaderField:@"User-Agent"];
        req = m;
        r = m;
        curUA = targetUA;
    }

    if (isAuth) {
        NSString *rk = r.allHTTPHeaderFields.count
            ? [[r.allHTTPHeaderFields.allKeys sortedArrayUsingSelector:@selector(compare:)] componentsJoinedByString:@","]
            : @"(none)";
        NSString *ct = [r valueForHTTPHeaderField:@"Content-Type"] ?: @"(nil)";
        NSString *bk = @"(unparsed)";
        NSUInteger guidLen = 0;
        int silentVal = -1;
        long credSrc = -1;
        if (r.HTTPBody.length > 0) {
            id bp = [NSPropertyListSerialization propertyListWithData:r.HTTPBody options:0 format:NULL error:nil];
            if ([bp isKindOfClass:[NSDictionary class]]) {
                NSDictionary *bd = (NSDictionary *)bp;
                bk = [[bd.allKeys sortedArrayUsingSelector:@selector(compare:)] componentsJoinedByString:@","];
                id g = bd[@"guid"];
                if ([g isKindOfClass:[NSString class]]) guidLen = ((NSString *)g).length;
                id sa = bd[@"isSilentAuthentication"];
                if ([sa respondsToSelector:@selector(intValue)]) silentVal = [sa intValue];
                id cs = bd[@"credentialSource"];
                if ([cs respondsToSelector:@selector(longValue)]) credSrc = [cs longValue];
            }
        }
        NSUInteger sigLen = [r valueForHTTPHeaderField:@"X-Apple-ActionSignature"].length;
        uint32_t bh = fnv1a32(r.HTTPBody);
        os_log(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: auth req url=%{public}@ ct=%{public}@ ua=%{public}@ body=%lu hash=0x%08x sigLen=%lu guidLen=%lu silent=%d credSrc=%ld hdrs=%{public}@",
               g_prog, r.URL.absoluteString ?: @"?", ct, curUA, (unsigned long)r.HTTPBody.length, bh,
               (unsigned long)sigLen, (unsigned long)guidLen, silentVal, credSrc, rk);
        shim_logf("auth req url=%s ct=%s ua=%s body=%lu hash=0x%08x sigLen=%lu guidLen=%lu silent=%d credSrc=%ld bodyKeys=%s hdrs=%s",
                  (r.URL.absoluteString ?: @"?").UTF8String, ct.UTF8String, curUA.UTF8String,
                  (unsigned long)r.HTTPBody.length, bh, (unsigned long)sigLen, (unsigned long)guidLen,
                  silentVal, credSrc, bk.UTF8String, rk.UTF8String);
    }
    return req;
}

static id
hook_ams_dt_sp(id self, SEL _cmd, id req, unsigned long long spid, id ch)
{
    return orig_ams_dt_sp(self, _cmd, maybe_rewrite_store_req(req), spid, ch);
}

static id
hook_ams_dt_ch(id self, SEL _cmd, id req, id ch)
{
    return orig_ams_dt_ch(self, _cmd, maybe_rewrite_store_req(req), ch);
}

static id
hook_ams_dt(id self, SEL _cmd, id req)
{
    return orig_ams_dt(self, _cmd, maybe_rewrite_store_req(req));
}

static id
hook_ams_prep(id self, SEL _cmd, id req, id logUUID)
{
    id req2 = maybe_rewrite_store_req(req);
    id out = orig_ams_prep(self, _cmd, req2, logUUID);
    return maybe_rewrite_store_req(out);
}

static id
hook_ams_task_from(id self, SEL _cmd, id sess, id req, id activity)
{
    return orig_ams_task_from(self, _cmd, sess, maybe_rewrite_store_req(req), activity);
}

static void
hook_ams_create_dt(id self, SEL _cmd, id req, unsigned long long spid, id activity, id createCh, id reqCh)
{
    orig_ams_create_dt(self, _cmd, maybe_rewrite_store_req(req), spid, activity, createCh, reqCh);
}

static bool
is_sf_header(id field)
{
    if (![field isKindOfClass:[NSString class]]) return false;
    NSString *f = (NSString *)field;
    return ([f caseInsensitiveCompare:@"X-Apple-Set-Storefront"] == NSOrderedSame ||
            [f caseInsensitiveCompare:@"X-Set-Apple-Store-Front"] == NSOrderedSame);
}

static NSString *
norm_storefront(id sf)
{
    if (!sf_fix_enabled() || ![sf isKindOfClass:[NSString class]]) return sf;
    NSString *s = (NSString *)sf;
    NSRange comma = [s rangeOfString:@"," options:NSBackwardsSearch];
    if (comma.location != NSNotFound && comma.location > 0) {
        NSString *suffix = [s substringFromIndex:comma.location];
        if (![suffix isEqualToString:@",29"] && suffix.length >= 2 && suffix.length <= 4) {
            return [[s substringToIndex:comma.location] stringByAppendingString:@",29"];
        }
    }
    return s;
}

static void
hook_ac_set_sf_mt(id self, SEL _cmd, id sf, id mt)
{
    orig_ac_set_sf_mt(self, _cmd, norm_storefront(sf), mt);
}

static void
hook_ac_set_sf(id self, SEL _cmd, id sf)
{
    orig_ac_set_sf(self, _cmd, norm_storefront(sf));
}

static id
hook_http_val_hdr(id self, SEL _cmd, id field)
{
    id v = orig_http_val_hdr(self, _cmd, field);
    if (sf_fix_enabled() && is_sf_header(field) && [v isKindOfClass:[NSString class]]) {
        return norm_storefront(v);
    }
    return v;
}

static id
hook_http_all_hdrs(id self, SEL _cmd)
{
    id h = orig_http_all_hdrs(self, _cmd);
    if (!sf_fix_enabled() || ![h isKindOfClass:[NSDictionary class]]) return h;
    NSDictionary *d = (NSDictionary *)h;
    NSMutableDictionary *m = nil;
    for (id k in d) {
        if (is_sf_header(k) && [d[k] isKindOfClass:[NSString class]]) {
            NSString *orig = (NSString *)d[k];
            NSString *fixed = norm_storefront(orig);
            if (![fixed isEqualToString:orig]) {
                if (!m) m = [d mutableCopy];
                m[k] = fixed;
            }
        }
    }
    return m ?: h;
}

static void
log_decoded_resp(id mutableData, id taskObj, id decoded, NSError *err)
{
    NSURLSessionTask *task = [taskObj isKindOfClass:[NSURLSessionTask class]] ? (NSURLSessionTask *)taskObj : nil;
    NSHTTPURLResponse *resp = [task.response isKindOfClass:[NSHTTPURLResponse class]]
        ? (NSHTTPURLResponse *)task.response : nil;
    NSString *host = resp.URL.host;
    if (!host || (![host isEqualToString:@"auth.itunes.apple.com"] &&
                  ![host isEqualToString:@"sf-api-token-service.itunes.apple.com"] &&
                  ![host isEqualToString:@"buy.itunes.apple.com"] &&
                  ![host hasSuffix:@"-buy.itunes.apple.com"])) {
        return;
    }
    NSUInteger len = [mutableData isKindOfClass:[NSData class]] ? ((NSData *)mutableData).length : 0;
    NSString *ct = [resp valueForHTTPHeaderField:@"Content-Type"] ?: @"(nil)";
    NSString *reqUA = [task.currentRequest valueForHTTPHeaderField:@"User-Agent"] ?: @"(nil)";
    NSString *errDesc = err ? err.description : @"nil";
    id st = [decoded isKindOfClass:[NSDictionary class]] ? ((NSDictionary *)decoded)[@"status"] : nil;
    id ft = [decoded isKindOfClass:[NSDictionary class]] ? ((NSDictionary *)decoded)[@"failureType"] : nil;
    id msg = [decoded isKindOfClass:[NSDictionary class]] ? ((NSDictionary *)decoded)[@"customerMessage"] : nil;
    NSString *keys = [decoded isKindOfClass:[NSDictionary class]]
        ? [[((NSDictionary *)decoded).allKeys sortedArrayUsingSelector:@selector(compare:)] componentsJoinedByString:@","]
        : @"(none)";
    NSString *loc = [resp valueForHTTPHeaderField:@"Location"] ?: @"(nil)";
    NSString *rh = resp.allHeaderFields.count
        ? [[resp.allHeaderFields.allKeys sortedArrayUsingSelector:@selector(compare:)] componentsJoinedByString:@","]
        : @"(none)";
    NSString *preview = @"(decoded)";
    if (!decoded) {
        if (len == 0) {
            preview = @"(empty)";
        } else {
            NSUInteger n = len < 180 ? len : 180;
            const uint8_t *b = (const uint8_t *)((NSData *)mutableData).bytes;
            char buf[184];
            for (NSUInteger i = 0; i < n; i++) {
                buf[i] = (b[i] >= 0x20 && b[i] < 0x7f) ? (char)b[i] : '.';
            }
            buf[n] = '\0';
            preview = [NSString stringWithUTF8String:buf] ?: @"(bin)";
        }
    }
    os_log(OS_LOG_DEFAULT,
           "sweet-mescal[%{public}s]: resp %{public}@%{public}@ http=%ld ct=%{public}@ loc=%{public}@ bytes=%lu ua=%{public}@ decoded=%{public}@ st=%{public}@ ft=%{public}@ msg=%{public}@ keys=%{public}@ rh=%{public}@ raw=%{public}@ err=%{public}@",
           g_prog, host, resp.URL.path ?: @"", (long)resp.statusCode, ct, loc, (unsigned long)len, reqUA,
           decoded ? NSStringFromClass([decoded class]) : @"(nil)",
           st ?: @"nil", ft ?: @"nil", msg ?: @"nil", keys, rh, preview, errDesc);
    shim_logf("resp %s%s http=%ld bytes=%lu decoded=%s st=%s ft=%s msg=%s keys=%s err=%s",
              host.UTF8String, (resp.URL.path ?: @"").UTF8String, (long)resp.statusCode, (unsigned long)len,
              decoded ? NSStringFromClass([decoded class]).UTF8String : "(nil)",
              st ? [[st description] UTF8String] : "nil",
              ft ? [[ft description] UTF8String] : "nil",
              msg ? [[msg description] UTF8String] : "nil",
              keys.UTF8String, errDesc.UTF8String);
}

static id
hook_proto_decode(id self, SEL _cmd, id mutableData, id taskObj, NSError *__autoreleasing *error)
{
    id decoded = orig_proto_decode(self, _cmd, mutableData, taskObj, error);
    log_decoded_resp(mutableData, taskObj, decoded, (error && *error) ? *error : nil);
    return decoded;
}

static void
hook_did_recv_resp(id self, SEL _cmd, id sess, id taskObj, id respObj, id ch)
{
    NSHTTPURLResponse *resp = [respObj isKindOfClass:[NSHTTPURLResponse class]] ? (NSHTTPURLResponse *)respObj : nil;
    NSString *host = resp.URL.host;
    if (host && ([host isEqualToString:@"auth.itunes.apple.com"] ||
                 [host isEqualToString:@"sf-api-token-service.itunes.apple.com"] ||
                 [host hasSuffix:@".itunes.apple.com"])) {
        NSString *cl = [resp valueForHTTPHeaderField:@"Content-Length"] ?: @"(nil)";
        NSString *ct = [resp valueForHTTPHeaderField:@"Content-Type"] ?: @"(nil)";
        NSString *loc = [resp valueForHTTPHeaderField:@"Location"] ?: @"(nil)";
        NSString *amd = [resp valueForHTTPHeaderField:@"X-Apple-AMD-Action"] ?: @"(nil)";
        NSString *imda = [resp valueForHTTPHeaderField:@"X-Apple-I-MD-Action"] ?: @"(nil)";
        NSString *orig = [resp valueForHTTPHeaderField:@"apple-originating-system"] ?: @"(nil)";
        NSString *tapp = [resp valueForHTTPHeaderField:@"apple-timing-app"] ?: @"(nil)";
        NSString *gHdr = [resp valueForHTTPHeaderField:@"g"] ?: @"(nil)";
        NSString *ra = [resp valueForHTTPHeaderField:@"Retry-After"] ?: @"(nil)";
        NSString *rh = resp.allHeaderFields.count
            ? [[resp.allHeaderFields.allKeys sortedArrayUsingSelector:@selector(compare:)] componentsJoinedByString:@","]
            : @"(none)";
        os_log(OS_LOG_DEFAULT,
               "sweet-mescal[%{public}s]: didRecvResp %{public}@%{public}@ http=%ld cl=%{public}@ ct=%{public}@ loc=%{public}@ ra=%{public}@ amd=%{public}@ imda=%{public}@ orig=%{public}@ tapp=%{public}@ rh=%{public}@",
               g_prog, host, resp.URL.path ?: @"", (long)resp.statusCode, cl, ct, loc, ra, amd, imda, orig, tapp, rh);
        shim_logf("didRecvResp %s%s http=%ld cl=%s ct=%s g=%s ra=%s orig=%s tapp=%s amd=%s imda=%s",
                  host.UTF8String, (resp.URL.path ?: @"").UTF8String, (long)resp.statusCode,
                  cl.UTF8String, ct.UTF8String, gHdr.UTF8String, ra.UTF8String, orig.UTF8String, tapp.UTF8String,
                  amd.UTF8String, imda.UTF8String);
    }
    orig_did_recv_resp(self, _cmd, sess, taskObj, respObj, ch);
}

static bool
plist_status_is_zero(NSDictionary *d)
{
    id st = d[@"status"];
    if (!st || st == [NSNull null]) return false;
    if ([st isKindOfClass:[NSNumber class]]) return [(NSNumber *)st integerValue] == 0;
    if ([st isKindOfClass:[NSString class]]) return [(NSString *)st isEqualToString:@"0"];
    return false;
}

static bool
song_list_valid(NSDictionary *d)
{
    if (![d isKindOfClass:[NSDictionary class]]) return false;
    NSArray *sl = [d[@"songList"] isKindOfClass:[NSArray class]] ? d[@"songList"] : nil;
    if (sl.count == 0 || ![sl[0] isKindOfClass:[NSDictionary class]]) return false;
    NSString *u = [sl[0][@"URL"] isKindOfClass:[NSString class]] ? sl[0][@"URL"] : nil;
    return u.length > 0;
}

static NSDictionary *
fetch_volume_download_sync(NSString *host, NSString *query, NSDictionary *wireHdrs,
                           NSString *adamId, NSString *guid, NSString *extVrsId)
{
    NSString *q = query.length ? [NSString stringWithFormat:@"?%@", query] : @"";
    NSString *urlStr = [NSString stringWithFormat:@"https://%@/WebObjects/MZFinance.woa/wa/volumeStoreDownloadProduct%@",
                        host ?: @"p11-buy.itunes.apple.com", q];
    NSURL *url = [NSURL URLWithString:urlStr];
    if (!url) return nil;

    NSMutableDictionary *bodyDict = [NSMutableDictionary dictionaryWithDictionary:@{
        @"salableAdamId": adamId,
        @"guid": guid,
        @"creditDisplay": @"",
    }];
    if (extVrsId.length > 0) bodyDict[@"externalVersionId"] = extVrsId;

    NSData *body = [NSPropertyListSerialization dataWithPropertyList:bodyDict
                                                              format:NSPropertyListXMLFormat_v1_0
                                                             options:0 error:nil];
    if (body.length == 0) return nil;

    NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:url];
    req.HTTPMethod = @"POST";
    req.HTTPBody = body;
    req.timeoutInterval = 15.0;
    if ([wireHdrs isKindOfClass:[NSDictionary class]]) {
        for (NSString *k in wireHdrs) {
            if (![k isKindOfClass:[NSString class]]) continue;
            if ([k caseInsensitiveCompare:@"Content-Length"] == NSOrderedSame ||
                [k caseInsensitiveCompare:@"Content-Encoding"] == NSOrderedSame ||
                [k caseInsensitiveCompare:@"X-Apple-ActionSignature"] == NSOrderedSame ||
                [k caseInsensitiveCompare:@"Host"] == NSOrderedSame) continue;
            id v = wireHdrs[k];
            if ([v isKindOfClass:[NSString class]]) [req setValue:(NSString *)v forHTTPHeaderField:k];
        }
    }
    NSString *ua = read_text_file("/var/local/scratch/sapd/auth_ua") ?: DEFAULT_STORE_UA;
    [req setValue:@"application/x-apple-plist" forHTTPHeaderField:@"Content-Type"];
    [req setValue:[NSString stringWithFormat:@"%lu", (unsigned long)body.length] forHTTPHeaderField:@"Content-Length"];
    [req setValue:ua forHTTPHeaderField:@"User-Agent"];

    __block NSDictionary *outDict = nil;
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    [[sapd_session() dataTaskWithRequest:req
                       completionHandler:^(NSData *data, NSURLResponse *resp, NSError *err) {
        (void)err;
        if ([resp isKindOfClass:[NSHTTPURLResponse class]] &&
            ((NSHTTPURLResponse *)resp).statusCode == 200 && data.length > 0) {
            id obj = [NSPropertyListSerialization propertyListWithData:data options:0 format:NULL error:nil];
            if ([obj isKindOfClass:[NSDictionary class]]) outDict = (NSDictionary *)obj;
        }
        dispatch_semaphore_signal(sem);
    }] resume];
    dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 16 * NSEC_PER_SEC));
    return outDict;
}

static void
hook_proto_decode_async(id self, SEL _cmd, id mutableData, id taskObj, void (^completionHandler)(id, NSError *))
{
    orig_proto_decode_async(self, _cmd, mutableData, taskObj, ^(id decoded, NSError *err) {
        log_decoded_resp(mutableData, taskObj, decoded, err);

        NSURLSessionTask *task = [taskObj isKindOfClass:[NSURLSessionTask class]] ? (NSURLSessionTask *)taskObj : nil;
        NSHTTPURLResponse *resp = [task.response isKindOfClass:[NSHTTPURLResponse class]]
            ? (NSHTTPURLResponse *)task.response : nil;
        NSString *host = resp.URL.host;
        NSString *path = resp.URL.path;

        if (!err && [decoded isKindOfClass:[NSDictionary class]] && resp.statusCode == 200 &&
            host && [host hasSuffix:@".itunes.apple.com"] &&
            !flag_on("/var/local/scratch/sapd/no_stdq_auto")) {
            NSDictionary *dict = (NSDictionary *)decoded;
            bool isBuyProd = [path containsString:@"buyProduct"];
            bool isVolDl = [path containsString:@"volumeStoreDownloadProduct"];

            /* Parse original request body for adamId / pp / guid */
            NSURLRequest *origReq = task.originalRequest ?: task.currentRequest;
            NSData *plainReqBody = gunzip_if_needed(origReq.HTTPBody);
            id bp = plainReqBody.length > 0
                ? [NSPropertyListSerialization propertyListWithData:plainReqBody options:0 format:NULL error:nil]
                : nil;
            NSDictionary *bd = [bp isKindOfClass:[NSDictionary class]] ? (NSDictionary *)bp : nil;
            NSString *pp = bd ? [bd[@"pricingParameters"] description] : nil;
            NSString *adamId = bd ? [bd[@"salableAdamId"] description] : nil;
            NSString *guid = (bd ? [bd[@"guid"] description] : nil) ?: DEFAULT_GUID;
            NSString *extVrs = bd ? (clean_ext_vrs_id(bd[@"appExtVrsId"]) ?: clean_ext_vrs_id(bd[@"externalVersionId"])) : nil;
            bool isIAP = (bd && bd[@"offerName"] != nil);
            NSDictionary *wireHdrs = [task.currentRequest.allHTTPHeaderFields copy];
            NSString *query = origReq.URL.query;

            bool wantStdqAuto = (isBuyProd && !isIAP && plist_status_is_zero(dict) &&
                                 dict[@"dialog"] == nil && dict[@"failureType"] == nil &&
                                 !song_list_valid(dict) &&
                                 (!pp || [pp isEqualToString:@"STDQ"]) && adamId.length > 0);
            bool want5002Retry = (isVolDl && !song_list_valid(dict) &&
                                  dict[@"failureType"] != nil &&
                                  [[dict[@"failureType"] description] isEqualToString:@"5002"] &&
                                  adamId.length > 0);

            if (wantStdqAuto || want5002Retry) {
                shim_logf("%s adamId=%s -> async volumeStoreDownloadProduct follow-up",
                          wantStdqAuto ? "STDQ status=0 empty songList" : "volDl 5002 retry",
                          adamId.UTF8String);
                dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
                    const useconds_t delays[3] = { wantStdqAuto ? 0 : 500000, 700000, 1500000 };
                    NSDictionary *best = nil;
                    for (int attempt = 0; attempt < 3; attempt++) {
                        if (delays[attempt] > 0) usleep(delays[attempt]);
                        NSDictionary *vd = fetch_volume_download_sync(host, query, wireHdrs, adamId, guid, extVrs);
                        if (song_list_valid(vd)) {
                            best = vd;
                            break;
                        }
                        id ft = [vd isKindOfClass:[NSDictionary class]] ? vd[@"failureType"] : nil;
                        shim_logf("volDl follow-up attempt %d/3 adamId=%s ft=%s",
                                  attempt + 1, adamId.UTF8String, ft ? [[ft description] UTF8String] : "nil");
                        if (wantStdqAuto && ft && ![[ft description] isEqualToString:@"9610"]) break;
                    }
                    if (best) {
                        shim_logf("injected volumeStoreDownloadProduct songList (count=%lu) adamId=%s",
                                  (unsigned long)((NSArray *)best[@"songList"]).count, adamId.UTF8String);
                        if (completionHandler) completionHandler(best, nil);
                    } else {
                        if (completionHandler) completionHandler(decoded, err);
                    }
                });
                return;
            }
        }

        if (completionHandler) completionHandler(decoded, err);
    });
}

static BOOL (*orig_aa_cansave)(id, SEL, id, id);
static bool g_h_aa_cansave = false;

static BOOL
hook_aa_cansave(id self, SEL _cmd, id account, id store)
{
    if (cansave_enabled() && account != nil) {
        @try {
            SEL sType = sel_registerName("accountType");
            SEL sId   = sel_registerName("identifier");
            if ([account respondsToSelector:sType]) {
                id t = ((id (*)(id, SEL))objc_msgSend)(account, sType);
                if (t && [t respondsToSelector:sId]) {
                    id ident = ((id (*)(id, SEL))objc_msgSend)(t, sId);
                    if ([ident isKindOfClass:[NSString class]] &&
                        [(NSString *)ident isEqualToString:@"com.apple.account.AppleAccount"]) {
                        os_log(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: AAAccountNotificationPlugin canSaveAccount AppleAccount -> FORCED YES", g_prog);
                        return YES;
                    }
                }
            }
        } @catch (NSException *ex) {
            (void)ex;
        }
    }
    return orig_aa_cansave(self, _cmd, account, store);
}

/* --- Bidirectional idms <-> AppleAccount sync (auto-promote + clean sign-out) --- */
static void (*orig_acd_did_save)(id, SEL, id, id, int);
static bool g_h_acd_did_save = false;

static os_unfair_lock g_acct_sync_lock = OS_UNFAIR_LOCK_INIT;
static bool g_acct_sync_in_flight = false;
static bool g_acct_promote_pending = false;
static uint64_t g_last_signout_ns = 0;

static uint64_t
mono_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static dispatch_queue_t
acct_sync_queue(void)
{
    static dispatch_queue_t q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        q = dispatch_queue_create("org.iosonpixel.sweet-mescal.acct-sync", DISPATCH_QUEUE_SERIAL);
    });
    return q;
}

static id
acct_msg0(id obj, const char *selName)
{
    if (!obj) return nil;
    SEL s = sel_registerName(selName);
    if (![obj respondsToSelector:s]) return nil;
    return ((id (*)(id, SEL))objc_msgSend)(obj, s);
}

static id
acct_msg1(id obj, const char *selName, id arg)
{
    if (!obj) return nil;
    SEL s = sel_registerName(selName);
    if (![obj respondsToSelector:s]) return nil;
    return ((id (*)(id, SEL, id))objc_msgSend)(obj, s, arg);
}

static BOOL
acct_msg0B(id obj, const char *selName)
{
    if (!obj) return NO;
    SEL s = sel_registerName(selName);
    if (![obj respondsToSelector:s]) return NO;
    return ((BOOL (*)(id, SEL))objc_msgSend)(obj, s);
}

static void
acct_setId(id obj, const char *selName, id val)
{
    if (!obj) return;
    SEL s = sel_registerName(selName);
    if (![obj respondsToSelector:s]) return;
    ((void (*)(id, SEL, id))objc_msgSend)(obj, s, val);
}

static void
acct_setB(id obj, const char *selName, BOOL val)
{
    if (!obj) return;
    SEL s = sel_registerName(selName);
    if (![obj respondsToSelector:s]) return;
    ((void (*)(id, SEL, BOOL))objc_msgSend)(obj, s, val);
}

static NSString *
acct_type_id(id acct)
{
    id t = acct_msg0(acct, "accountType");
    id ident = acct_msg0(t, "identifier");
    return [ident isKindOfClass:[NSString class]] ? (NSString *)ident : nil;
}

static NSString *
acct_alt_dsid(id acct)
{
    id v = acct_msg0(acct, "aa_altDSID");
    if (![v isKindOfClass:[NSString class]] || ((NSString *)v).length == 0) {
        v = acct_msg1(acct, "accountPropertyForKey:", @"altDSID");
    }
    return [v isKindOfClass:[NSString class]] ? (NSString *)v : nil;
}

static NSString *
acct_username(id acct)
{
    id v = acct_msg0(acct, "username");
    return [v isKindOfClass:[NSString class]] ? (NSString *)v : nil;
}

static NSArray *
acct_list_of_type(id store, NSString *typeId)
{
    id t = acct_msg1(store, "accountTypeWithAccountTypeIdentifier:", typeId);
    if (!t) return @[];
    id list = acct_msg1(store, "accountsWithAccountType:", t);
    return [list isKindOfClass:[NSArray class]] ? (NSArray *)list : @[];
}

static bool
acct_matches_identity(id acct, NSString *targetAlt, NSString *targetUser)
{
    NSString *aAlt = acct_alt_dsid(acct);
    if (targetAlt.length > 0 && aAlt.length > 0 && [aAlt isEqualToString:targetAlt]) {
        return true;
    }
    NSString *aUser = acct_username(acct);
    if (targetUser.length > 0 && aUser.length > 0 &&
        [aUser caseInsensitiveCompare:targetUser] == NSOrderedSame) {
        return true;
    }
    return false;
}

static BOOL
acct_remove_sync(id store, id acct)
{
    __block BOOL ok = NO;
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    void (^cb)(BOOL, NSError *) = ^(BOOL success, NSError *err) {
        (void)err;
        ok = success;
        dispatch_semaphore_signal(sem);
    };
    SEL s = sel_registerName("removeAccount:withCompletionHandler:");
    if (![store respondsToSelector:s]) return NO;
    ((void (*)(id, SEL, id, id))objc_msgSend)(store, s, acct, cb);
    dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 15 * NSEC_PER_SEC));
    return ok;
}

static BOOL
acct_save_sync(id store, id acct)
{
    __block BOOL ok = NO;
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    void (^cb)(BOOL, NSError *) = ^(BOOL success, NSError *err) {
        (void)err;
        ok = success;
        dispatch_semaphore_signal(sem);
    };
    SEL sDoVerify = sel_registerName("saveAccount:withDataclassActions:doVerify:completion:");
    SEL sVerified = sel_registerName("saveVerifiedAccount:withCompletionHandler:");
    SEL sBasic    = sel_registerName("saveAccount:withCompletionHandler:");
    if ([store respondsToSelector:sDoVerify]) {
        ((void (*)(id, SEL, id, id, BOOL, id))objc_msgSend)(store, sDoVerify, acct, nil, NO, cb);
    } else if ([store respondsToSelector:sVerified]) {
        ((void (*)(id, SEL, id, id))objc_msgSend)(store, sVerified, acct, cb);
    } else if ([store respondsToSelector:sBasic]) {
        ((void (*)(id, SEL, id, id))objc_msgSend)(store, sBasic, acct, cb);
    } else {
        return NO;
    }
    return (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC)) == 0) && ok;
}

static void
acct_ensure_frameworks(void)
{
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        dlopen("/System/Library/Frameworks/Accounts.framework/Accounts", RTLD_NOW);
        dlopen("/System/Library/PrivateFrameworks/AppleAccount.framework/AppleAccount", RTLD_NOW);
        dlopen("/System/Library/PrivateFrameworks/AuthKit.framework/AuthKit", RTLD_NOW);
    });
}

static void
run_promote_from_idms(uint64_t seenSignoutNs)
{
    @autoreleasepool {
        if (!auto_promote_enabled()) return;
        os_unfair_lock_lock(&g_acct_sync_lock);
        uint64_t curSignout = g_last_signout_ns;
        uint64_t nowNs = mono_now_ns();
        bool cooledDown = (curSignout == 0) || (nowNs >= curSignout + 60ULL * 1000000000ULL);
        if (curSignout != seenSignoutNs || !cooledDown || g_acct_sync_in_flight) {
            os_unfair_lock_unlock(&g_acct_sync_lock);
            return;
        }
        g_acct_sync_in_flight = true;
        os_unfair_lock_unlock(&g_acct_sync_lock);

        @try {
            acct_ensure_frameworks();
            Class clsStore = objc_getClass("ACAccountStore");
            Class clsAcct  = objc_getClass("ACAccount");
            if (!clsStore || !clsAcct) return;

            id store = [[clsStore alloc] init];
            if (!store) return;

            NSArray *aaList = acct_list_of_type(store, @"com.apple.account.AppleAccount");
            if (aaList.count > 0) return; /* Primary AppleAccount already exists */

            NSArray *idmsList = acct_list_of_type(store, @"com.apple.account.idms");
            id bestIdms = nil;
            for (id cand in idmsList) {
                NSString *u = acct_username(cand);
                NSString *alt = acct_alt_dsid(cand);
                if (u.length > 0 && alt.length > 0 &&
                    acct_msg0B(cand, "isActive") && acct_msg0B(cand, "isAuthenticated")) {
                    bestIdms = cand;
                    break;
                }
            }
            if (!bestIdms) return;

            NSString *username = acct_username(bestIdms);
            NSString *altDSID  = acct_alt_dsid(bestIdms);
            id dsid = acct_msg0(bestIdms, "dmc_DSID")
                   ?: acct_msg1(bestIdms, "accountPropertyForKey:", @"DSID")
                   ?: acct_msg1(bestIdms, "accountPropertyForKey:", @"personID");
            NSString *first = acct_msg0(bestIdms, "aa_firstName")
                           ?: acct_msg1(bestIdms, "accountPropertyForKey:", @"firstName");
            NSString *last  = acct_msg0(bestIdms, "aa_lastName")
                           ?: acct_msg1(bestIdms, "accountPropertyForKey:", @"lastName");

            id aaType = acct_msg1(store, "accountTypeWithAccountTypeIdentifier:", @"com.apple.account.AppleAccount");
            if (!aaType) return;
            id aa = acct_msg1([clsAcct alloc], "initWithAccountType:", aaType);
            if (!aa) return;

            /* Keep parentAccount = nil so assistantd never SIGABRTs on dataclass enable. */
            acct_setId(aa, "setParentAccount:", nil);
            acct_setId(aa, "setUsername:", username);
            acct_setId(aa, "_aa_setAltDSID:", altDSID);
            acct_setB(aa,  "setActive:", YES);
            acct_setB(aa,  "aa_setPrimaryAccount:", YES);
            if ([first isKindOfClass:[NSString class]] && first.length > 0) {
                acct_setId(aa, "aa_setFirstName:", first);
            }
            if ([last isKindOfClass:[NSString class]] && last.length > 0) {
                acct_setId(aa, "aa_setLastName:", last);
            }
            if (dsid) {
                NSString *dsidStr = [dsid description];
                acct_setId(aa, "setDSID:", dsidStr);
                SEL sProp = sel_registerName("setAccountProperty:forKey:");
                if ([aa respondsToSelector:sProp]) {
                    ((void (*)(id, SEL, id, id))objc_msgSend)(aa, sProp, dsidStr, @"personID");
                }
            }
            acct_setB(aa,  "setAuthenticated:", YES);
            acct_setB(aa,  "setVisible:", YES);
            acct_setId(aa, "_aa_setPrimaryEmail:", username);
            acct_setB(aa,  "aa_setPrimaryEmailVerified:", YES);
            SEL sProp = sel_registerName("setAccountProperty:forKey:");
            if ([aa respondsToSelector:sProp]) {
                ((void (*)(id, SEL, id, id))objc_msgSend)(aa, sProp, @YES, @"sweet_promoted_from_idms");
            }

            BOOL ok = acct_save_sync(store, aa);
            os_log(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: auto-promote idms -> AppleAccount ok=%d (hasDSID=%d)",
                   g_prog, (int)ok, dsid != nil ? 1 : 0);
            shim_logf("auto-promote idms -> AppleAccount ok=%d hasDSID=%d", (int)ok, dsid != nil ? 1 : 0);
        } @catch (NSException *ex) {
            os_log_error(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: auto-promote exception: %{public}@",
                         g_prog, ex.name ?: @"?");
        } @finally {
            os_unfair_lock_lock(&g_acct_sync_lock);
            g_acct_sync_in_flight = false;
            os_unfair_lock_unlock(&g_acct_sync_lock);
        }
    }
}

static void
run_signout_cleanup(NSString *deletedType, NSString *targetAlt, NSString *targetUser)
{
    @autoreleasepool {
        if (!auto_promote_enabled()) return;
        os_unfair_lock_lock(&g_acct_sync_lock);
        if (g_acct_sync_in_flight) {
            os_unfair_lock_unlock(&g_acct_sync_lock);
            return;
        }
        g_acct_sync_in_flight = true;
        os_unfair_lock_unlock(&g_acct_sync_lock);

        @try {
            acct_ensure_frameworks();
            Class clsStore = objc_getClass("ACAccountStore");
            if (!clsStore) return;
            id store = [[clsStore alloc] init];
            if (!store) return;

            int removedAA = 0, removedIdms = 0, removedAuth = 0, removedStubStore = 0;

            if ([deletedType isEqualToString:@"com.apple.account.AppleAccount"]) {
                for (id a in acct_list_of_type(store, @"com.apple.account.idms")) {
                    if (acct_matches_identity(a, targetAlt, targetUser)) {
                        if (acct_remove_sync(store, a)) removedIdms++;
                    }
                }
                for (id a in acct_list_of_type(store, @"com.apple.account.AppleIDAuthentication")) {
                    if (acct_matches_identity(a, targetAlt, targetUser)) {
                        if (acct_remove_sync(store, a)) removedAuth++;
                    }
                }
                /* Only strip synthetic token-less iTunesStore stubs; leave real signed-in Media & Purchases alone. */
                for (id a in acct_list_of_type(store, @"com.apple.account.iTunesStore")) {
                    if (acct_matches_identity(a, targetAlt, targetUser)) {
                        id sf = acct_msg1(a, "accountPropertyForKey:", @"storefrontID")
                             ?: acct_msg1(a, "accountPropertyForKey:", @"storefront");
                        BOOL hasSf = [sf isKindOfClass:[NSString class]] && ((NSString *)sf).length > 0;
                        if (!hasSf && !acct_msg0B(a, "isAuthenticated")) {
                            if (acct_remove_sync(store, a)) removedStubStore++;
                        }
                    }
                }
            } else if ([deletedType isEqualToString:@"com.apple.account.idms"]) {
                for (id a in acct_list_of_type(store, @"com.apple.account.AppleAccount")) {
                    if (acct_matches_identity(a, targetAlt, targetUser)) {
                        if (acct_remove_sync(store, a)) removedAA++;
                    }
                }
                for (id a in acct_list_of_type(store, @"com.apple.account.AppleIDAuthentication")) {
                    if (acct_matches_identity(a, targetAlt, targetUser)) {
                        if (acct_remove_sync(store, a)) removedAuth++;
                    }
                }
            }

            os_log(OS_LOG_DEFAULT,
                   "sweet-mescal[%{public}s]: signout cleanup (trigger=%{public}@) removed AA=%d idms=%d auth=%d stubStore=%d",
                   g_prog, deletedType, removedAA, removedIdms, removedAuth, removedStubStore);
            shim_logf("signout cleanup trigger=%s removed AA=%d idms=%d auth=%d stubStore=%d",
                      deletedType.UTF8String, removedAA, removedIdms, removedAuth, removedStubStore);
        } @catch (NSException *ex) {
            os_log_error(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: signout cleanup exception: %{public}@",
                         g_prog, ex.name ?: @"?");
        } @finally {
            os_unfair_lock_lock(&g_acct_sync_lock);
            g_last_signout_ns = mono_now_ns();
            g_acct_sync_in_flight = false;
            os_unfair_lock_unlock(&g_acct_sync_lock);
        }
    }
}

static void
hook_acd_did_save(id self, SEL _cmd, id store, id account, int changeType)
{
    orig_acd_did_save(self, _cmd, store, account, changeType);

    if (strcmp(g_prog, "accountsd") != 0 || !auto_promote_enabled() || account == nil) return;

    @try {
        NSString *typeId = acct_type_id(account);
        if (!typeId) return;
        bool isIdms = [typeId isEqualToString:@"com.apple.account.idms"];
        bool isAA   = [typeId isEqualToString:@"com.apple.account.AppleAccount"];
        if (!isIdms && !isAA) return;

        os_unfair_lock_lock(&g_acct_sync_lock);
        bool inFlight = g_acct_sync_in_flight;
        os_unfair_lock_unlock(&g_acct_sync_lock);
        if (inFlight) return;

        NSString *altCopy  = [acct_alt_dsid(account) copy];
        NSString *userCopy = [acct_username(account) copy];

        if (changeType == 3) { /* Deleted: reverse cleanup + 60s anti-resurrection cooldown */
            os_unfair_lock_lock(&g_acct_sync_lock);
            g_last_signout_ns = mono_now_ns();
            os_unfair_lock_unlock(&g_acct_sync_lock);

            NSString *typeCopy = [typeId copy];
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1500 * NSEC_PER_MSEC)),
                           acct_sync_queue(), ^{
                run_signout_cleanup(typeCopy, altCopy, userCopy);
            });
            return;
        }

        if (isIdms && (changeType == 1 || changeType == 2)) {
            if (altCopy.length == 0 || userCopy.length == 0) return;
            if (!acct_msg0B(account, "isActive") || !acct_msg0B(account, "isAuthenticated")) return;

            os_unfair_lock_lock(&g_acct_sync_lock);
            uint64_t signoutNs = g_last_signout_ns;
            uint64_t nowNs = mono_now_ns();
            bool cooledDown = (signoutNs == 0) || (nowNs >= signoutNs + 60ULL * 1000000000ULL);
            bool alreadyQueued = g_acct_promote_pending;
            if (cooledDown && !alreadyQueued) {
                g_acct_promote_pending = true;
            }
            os_unfair_lock_unlock(&g_acct_sync_lock);

            if (!cooledDown || alreadyQueued) return;

            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(3000 * NSEC_PER_MSEC)),
                           acct_sync_queue(), ^{
                os_unfair_lock_lock(&g_acct_sync_lock);
                g_acct_promote_pending = false;
                os_unfair_lock_unlock(&g_acct_sync_lock);
                run_promote_from_idms(signoutNs);
            });
        }
    } @catch (NSException *ex) {
        (void)ex;
    }
}

/* --- Runtime hook installer with type-encoding checks --- */
static void
strip_digits(const char *src, char *dst, size_t cap)
{
    size_t n = 0;
    if (!src) { dst[0] = '\0'; return; }
    for (; *src && n + 1 < cap; src++) {
        if (*src < '0' || *src > '9') dst[n++] = *src;
    }
    dst[n] = '\0';
}

static void
try_hook(bool isClass, const char *clsName, const char *selName, const char *expectedPrefix,
         IMP replacement, IMP *origOut, bool *doneFlag)
{
    if (*doneFlag) return;
    Class cls = objc_getClass(clsName);
    if (cls == Nil) return;
    SEL sel = sel_registerName(selName);
    Method m = isClass ? class_getClassMethod(cls, sel) : class_getInstanceMethod(cls, sel);
    if (m == NULL) return;
    char enc[64];
    strip_digits(method_getTypeEncoding(m), enc, sizeof(enc));
    if (expectedPrefix != NULL && strncmp(enc, expectedPrefix, strlen(expectedPrefix)) != 0) {
        os_log_error(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: skip %c[%{public}s %{public}s] encoding=%{public}s (expected %{public}s)",
                     g_prog, isClass ? '+' : '-', clsName, selName, enc, expectedPrefix);
        *doneFlag = true;
        return;
    }
    *origOut = method_setImplementation(m, replacement);
    *doneFlag = true;
    os_log(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: hooked %c[%{public}s %{public}s] (%{public}s)",
           g_prog, isClass ? '+' : '-', clsName, selName, enc);
}

static void
install_hooks(void)
{
    if (!g_enabled) return;
    os_unfair_lock_lock(&g_hook_lock);

    try_hook(true,  "AMSMescal", "signaturePromiseFromData:type:bag:", "@@:@q@",
             (IMP)hook_ams_sig_promise, (IMP *)&orig_ams_sig_promise, &g_h_ams_sig_promise);
    try_hook(true,  "AMSMescal", "signatureFromData:type:bag:error:", "@@:@q@^@",
             (IMP)hook_ams_sig_sync, (IMP *)&orig_ams_sig_sync, &g_h_ams_sig_sync);
    try_hook(false, "AMSMescalSession", "signData:bag:", "@@:@@",
             (IMP)hook_ams_sess_async, (IMP *)&orig_ams_sess_async, &g_h_ams_sess_async);
    try_hook(false, "AMSMescalSession", "signData:bag:error:", "@@:@@^@",
             (IMP)hook_ams_sess_sync, (IMP *)&orig_ams_sess_sync, &g_h_ams_sess_sync);
    try_hook(false, "AMSMescalFairPlay", "signData:error:", "@@:@^@",
             (IMP)hook_ams_fp_sign, (IMP *)&orig_ams_fp_sign, &g_h_ams_fp_sign);
    try_hook(false, "SSVFairPlaySAPSession", "signatureWithData:error:", "@@:@^@",
             (IMP)hook_ssv_sig, (IMP *)&orig_ssv_sig, &g_h_ssv_sig);
    try_hook(false, "SSVFairPlaySAPSession", "signData:completionBlock:", "v@:@",
             (IMP)hook_ssv_async, (IMP *)&orig_ssv_async, &g_h_ssv_async);

    try_hook(true,  "ACDKeychain", "addItemWithServiceName:username:accessGroup:passwordData:options:error:", "v@:@@@@@^@",
             (IMP)hook_acd_add, (IMP *)&orig_acd_add, &g_h_acd_add);
    try_hook(true,  "ACDKeychain", "updateItemForServiceName:username:accessGroup:newValues:options:error:", "v@:@@@@@^@",
             (IMP)hook_acd_upd, (IMP *)&orig_acd_upd, &g_h_acd_upd);
    try_hook(true,  "ACDKeychainManager", "_keychainLock_addItem:forServiceName:username:accessGroup:accessibility:syncable:requiresTouchID:error:", NULL,
             (IMP)hook_acdm_add, (IMP *)&orig_acdm_add, &g_h_acdm_add);
    try_hook(true,  "ACDKeychainManager", "_setItem:forServiceName:username:accessGroup:accessibility:syncable:requiresTouchID:options:error:", NULL,
             (IMP)hook_acdm_set, (IMP *)&orig_acdm_set, &g_h_acdm_set);

    try_hook(false, "AMSURLSession", "dataTaskWithRequest:signpostID:completionHandler:", "@@:@Q",
             (IMP)hook_ams_dt_sp, (IMP *)&orig_ams_dt_sp, &g_h_ams_dt_sp);
    try_hook(false, "AMSURLSession", "dataTaskWithRequest:completionHandler:", "@@:@",
             (IMP)hook_ams_dt_ch, (IMP *)&orig_ams_dt_ch, &g_h_ams_dt_ch);
    try_hook(false, "AMSURLSession", "dataTaskWithRequest:", "@@:@",
             (IMP)hook_ams_dt, (IMP *)&orig_ams_dt, &g_h_ams_dt);
    try_hook(false, "AMSURLSession", "_prepareRequest:logUUID:", "@@:@@",
             (IMP)hook_ams_prep, (IMP *)&orig_ams_prep, &g_h_ams_prep);
    try_hook(true,  "AMSURLSession", "_taskFromSession:request:activity:", "@@:@@@",
             (IMP)hook_ams_task_from, (IMP *)&orig_ams_task_from, &g_h_ams_task_from);
    try_hook(false, "AMSURLSession", "createDataTaskWithRequest:signpostID:activity:dataTaskCreationCompletionHandler:requestCompletionHandler:", "v@:@Q@",
             (IMP)hook_ams_create_dt, (IMP *)&orig_ams_create_dt, &g_h_ams_create_dt);

    try_hook(false, "ACAccount", "ams_setStorefront:forMediaType:", "v@:@@",
             (IMP)hook_ac_set_sf_mt, (IMP *)&orig_ac_set_sf_mt, &g_h_ac_set_sf_mt);
    try_hook(false, "ACAccount", "ams_setStorefront:", "v@:@",
             (IMP)hook_ac_set_sf, (IMP *)&orig_ac_set_sf, &g_h_ac_set_sf);
    try_hook(false, "NSHTTPURLResponse", "valueForHTTPHeaderField:", "@@:@",
             (IMP)hook_http_val_hdr, (IMP *)&orig_http_val_hdr, &g_h_http_val_hdr);
    try_hook(false, "NSHTTPURLResponse", "allHeaderFields", "@@:",
             (IMP)hook_http_all_hdrs, (IMP *)&orig_http_all_hdrs, &g_h_http_all_hdrs);
    try_hook(false, "AMSURLProtocolHandler", "decodeMutableData:task:error:", "@@:@@^@",
             (IMP)hook_proto_decode, (IMP *)&orig_proto_decode, &g_h_proto_decode);
    try_hook(false, "AMSURLProtocolHandler", "decodeMutableData:task:completionHandler:", "v@:@@",
             (IMP)hook_proto_decode_async, (IMP *)&orig_proto_decode_async, &g_h_proto_decode_async);
    try_hook(false, "AMSURLSession", "URLSession:dataTask:didReceiveResponse:completionHandler:", "v@:@@@",
             (IMP)hook_did_recv_resp, (IMP *)&orig_did_recv_resp, &g_h_did_recv_resp);
    try_hook(true,  "AMSDevice", "hardwarePlatform", "@@:",
             (IMP)hook_hw_platform, (IMP *)&orig_hw_platform, &g_h_hw_platform);
    try_hook(true,  "AMSDevice", "deviceGUID", "@@:",
             (IMP)hook_device_guid, (IMP *)&orig_device_guid, &g_h_device_guid);
    try_hook(true,  "AMSAnisette", "_accountIDForType:account:", "Q@:q@",
             (IMP)hook_anisette_acct_id, (IMP *)&orig_anisette_acct_id, &g_h_anisette_acct_id);
    try_hook(false, "AMSURLRequestProperties", "reversePushType", "q@:",
             (IMP)hook_revpush_get, (IMP *)&orig_revpush_get, &g_h_revpush_get);
    try_hook(false, "AMSURLRequestProperties", "setReversePushType:", "v@:q",
             (IMP)hook_revpush_set, (IMP *)&orig_revpush_set, &g_h_revpush_set);
    try_hook(false, "AMSMediaTokenService", "getPrivateAccessToken:", "@@:@",
             (IMP)hook_pat_get, (IMP *)&orig_pat_get, &g_h_pat_get);
    try_hook(false, "AMSMediaTokenServiceBagProperties", "anonymousRateLimitingClientIds", "@@:",
             (IMP)hook_pat_ids, (IMP *)&orig_pat_ids, &g_h_pat_ids);
    try_hook(false, "AMSMediaTokenServiceBagProperties", "anonymousRateLimitingClientChallenges", "@@:",
             (IMP)hook_pat_chals, (IMP *)&orig_pat_chals, &g_h_pat_chals);
    try_hook(false, "AAAccountNotificationPlugin", "canSaveAccount:inStore:", NULL,
             (IMP)hook_aa_cansave, (IMP *)&orig_aa_cansave, &g_h_aa_cansave);
    if (strcmp(g_prog, "accountsd") == 0) {
        try_hook(false, "ACDServer", "accountStore:didSaveAccount:changeType:", "v@:@@i",
                 (IMP)hook_acd_did_save, (IMP *)&orig_acd_did_save, &g_h_acd_did_save);
    }

    os_unfair_lock_unlock(&g_hook_lock);
}

static void
on_image_added(const struct mach_header *mh, intptr_t slide)
{
    (void)mh;
    (void)slide;
    install_hooks();
}

__attribute__((constructor))
static void
sweet_mescal_init(void)
{
    const char *p = getprogname();
    g_prog = (p != NULL && p[0] != '\0') ? p : "?";
    if (strcmp(g_prog, "AppStore") == 0 ||
        strcmp(g_prog, "appstored") == 0 ||
        strcmp(g_prog, "itunesstored") == 0 ||
        strcmp(g_prog, "accountsd") == 0 ||
        strcmp(g_prog, "amsaccountsd") == 0 ||
        strcmp(g_prog, "akd") == 0) {
        g_enabled = true;
    }
    if (!g_enabled) return;
    os_log(OS_LOG_DEFAULT, "sweet-mescal[%{public}s]: loaded (pid=%d, uid=%u)",
           g_prog, (int)getpid(), (unsigned)getuid());
    install_hooks();
    _dyld_register_func_for_add_image(on_image_added);
}
