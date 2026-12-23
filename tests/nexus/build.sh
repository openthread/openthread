#!/bin/bash
#
#  Copyright (c) 2024, The OpenThread Authors.
#  All rights reserved.
#
#  Redistribution and use in source and binary forms, with or without
#  modification, are permitted provided that the following conditions are met:
#  1. Redistributions of source code must retain the above copyright
#     notice, this list of conditions and the following disclaimer.
#  2. Redistributions in binary form must reproduce the above copyright
#     notice, this list of conditions and the following disclaimer in the
#     documentation and/or other materials provided with the distribution.
#  3. Neither the name of the copyright holder nor the
#     names of its contributors may be used to endorse or promote products
#     derived from this software without specific prior written permission.
#
#  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
#  AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
#  IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
#  ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
#  LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
#  CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
#  SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
#  INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
#  CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
#  ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
#  POSSIBILITY OF SUCH DAMAGE.
#

display_usage()
{
    echo ""
    echo "Nexus Build script"
    echo ""
    echo "Usage: $(basename "$0") [config] [-- <cmake-args>...]"
    echo "    <config> can be:"
    echo "        (no arg)        : Build OpenThread Nexus platform with default config"
    echo "        trel            : Build OpenThread Nexus platform with TREL radio (no 15.4)"
    echo "        wasm            : Build OpenThread Nexus platform for WebAssembly"
    echo "        long_routes     : Build OpenThread Nexus platform with LONG_ROUTES feature enabled"
    echo "        time_sync       : Build OpenThread Nexus platform with TIME_SYNC feature enabled"
    echo "        fixed_pool      : Build OpenThread Nexus platform with fixed MessagePool (override size via OT_NEXUS_NUM_MESSAGE_BUFFERS)"
    echo "        psa             : Build OpenThread Nexus platform with PSA Crypto"
    echo "        asan            : Build OpenThread Nexus platform with AddressSanitizer and UndefinedBehaviorSanitizer"
    echo "        no_tests        : Build OpenThread Nexus platform without test executables"
    echo ""
    echo '    Extra CMake arguments after "--" are forwarded directly to cmake'
    echo "    (after preset options so they can compose with or override defaults)."
    echo ""
}

die()
{
    echo " *** ERROR: " "$*"
    exit 1
}

cd "$(dirname "$0")" || die "cd failed"
cd ../.. || die "cd failed"

top_srcdir=$(pwd)

if [ -n "${top_builddir}" ]; then
    mkdir -p "${top_builddir}"
else
    top_builddir=.
fi

config=""
EXTRA_CMAKE_ARGS=()

if [ "$#" -gt 0 ]; then
    if [ "$1" = "--" ]; then
        shift
        EXTRA_CMAKE_ARGS=("$@")
    else
        config="$1"
        shift
        if [ "$#" -gt 0 ]; then
            if [ "$1" = "--" ]; then
                shift
                EXTRA_CMAKE_ARGS=("$@")
            else
                echo "Error: Unexpected argument \"$1\" (pass extra CMake arguments after \"--\")"
                display_usage
                exit 1
            fi
        fi
    fi
fi

long_routes=OFF
time_sync=OFF
build_tests=ON
asan=OFF
message_use_heap=""
num_message_buffers=""
crypto_lib=""

case "${config}" in
    trel)
        fifteenfour=OFF
        wasm=OFF
        ;;
    wasm)
        fifteenfour=ON
        wasm=ON
        ;;
    long_routes)
        fifteenfour=ON
        wasm=OFF
        long_routes=ON
        ;;
    time_sync)
        fifteenfour=ON
        wasm=OFF
        time_sync=ON
        ;;
    fixed_pool)
        fifteenfour=ON
        wasm=OFF
        message_use_heap=OFF
        num_message_buffers="${OT_NEXUS_NUM_MESSAGE_BUFFERS:-}"
        ;;
    psa)
        fifteenfour=ON
        wasm=OFF
        crypto_lib=PSA
        ;;
    asan)
        fifteenfour=ON
        wasm=OFF
        asan=ON
        ;;
    no_tests)
        fifteenfour=ON
        wasm=OFF
        build_tests=OFF
        ;;
    "")
        fifteenfour=ON
        wasm=OFF
        ;;
    help | --help | -h)
        display_usage
        exit 0
        ;;
    *)
        echo "Error: Unknown configuration \"${config}\""
        display_usage
        exit 1
        ;;
esac

echo "===================================================================================================="
echo "Building OpenThread Nexus test platform"
echo "===================================================================================================="
cd "${top_builddir}" || die "cd failed"

CMAKE_ARGS=(
    -GNinja
    -DOT_PLATFORM=nexus
    -DOT_COMPILE_WARNING_AS_ERROR=ON
    -DOT_THREAD_VERSION=1.4
    -DOT_APP_CLI=OFF
    -DOT_APP_NCP=OFF
    -DOT_APP_RCP=OFF
    -DOT_15_4="${fifteenfour}"
    -DOT_MLE_LONG_ROUTES="${long_routes}"
    -DOT_TIME_SYNC="${time_sync}"
    -DOT_MESSAGE_USE_HEAP="${message_use_heap}"
    -DOT_NEXUS_NUM_MESSAGE_BUFFERS="${num_message_buffers}"
    -DOT_CRYPTO_LIB="${crypto_lib}"
    -DOT_NEXUS_BUILD_TESTS="${build_tests}"
    -DOT_PROJECT_CONFIG="${top_srcdir}/tests/nexus/openthread-core-nexus-config.h"
)

if [ "${asan}" = "ON" ]; then
    sanitizer_flags="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer"
    CMAKE_ARGS+=(
        -DCMAKE_C_FLAGS="${CFLAGS:+${CFLAGS} }${sanitizer_flags}"
        -DCMAKE_CXX_FLAGS="${CXXFLAGS:+${CXXFLAGS} }${sanitizer_flags}"
        -DCMAKE_C_FLAGS_DEBUG="-g1"
        -DCMAKE_CXX_FLAGS_DEBUG="-g1"
        -DCMAKE_EXE_LINKER_FLAGS="${LDFLAGS:+${LDFLAGS} }-fsanitize=address,undefined"
        -DCMAKE_SHARED_LINKER_FLAGS="${LDFLAGS:+${LDFLAGS} }-fsanitize=address,undefined"
    )
elif [ "${wasm}" = "OFF" ]; then
    CMAKE_ARGS+=(
        -UCMAKE_C_FLAGS
        -UCMAKE_CXX_FLAGS
        -UCMAKE_C_FLAGS_DEBUG
        -UCMAKE_CXX_FLAGS_DEBUG
        -UCMAKE_EXE_LINKER_FLAGS
        -UCMAKE_SHARED_LINKER_FLAGS
    )
fi

if [ "${wasm}" = "ON" ]; then
    emcmake cmake "${CMAKE_ARGS[@]}" "${EXTRA_CMAKE_ARGS[@]}" "${top_srcdir}" || die
else
    cmake "${CMAKE_ARGS[@]}" -DOT_NEXUS_GRPC="${OT_NEXUS_GRPC:-OFF}" "${EXTRA_CMAKE_ARGS[@]}" "${top_srcdir}" || die
fi

cmake --build . || die

exit 0
