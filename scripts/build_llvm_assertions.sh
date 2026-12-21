#!/usr/bin/env bash
# Fetch, verify, and build pinned LLVM 21.1.8 with assertions enabled into a
# git-ignored directory (default: build/llvm-assertions, overridable via
# SLANG_LLVM_ASSERTIONS_DIR). Only the libraries and targets used by
# simple_lang are built, and parallelism is bounded by available RAM.
set -euo pipefail

LLVM_VERSION="21.1.8"
LLVM_TARBALL="llvm-project-${LLVM_VERSION}.src.tar.xz"
LLVM_URL="https://github.com/llvm/llvm-project/releases/download/llvmorg-${LLVM_VERSION}/${LLVM_TARBALL}"
LLVM_SHA256="4633a23617fa31a3ea51242586ea7fb1da7140e426bd62fc164261fe036aa142"

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
INSTALL_DIR="${SLANG_LLVM_ASSERTIONS_DIR:-${REPO_ROOT}/build/llvm-assertions}"
WORK_DIR="${SLANG_LLVM_ASSERTIONS_BUILD_DIR:-${INSTALL_DIR}.work}"
TARGETS="${SLANG_LLVM_TARGETS:-X86;AArch64;ARM}"

if [ -x "${INSTALL_DIR}/bin/llvm-config" ] &&
   [ "$("${INSTALL_DIR}/bin/llvm-config" --version)" = "${LLVM_VERSION}" ] &&
   [ "$("${INSTALL_DIR}/bin/llvm-config" --assertion-mode)" = "ON" ]; then
    echo "LLVM ${LLVM_VERSION} (assertions ON) already installed at ${INSTALL_DIR}"
    exit 0
fi

mkdir -p "${WORK_DIR}" "${INSTALL_DIR}"
TARBALL_PATH="${WORK_DIR}/${LLVM_TARBALL}"

if [ ! -f "${TARBALL_PATH}" ]; then
    echo "Downloading ${LLVM_URL}..."
    curl -fsSL --retry 3 -o "${TARBALL_PATH}.part" "${LLVM_URL}"
    mv "${TARBALL_PATH}.part" "${TARBALL_PATH}"
fi

echo "${LLVM_SHA256}  ${TARBALL_PATH}" | sha256sum -c -

SRC_DIR="${WORK_DIR}/llvm-project-${LLVM_VERSION}.src"
if [ ! -d "${SRC_DIR}/llvm" ]; then
    echo "Extracting ${LLVM_TARBALL}..."
    tar -xf "${TARBALL_PATH}" -C "${WORK_DIR}"
fi

# Limit parallel compile/link jobs by available memory (~2 GB per compile job,
# 1 link job) so smaller hosts do not OOM.
NPROC="$(nproc 2>/dev/null || echo 2)"
MEM_KB="$(awk '/MemAvailable:/ {print $2; exit}' /proc/meminfo 2>/dev/null || echo 4194304)"
MEM_GB=$(( MEM_KB / 1048576 ))
COMPILE_JOBS=$(( MEM_GB / 2 ))
if [ "${COMPILE_JOBS}" -lt 1 ]; then COMPILE_JOBS=1; fi
if [ "${COMPILE_JOBS}" -gt "${NPROC}" ]; then COMPILE_JOBS="${NPROC}"; fi
LINK_JOBS=1
if [ "${MEM_GB}" -ge 12 ]; then LINK_JOBS=2; fi

CXX_COMPILER="${CXX:-clang++-21}"
C_COMPILER="${CC:-clang-21}"
if ! command -v "${CXX_COMPILER}" >/dev/null 2>&1; then CXX_COMPILER=c++; fi
if ! command -v "${C_COMPILER}" >/dev/null 2>&1; then C_COMPILER=cc; fi

BUILD_DIR="${WORK_DIR}/build"
echo "Configuring LLVM ${LLVM_VERSION} (assertions ON, targets=${TARGETS}, compile_jobs=${COMPILE_JOBS}, link_jobs=${LINK_JOBS})..."
cmake -S "${SRC_DIR}/llvm" -B "${BUILD_DIR}" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER="${C_COMPILER}" \
    -DCMAKE_CXX_COMPILER="${CXX_COMPILER}" \
    -DCMAKE_INSTALL_PREFIX="${INSTALL_DIR}" \
    -DLLVM_ENABLE_ASSERTIONS=ON \
    -DLLVM_TARGETS_TO_BUILD="${TARGETS}" \
    -DLLVM_BUILD_LLVM_DYLIB=ON \
    -DLLVM_LINK_LLVM_DYLIB=ON \
    -DLLVM_INCLUDE_TESTS=OFF \
    -DLLVM_INCLUDE_BENCHMARKS=OFF \
    -DLLVM_INCLUDE_EXAMPLES=OFF \
    -DLLVM_INCLUDE_DOCS=OFF \
    -DLLVM_ENABLE_BINDINGS=OFF \
    -DLLVM_ENABLE_OCAMLDOC=OFF \
    -DLLVM_ENABLE_Z3_SOLVER=OFF \
    -DLLVM_PARALLEL_COMPILE_JOBS="${COMPILE_JOBS}" \
    -DLLVM_PARALLEL_LINK_JOBS="${LINK_JOBS}"

echo "Building and installing LLVM ${LLVM_VERSION}..."
cmake --build "${BUILD_DIR}" --target install -j "${COMPILE_JOBS}"

echo "Verified: $("${INSTALL_DIR}/bin/llvm-config" --version), assertions=$("${INSTALL_DIR}/bin/llvm-config" --assertion-mode)"
