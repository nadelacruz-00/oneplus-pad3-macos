// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 OnePlus Pad 2 Pro macOS Port Contributors.
// Host macOS CoreMedia + Foundation verification of Sm8750VideoVTEncoder.h:
// validates encs/esup/Epba/Efds bplist00 payloads against NSPropertyListSerialization
// and validates generated avcC against CMVideoFormatDescriptionCreate.
#import <Foundation/Foundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreMedia/CMFormatDescriptionBridge.h>
#import <cassert>
#import <cstdio>
#import <memory>
#import <vector>
#include "../vt/Sm8750VideoVTEncoder.h"
#include "../VideoFixture.h"
#include "HEVCFixture.h"

using namespace vtwire;
using namespace sm8750video::vtenc;

int main()
{
  @autoreleasepool {
    // 1. Validate encs inventory plist (H.264 + HEVC) with Apple Foundation NSPropertyListSerialization.
    {
      Plist p;
      const int entries[2] = {inventoryEntry(p, false), inventoryEntry(p, true)};
      const int list = p.array(entries, 2);
      uint8_t buf[1024];
      const uint32_t len = p.write(list, buf, sizeof buf);
      assert(len > 0);
      NSError *err = nil;
      id obj = [NSPropertyListSerialization propertyListWithData:[NSData dataWithBytes:buf length:len]
                                                         options:0 format:nil error:&err];
      assert(err == nil && [obj isKindOfClass:[NSArray class]]);
      NSArray *arr = obj;
      assert(arr.count == 2);
      NSDictionary *d0 = arr[0], *d1 = arr[1];
      assert([d0[@"CMClassImplementationID"] isEqualToString:@(kAvcEncoderId)]);
      assert([d0[@"VTCodecName"] isEqualToString:@"H.264"]);
      assert([d0[@"VTCodecType"] unsignedIntValue] == cc("avc1"));
      assert([d0[@"VTRating"] intValue] == 400);
      assert([d1[@"CMClassImplementationID"] isEqualToString:@(kHevcEncoderId)]);
      assert([d1[@"VTCodecName"] isEqualToString:@"HEVC"]);
      assert([d1[@"VTCodecType"] unsignedIntValue] == cc("hvc1"));
      assert([d1[@"VTRating"] intValue] == 400);
    }

    // 2. Validate esup supported-properties plist with Apple Foundation.
    {
      Plist p;
      const int sup = supportedProperties(p);
      uint8_t buf[2048];
      const uint32_t len = p.write(sup, buf, sizeof buf);
      assert(len > 0);
      NSError *err = nil;
      id obj = [NSPropertyListSerialization propertyListWithData:[NSData dataWithBytes:buf length:len]
                                                         options:0 format:nil error:&err];
      assert(err == nil && [obj isKindOfClass:[NSDictionary class]]);
      NSDictionary *d = obj;
      assert([d[@"UsingHardwareAcceleratedVideoEncoder"][@"ReadWriteStatus"] isEqualToString:@"ReadOnly"]);
      assert([d[@"AverageBitRate"][@"PropertyType"] isEqualToString:@"Number"]);
      assert([d[@"ProfileLevel"][@"PropertyType"] isEqualToString:@"String"]);
    }

    // 3. Convert real Annex-B H.264 fixture -> avcC -> Efds ,ext -> real CMVideoFormatDescriptionCreate!
    {
      AvcParamSets ps;
      uint8_t avcc[2048];
      uint32_t avccLen = 0;
      bool isSync = false, psUpd = false;
      assert(convertAnnexBToAvcc(sm8750video::session::kAccessUnit, sizeof(sm8750video::session::kAccessUnit),
                                 avcc, sizeof avcc, avccLen, ps, isSync, psUpd));
      assert(isSync && ps.valid());

      uint8_t avcC[kMaxAvcC];
      const uint32_t avcCLen = buildAvcC(ps, avcC, sizeof avcC);
      assert(avcCLen > 11);

      EncSettings st;
      st.hasColorPrimaries = true; strcpy(st.colorPrimaries, "ITU_R_709_2");
      st.hasTransfer = true; strcpy(st.transferFunction, "ITU_R_709_2");
      st.hasMatrix = true; strcpy(st.ycbcrMatrix, "ITU_R_709_2");
      uint8_t sessUuid[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
      uint8_t efdsMsg[1024];
      auto efdsP = std::make_unique<Plist>();
      const uint32_t efdsLen = buildEfdsMessage(*efdsP, sessUuid, 200, 320, 240, avcC, avcCLen, st, efdsMsg, sizeof efdsMsg);
      assert(efdsLen > HeaderBytes);

      Param ext;
      assert(param(efdsMsg, efdsLen, cc(",ext"), ext) && ext.type == cc("=pls"));
      NSError *err = nil;
      NSDictionary *extDict = [NSPropertyListSerialization propertyListWithData:[NSData dataWithBytes:ext.value length:ext.size]
                                                                        options:0 format:nil error:&err];
      assert(err == nil && [extDict isKindOfClass:[NSDictionary class]]);

      CMVideoFormatDescriptionRef fdesc = nullptr;
      const OSStatus cst = CMVideoFormatDescriptionCreate(
        kCFAllocatorDefault, kCMVideoCodecType_H264, 320, 240, (__bridge CFDictionaryRef)extDict, &fdesc);
      assert(cst == noErr && fdesc != nullptr);
      const CMVideoDimensions dim = CMVideoFormatDescriptionGetDimensions(fdesc);
      assert(dim.width == 320 && dim.height == 240);

      // Verify Apple's CoreMedia ImageDescription bridge accepts our format description.
      CMBlockBufferRef imgDesc = nullptr;
      assert(CMVideoFormatDescriptionCopyAsBigEndianImageDescriptionBlockBuffer(
               kCFAllocatorDefault, fdesc, kCFStringEncodingUTF8, nullptr, &imgDesc) == noErr && imgDesc != nullptr);
      assert(CMBlockBufferGetDataLength(imgDesc) >= 86);
      CFRelease(imgDesc);
      CFRelease(fdesc);
    }

    // 4. Convert real HEVC Annex-B fixture -> hvcC -> Efds ,ext -> real CMVideoFormatDescriptionCreate(HEVC)!
    {
      (void)&hevcfixture::append;
      hevcfixture::Fixture fx(8, true, 1920, 1080, 120);
      std::vector<uint8_t> annexb;
      auto putSc = [&](const std::vector<uint8_t> &n) {
        annexb.insert(annexb.end(), {0, 0, 0, 1});
        annexb.insert(annexb.end(), n.begin(), n.end());
      };
      putSc(fx.vps); putSc(fx.sps); putSc(fx.pps); putSc(fx.slice(19, 2));

      HevcParamSets ps;
      uint8_t hvcc[4096];
      uint32_t hvccLen = 0;
      bool isSync = false, psUpd = false;
      assert(convertHevcAnnexBToHvcc(annexb.data(), uint32_t(annexb.size()),
                                     hvcc, sizeof hvcc, hvccLen, ps, isSync, psUpd));
      assert(isSync && ps.valid());

      uint8_t hvcC[kMaxHvcC];
      const uint32_t hvcCLen = buildHvcC(ps, hvcC, sizeof hvcC);
      assert(hvcCLen > 23);

      EncSettings st;
      st.configureCodec(true);
      st.hasColorPrimaries = true; strcpy(st.colorPrimaries, "ITU_R_709_2");
      uint8_t sessUuid[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
      uint8_t efdsMsg[1536];
      auto efdsP = std::make_unique<Plist>();
      const uint32_t efdsLen = buildEfdsMessage(*efdsP, sessUuid, 201, 1920, 1080, hvcC, hvcCLen, st, efdsMsg, sizeof efdsMsg, true);
      assert(efdsLen > HeaderBytes);

      Param ext;
      assert(param(efdsMsg, efdsLen, cc(",ext"), ext) && ext.type == cc("=pls"));
      NSError *err = nil;
      NSDictionary *extDict = [NSPropertyListSerialization propertyListWithData:[NSData dataWithBytes:ext.value length:ext.size]
                                                                        options:0 format:nil error:&err];
      assert(err == nil && [extDict isKindOfClass:[NSDictionary class]]);

      CMVideoFormatDescriptionRef fdesc = nullptr;
      const OSStatus cst = CMVideoFormatDescriptionCreate(
        kCFAllocatorDefault, kCMVideoCodecType_HEVC, 1920, 1080, (__bridge CFDictionaryRef)extDict, &fdesc);
      assert(cst == noErr && fdesc != nullptr);
      const CMVideoDimensions dim = CMVideoFormatDescriptionGetDimensions(fdesc);
      assert(dim.width == 1920 && dim.height == 1080);

      CMBlockBufferRef imgDesc = nullptr;
      assert(CMVideoFormatDescriptionCopyAsBigEndianImageDescriptionBlockBuffer(
               kCFAllocatorDefault, fdesc, kCFStringEncodingUTF8, nullptr, &imgDesc) == noErr && imgDesc != nullptr);
      assert(CMBlockBufferGetDataLength(imgDesc) >= 86);
      CFRelease(imgDesc);
      CFRelease(fdesc);
    }

    // 5. Convert real HEVC 10-bit Main10 Annex-B fixture -> hvcC -> Efds ,ext -> CMVideoFormatDescriptionCreate(HEVC)!
    {
      hevcfixture::Fixture fx10(10, true, 3840, 2160, 153);
      std::vector<uint8_t> annexb;
      auto putSc = [&](const std::vector<uint8_t> &n) {
        annexb.insert(annexb.end(), {0, 0, 0, 1});
        annexb.insert(annexb.end(), n.begin(), n.end());
      };
      putSc(fx10.vps); putSc(fx10.sps); putSc(fx10.pps); putSc(fx10.slice(19, 2));

      HevcParamSets ps; uint8_t hvcc[4096]; uint32_t hvccLen = 0; bool isSync = false, psUpd = false;
      assert(convertHevcAnnexBToHvcc(annexb.data(), uint32_t(annexb.size()), hvcc, sizeof hvcc, hvccLen, ps, isSync, psUpd));
      uint8_t hvcC[kMaxHvcC];
      const uint32_t hvcCLen = buildHvcC(ps, hvcC, sizeof hvcC);
      assert(hvcCLen > 23 && (hvcC[1] & 31) == 2 && (hvcC[17] & 7) == 2);

      EncSettings st; st.configureCodec(true); st.bitDepth = 10;
      uint8_t sessUuid[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
      uint8_t efdsMsg[1536];
      auto efdsP = std::make_unique<Plist>();
      const uint32_t efdsLen = buildEfdsMessage(*efdsP, sessUuid, 202, 3840, 2160, hvcC, hvcCLen, st, efdsMsg, sizeof efdsMsg, true);
      Param ext; assert(param(efdsMsg, efdsLen, cc(",ext"), ext) && ext.type == cc("=pls"));
      NSError *err = nil;
      NSDictionary *extDict = [NSPropertyListSerialization propertyListWithData:[NSData dataWithBytes:ext.value length:ext.size]
                                                                        options:0 format:nil error:&err];
      assert(err == nil && [extDict isKindOfClass:[NSDictionary class]]);

      CMVideoFormatDescriptionRef fdesc = nullptr;
      assert(CMVideoFormatDescriptionCreate(kCFAllocatorDefault, kCMVideoCodecType_HEVC, 3840, 2160,
                                            (__bridge CFDictionaryRef)extDict, &fdesc) == noErr && fdesc != nullptr);
      const CMVideoDimensions dim = CMVideoFormatDescriptionGetDimensions(fdesc);
      assert(dim.width == 3840 && dim.height == 2160);
      CMBlockBufferRef imgDesc = nullptr;
      assert(CMVideoFormatDescriptionCopyAsBigEndianImageDescriptionBlockBuffer(
               kCFAllocatorDefault, fdesc, kCFStringEncodingUTF8, nullptr, &imgDesc) == noErr && imgDesc != nullptr);
      CFRelease(imgDesc);
      CFRelease(fdesc);
    }

    std::printf("vt_enc_serializer_host: CoreMedia + Foundation H.264+HEVC8+HEVC10 roundtrip PASS\n");
  }
  return 0;
}
