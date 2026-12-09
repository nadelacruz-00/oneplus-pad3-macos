// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "CameraClient.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, const char **argv) { @autoreleasepool {
    unsigned sensor = 0, frames = 1; BOOL status = NO, probe = NO; NSString *path = nil;
    for (int i=1; i<argc; ++i) {
        if (!strcmp(argv[i], "--status")) status = YES;
        else if (!strcmp(argv[i], "--probe")) probe = YES;
        else if ((!strcmp(argv[i], "--rear") || !strcmp(argv[i], "--front")) && i+1<argc) {
            sensor = !strcmp(argv[i], "--rear") ? kSm8750CameraRear : kSm8750CameraFront;
            path = @(argv[++i]);
        } else if (!strcmp(argv[i], "--frames") && i+1<argc) {
            char *end = NULL; errno = 0; unsigned long n = strtoul(argv[++i], &end, 10);
            if (errno || !end || *end || !n || n>UINT32_MAX) return 2;
            frames = (unsigned)n;
        } else { fprintf(stderr, "Usage: erhai-camera --status | --probe | --rear PNG | --front PNG [--frames N]\n"); return 2; }
    }
    if (!status && !probe && !sensor) return 2;
    CameraClient *client = [CameraClient new];
    if (![client open]) { fprintf(stderr,"Camera open: 0x%x\n",client.lastError); return 1; }
    if (status) {
        Sm8750CameraFrameInfo f = {0};
        if (![client status:&f]) { fprintf(stderr,"Camera status: 0x%x\n",client.lastError); return 1; }
        printf("version=%u level=%u status=%u sequence=%u sensor=%u size=%ux%u\n",f.version,f.level,f.status,f.sequence,f.sensor,f.width,f.height);
    }
    if (!probe && !sensor) return 0;
    // ABI 2 probe takes a real frame on each sensor and reports failure. It does
    // not claim to be a read-only survey or a chip-ID-only diagnostic.
    for (unsigned s = probe ? 1 : sensor; s <= (probe ? 2 : sensor); ++s) {
        [client close];
        if (![client open] || ![client start:s]) { fprintf(stderr,"Camera start: 0x%x\n",client.lastError); return 1; }
        NSBitmapImageRep *image = nil;
        for (unsigned n=0; n<(probe ? 1 : frames); ++n) {
            NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:10];
            do { image = [client frame]; }
            while (!image && client.lastError == kIOReturnTimeout && [deadline timeIntervalSinceNow] > 0);
            if (!image) { fprintf(stderr,"Camera frame: 0x%x\n",client.lastError); return 1; }
        }
        if (probe) printf("sensor=%u frame=%ldx%ld\n",s,(long)image.pixelsWide,(long)image.pixelsHigh);
        else {
            NSError *error = nil;
            NSData *data = [image representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
            if (!data || ![data writeToFile:path options:NSDataWritingAtomic error:&error]) {
                fprintf(stderr,"PNG save: %s\n",error.localizedDescription.UTF8String ?: "encoding failed"); return 1;
            }
        }
    }
    [client close]; return 0;
} }
