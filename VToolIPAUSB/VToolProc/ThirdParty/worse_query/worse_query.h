//
//  worse_query.h

#ifndef worse_query_h
#define worse_query_h

#import <Foundation/Foundation.h>
#include <stdint.h>
#include <stdbool.h>

int64_t worse_query(NSString *path, NSString *group, bool alt_flags, bool create_dir);
int64_t worse_query_with_flags(NSString *path, NSString *group, uint64_t flags, bool create_dir);
/// Tries iOS 27.2 (0x8100000000) then legacy flag sets.
int64_t worse_query_auto(NSString *path, NSString *group, bool create_dir);
int64_t worse_query_class13_systemgroup(NSString *systemGroupId);
/// MCM class 2 (app data container) + Caches symlink — no App Group path.
int64_t worse_query_class2_auto(NSString *target, bool create_dir);
void worse_query_release(int64_t handle);

#endif /* worse_query_h */