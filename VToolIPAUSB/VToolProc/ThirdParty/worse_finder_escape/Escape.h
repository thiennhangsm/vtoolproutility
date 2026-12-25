// GPL-3.0 — ported from https://github.com/melvinsh/worse_finder (worse_query technique)
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

NSArray<NSString *> *wq_entitled_groups(void);
NSString * _Nullable wq_app_group(void);
NSString * _Nullable wq_last_error(void);
int64_t wq_grant(NSString *target, NSString *group, BOOL alt_flags);
void wq_release(int64_t handle);
NSArray<NSString *> * _Nullable wq_pathleak(NSString *path, uint64_t max_inode);
uint64_t wq_baseline_inode(void);

NS_ASSUME_NONNULL_END