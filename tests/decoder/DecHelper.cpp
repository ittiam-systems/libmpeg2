/******************************************************************************
 *
 * Copyright (C) 2026 Ittiam Systems Pvt Ltd, Bangalore
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at:
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 ******************************************************************************/

#include "DecHelper.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>

#include "BitsFile.h"
#include "Md5Wrapper.h"
#include "RawFile.h"

// Include internal libmpeg2 decoder headers here inside the .cpp file to
// prevent public header pollution
// clang-format off
extern "C" {
#include "iv_datatypedef.h"
#include "iv.h"
#include "ivd.h"
#include "impeg2d.h"
}
// clang-format on

using ::testing::Eq;

// Standard aligned memory allocators for libmpeg2 memory records
static void* alignedAlloc(size_t alignment, size_t size) {
#if defined(_WIN32)
  return _aligned_malloc(size, alignment);
#else
  void* buf = nullptr;
  size_t align = std::max<size_t>(alignment, sizeof(void*));
  if (0 != posix_memalign(&buf, align, size)) {
    return nullptr;
  }
  return buf;
#endif
}

static void alignedFree(void* pv_buf) {
#if defined(_WIN32)
  _aligned_free(pv_buf);
#else
  free(pv_buf);
#endif
}

static IVD_ARCH_T getDefaultArch() {
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || \
    defined(_M_IX86)
  return ARCH_X86_SSE42;
#elif defined(__arm__) || defined(_M_ARM)
  return ARCH_ARM_A9Q;
#elif defined(__aarch64__) || defined(_M_ARM64)
  return ARCH_ARMV8_GENERIC;
#elif defined(__riscv)
  return ARCH_RISCV_GENERIC;
#else
  return ARCH_ARM_NONEON;
#endif
}

// Maps high-level Arch enum to stable native Ittiam API architecture values
static IVD_ARCH_T getNativeArch(libmpeg2::test::Arch arch) {
  switch (arch) {
    case libmpeg2::test::Arch::defaultArch:
      return getDefaultArch();
    case libmpeg2::test::Arch::generic:
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || \
    defined(_M_IX86)
      return ARCH_X86_GENERIC;
#elif defined(__riscv)
      return ARCH_RISCV_GENERIC;
#else  // defined(__arm__) || defined(_M_ARM) || defined(__aarch64__) ||
       // defined(_M_ARM64)
      return ARCH_ARM_NONEON;
#endif
    case libmpeg2::test::Arch::armv7:
      return ARCH_ARM_A9Q;
    case libmpeg2::test::Arch::armv8:
      return ARCH_ARMV8_GENERIC;
    case libmpeg2::test::Arch::x86_sse42:
      return ARCH_X86_SSE42;
    case libmpeg2::test::Arch::x86_avx2:
      return ARCH_X86_AVX2;
  }
  return ARCH_ARM_NONEON;
}

static bool getNativeColorFormat(libmpeg2::test::Format format,
                                 IV_COLOR_FORMAT_T& colorFmt) {
  switch (format) {
    case libmpeg2::test::Format::yuv420p:
      colorFmt = IV_YUV_420P;
      return true;
    case libmpeg2::test::Format::yuv420sp_uv:
      colorFmt = IV_YUV_420SP_UV;
      return true;
    case libmpeg2::test::Format::yuv420sp_vu:
      colorFmt = IV_YUV_420SP_VU;
      return true;
    case libmpeg2::test::Format::yuv400p:
    case libmpeg2::test::Format::yuv422p:
    case libmpeg2::test::Format::yuv444p:
      return false;
  }
  return false;
}

// Helper to set decoder configuration parameters and decode mode
static bool setDecoderConfig(void* codec, IVD_VIDEO_DECODE_MODE_T decMode,
                             size_t dispWd) {
  impeg2d_ctl_set_config_ip_t setConfigIp = {};
  impeg2d_ctl_set_config_op_t setConfigOp = {};
  setConfigIp.s_ivd_ctl_set_config_ip_t.e_cmd = IVD_CMD_VIDEO_CTL;
  setConfigIp.s_ivd_ctl_set_config_ip_t.e_sub_cmd = IVD_CMD_CTL_SETPARAMS;
  setConfigIp.s_ivd_ctl_set_config_ip_t.u4_disp_wd = dispWd;
  setConfigIp.s_ivd_ctl_set_config_ip_t.e_frm_skip_mode = IVD_SKIP_NONE;
  setConfigIp.s_ivd_ctl_set_config_ip_t.e_frm_out_mode = IVD_DISPLAY_FRAME_OUT;
  setConfigIp.s_ivd_ctl_set_config_ip_t.e_vid_dec_mode = decMode;
  setConfigIp.s_ivd_ctl_set_config_ip_t.u4_size =
      sizeof(impeg2d_ctl_set_config_ip_t);
  setConfigOp.s_ivd_ctl_set_config_op_t.u4_size =
      sizeof(impeg2d_ctl_set_config_op_t);

  IV_API_CALL_STATUS_T ret = impeg2d_api_function(
      static_cast<iv_obj_t*>(codec), &setConfigIp, &setConfigOp);
  return (ret == IV_SUCCESS);
}

std::unique_ptr<DecHelper> DecHelper::Builder::build() {
  if (mNumLoops == 0) {
    return nullptr;
  }

  std::unique_ptr<DecHelper> helper(new DecHelper());
  helper->mFormat = mFormat;
  helper->mCores = mCores;
  helper->mArch = mArch;
  helper->mMaxWidth = mMaxWidth;
  helper->mMaxHeight = mMaxHeight;
  helper->mInputFilePath = mInputFilePath;
  helper->mOutputFilePath = mOutputFilePath;
  helper->mRefMd5Path = mRefMd5Path;
  helper->mNumLoops = mNumLoops;

  // Load and parse expected reference MD5s if the path is provided
  if (mRefMd5Path.has_value()) {
    std::ifstream md5File(*mRefMd5Path);
    if (!md5File.is_open()) {
      return nullptr;
    }
    std::string line;
    while (std::getline(md5File, line)) {
      if (!line.empty()) {
        std::stringstream ss(line);
        std::string md5;
        ss >> md5;
        if (!md5.empty()) {
          helper->mRefMd5s.push_back(md5);
        }
      }
    }
  }

  // Open input bitstream file
  if (!mInputFilePath.has_value() ||
      !helper->mBitsFile.open(*mInputFilePath, true)) {
    return nullptr;
  }

  // Open output YUV file if path is provided
  if (mOutputFilePath.has_value()) {
    if (!helper->mOutFile.open(*mOutputFilePath, false)) {
      return nullptr;
    }
  }

  // Initialize native decoder (allocates mInputBuf internally)
  if (!helper->initDecoder()) {
    return nullptr;
  }
  return helper;
}

bool DecHelper::initDecoder() {
  IV_COLOR_FORMAT_T colorFmt = IV_YUV_420P;
  if (!getNativeColorFormat(mFormat, colorFmt)) {
    return false;
  }

  // Query number of memory records
  impeg2d_num_mem_rec_ip_t numMemRecIp = {};
  impeg2d_num_mem_rec_op_t numMemRecOp = {};
  numMemRecIp.s_ivd_num_mem_rec_ip_t.e_cmd = IV_CMD_GET_NUM_MEM_REC;
  numMemRecIp.s_ivd_num_mem_rec_ip_t.u4_size = sizeof(impeg2d_num_mem_rec_ip_t);
  numMemRecOp.s_ivd_num_mem_rec_op_t.u4_size = sizeof(impeg2d_num_mem_rec_op_t);

  IV_API_CALL_STATUS_T ret =
      impeg2d_api_function(nullptr, &numMemRecIp, &numMemRecOp);
  if (ret != IV_SUCCESS) {
    return false;
  }

  mNumMemRecords = numMemRecOp.s_ivd_num_mem_rec_op_t.u4_num_mem_rec;
  iv_mem_rec_t* memRecords = static_cast<iv_mem_rec_t*>(
      calloc(mNumMemRecords, sizeof(iv_mem_rec_t)));
  if (!memRecords) {
    mNumMemRecords = 0;
    return false;
  }
  mMemRecords = memRecords;

  for (size_t i = 0; i < mNumMemRecords; ++i) {
    memRecords[i].u4_size = sizeof(iv_mem_rec_t);
  }

  // Fill memory records
  impeg2d_fill_mem_rec_ip_t fillMemRecIp = {};
  impeg2d_fill_mem_rec_op_t fillMemRecOp = {};
  fillMemRecIp.s_ivd_fill_mem_rec_ip_t.e_cmd = IV_CMD_FILL_NUM_MEM_REC;
  fillMemRecIp.s_ivd_fill_mem_rec_ip_t.pv_mem_rec_location = memRecords;
  fillMemRecIp.s_ivd_fill_mem_rec_ip_t.u4_max_frm_wd = mMaxWidth;
  fillMemRecIp.s_ivd_fill_mem_rec_ip_t.u4_max_frm_ht = mMaxHeight;
  fillMemRecIp.u4_share_disp_buf = 0;  // Non-sharing mode is safer for tests
  fillMemRecIp.u4_deinterlace = 0;
  fillMemRecIp.u4_keep_threads_active = 1;
  fillMemRecIp.e_output_format = colorFmt;
  fillMemRecIp.s_ivd_fill_mem_rec_ip_t.u4_size =
      sizeof(impeg2d_fill_mem_rec_ip_t);
  fillMemRecOp.s_ivd_fill_mem_rec_op_t.u4_size =
      sizeof(impeg2d_fill_mem_rec_op_t);

  ret = impeg2d_api_function(nullptr, &fillMemRecIp, &fillMemRecOp);
  if (ret != IV_SUCCESS) {
    deinitDecoder();
    return false;
  }
  mNumMemRecords = fillMemRecOp.s_ivd_fill_mem_rec_op_t.u4_num_mem_rec_filled;

  // Allocate aligned memory for each memory record
  for (size_t i = 0; i < mNumMemRecords; ++i) {
    memRecords[i].pv_base =
        alignedAlloc(memRecords[i].u4_mem_alignment, memRecords[i].u4_mem_size);
    if (!memRecords[i].pv_base) {
      deinitDecoder();
      return false;
    }
  }

  // Initialize decoder instance
  iv_obj_t* codecObj = static_cast<iv_obj_t*>(memRecords[0].pv_base);
  codecObj->pv_fxns = reinterpret_cast<void*>(&impeg2d_api_function);
  codecObj->u4_size = sizeof(iv_obj_t);

  impeg2d_init_ip_t initIp = {};
  impeg2d_init_op_t initOp = {};
  initIp.s_ivd_init_ip_t.e_cmd =
      static_cast<IVD_API_COMMAND_TYPE_T>(IV_CMD_INIT);
  initIp.s_ivd_init_ip_t.pv_mem_rec_location = memRecords;
  initIp.s_ivd_init_ip_t.u4_frm_max_wd = mMaxWidth;
  initIp.s_ivd_init_ip_t.u4_frm_max_ht = mMaxHeight;
  initIp.u4_share_disp_buf = 0;
  initIp.u4_deinterlace = 0;
  initIp.u4_keep_threads_active = 1;
  initIp.s_ivd_init_ip_t.u4_num_mem_rec = mNumMemRecords;
  initIp.s_ivd_init_ip_t.e_output_format = colorFmt;
  initIp.s_ivd_init_ip_t.u4_size = sizeof(impeg2d_init_ip_t);
  initOp.s_ivd_init_op_t.u4_size = sizeof(impeg2d_init_op_t);

  ret = impeg2d_api_function(codecObj, &initIp, &initOp);
  if (ret != IV_SUCCESS) {
    deinitDecoder();
    return false;
  }
  mCodec = codecObj;

  // Set number of cores
  impeg2d_ctl_set_num_cores_ip_t setCoresIp = {};
  impeg2d_ctl_set_num_cores_op_t setCoresOp = {};
  setCoresIp.e_cmd = IVD_CMD_VIDEO_CTL;
  setCoresIp.e_sub_cmd = static_cast<IVD_CONTROL_API_COMMAND_TYPE_T>(
      IMPEG2D_CMD_CTL_SET_NUM_CORES);
  setCoresIp.u4_num_cores = mCores;
  setCoresIp.u4_size = sizeof(impeg2d_ctl_set_num_cores_ip_t);
  setCoresOp.u4_size = sizeof(impeg2d_ctl_set_num_cores_op_t);

  ret = impeg2d_api_function(static_cast<iv_obj_t*>(mCodec), &setCoresIp,
                             &setCoresOp);
  if (ret != IV_SUCCESS) {
    deinitDecoder();
    return false;
  }

  // Set processor architecture using local mapper helper
  impeg2d_ctl_set_processor_ip_t setProcIp = {};
  impeg2d_ctl_set_processor_op_t setProcOp = {};
  setProcIp.e_cmd = IVD_CMD_VIDEO_CTL;
  setProcIp.e_sub_cmd = static_cast<IVD_CONTROL_API_COMMAND_TYPE_T>(
      IMPEG2D_CMD_CTL_SET_PROCESSOR);
  setProcIp.u4_arch = getNativeArch(mArch);
  setProcIp.u4_soc = SOC_GENERIC;
  setProcIp.u4_size = sizeof(impeg2d_ctl_set_processor_ip_t);
  setProcOp.u4_size = sizeof(impeg2d_ctl_set_processor_op_t);

  ret = impeg2d_api_function(static_cast<iv_obj_t*>(mCodec), &setProcIp,
                             &setProcOp);
  if (ret != IV_SUCCESS) {
    deinitDecoder();
    return false;
  }

  // Initialize to header decode mode using config helper
  if (!setDecoderConfig(mCodec, IVD_DECODE_HEADER, 0)) {
    deinitDecoder();
    return false;
  }

  // Allocate chunk-sized input bitstream buffer
  if (!mInputBuf.allocBuffer(1024 * 1024)) {
    deinitDecoder();
    return false;
  }

  mHeaderDecoded = false;
  mInFlushMode = false;
  return true;
}

void DecHelper::deinitDecoder() {
  if (mMemRecords) {
    iv_mem_rec_t* memRecords = static_cast<iv_mem_rec_t*>(mMemRecords);
    if (mCodec) {
      for (size_t i = 0; i < mNumMemRecords; ++i) {
        memRecords[i].u4_size = sizeof(iv_mem_rec_t);
      }

      impeg2d_retrieve_mem_rec_ip_t retrieveIp = {};
      impeg2d_retrieve_mem_rec_op_t retrieveOp = {};
      retrieveIp.s_ivd_retrieve_mem_rec_ip_t.e_cmd = IV_CMD_RETRIEVE_MEMREC;
      retrieveIp.s_ivd_retrieve_mem_rec_ip_t.pv_mem_rec_location = memRecords;
      retrieveIp.s_ivd_retrieve_mem_rec_ip_t.u4_size =
          sizeof(impeg2d_retrieve_mem_rec_ip_t);
      retrieveOp.s_ivd_retrieve_mem_rec_op_t.u4_size =
          sizeof(impeg2d_retrieve_mem_rec_op_t);

      IV_API_CALL_STATUS_T ret = impeg2d_api_function(
          static_cast<iv_obj_t*>(mCodec), &retrieveIp, &retrieveOp);
      if (ret == IV_SUCCESS) {
        mNumMemRecords =
            retrieveOp.s_ivd_retrieve_mem_rec_op_t.u4_num_mem_rec_filled;
      }
      mCodec = nullptr;
    }

    for (size_t i = 0; i < mNumMemRecords; ++i) {
      if (memRecords[i].pv_base) {
        alignedFree(memRecords[i].pv_base);
        memRecords[i].pv_base = nullptr;
      }
    }
    free(memRecords);
    mMemRecords = nullptr;
    mNumMemRecords = 0;
  }
}

bool DecHelper::decodeHeader(size_t& bytesConsumed) {
  bytesConsumed = 0;
  if (!mCodec) {
    return false;
  }

  impeg2d_video_decode_ip_t decodeIp = {};
  impeg2d_video_decode_op_t decodeOp = {};

  decodeIp.s_ivd_video_decode_ip_t.e_cmd = IVD_CMD_VIDEO_DECODE;
  decodeIp.s_ivd_video_decode_ip_t.u4_ts = 0;
  decodeIp.s_ivd_video_decode_ip_t.u4_num_Bytes = mInputBuf.size();
  decodeIp.s_ivd_video_decode_ip_t.pv_stream_buffer = mInputBuf.data();
  decodeIp.s_ivd_video_decode_ip_t.u4_size = sizeof(impeg2d_video_decode_ip_t);
  decodeOp.s_ivd_video_decode_op_t.u4_size = sizeof(impeg2d_video_decode_op_t);

  IV_API_CALL_STATUS_T ret = impeg2d_api_function(
      static_cast<iv_obj_t*>(mCodec), &decodeIp, &decodeOp);

  bytesConsumed = decodeOp.s_ivd_video_decode_op_t.u4_num_bytes_consumed;

  if (ret != IV_SUCCESS ||
      decodeOp.s_ivd_video_decode_op_t.u4_error_code != 0) {
    return false;
  }

  if (decodeOp.s_ivd_video_decode_op_t.u4_pic_wd == 0 ||
      decodeOp.s_ivd_video_decode_op_t.u4_pic_ht == 0) {
    return false;
  }

  mWidth = decodeOp.s_ivd_video_decode_op_t.u4_pic_wd;
  mHeight = decodeOp.s_ivd_video_decode_op_t.u4_pic_ht;
  mBitDepth = 8;

  // Allocate the output reconstructed YUV frame buffer
  if (!mOutputBuf.allocBuffer(mWidth, mHeight, mBitDepth, mFormat)) {
    return false;
  }

  // Ensure input buffer is large enough for a frame
  size_t requiredInputSize = std::max<size_t>(
      mWidth * mHeight * 3 * ((mBitDepth + 7) / 8), 1024 * 1024);
  if (mInputBuf.capacity() < requiredInputSize) {
    if (!mInputBuf.allocBuffer(requiredInputSize)) {
      return false;
    }
  }

  // Transition decoder to frame decode mode using config helper
  if (!setDecoderConfig(mCodec, IVD_DECODE_FRAME, 0)) {
    return false;
  }

  mHeaderDecoded = true;
  return true;
}

bool DecHelper::decodeFrame(size_t& bytesConsumed, bool& frameReady,
                            size_t& frameIndex, bool noInput) {
  bytesConsumed = 0;
  frameReady = false;
  if (!mCodec) {
    return false;
  }

  impeg2d_video_decode_ip_t decodeIp = {};
  impeg2d_video_decode_op_t decodeOp = {};

  decodeIp.s_ivd_video_decode_ip_t.e_cmd = IVD_CMD_VIDEO_DECODE;
  decodeIp.s_ivd_video_decode_ip_t.u4_ts = 0;
  if (noInput) {
    decodeIp.s_ivd_video_decode_ip_t.pv_stream_buffer = nullptr;
    decodeIp.s_ivd_video_decode_ip_t.u4_num_Bytes = 0;
  } else {
    decodeIp.s_ivd_video_decode_ip_t.pv_stream_buffer =
        static_cast<uint8_t*>(mInputBuf.data()) + mInputBuf.offset();
    decodeIp.s_ivd_video_decode_ip_t.u4_num_Bytes =
        mInputBuf.size() - mInputBuf.offset();
  }
  decodeIp.s_ivd_video_decode_ip_t.u4_size = sizeof(impeg2d_video_decode_ip_t);
  decodeOp.s_ivd_video_decode_op_t.u4_size = sizeof(impeg2d_video_decode_op_t);

  // Map destination output buffers for reconstruction
  size_t pixelSize = (mOutputBuf.bitDepth() + 7) / 8;
  decodeIp.s_ivd_video_decode_ip_t.s_out_buffer.u4_num_bufs =
      mOutputBuf.numPlanes();
  for (size_t i = 0; i < mOutputBuf.numPlanes(); ++i) {
    decodeIp.s_ivd_video_decode_ip_t.s_out_buffer.pu1_bufs[i] =
        mOutputBuf.planeData(i);
    decodeIp.s_ivd_video_decode_ip_t.s_out_buffer.u4_min_out_buf_size[i] =
        mOutputBuf.stride(i) * mOutputBuf.planeHeight(i) * pixelSize;
  }

  IV_API_CALL_STATUS_T ret = impeg2d_api_function(
      static_cast<iv_obj_t*>(mCodec), &decodeIp, &decodeOp);
  bytesConsumed = decodeOp.s_ivd_video_decode_op_t.u4_num_bytes_consumed;
  if (ret != IV_SUCCESS) {
    return false;
  }

  // Check if a frame has been decoded and is ready for display
  if (decodeOp.s_ivd_video_decode_op_t.u4_output_present == 1) {
    frameReady = true;

    // Process the decoded frame directly inside decodeFrame
    processDecodedFrame(mOutputBuf, frameIndex);
    mFramesDecoded = frameIndex;
  }

  return true;
}

bool DecHelper::flushDecoder(size_t& frameIndex) {
  if (!mCodec || !mHeaderDecoded) {
    return false;
  }

  // Put decoder in flush mode if not already done
  if (!mInFlushMode) {
    impeg2d_ctl_flush_ip_t flushIp = {};
    impeg2d_ctl_flush_op_t flushOp = {};
    flushIp.s_ivd_ctl_flush_ip_t.e_cmd = IVD_CMD_VIDEO_CTL;
    flushIp.s_ivd_ctl_flush_ip_t.e_sub_cmd = IVD_CMD_CTL_FLUSH;
    flushIp.s_ivd_ctl_flush_ip_t.u4_size = sizeof(impeg2d_ctl_flush_ip_t);
    flushOp.s_ivd_ctl_flush_op_t.u4_size = sizeof(impeg2d_ctl_flush_op_t);

    IV_API_CALL_STATUS_T ret = impeg2d_api_function(
        static_cast<iv_obj_t*>(mCodec), &flushIp, &flushOp);
    if (ret != IV_SUCCESS ||
        flushOp.s_ivd_ctl_flush_op_t.u4_error_code != 0) {
      return false;
    }
    mInFlushMode = true;
  }

  // Loop internally and delegate to decodeFrame with noInput = true
  while (true) {
    size_t consumed = 0;
    bool frameReady = false;
    if (!decodeFrame(consumed, frameReady, frameIndex, true)) {
      mInFlushMode = false;
      if (frameReady) {
        return false;
      }
      // Decoder returns an error once all the frames are flushed
      // which is expected. So return true here.
      return true;
    }
    if (!frameReady) {
      mInFlushMode = false;
      break;
    }
  }

  return true;
}

std::string DecHelper::computeFrameMd5(const RawBuf& buf) {
  Md5Wrapper md5;
  md5.init();

  size_t planesCount = buf.numPlanes();
  for (size_t p = 0; p < planesCount; ++p) {
    const uint8_t* planePtr = buf.planeData(p);
    size_t pixelSize = (buf.bitDepth() + 7) / 8;
    size_t planeW = buf.planeWidth(p);
    size_t planeH = buf.planeHeight(p);
    size_t planeStride = buf.stride(p);

    for (size_t r = 0; r < planeH; ++r) {
      md5.update(planePtr + (r * planeStride * pixelSize), planeW * pixelSize);
    }
  }

  return md5.finalize();
}

void DecHelper::processDecodedFrame(RawBuf& buf, size_t& frameIndex) {
  if (mOutputFilePath.has_value()) {
    mOutFile.write(buf);
  }

  if (frameIndex < mRefMd5s.size()) {
    std::string computedMd5 = computeFrameMd5(buf);
    EXPECT_THAT(computedMd5, Eq(mRefMd5s[frameIndex]))
        << "MD5 mismatch at decoded frame " << frameIndex << " of file "
        << *mInputFilePath;
  }
  frameIndex++;
}

bool DecHelper::decodeFile() {
  size_t frameIndex = 0;
  mFramesDecoded = 0;

  size_t inputFrameSize = mInputBuf.capacity();
  for (size_t loop = 0; loop < mNumLoops; ++loop) {
    size_t inputFileOffset = 0;
    mBitsFile.seek(0);
    while (!mBitsFile.isEof()) {
      size_t bytesRead = mBitsFile.read(mInputBuf, inputFrameSize);
      if (bytesRead == 0) break;

      size_t consumed = 0;
      if (!mHeaderDecoded) {
        if (!decodeHeader(consumed)) {
          if (consumed == 0) {
            return false;
          }
        }
        inputFrameSize = mInputBuf.capacity();
      } else {
        bool frameReady = false;

        if (!decodeFrame(consumed, frameReady, frameIndex)) {
          return false;
        }
        if (consumed == 0 && !frameReady) {
          break;
        }
      }
      inputFileOffset += consumed;
      mBitsFile.seek(inputFileOffset);
    }

    if (!mHeaderDecoded) {
      return false;
    }
  }

  // Flush remaining frames (invokes processDecodedFrame internally for all
  // remaining frames)
  if (!flushDecoder(frameIndex)) {
    return false;
  }

  mOutFile.close();

  return true;
}
