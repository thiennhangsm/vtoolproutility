//
// MCM.m — LSApplicationProxy data container (subset of worse_finder)
//

#import "MCM.h"
#import <objc/message.h>
#include <dlfcn.h>

static id ls_proxy(NSString *bundleID) {
    static Class proxyClass;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        dlopen("/System/Library/Frameworks/MobileCoreServices.framework/MobileCoreServices", RTLD_NOW);
        dlopen("/System/Library/PrivateFrameworks/MobileCoreServices.framework/MobileCoreServices", RTLD_NOW);
        proxyClass = NSClassFromString(@"LSApplicationProxy");
    });
    if (!proxyClass) return nil;
    SEL selector = NSSelectorFromString(@"applicationProxyForIdentifier:");
    if (![(id)proxyClass respondsToSelector:selector]) return nil;
    return ((id (*)(id, SEL, id))objc_msgSend)((id)proxyClass, selector, bundleID);
}

static id send_object(id object, NSString *selectorName) {
    SEL selector = NSSelectorFromString(selectorName);
    if (!object || ![object respondsToSelector:selector]) return nil;
    return ((id (*)(id, SEL))objc_msgSend)(object, selector);
}

NSString *wq_ls_container(NSString *bundleID) {
    id proxy = ls_proxy(bundleID);
    if (!proxy) return nil;
    id url = send_object(proxy, @"dataContainerURL");
    return [url isKindOfClass:[NSURL class]] ? [url path] : nil;
}