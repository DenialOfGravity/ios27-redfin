/*
 * appleid-construct.m — Materialize primary com.apple.account.AppleAccount from
 * an already-authenticated com.apple.account.idms account in Accounts3.sqlite
 * (iOS 27.3 USR-13, adapted from ios-redfin STR-10 with parentAccount = nil fix
 * from docs/learnings/ios16/siri.md L11 so assistantd never SIGABRTs).
 *
 * Env flags:
 *   APPLEID_RESET=1     — remove AppleAccount, idms, and AppleIDAuthentication rows and exit
 *   APPLEID_RESET_ALL=1 — same as APPLEID_RESET=1, plus remove iTunesStore rows
 *   APPLEID_DRYRUN=1    — inspect only, do not write
 *
 * Prints zero PII (only booleans, lengths, and status codes).
 */
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <stdlib.h>

static id msg0(id obj, const char *sel) {
    if (!obj) return nil;
    SEL s = sel_registerName(sel);
    if (![obj respondsToSelector:s]) return nil;
    return ((id (*)(id, SEL))objc_msgSend)(obj, s);
}

static id msg1(id obj, const char *sel, id arg) {
    if (!obj) return nil;
    SEL s = sel_registerName(sel);
    if (![obj respondsToSelector:s]) return nil;
    return ((id (*)(id, SEL, id))objc_msgSend)(obj, s, arg);
}

static BOOL msg0B(id obj, const char *sel) {
    if (!obj) return NO;
    SEL s = sel_registerName(sel);
    if (![obj respondsToSelector:s]) return NO;
    return ((BOOL (*)(id, SEL))objc_msgSend)(obj, s);
}

static void setId(id obj, const char *sel, id val) {
    if (!obj) return;
    SEL s = sel_registerName(sel);
    if (![obj respondsToSelector:s]) return;
    ((void (*)(id, SEL, id))objc_msgSend)(obj, s, val);
}

static void setB(id obj, const char *sel, BOOL val) {
    if (!obj) return;
    SEL s = sel_registerName(sel);
    if (![obj respondsToSelector:s]) return;
    ((void (*)(id, SEL, BOOL))objc_msgSend)(obj, s, val);
}

static NSArray *accountsOfType(id store, NSString *typeId) {
    id acctType = msg1(store, "accountTypeWithAccountTypeIdentifier:", typeId);
    if (!acctType) return @[];
    id list = msg1(store, "accountsWithAccountType:", acctType);
    return [list isKindOfClass:[NSArray class]] ? (NSArray *)list : @[];
}

static BOOL removeAccountSync(id store, id acct) {
    __block BOOL ok = NO;
    __block NSError *errOut = nil;
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    void (^cb)(BOOL, NSError *) = ^(BOOL success, NSError *err) {
        ok = success;
        errOut = err;
        dispatch_semaphore_signal(sem);
    };
    SEL s = sel_registerName("removeAccount:withCompletionHandler:");
    ((void (*)(id, SEL, id, id))objc_msgSend)(store, s, acct, cb);
    dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 15 * NSEC_PER_SEC));
    if (!ok) {
        printf("  remove failed: %s\n", errOut ? [[errOut description] UTF8String] : "(timeout)");
    }
    return ok;
}

static BOOL saveAccountSync(id store, id acct, const char *label) {
    __block BOOL ok = NO;
    __block NSError *errOut = nil;
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    void (^cb)(BOOL, NSError *) = ^(BOOL success, NSError *err) {
        ok = success;
        errOut = err;
        dispatch_semaphore_signal(sem);
    };
    SEL sDoVerify = sel_registerName("saveAccount:withDataclassActions:doVerify:completion:");
    SEL sVerified = sel_registerName("saveVerifiedAccount:withCompletionHandler:");
    SEL sBasic    = sel_registerName("saveAccount:withCompletionHandler:");

    if ([store respondsToSelector:sDoVerify]) {
        printf("  saving (%s) via saveAccount:withDataclassActions:doVerify:NO...\n", label);
        ((void (*)(id, SEL, id, id, BOOL, id))objc_msgSend)(store, sDoVerify, acct, nil, NO, cb);
    } else if ([store respondsToSelector:sVerified]) {
        printf("  saving (%s) via saveVerifiedAccount...\n", label);
        ((void (*)(id, SEL, id, id))objc_msgSend)(store, sVerified, acct, cb);
    } else {
        printf("  saving (%s) via saveAccount...\n", label);
        ((void (*)(id, SEL, id, id))objc_msgSend)(store, sBasic, acct, cb);
    }
    long rc = dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC));
    if (rc != 0) {
        printf("  save (%s): TIMEOUT\n", label);
        return NO;
    }
    if (ok) {
        printf("  save (%s): OK\n", label);
    } else {
        printf("  save (%s): FAILED err=%s\n", label,
               errOut ? [[errOut description] UTF8String] : "(nil)");
    }
    return ok;
}

int main(void) {
    @autoreleasepool {
        setvbuf(stdout, NULL, _IOLBF, 0);
        dlopen("/System/Library/Frameworks/Accounts.framework/Accounts", RTLD_NOW);
        dlopen("/System/Library/PrivateFrameworks/AppleAccount.framework/AppleAccount", RTLD_NOW);
        dlopen("/System/Library/PrivateFrameworks/AuthKit.framework/AuthKit", RTLD_NOW);

        Class clsStore = objc_getClass("ACAccountStore");
        Class clsAcct  = objc_getClass("ACAccount");
        if (!clsStore || !clsAcct) {
            printf("ERROR: missing ACAccountStore/ACAccount classes\n");
            return 1;
        }
        id store = [[clsStore alloc] init];
        if (!store) {
            printf("ERROR: failed to init ACAccountStore\n");
            return 1;
        }

        if (getenv("APPLEID_RESET") || getenv("APPLEID_RESET_ALL")) {
            BOOL resetAll = (getenv("APPLEID_RESET_ALL") != NULL);
            NSArray *types = resetAll
                ? @[ @"com.apple.account.AppleAccount",
                     @"com.apple.account.idms",
                     @"com.apple.account.AppleIDAuthentication",
                     @"com.apple.account.iTunesStore" ]
                : @[ @"com.apple.account.AppleAccount",
                     @"com.apple.account.idms",
                     @"com.apple.account.AppleIDAuthentication" ];
            for (NSString *tid in types) {
                NSArray *list = accountsOfType(store, tid);
                printf("RESET: found %lu %s\n", (unsigned long)list.count, tid.UTF8String);
                for (id a in list) {
                    BOOL ok = removeAccountSync(store, a);
                    printf("  removed %s ok=%d\n", tid.UTF8String, (int)ok);
                }
            }
            return 0;
        }

        NSArray *idmsList = accountsOfType(store, @"com.apple.account.idms");
        NSArray *authList = accountsOfType(store, @"com.apple.account.AppleIDAuthentication");
        NSArray *aaList   = accountsOfType(store, @"com.apple.account.AppleAccount");
        printf("found: idms=%lu AppleIDAuth=%lu AppleAccount=%lu\n",
               (unsigned long)idmsList.count,
               (unsigned long)authList.count,
               (unsigned long)aaList.count);

        if (idmsList.count == 0) {
            printf("not signed in (no idms account)\n");
            return 2;
        }
        id idms = idmsList[0];
        NSString *username = msg0(idms, "username");
        NSString *altDSID  = msg0(idms, "aa_altDSID") ?: msg1(idms, "accountPropertyForKey:", @"altDSID");
        id dsid            = msg0(idms, "dmc_DSID")
                          ?: msg1(idms, "accountPropertyForKey:", @"DSID")
                          ?: msg1(idms, "accountPropertyForKey:", @"personID");
        NSString *first    = msg0(idms, "aa_firstName") ?: msg1(idms, "accountPropertyForKey:", @"firstName");
        NSString *last     = msg0(idms, "aa_lastName")  ?: msg1(idms, "accountPropertyForKey:", @"lastName");

        printf("idms fields: userLen=%lu altDSIDLen=%lu hasDSID=%d firstLen=%lu lastLen=%lu\n",
               (unsigned long)username.length,
               (unsigned long)altDSID.length,
               dsid != nil ? 1 : 0,
               (unsigned long)first.length,
               (unsigned long)last.length);

        if (username.length == 0 || altDSID.length == 0) {
            printf("ERROR: idms missing username or altDSID\n");
            return 3;
        }

        if (getenv("APPLEID_DRYRUN")) {
            printf("DRYRUN: stopping before write\n");
            return 0;
        }

        id aa = nil;
        const char *mode = "create";
        if (aaList.count > 0) {
            aa = aaList[0];
            mode = "rewire";
            BOOL isPrim = msg0B(aa, "aa_isPrimaryAccount");
            BOOL isVis  = msg0B(aa, "isVisible");
            BOOL isAuth = msg0B(aa, "isAuthenticated");
            id parent   = msg0(aa, "parentAccount");
            printf("existing AppleAccount: primary=%d vis=%d auth=%d hasParent=%d\n",
                   (int)isPrim, (int)isVis, (int)isAuth, parent != nil ? 1 : 0);
        } else {
            id aaType = msg1(store, "accountTypeWithAccountTypeIdentifier:", @"com.apple.account.AppleAccount");
            if (!aaType) {
                printf("ERROR: no com.apple.account.AppleAccount type\n");
                return 4;
            }
            aa = msg1([clsAcct alloc], "initWithAccountType:", aaType);
            if (!aa) {
                printf("ERROR: failed to alloc AppleAccount\n");
                return 5;
            }
        }

        /* IMPORTANT: keep parentAccount = nil so assistantd does not SIGABRT on dataclass enable */
        setId(aa, "setParentAccount:", nil);
        setId(aa, "setUsername:", username);
        setId(aa, "_aa_setAltDSID:", altDSID);
        setB(aa,  "setActive:", YES);
        setB(aa,  "aa_setPrimaryAccount:", YES);
        if (first.length > 0) setId(aa, "aa_setFirstName:", first);
        if (last.length > 0)  setId(aa, "aa_setLastName:", last);
        if (dsid) {
            NSString *dsidStr = [dsid description];
            setId(aa, "setDSID:", dsidStr);
            SEL sProp = sel_registerName("setAccountProperty:forKey:");
            if ([aa respondsToSelector:sProp]) {
                ((void (*)(id, SEL, id, id))objc_msgSend)(aa, sProp, dsidStr, @"personID");
            }
        }
        setB(aa,  "setAuthenticated:", YES);
        setB(aa,  "setVisible:", YES);
        setId(aa, "_aa_setPrimaryEmail:", username);
        setB(aa,  "aa_setPrimaryEmailVerified:", YES);

        BOOL ok = saveAccountSync(store, aa, mode);
        return ok ? 0 : 6;
    }
}
