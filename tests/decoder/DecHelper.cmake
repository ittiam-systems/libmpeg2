#******************************************************************************
#
# Copyright (C) 2026 Ittiam Systems Pvt Ltd, Bangalore
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at:
#
# http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#
#******************************************************************************

# Define the decoder test helper library
add_library(libmpeg2_dec_helper STATIC
  ${MPEG2_ROOT}/tests/decoder/DecHelper.cpp
)

# Export include directories
target_include_directories(libmpeg2_dec_helper PUBLIC
  ${MPEG2_ROOT}/tests/decoder
  ${MPEG2_ROOT}/tests/common
  ${MPEG2_ROOT}/common
  ${MPEG2_ROOT}/decoder
)

# Link against the native decoder, common test helper, and GTest/GMock
target_link_libraries(libmpeg2_dec_helper PUBLIC
  libmpeg2dec
  libmpeg2_test_common
  GTest::gtest
  GTest::gmock
)

# Define the decoder regression test executable
libmpeg2_add_executable(
  mpeg2_dec_tests
  libmpeg2_dec_helper
  SOURCES ${MPEG2_ROOT}/tests/decoder/DecTests.cpp
  LIBS GTest::gtest_main
)
target_compile_definitions(mpeg2_dec_tests PRIVATE "PROJECT_DIR=\"${MPEG2_ROOT}\"")

gtest_discover_tests(
  mpeg2_dec_tests
  ${MPEG2_GTEST_DISCOVERY_MODE}
  PROPERTIES ENVIRONMENT "MPEG2_TEST_DIR=${mpeg2_test_data_SOURCE_DIR}"
)
