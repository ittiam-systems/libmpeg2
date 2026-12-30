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

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "BitsBuf.h"
#include "BitsFile.h"
#include "RawBuf.h"
#include "RawFile.h"
#include "TestEnums.h"

class DecHelper {
 public:
  class Builder {
   public:
    Builder() = default;
    ~Builder() = default;

    Builder& setFormat(libmpeg2::test::Format format) {
      mFormat = format;
      return *this;
    }
    Builder& setCores(size_t cores) {
      mCores = cores;
      return *this;
    }
    Builder& setArch(libmpeg2::test::Arch arch) {
      mArch = arch;
      return *this;
    }
    Builder& setMaxResolution(size_t maxWidth, size_t maxHeight) {
      mMaxWidth = maxWidth;
      mMaxHeight = maxHeight;
      return *this;
    }
    Builder& setInputFilePath(const std::string& path) {
      mInputFilePath = path;
      return *this;
    }
    Builder& setOutputFilePath(const std::string& path) {
      mOutputFilePath = path;
      return *this;
    }
    Builder& setRefMd5Path(const std::string& path) {
      mRefMd5Path = path;
      return *this;
    }
    Builder& setNumLoops(size_t numLoops) {
      mNumLoops = numLoops;
      return *this;
    }

    // Validates parameters and returns an initialized DecHelper instance
    std::unique_ptr<DecHelper> build();

   private:
    libmpeg2::test::Format mFormat = libmpeg2::test::Format::yuv420p;
    size_t mCores = 1;
    libmpeg2::test::Arch mArch = libmpeg2::test::Arch::defaultArch;
    size_t mMaxWidth = 2560;
    size_t mMaxHeight = 1600;
    std::optional<std::string> mInputFilePath;
    std::optional<std::string> mOutputFilePath;
    std::optional<std::string> mRefMd5Path;
    size_t mNumLoops = 1;
    friend class DecHelper;
  };

  ~DecHelper() { deinitDecoder(); }

  // Executes the entire decoding process using the configured input/output
  // files. Uses inline GTest assertions to validate frame MD5 checksums.
  bool decodeFile();

  // Low-level chunk-based frame decoding
  bool decodeHeader(size_t& bytesConsumed);
  bool decodeFrame(size_t& bytesConsumed, bool& frameReady, size_t& frameIndex,
                   bool noInput = false);
  bool flushDecoder(size_t& frameIndex);
  void deinitDecoder();

  // Computes plane-by-plane MD5 checksum of a raw frame (ignoring stride
  // padding row-by-row)
  std::string computeFrameMd5(const RawBuf& buf);

  size_t width() const { return mWidth; }
  size_t height() const { return mHeight; }
  bool isHeaderDecoded() const { return mHeaderDecoded; }
  size_t numFramesDecoded() const { return mFramesDecoded; }
  size_t numRefMd5s() const { return mRefMd5s.size(); }

 private:
  DecHelper() = default;  // Private constructor, instantiated only via Builder
  bool initDecoder();
  void processDecodedFrame(RawBuf& buf, size_t& frameIndex);

  void* mCodec = nullptr;       // Opaque pointer to internal iv_obj_t
  void* mMemRecords = nullptr;  // Opaque pointer to iv_mem_rec_t array
  size_t mNumMemRecords = 0;
  bool mHeaderDecoded = false;
  bool mInFlushMode = false;
  size_t mWidth = 0;
  size_t mHeight = 0;
  size_t mMaxWidth = 2560;
  size_t mMaxHeight = 1600;
  size_t mBitDepth = 8;
  libmpeg2::test::Format mFormat = libmpeg2::test::Format::yuv420p;
  size_t mCores = 1;
  libmpeg2::test::Arch mArch = libmpeg2::test::Arch::defaultArch;

  std::optional<std::string> mInputFilePath;
  std::optional<std::string> mOutputFilePath;
  std::optional<std::string> mRefMd5Path;
  std::vector<std::string> mRefMd5s;
  size_t mNumLoops = 1;
  size_t mFramesDecoded = 0;

  BitsFile mBitsFile;
  RawFile mOutFile;

  BitsBuf mInputBuf;
  RawBuf mOutputBuf;
};
