#!/bin/sh
#
# Use this script to run your program LOCALLY.
#
# Note: Changing this script WILL NOT affect how CodeCrafters runs your program.
#
# Learn more: https://codecrafters.io/program-interface

set -e # Exit early if any commands fail

# Copied from .codecrafters/compile.sh
#
# - Edit this to change how your program compiles locally
# - Edit .codecrafters/compile.sh to change how your program compiles remotely
(
  cd "$(dirname "$0")" # Ensure compile steps are run within the repository directory
  if [ -n "$VCPKG_ROOT" ] && [ -d "$VCPKG_ROOT/scripts/buildsystems" ]; then
    echo "Using vcpkg toolchain from $VCPKG_ROOT"
    cmake -B build -S . -DCMAKE_TOOLCHAIN_FILE=${VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake
  else
    echo "No valid VCPKG_ROOT found — building without vcpkg."
    cmake -B build -S . \
      -DZLIB_ROOT=$(brew --prefix zlib) \
      -DOPENSSL_ROOT_DIR=$(brew --prefix openssl) \
      -G "Unix Makefiles"
  fi
  cmake --build ./build
)

# Copied from .codecrafters/run.sh
#
# - Edit this to change how your program runs locally
# - Edit .codecrafters/run.sh to change how your program runs remotely
exec $(dirname "$0")/build/git "$@"
