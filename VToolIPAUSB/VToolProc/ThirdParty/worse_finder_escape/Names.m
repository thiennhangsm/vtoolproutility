//
// Names.m — container metadata (subset of worse_finder)
//

#import "Names.h"
#include <sys/xattr.h>

NSString *wq_container_identifier(NSString *path) {
    char buffer[512];
    ssize_t length = getxattr(path.fileSystemRepresentation,
                              "com.apple.containermanager.identifier",
                              buffer, sizeof(buffer) - 1, 0, 0);
    if (length > 0) {
        buffer[length] = 0;
        return [NSString stringWithUTF8String:buffer];
    }

    NSString *meta = [path stringByAppendingPathComponent:
                      @".com.apple.mobile_container_manager.metadata.plist"];
    NSDictionary *plist = [NSDictionary dictionaryWithContentsOfFile:meta];
    NSString *identifier = plist[@"MCMMetadataIdentifier"];
    return [identifier isKindOfClass:[NSString class]] ? identifier : nil;
}