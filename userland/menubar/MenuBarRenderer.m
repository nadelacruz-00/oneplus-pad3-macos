// SPDX-License-Identifier: BSD-2-Clause-Patent
// Retina vector template NSImage renderer for the ErhaiStatus menu bar item.
// Draws pure black with calibrated alpha levels on a template = YES canvas so
// macOS NSStatusBarButton automatically adapts to dark/light menu bars and
// pressed highlight states without colour mismatches.
#import "MenuBarRenderer.h"
#import "StatusFormat.h"
#include <math.h>
#include <string.h>

static NSString *LBar(NSString *key) {
    return NSLocalizedString(key, nil);
}

static NSString *const kCreatorHandle = @"yzddmr6";
static const CGFloat kBarHeight       = 22.0;
static const CGFloat kOuterMarginX    = 4.0;
static const CGFloat kStackedGapX     = 7.0;
static const CGFloat kSingleLineGapX  = 8.0;

static const CGFloat kColWidthNet     = 64.0;
static const CGFloat kColWidthCpu     = 32.0;
static const CGFloat kColWidthMem     = 32.0;
static const CGFloat kColWidthPower   = 38.0;

static NSFont *roundedSemiboldFont(CGFloat size) {
    NSFont *base = [NSFont systemFontOfSize:size weight:NSFontWeightSemibold];
    NSFontDescriptor *rounded = [base.fontDescriptor fontDescriptorWithDesign:NSFontDescriptorSystemDesignRounded];
    if (rounded) {
        NSFont *f = [NSFont fontWithDescriptor:rounded size:size];
        if (f) return f;
    }
    return base;
}

static uint64_t effectiveBarPowerMw(ErhaiPowerSample power) {
    if (power.online) {
        if (power.systemPowerInMw > 0) return power.systemPowerInMw;
        if (power.batteryPowerMw > 0) return (uint64_t)power.batteryPowerMw;
        if (power.adapterWatts > 0) return (uint64_t)power.adapterWatts * 1000ULL;
        return 0;
    }
    if (power.systemLoadMw > 0) return power.systemLoadMw;
    if (power.batteryPowerMw != 0) {
        return (uint64_t)(power.batteryPowerMw < 0 ? -power.batteryPowerMw : power.batteryPowerMw);
    }
    if (power.voltageMv > 0 && power.amperageMa != 0) {
        int64_t ma = power.amperageMa < 0 ? -(int64_t)power.amperageMa : (int64_t)power.amperageMa;
        return (uint64_t)((int64_t)power.voltageMv * ma / 1000);
    }
    return 0;
}

static NSString *formatBarPowerString(ErhaiPowerSample power) {
    if (!power.valid) return @"--";
    uint64_t mw = effectiveBarPowerMw(power);
    int deciwatts = (int)llround((double)mw / 100.0);
    if (deciwatts < 100) {
        return [NSString stringWithFormat:@"%.1fW", (double)deciwatts / 10.0];
    }
    return [NSString stringWithFormat:@"%dW", (deciwatts + 5) / 10];
}

static NSString *barPowerMicroLabel(ErhaiPowerSample power) {
    if (power.online) {
        return power.charging ? LBar(@"bar.micro.charging") : LBar(@"bar.micro.external");
    }
    return LBar(@"bar.micro.battery");
}

static void drawRightAlignedText(NSString *text, NSDictionary<NSAttributedStringKey, id> *attrs,
                                 CGFloat rightX, CGFloat y) {
    NSSize sz = [text sizeWithAttributes:attrs];
    [text drawAtPoint:NSMakePoint(rightX - sz.width, y) withAttributes:attrs];
}

static void drawRightAlignedMicroLabel(NSString *text, NSDictionary<NSAttributedStringKey, id> *attrs,
                                       CGFloat rightX) {
    NSSize sz = [text sizeWithAttributes:attrs];
    CGFloat topY = fmax(0.0, round(9.5 - sz.height));
    [text drawAtPoint:NSMakePoint(rightX - sz.width, topY) withAttributes:attrs];
}

static void drawCenteredSingleLabel(NSString *text, NSDictionary<NSAttributedStringKey, id> *attrs,
                                    CGFloat leftX) {
    NSSize sz = [text sizeWithAttributes:attrs];
    CGFloat y = (kBarHeight - sz.height) * 0.5;
    [text drawAtPoint:NSMakePoint(leftX, y) withAttributes:attrs];
}

@implementation ErhaiMenuBarRenderer {
    NSFont *_pillFont;
    NSFont *_microFont;
    NSFont *_stackedValueFont;
    NSFont *_stackedNetFont;
    NSFont *_singleLabelFont;
    NSFont *_singleValueFont;
    NSImage *_boltSingleIcon;
    NSImage *_fallbackGaugeIcon;
}

- (instancetype)init {
    self = [super init];
    if (!self) return nil;

    _pillFont = roundedSemiboldFont(10.5);
    _microFont = [NSFont systemFontOfSize:7.5 weight:NSFontWeightBold];
    _stackedValueFont = [NSFont monospacedDigitSystemFontOfSize:10.0 weight:NSFontWeightSemibold];
    _stackedNetFont = [NSFont monospacedDigitSystemFontOfSize:8.5 weight:NSFontWeightSemibold];
    _singleLabelFont = [NSFont systemFontOfSize:11.0 weight:NSFontWeightMedium];
    _singleValueFont = [NSFont monospacedDigitSystemFontOfSize:12.0 weight:NSFontWeightMedium];

    NSImageSymbolConfiguration *boltCfg =
        [NSImageSymbolConfiguration configurationWithPointSize:10.5
                                                        weight:NSFontWeightMedium
                                                         scale:NSImageSymbolScaleSmall];
    _boltSingleIcon = [[NSImage imageWithSystemSymbolName:@"bolt.fill" accessibilityDescription:nil]
                       imageWithSymbolConfiguration:boltCfg];
    _boltSingleIcon.template = YES;

    CGFloat barSize = [NSFont menuBarFontOfSize:0].pointSize;
    if (barSize <= 0.0) barSize = 13.0;
    NSImageSymbolConfiguration *symCfg =
        [NSImageSymbolConfiguration configurationWithPointSize:barSize
                                                        weight:NSFontWeightRegular
                                                         scale:NSImageSymbolScaleMedium];
    _fallbackGaugeIcon = [[NSImage imageWithSystemSymbolName:@"gauge.with.dots.needle.33percent"
                                     accessibilityDescription:@"ErhaiStatus"]
                          imageWithSymbolConfiguration:symCfg];
    _fallbackGaugeIcon.template = YES;
    return self;
}

- (BOOL)shouldShowPowerForPrefs:(ErhaiStatusPrefs)prefs power:(ErhaiPowerSample)power {
    return prefs.showPower && (power.online || prefs.showPowerOnBattery);
}

- (NSString *)signatureForPrefs:(ErhaiStatusPrefs)prefs
                            cpu:(ErhaiCpuSample)cpu
                         memory:(ErhaiMemSample)mem
                        network:(ErhaiNetSample)net
                          power:(ErhaiPowerSample)power {
    char rxBuf[24] = "0 KB/s";
    char txBuf[24] = "0 KB/s";
    if (prefs.showBarNetwork && net.valid) {
        erhai_format_net_rate(net.rxBytesPerSec, rxBuf, sizeof(rxBuf));
        erhai_format_net_rate(net.txBytesPerSec, txBuf, sizeof(txBuf));
    }
    int cpuPct = (prefs.showCpu && cpu.valid) ? (int)llround(erhai_clamp_percent(cpu.totalPercent)) : -1;
    int memPct = (prefs.showMemory && mem.valid) ? (int)llround(erhai_clamp_percent(mem.usedPercent)) : -1;
    BOOL showPwr = [self shouldShowPowerForPrefs:prefs power:power];
    NSString *pwrLbl = showPwr ? barPowerMicroLabel(power) : @"";
    NSString *pwrVal = showPwr ? formatBarPowerString(power) : @"";

    return [NSString stringWithFormat:@"S%d|I%d|N%d:%s:%s|C%d:%d|M%d:%d|P%d:%d:%@:%@",
            prefs.barCompactStacked ? 1 : 0,
            prefs.showBarIdentity ? 1 : 0,
            prefs.showBarNetwork ? 1 : 0, rxBuf, txBuf,
            prefs.showCpu ? 1 : 0, cpuPct,
            prefs.showMemory ? 1 : 0, memPct,
            showPwr ? 1 : 0, power.online ? 1 : 0, pwrLbl, pwrVal];
}

- (CGFloat)identityPillWidth {
    NSSize textSz = [kCreatorHandle sizeWithAttributes:@{ NSFontAttributeName: _pillFont }];
    return ceil(textSz.width) + 12.0;
}

- (void)drawIdentityPillAtX:(CGFloat)x width:(CGFloat)pillWidth {
    NSRect pillRect = NSMakeRect(x + 0.5, 3.0, pillWidth - 1.0, 16.0);
    NSBezierPath *pillPath = [NSBezierPath bezierPathWithRoundedRect:pillRect xRadius:5.0 yRadius:5.0];
    [[NSColor colorWithWhite:0.0 alpha:0.13] setFill];
    [pillPath fill];
    pillPath.lineWidth = 1.0;
    [[NSColor colorWithWhite:0.0 alpha:0.28] setStroke];
    [pillPath stroke];

    NSDictionary<NSAttributedStringKey, id> *attrs = @{
        NSFontAttributeName: _pillFont,
        NSForegroundColorAttributeName: [NSColor colorWithWhite:0.0 alpha:0.95],
    };
    NSSize textSz = [kCreatorHandle sizeWithAttributes:attrs];
    CGFloat tx = x + (pillWidth - textSz.width) * 0.5;
    CGFloat ty = 3.0 + (16.0 - textSz.height) * 0.5;
    [kCreatorHandle drawAtPoint:NSMakePoint(tx, ty) withAttributes:attrs];
}

- (NSImage *)renderImageForPrefs:(ErhaiStatusPrefs)prefs
                             cpu:(ErhaiCpuSample)cpu
                          memory:(ErhaiMemSample)mem
                         network:(ErhaiNetSample)net
                           power:(ErhaiPowerSample)power {
    BOOL showPowerNow = [self shouldShowPowerForPrefs:prefs power:power];
    BOOL anyItem = prefs.showBarIdentity || prefs.showBarNetwork || prefs.showCpu ||
                   prefs.showMemory || showPowerNow;
    if (!anyItem) {
        if (_fallbackGaugeIcon) return _fallbackGaugeIcon;
        NSImage *dot = [NSImage imageWithSize:NSMakeSize(18.0, kBarHeight)
                                      flipped:YES
                               drawingHandler:^BOOL(NSRect dstRect) {
            (void)dstRect;
            NSBezierPath *p = [NSBezierPath bezierPathWithOvalInRect:NSMakeRect(5.0, 7.0, 8.0, 8.0)];
            [[NSColor colorWithWhite:0.0 alpha:0.90] setFill];
            [p fill];
            return YES;
        }];
        dot.template = YES;
        return dot;
    }

    char rxBuf[24] = "0 KB/s";
    char txBuf[24] = "0 KB/s";
    if (net.valid) {
        erhai_format_net_rate(net.rxBytesPerSec, rxBuf, sizeof(rxBuf));
        erhai_format_net_rate(net.txBytesPerSec, txBuf, sizeof(txBuf));
    }
    NSString *rxText = [NSString stringWithUTF8String:rxBuf];
    NSString *txText = [NSString stringWithUTF8String:txBuf];
    BOOL rxIdle = (strcmp(rxBuf, "0 KB/s") == 0);
    BOOL txIdle = (strcmp(txBuf, "0 KB/s") == 0);

    NSString *cpuStr = cpu.valid
        ? [NSString stringWithFormat:@"%d%%", (int)llround(erhai_clamp_percent(cpu.totalPercent))]
        : @"--";
    NSString *memStr = mem.valid
        ? [NSString stringWithFormat:@"%d%%", (int)llround(erhai_clamp_percent(mem.usedPercent))]
        : @"--";
    NSString *cpuMicro = LBar(@"bar.micro.cpu");
    NSString *memMicro = LBar(@"bar.micro.mem");
    NSString *pwrMicro = barPowerMicroLabel(power);
    NSString *pwrStr = formatBarPowerString(power);

    CGFloat pillW = prefs.showBarIdentity ? [self identityPillWidth] : 0.0;

    if (prefs.barCompactStacked) {
        return [self renderCompactStackedWithPrefs:prefs
                                             pillW:pillW
                                            rxText:rxText
                                            txText:txText
                                            rxIdle:rxIdle
                                            txIdle:txIdle
                                          cpuMicro:cpuMicro
                                            cpuStr:cpuStr
                                          memMicro:memMicro
                                            memStr:memStr
                                      showPowerNow:showPowerNow
                                          pwrMicro:pwrMicro
                                            pwrStr:pwrStr];
    }

    return [self renderSingleLineWithPrefs:prefs
                                     pillW:pillW
                                    rxText:rxText
                                    rxIdle:rxIdle
                                  cpuMicro:cpuMicro
                                    cpuStr:cpuStr
                                  memMicro:memMicro
                                    memStr:memStr
                              showPowerNow:showPowerNow
                                     power:power
                                    pwrStr:pwrStr];
}

- (NSImage *)renderCompactStackedWithPrefs:(ErhaiStatusPrefs)prefs
                                     pillW:(CGFloat)pillW
                                    rxText:(NSString *)rxText
                                    txText:(NSString *)txText
                                    rxIdle:(BOOL)rxIdle
                                    txIdle:(BOOL)txIdle
                                  cpuMicro:(NSString *)cpuMicro
                                    cpuStr:(NSString *)cpuStr
                                  memMicro:(NSString *)memMicro
                                    memStr:(NSString *)memStr
                              showPowerNow:(BOOL)showPowerNow
                                  pwrMicro:(NSString *)pwrMicro
                                    pwrStr:(NSString *)pwrStr {
    CGFloat x = kOuterMarginX;
    unsigned cols = 0;
    if (prefs.showBarIdentity) { x += pillW; ++cols; }
    if (prefs.showBarNetwork)  { if (cols++) x += kStackedGapX; x += kColWidthNet; }
    if (prefs.showCpu)         { if (cols++) x += kStackedGapX; x += kColWidthCpu; }
    if (prefs.showMemory)      { if (cols++) x += kStackedGapX; x += kColWidthMem; }
    if (showPowerNow)          { if (cols++) x += kStackedGapX; x += kColWidthPower; }
    CGFloat totalWidth = ceil(x + kOuterMarginX);

    NSFont *microFont = _microFont;
    NSFont *valFont = _stackedValueFont;
    NSFont *netFont = _stackedNetFont;

    NSImage *img = [NSImage imageWithSize:NSMakeSize(totalWidth, kBarHeight)
                                  flipped:YES
                           drawingHandler:^BOOL(NSRect dstRect) {
        (void)dstRect;
        NSDictionary<NSAttributedStringKey, id> *microAttrs = @{
            NSFontAttributeName: microFont,
            NSForegroundColorAttributeName: [NSColor colorWithWhite:0.0 alpha:0.58],
        };
        NSDictionary<NSAttributedStringKey, id> *valAttrs = @{
            NSFontAttributeName: valFont,
            NSForegroundColorAttributeName: [NSColor colorWithWhite:0.0 alpha:0.95],
        };
        NSDictionary<NSAttributedStringKey, id> *netActiveAttrs = @{
            NSFontAttributeName: netFont,
            NSForegroundColorAttributeName: [NSColor colorWithWhite:0.0 alpha:0.95],
        };
        NSDictionary<NSAttributedStringKey, id> *netIdleAttrs = @{
            NSFontAttributeName: netFont,
            NSForegroundColorAttributeName: [NSColor colorWithWhite:0.0 alpha:0.55],
        };

        CGFloat curX = kOuterMarginX;
        unsigned drawn = 0;

        if (prefs.showBarIdentity) {
            [self drawIdentityPillAtX:curX width:pillW];
            curX += pillW;
            ++drawn;
        }
        if (prefs.showBarNetwork) {
            if (drawn++) curX += kStackedGapX;
            CGFloat rightEdge = curX + kColWidthNet;
            NSString *upLine = [NSString stringWithFormat:@"↑ %@", txText];
            NSString *dnLine = [NSString stringWithFormat:@"↓ %@", rxText];
            drawRightAlignedText(upLine, txIdle ? netIdleAttrs : netActiveAttrs, rightEdge, 1.0);
            drawRightAlignedText(dnLine, rxIdle ? netIdleAttrs : netActiveAttrs, rightEdge, 11.0);
            curX += kColWidthNet;
        }
        if (prefs.showCpu) {
            if (drawn++) curX += kStackedGapX;
            CGFloat rightEdge = curX + kColWidthCpu;
            drawRightAlignedMicroLabel(cpuMicro, microAttrs, rightEdge);
            drawRightAlignedText(cpuStr, valAttrs, rightEdge, 10.0);
            curX += kColWidthCpu;
        }
        if (prefs.showMemory) {
            if (drawn++) curX += kStackedGapX;
            CGFloat rightEdge = curX + kColWidthMem;
            drawRightAlignedMicroLabel(memMicro, microAttrs, rightEdge);
            drawRightAlignedText(memStr, valAttrs, rightEdge, 10.0);
            curX += kColWidthMem;
        }
        if (showPowerNow) {
            if (drawn++) curX += kStackedGapX;
            CGFloat rightEdge = curX + kColWidthPower;
            drawRightAlignedMicroLabel(pwrMicro, microAttrs, rightEdge);
            drawRightAlignedText(pwrStr, valAttrs, rightEdge, 10.0);
        }
        return YES;
    }];
    img.template = YES;
    return img;
}

- (NSImage *)renderSingleLineWithPrefs:(ErhaiStatusPrefs)prefs
                                 pillW:(CGFloat)pillW
                                rxText:(NSString *)rxText
                                rxIdle:(BOOL)rxIdle
                              cpuMicro:(NSString *)cpuMicro
                                cpuStr:(NSString *)cpuStr
                              memMicro:(NSString *)memMicro
                                memStr:(NSString *)memStr
                          showPowerNow:(BOOL)showPowerNow
                                 power:(ErhaiPowerSample)power
                                pwrStr:(NSString *)pwrStr {
    NSDictionary<NSAttributedStringKey, id> *lblAttrs = @{
        NSFontAttributeName: _singleLabelFont,
        NSForegroundColorAttributeName: [NSColor colorWithWhite:0.0 alpha:0.60],
    };
    NSDictionary<NSAttributedStringKey, id> *valAttrs = @{
        NSFontAttributeName: _singleValueFont,
        NSForegroundColorAttributeName: [NSColor colorWithWhite:0.0 alpha:0.95],
    };
    NSDictionary<NSAttributedStringKey, id> *idleValAttrs = @{
        NSFontAttributeName: _singleValueFont,
        NSForegroundColorAttributeName: [NSColor colorWithWhite:0.0 alpha:0.55],
    };

    const CGFloat netSlotW = 76.0;
    const CGFloat pctValW = 36.0;
    const CGFloat pwrValW = 38.0;
    CGFloat cpuLblW = ceil([cpuMicro sizeWithAttributes:lblAttrs].width);
    CGFloat memLblW = ceil([memMicro sizeWithAttributes:lblAttrs].width);
    NSString *battLbl = LBar(@"bar.micro.battery");
    NSImage *boltIcon = _boltSingleIcon;
    CGFloat pwrLblW = (power.online && boltIcon)
        ? ceil(boltIcon.size.width)
        : ceil([battLbl sizeWithAttributes:lblAttrs].width);

    CGFloat cpuSlotW = cpuLblW + 3.0 + pctValW;
    CGFloat memSlotW = memLblW + 3.0 + pctValW;
    CGFloat pwrSlotW = pwrLblW + 3.0 + pwrValW;

    CGFloat x = kOuterMarginX;
    unsigned cols = 0;
    if (prefs.showBarIdentity) { x += pillW; ++cols; }
    if (prefs.showBarNetwork)  { if (cols++) x += kSingleLineGapX; x += netSlotW; }
    if (prefs.showCpu)         { if (cols++) x += kSingleLineGapX; x += cpuSlotW; }
    if (prefs.showMemory)      { if (cols++) x += kSingleLineGapX; x += memSlotW; }
    if (showPowerNow)          { if (cols++) x += kSingleLineGapX; x += pwrSlotW; }
    CGFloat totalWidth = ceil(x + kOuterMarginX);

    CGFloat valH = [@"99%" sizeWithAttributes:valAttrs].height;
    CGFloat valY = (kBarHeight - valH) * 0.5;

    NSImage *img = [NSImage imageWithSize:NSMakeSize(totalWidth, kBarHeight)
                                  flipped:YES
                           drawingHandler:^BOOL(NSRect dstRect) {
        (void)dstRect;
        CGFloat curX = kOuterMarginX;
        unsigned drawn = 0;

        if (prefs.showBarIdentity) {
            [self drawIdentityPillAtX:curX width:pillW];
            curX += pillW;
            ++drawn;
        }
        if (prefs.showBarNetwork) {
            if (drawn++) curX += kSingleLineGapX;
            drawCenteredSingleLabel(@"↓", lblAttrs, curX);
            drawRightAlignedText(rxText, rxIdle ? idleValAttrs : valAttrs, curX + netSlotW, valY);
            curX += netSlotW;
        }
        if (prefs.showCpu) {
            if (drawn++) curX += kSingleLineGapX;
            drawCenteredSingleLabel(cpuMicro, lblAttrs, curX);
            drawRightAlignedText(cpuStr, valAttrs, curX + cpuSlotW, valY);
            curX += cpuSlotW;
        }
        if (prefs.showMemory) {
            if (drawn++) curX += kSingleLineGapX;
            drawCenteredSingleLabel(memMicro, lblAttrs, curX);
            drawRightAlignedText(memStr, valAttrs, curX + memSlotW, valY);
            curX += memSlotW;
        }
        if (showPowerNow) {
            if (drawn++) curX += kSingleLineGapX;
            if (power.online && boltIcon) {
                NSSize bSz = boltIcon.size;
                NSRect bRect = NSMakeRect(curX, (kBarHeight - bSz.height) * 0.5, bSz.width, bSz.height);
                [boltIcon drawInRect:bRect
                            fromRect:NSZeroRect
                           operation:NSCompositingOperationSourceOver
                            fraction:0.60
                      respectFlipped:YES
                               hints:nil];
            } else {
                drawCenteredSingleLabel(battLbl, lblAttrs, curX);
            }
            drawRightAlignedText(pwrStr, valAttrs, curX + pwrSlotW, valY);
        }
        return YES;
    }];
    img.template = YES;
    return img;
}

@end
