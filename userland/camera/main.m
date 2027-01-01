// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "CameraClient.h"
#include "ErhaiCameraIsp.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
int main(int argc, const char **argv) { @autoreleasepool {
    unsigned sensor = 0, frames = 1, lens = kSm8750CameraLensKeep; BOOL probe = NO; NSString *path = nil;
    for (int i=1; i<argc; ++i) {
        if (!strcmp(argv[i], "--probe")) probe = YES;
        else if ((!strcmp(argv[i], "--rear") || !strcmp(argv[i], "--front")) && i+1<argc) {
            sensor = !strcmp(argv[i], "--rear") ? kSm8750CameraRear : kSm8750CameraFront;
            path = @(argv[++i]);
        } else if (!strcmp(argv[i], "--frames") && i+1<argc) {
            char *end = NULL; errno = 0; unsigned long n = strtoul(argv[++i], &end, 10);
            if (errno || !end || *end || !n || n>UINT32_MAX) return 2;
            frames = (unsigned)n;
        } else if (!strcmp(argv[i], "--lens") && i+1<argc) {
            char *end = NULL; errno = 0; unsigned long n = strtoul(argv[++i], &end, 10);
            if (errno || !end || *end || n>1023) return 2;
            lens = (unsigned)n;
        } else { fprintf(stderr, "Usage: sudo erhai-camera --probe | --rear PNG | --front PNG [--frames N] [--lens 0-1023]\n"); return 2; }
    }
    if (!probe && !sensor) return 2;
    CameraClient *client = [CameraClient new];
    if (![client open]) { fprintf(stderr,"Camera open: 0x%x\n",client.lastError); return 1; }
    // The probe takes a real frame on each of the board's sensors and reports failure. It does
    // not claim to be a read-only survey or a chip-ID-only diagnostic.
    for (unsigned s = probe ? kSm8750CameraRear : sensor; s <= (probe ? kSm8750CameraFront : sensor); ++s) {
        if (probe && !erhaiIspOptics(s)) continue;
        [client close];
        const uint64_t opened = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        if (![client open] || ![client start:s]) { fprintf(stderr,"Camera start: 0x%x\n",client.lastError); return 1; }
        NSBitmapImageRep *image = nil; Sm8750CameraLiveLensState at = {0};
        client.fixedLens = lens != kSm8750CameraLensKeep;
        uint32_t searches = 0; BOOL searching = NO; double from = 0;
        if (lens != kSm8750CameraLensKeep && ![client lens:lens state:&at]) { fprintf(stderr,"Camera lens: 0x%x\n",client.lastError); return 1; }
        for (unsigned n=0; n<(probe ? 1 : frames); ++n) {
            NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:10];
            do { image = [client frame]; }
            while (!image && client.lastError == kIOReturnTimeout && [deadline timeIntervalSinceNow] > 0);
            if (!image) { fprintf(stderr,"Camera frame: 0x%x\n",client.lastError); return 1; }
            const ErhaiFocus *f = client.focus; const double ms = (clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-opened)/1e6;
            if (!n) printf("first frame at %.0f ms\n", ms);
            const BOOL now = f->state != kErhaiFocusOff && f->state != kErhaiFocusHeld;
            if (now && !searching) from = ms;
            if (f->scans != searches) printf("focus %u: %.0f-%.0f ms position=%u sharpness=%.4f\n", f->scans, from, ms, f->want, f->sharpness);
            searching = now; searches = f->scans;
        }
        if (s == kSm8750CameraRear && [client lens:kSm8750CameraLensKeep state:&at])
            printf("lens state=%u position=%u moves=%u stored=%02x%02x,%02x%02x,%02x%02x\n", at.state, at.position, at.moves,
                   at.stored[0], at.stored[1], at.stored[2], at.stored[3], at.stored[4], at.stored[5]);
        if (searches) printf("focus searches=%u sharpness=%.4f cpu=%.0f us/frame\n", searches, client.focus->sharpness, client.focusNs/1e3/frames);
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
