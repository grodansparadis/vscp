// FILE: vscphelper.cpp
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright (C) 2000-2027 Ake Hedman and contributors, the VSCP project
// <info@vscp.org>
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
//

#ifdef WIN32
#include <pch.h>
#endif

#include <limits.h>
#include <math.h>
#include <cmath>
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/types.h>

namespace {
void helperLogEntry(const char *function) noexcept;
}

#ifdef _WIN32
#ifndef _WINSOCK_DEPRECATED_NO_WARNINGS
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#endif
#include <io.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#define access _access_s
// Windows alternative for timegm (converts struct tm to time_t in UTC)
#define timegm _mkgmtime
// Windows alternative for clock_gettime
#ifndef CLOCK_REALTIME
#define CLOCK_REALTIME 0
#endif
////////////////////////////////////////////////////////////////
// clock_gettime
//
static inline int
clock_gettime(int, struct timespec *ts)
{
  helperLogEntry(__func__);
  __int64 wintime;
  GetSystemTimeAsFileTime((FILETIME *) &wintime);
  wintime -= 116444736000000000LL; // 1601 to 1970 epoch
  ts->tv_sec  = wintime / 10000000LL;
  ts->tv_nsec = (wintime % 10000000LL) * 100;
  return 0;
}
#else
#include <arpa/inet.h>
#include <dirent.h>
#include <grp.h>
#include <netdb.h>
#include <pwd.h>
#include <sys/time.h>
#include <sys/times.h>
#include <unistd.h>
#endif

#include <expat.h>
#include <nlohmann/json.hpp>

#include <canal-macro.h>
#include <crc.h>
#include <crc8.h>
#include <vscp-aes.h>
#include <vscpbase64.h>
#include <vscpmd5.h>

#include <guid.h>
// #include <mdf.h>
#include <vscp.h>
#include <vscp-socket-address.h>
#include <vscphelper.h>
#include "vscp-units.h"
#ifdef VSCP_ENABLE_HELPER_LOGGING
#include "vscphelperlogging.h"
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <deque>
#include <fstream>
#include <functional>
#include <ios>
#include <iostream>
#include <locale>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <spdlog/async.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include <openssl/evp.h>
#include <openssl/crypto.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

#define UNUSED(expr)                                                                                                   \
  do {                                                                                                                 \
    (void) (expr);                                                                                                     \
  } while (0)

// Check windows
#if _WIN32 || _WIN64
#if _WIN64
#define ENVIRONMENT64
#else
#define ENVIRONMENT32
#endif
#endif

// Check GCC
#if __GNUC__
#if __x86_64__ || __ppc64__
#define ENVIRONMENT64
#else
#define ENVIRONMENT32
#endif
#endif

#define vsnprintf_impl vsnprintf
#define XML_BUFF_SIZE  0xffff

using namespace std;

namespace {

////////////////////////////////////////////////////////////////
// helperLogEntry
//
void
helperLogEntry(const char *function) noexcept
{
#ifndef VSCP_DISABLE_HELPER_LOGGING
  vscphelper_logFunctionEntry("helper", function);
#else
  (void) function;
#endif
}

////////////////////////////////////////////////////////////////
// helperLogFailure
//
void
helperLogFailure(const char *function, int error = 0) noexcept
{
#ifndef VSCP_DISABLE_HELPER_LOGGING
  vscphelper_logFunctionFailure("helper", function, error);
#else
  int savedError = errno;
#ifdef _WIN32
  DWORD savedWindowsError = GetLastError();
  int savedSocketError = WSAGetLastError();
#endif
  if (error) {
    fprintf(stderr, "VSCP helper: %s failed (error %d)\n", function, error);
  }
  else {
    fprintf(stderr, "VSCP helper: %s failed\n", function);
  }
#ifdef _WIN32
  WSASetLastError(savedSocketError);
  SetLastError(savedWindowsError);
#endif
  errno = savedError;
#endif
}

////////////////////////////////////////////////////////////////
// helperLogBoolResult
//
bool
helperLogBoolResult(const char *function, bool result) noexcept
{
  if (!result) {
    helperLogFailure(function);
  }
  return result;
}

////////////////////////////////////////////////////////////////
// helperLogStatusResult
//
int
helperLogStatusResult(const char *function, int result) noexcept
{
  if (result != VSCP_ERROR_SUCCESS) {
    helperLogFailure(function, result);
  }
  return result;
}

////////////////////////////////////////////////////////////////
// helperLogNegativeResult
//
int
helperLogNegativeResult(const char *function, int result) noexcept
{
  if (result < 0) {
    helperLogFailure(function, result);
  }
  return result;
}

////////////////////////////////////////////////////////////////
// helperLogSizeResult
//
size_t
helperLogSizeResult(const char *function, size_t result) noexcept
{
  if (!result) {
    helperLogFailure(function);
  }
  return result;
}

////////////////////////////////////////////////////////////////
// helperLogWaitResult
//
int
helperLogWaitResult(const char *function, int result, int error) noexcept
{
  if (result) {
    if (error == ETIMEDOUT) {
#ifndef VSCP_DISABLE_HELPER_LOGGING
      vscphelper_logFunctionStatus("helper", function, error);
#endif
    }
    else {
      helperLogFailure(function, error);
    }
  }
  return result;
}

} // namespace

static std::atomic<bool> g_vscp_use_openssl_frame_crypto(false);

////////////////////////////////////////////////////////////////
// vscp_getOpenSslCipherFromAlgorithm
//
static const EVP_CIPHER *
vscp_getOpenSslCipherFromAlgorithm(uint8_t algorithm)
{
  helperLogEntry(__func__);
  switch (algorithm) {

    case VSCP_ENCRYPTION_AES128:
      return EVP_aes_128_cbc();

    case VSCP_ENCRYPTION_AES192:
      return EVP_aes_192_cbc();

    case VSCP_ENCRYPTION_AES256:
      return EVP_aes_256_cbc();

    default:
      helperLogFailure(__func__);
      return nullptr;
  }
}

////////////////////////////////////////////////////////////////
// vscp_pkcs7Pad
//
static bool
vscp_pkcs7Pad(const uint8_t *input, size_t len, std::vector<uint8_t> &padded)
{
  helperLogEntry(__func__);
  constexpr size_t block_size = 16;
  if ((nullptr == input) || (len > SIZE_MAX - block_size)) {
    return helperLogBoolResult(__func__, false);
  }

  const uint8_t padlen = (uint8_t) (block_size - (len % block_size));
  padded.assign(len + padlen, padlen);
  if (len) {
    memcpy(padded.data(), input, len);
  }

  return true;
}

////////////////////////////////////////////////////////////////
// vscp_pkcs7Unpad
//
static bool
vscp_pkcs7Unpad(uint8_t *plaintext, size_t &len)
{
  helperLogEntry(__func__);
  constexpr size_t block_size = 16;
  if ((nullptr == plaintext) || !len || (len % block_size)) {
    return helperLogBoolResult(__func__, false);
  }

  const uint8_t padlen = plaintext[len - 1];
  if (!padlen || (padlen > block_size) || (padlen > len)) {
    return helperLogBoolResult(__func__, false);
  }

  for (size_t i = len - padlen; i < len; ++i) {
    if (plaintext[i] != padlen) {
      return helperLogBoolResult(__func__, false);
    }
  }

  // The frame format carries its own payload length, so keep the legacy
  // zero-filled tail after removing the PKCS#7 padding.
  memset(plaintext + len - padlen, 0, padlen);
  len -= padlen;
  return true;
}

////////////////////////////////////////////////////////////////
// vscp_validFrameCrc
//
static bool
vscp_validFrameCrc(const uint8_t *frame, size_t len)
{
  helperLogEntry(__func__);
  if (len < 5 || len - 3 > INT_MAX) {
    return helperLogBoolResult(__func__, false);
  }
  const uint16_t expected = ((uint16_t) frame[len - 2] << 8) | frame[len - 1];
  return helperLogBoolResult(__func__, crcSlow(frame + 1, (int) (len - 3)) == expected);
}

////////////////////////////////////////////////////////////////
// vscp_validateDecryptedFrame
//
static bool
vscp_validateDecryptedFrame(uint8_t *frame, size_t len)
{
  helperLogEntry(__func__);
  size_t payload_len = len - 1;
  return helperLogBoolResult(__func__, vscp_pkcs7Unpad(frame + 1, payload_len) && vscp_validFrameCrc(frame, payload_len + 1));
}

////////////////////////////////////////////////////////////////
// vscp_resolveFrameCryptoAlgorithm
//
static uint8_t
vscp_resolveFrameCryptoAlgorithm(uint8_t algorithm, const uint8_t *input)
{
  helperLogEntry(__func__);
  if (VSCP_ENCRYPTION_FROM_TYPE_BYTE == (algorithm & 0x0f)) {
    return input[0] & 0x0f;
  }

  return algorithm;
}

////////////////////////////////////////////////////////////////
// vscp_getEncryptionIv
//
static bool
vscp_getEncryptionIv(uint8_t *target, const uint8_t *iv)
{
  helperLogEntry(__func__);
  if (nullptr == iv) {
    // OpenSSL CSPRNG. getRandomIV() falls back to a predictable pattern on
    // Windows when rand_s fails.
    return helperLogBoolResult(__func__, (1 == RAND_bytes(target, 16)));
  }

  memcpy(target, iv, 16);
  return true;
}

////////////////////////////////////////////////////////////////
// vscp_validateEvpArgs
//
static bool
vscp_validateEvpArgs(const EVP_CIPHER *pcipher,
                     uint8_t *output,
                     const uint8_t *input,
                     const uint8_t *key,
                     const uint8_t *iv)
{
  helperLogEntry(__func__);
  if (nullptr == pcipher) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == output) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == input) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == key) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == iv) {
    return helperLogBoolResult(__func__, false);
  }

  return true;
}

////////////////////////////////////////////////////////////////
// vscp_evpEncryptBuffer
//
static bool
vscp_evpEncryptBuffer(const EVP_CIPHER *pcipher,
                      uint8_t *output,
                      const uint8_t *input,
                      size_t len,
                      const uint8_t *key,
                      const uint8_t *iv)
{
  helperLogEntry(__func__);
  if (!vscp_validateEvpArgs(pcipher, output, input, key, iv)) {
    return helperLogBoolResult(__func__, false);
  }

  EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
  if (nullptr == ctx) {
    return helperLogBoolResult(__func__, false);
  }

  int outlen1 = 0;
  int outlen2 = 0;
  if (!EVP_EncryptInit_ex(ctx, pcipher, nullptr, key, iv)) {
    EVP_CIPHER_CTX_free(ctx);
    return helperLogBoolResult(__func__, false);
  }

  if (!EVP_CIPHER_CTX_set_padding(ctx, 0)) {
    EVP_CIPHER_CTX_free(ctx);
    return helperLogBoolResult(__func__, false);
  }

  if (!EVP_EncryptUpdate(ctx, output, &outlen1, input, (int) len)) {
    EVP_CIPHER_CTX_free(ctx);
    return helperLogBoolResult(__func__, false);
  }

  if (!EVP_EncryptFinal_ex(ctx, output + outlen1, &outlen2)) {
    EVP_CIPHER_CTX_free(ctx);
    return helperLogBoolResult(__func__, false);
  }

  EVP_CIPHER_CTX_free(ctx);

  return helperLogBoolResult(__func__, (((size_t) outlen1 + (size_t) outlen2) == len));
}

////////////////////////////////////////////////////////////////
// vscp_evpDecryptBuffer
//
static bool
vscp_evpDecryptBuffer(const EVP_CIPHER *pcipher,
                      uint8_t *output,
                      const uint8_t *input,
                      size_t len,
                      const uint8_t *key,
                      const uint8_t *iv)
{
  helperLogEntry(__func__);
  if (!vscp_validateEvpArgs(pcipher, output, input, key, iv)) {
    return helperLogBoolResult(__func__, false);
  }

  EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
  if (nullptr == ctx) {
    return helperLogBoolResult(__func__, false);
  }

  int outlen1 = 0;
  int outlen2 = 0;
  if (!EVP_DecryptInit_ex(ctx, pcipher, nullptr, key, iv)) {
    EVP_CIPHER_CTX_free(ctx);
    return helperLogBoolResult(__func__, false);
  }

  if (!EVP_CIPHER_CTX_set_padding(ctx, 0)) {
    EVP_CIPHER_CTX_free(ctx);
    return helperLogBoolResult(__func__, false);
  }

  if (!EVP_DecryptUpdate(ctx, output, &outlen1, input, (int) len)) {
    EVP_CIPHER_CTX_free(ctx);
    return helperLogBoolResult(__func__, false);
  }

  if (!EVP_DecryptFinal_ex(ctx, output + outlen1, &outlen2)) {
    EVP_CIPHER_CTX_free(ctx);
    return helperLogBoolResult(__func__, false);
  }

  EVP_CIPHER_CTX_free(ctx);

  return helperLogBoolResult(__func__, (0 == outlen2) && (((size_t) outlen1) == len));
}

////////////////////////////////////////////////////////////////
// vscp_encryptFrameOpenSSL
//
static size_t
vscp_encryptFrameOpenSSL(uint8_t *output,
                         uint8_t *input,
                         size_t len,
                         const uint8_t *key,
                         const uint8_t *iv,
                         uint8_t nAlgorithm)
{
  helperLogEntry(__func__);
  uint8_t generated_iv[16];

  if (nullptr == output || nullptr == input || !len) {
    return helperLogSizeResult(__func__, 0);
  }

  nAlgorithm = vscp_resolveFrameCryptoAlgorithm(nAlgorithm, input);
  // If no encryption needed - return
  if (VSCP_ENCRYPTION_NONE == nAlgorithm) {
    memmove(output, input, len);
    output[0] &= 0xf0;
    return len;
  }

  const EVP_CIPHER *pcipher = vscp_getOpenSslCipherFromAlgorithm(nAlgorithm);
  if (nullptr == pcipher || nullptr == key) {
    return helperLogSizeResult(__func__, 0);
  }

  std::vector<uint8_t> plaintext;
  if (!vscp_pkcs7Pad(input + 1, len - 1, plaintext)) {
    return helperLogSizeResult(__func__, 0);
  }
  size_t padlen = plaintext.size();

  // The packet type is always un-encrypted
  output[0] = (input[0] & 0xf0) | nAlgorithm;

  if (!vscp_getEncryptionIv(generated_iv, iv)) {
    return helperLogSizeResult(__func__, 0);
  }

  if (!vscp_evpEncryptBuffer(pcipher, output + 1, plaintext.data(), padlen, key, generated_iv)) {
    return helperLogSizeResult(__func__, 0);
  }

  // Append iv
  memcpy(output + 1 + padlen, generated_iv, 16);
  padlen += 16;

  return padlen + 1; // Count packet type byte
}

////////////////////////////////////////////////////////////////
// vscp_decryptFrameOpenSSL
//
static bool
vscp_decryptFrameOpenSSL(uint8_t *output,
                         uint8_t *input,
                         size_t len,
                         const uint8_t *key,
                         const uint8_t *iv,
                         uint8_t nAlgorithm)
{
  helperLogEntry(__func__);
  uint8_t appended_iv[16];
  size_t real_len = len;

  if (nullptr == output || nullptr == input || !len) {
    return helperLogBoolResult(__func__, false);
  }

  nAlgorithm = vscp_resolveFrameCryptoAlgorithm(nAlgorithm, input);
  if (VSCP_ENCRYPTION_NONE == nAlgorithm) {
    if (!vscp_validFrameCrc(input, len)) {
      return helperLogBoolResult(__func__, false);
    }
    memmove(output, input, len);
    return true;
  }
  if (nullptr == key) {
    return helperLogBoolResult(__func__, false);
  }

  // If iv is not given it should be fetched from the end of input
  if (nullptr == iv) {
    if (len < 1 + 16 + 16) {
      return helperLogBoolResult(__func__, false);
    }
    memcpy(appended_iv, (input + len - 16), 16);
    real_len -= 16;
  }
  else {
    memcpy(appended_iv, iv, 16);
  }

  if ((real_len < 1 + 16) || ((real_len - 1) % 16)) {
    return helperLogBoolResult(__func__, false);
  }

  // Preserve packet type which always is un-encrypted
  output[0] = input[0];

  const EVP_CIPHER *pcipher = vscp_getOpenSslCipherFromAlgorithm(nAlgorithm);
  if (nullptr == pcipher) {
    return helperLogBoolResult(__func__, false);
  }

  if (!vscp_evpDecryptBuffer(pcipher, output + 1, input + 1, real_len - 1, key, appended_iv)) {
    return helperLogBoolResult(__func__, false);
  }

  return helperLogBoolResult(__func__, vscp_validateDecryptedFrame(output, real_len));
}

// https://github.com/nlohmann/json
using json = nlohmann::json;

////////////////////////////////////////////////////////////////////////////////
// jsonArrayToBytes
//
// Event data from a JSON array. Every element must be an integer 0-255: a
// float, a string or a value out of range fails (converting such a value
// straight to uint8_t is undefined for floats and silently wrong for the rest).
//

static bool
jsonArrayToBytes(const json &arr, std::vector<uint8_t> &out)
{
  out.clear();
  if (!arr.is_array()) {
    return false;
  }
  out.reserve(arr.size());
  for (const auto &v : arr) {
    if (v.is_number_unsigned()) {
      uint64_t u = v.get<uint64_t>();
      if (u > 255) {
        return false;
      }
      out.push_back((uint8_t) u);
    }
    else if (v.is_number_integer()) {
      int64_t i = v.get<int64_t>();
      if ((i < 0) || (i > 255)) {
        return false;
      }
      out.push_back((uint8_t) i);
    }
    else {
      return false;
    }
  }
  return true;
}

// ***************************************************************************
//                              General Helpers
// ***************************************************************************

///////////////////////////////////////////////////////////////////////////////
// vscp_is64Bit
//

int
vscp_is64Bit()
{
  helperLogEntry(__func__);
#ifdef ENVIRONMENT64
  return -1;
#else
  return 0;
#endif
}

///////////////////////////////////////////////////////////////////////////////
// vscp_is32Bit
//

int
vscp_is32Bit()
{
  helperLogEntry(__func__);
#ifdef ENVIRONMENT32
  return -1;
#else
  return 0;
#endif
}

///////////////////////////////////////////////////////////////////////////////
// vscp_isLittleEndian
//

int
vscp_isLittleEndian(void)
{
  helperLogEntry(__func__);
  int x = 1;
  return (*(char *) &x);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_isBigEndian
//
//

int
vscp_isBigEndian(void)
{
  helperLogEntry(__func__);
  return ~vscp_isLittleEndian();
}

///////////////////////////////////////////////////////////////////////////////
// vscp_mem_usage
//
// https://gist.github.com/thirdwing/da4621eb163a886a03c5

#ifndef WIN32
void
vscp_mem_usage(double &vm_usage, double &resident_set)
{
  helperLogEntry(__func__);
  vm_usage     = 0.0;
  resident_set = 0.0;

  // the two fields we want
  unsigned long vsize;
  long rss;

  {
    std::string ignore;
    std::ifstream ifs("/proc/self/stat",
                      std::ios_base::in); // get info from proc directory
    ifs >> ignore >> ignore >> ignore >> ignore >> ignore >> ignore >> ignore >> ignore >> ignore >> ignore >> ignore >>
      ignore >> ignore >> ignore >> ignore >> ignore >> ignore >> ignore >> ignore >> ignore >> ignore >> ignore >>
      vsize >> rss;
    ifs.close();
  }
  long page_size_kb = sysconf(_SC_PAGE_SIZE) / 1024; // in case x86-64 is configured to use 2MB pages
  vm_usage          = vsize / 1024.0;
  resident_set      = rss * page_size_kb;
}
#endif

///////////////////////////////////////////////////////////////////////////////
// vscp_sem_wait
//

#ifdef WIN32
////////////////////////////////////////////////////////////////
// vscp_sem_wait
//
int
vscp_sem_wait(HANDLE *phHandle, uint32_t waitms)
{
  helperLogEntry(__func__);
  int rv;

  DWORD dwrv = WaitForSingleObject(*phHandle, waitms);
  if (WAIT_OBJECT_0 == dwrv) {
    rv = 0;
  }
  else if (WAIT_TIMEOUT == dwrv) {
    rv = ETIMEDOUT;
  }
  else {
    rv = -1;
  }
  return helperLogWaitResult(__func__, rv, rv == ETIMEDOUT ? ETIMEDOUT : (rv ? static_cast<int>(GetLastError()) : 0));
}
#else
////////////////////////////////////////////////////////////////
// vscp_sem_wait
//
int
vscp_sem_wait(sem_t *sem, uint32_t waitms)
{
  helperLogEntry(__func__);
  // Wait time must be less than four seconds
  if (waitms >= 4000) {
    helperLogFailure(__func__, VSCP_ERROR_PARAMETER);
    return -1;
  }

#if defined(__linux__) && defined(_GNU_SOURCE)
  // Linux version with sem_timedwait (only on Linux with GNU extensions)
  uint64_t ns;
  struct timespec ts;

  if (-1 == clock_gettime(CLOCK_REALTIME, &ts)) {
    helperLogFailure(__func__, errno);
    return -1;
  }

  ns = ts.tv_nsec + (waitms * 1000000);
  ts.tv_sec += (ns / 1000000000);
  ts.tv_nsec = ns % 1000000000;

  int result = sem_timedwait(sem, &ts);
  return helperLogWaitResult(__func__, result, result ? errno : 0);
#elif defined(__APPLE__)
  // macOS does not support unnamed POSIX semaphores (sem_init returns ENOSYS).
  // Since the semaphore is non-functional, just sleep for the timeout period.
  usleep(waitms * 1000);
  errno = ETIMEDOUT;
  return helperLogWaitResult(__func__, -1, ETIMEDOUT);
#else
  // Portable version using sem_trywait with polling (BSD, other Unix)
  uint32_t elapsed        = 0;
  const uint32_t sleep_ms = 1; // Sleep 1ms between attempts

  while (elapsed < waitms) {
    if (sem_trywait(sem) == 0) {
      return 0; // Successfully acquired semaphore
    }

    if (errno != EAGAIN) {
      helperLogFailure(__func__, errno);
      return -1; // Real error
    }

    usleep(sleep_ms * 1000); // Sleep 1ms
    elapsed += sleep_ms;
  }

  errno = ETIMEDOUT;
  return helperLogWaitResult(__func__, -1, ETIMEDOUT); // Timeout
#endif
}
#endif

///////////////////////////////////////////////////////////////////////////////
// vscp_sem_post
//

#ifdef WIN32
////////////////////////////////////////////////////////////////
// vscp_sem_post
//
int
vscp_sem_post(HANDLE *phHandle)
{
  helperLogEntry(__func__);
  if (!ReleaseSemaphore(*phHandle, 1, NULL)) {
    helperLogFailure(__func__, static_cast<int>(GetLastError()));
  }
  return 0;
}
#else
////////////////////////////////////////////////////////////////
// vscp_sem_post
//
int
vscp_sem_post(sem_t *sem)
{
  helperLogEntry(__func__);
  if (sem_post(sem) != 0) {
    helperLogFailure(__func__, errno);
  }
  return 0;
}
#endif

#ifdef WIN32
////////////////////////////////////////////////////////////////
// vscp_usleep
//
static void
vscp_usleep(__int64 usec)
{
  helperLogEntry(__func__);
  HANDLE timer;
  LARGE_INTEGER ft;

  ft.QuadPart = -(10 * usec); // Convert to 100 nanosecond interval, negative value indicates relative time

  timer = CreateWaitableTimer(nullptr, TRUE, nullptr);
  if (!timer) {
    helperLogFailure(__func__, static_cast<int>(GetLastError()));
  }
  if (!SetWaitableTimer(timer, &ft, 0, nullptr, nullptr, 0)) {
    helperLogFailure(__func__, static_cast<int>(GetLastError()));
  }
  if (WaitForSingleObject(timer, INFINITE) == WAIT_FAILED) {
    helperLogFailure(__func__, static_cast<int>(GetLastError()));
  }
  if (!CloseHandle(timer)) {
    helperLogFailure(__func__, static_cast<int>(GetLastError()));
  }
}
#endif

///////////////////////////////////////////////////////////////////////////////
// vscp_almostEqualRelativeFloat
//

bool
vscp_almostEqualRelativeFloat(float A, float B, float maxRelDiff)
{
  helperLogEntry(__func__);
  // Calculate the difference.
  float diff = fabs(A - B);
  A          = fabs(A);
  B          = fabs(B);

  // Find the largest
  float largest = (B > A) ? B : A;

  if (diff <= (largest * maxRelDiff)) {
    return true;
  }

  return false;
}

union Float_t {
  ////////////////////////////////////////////////////////////////
  // Float_t
  //
  Float_t(float num = 0.0f)
    : f(num)
  {
    helperLogEntry(__func__);
  }
  // Portable extraction of components.
  ////////////////////////////////////////////////////////////////
  // Negative
  //
  bool Negative() const { helperLogEntry(__func__); return i < 0; }
  ////////////////////////////////////////////////////////////////
  // RawMantissa
  //
  int32_t RawMantissa() const { helperLogEntry(__func__); return i & ((1 << 23) - 1); }
  ////////////////////////////////////////////////////////////////
  // RawExponent
  //
  int32_t RawExponent() const { helperLogEntry(__func__); return (i >> 23) & 0xFF; }

  int32_t i;
  float f;
#ifdef _DEBUG
  struct { // Bitfields for exploration. Do not use in production code.
    uint32_t mantissa : 23;
    uint32_t exponent : 8;
    uint32_t sign : 1;
  } parts;
#endif
};

///////////////////////////////////////////////////////////////////////////////
// vscp_almostEqualUlpsAndAbsFloat
//

bool
vscp_almostEqualUlpsAndAbsFloat(float A, float B, float maxDiff, int maxUlpsDiff)
{
  helperLogEntry(__func__);
  // Check if the numbers are really close -- needed
  // when comparing numbers near zero.
  float absDiff = fabs(A - B);
  if (absDiff <= maxDiff) {
    return true;
  }

  Float_t uA(A);
  Float_t uB(B);

  // Different signs means they do not match.
  if (uA.Negative() != uB.Negative()) {
    return false;
  }

  // Find the difference in ULPs.
  int ulpsDiff = abs(uA.i - uB.i);
  if (ulpsDiff <= maxUlpsDiff) {
    return true;
  }

  return false;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_almostEqualRelativeAndAbsFloat
//

bool
vscp_almostEqualRelativeAndAbsFloat(float A, float B, float maxDiff, float maxRelDiff)
{
  helperLogEntry(__func__);
  // Check if the numbers are really close -- needed
  // when comparing numbers near zero.
  float diff = fabs(A - B);
  if (diff <= maxDiff) {
    return true;
  }

  A             = fabs(A);
  B             = fabs(B);
  float largest = (B > A) ? B : A;

  if (diff <= (largest * maxRelDiff)) {
    return true;
  }

  return false;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_almostEqualRelativeDouble
//

bool
vscp_almostEqualRelativeDouble(double A, double B, double maxRelDiff)
{
  helperLogEntry(__func__);
  // Calculate the difference.
  double diff = fabs(A - B);
  A           = fabs(A);
  B           = fabs(B);

  // Find the largest
  double largest = (B > A) ? B : A;

  if (diff <= (largest * maxRelDiff)) {
    return true;
  }

  return false;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_lowercase
//

int
vscp_lowercase(const char *s)
{
  helperLogEntry(__func__);
  return tolower(*(const unsigned char *) s);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_strcasecmp
//

int
vscp_strcasecmp(const char *s1, const char *s2)
{
  helperLogEntry(__func__);
  int diff = 0;

  do {
    diff = vscp_lowercase(s1++) - vscp_lowercase(s2++);
  } while (diff == 0 && s1[-1] != '\0');

  return diff;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_strncasecmp
//

int
vscp_strncasecmp(const char *s1, const char *s2, size_t len)
{
  helperLogEntry(__func__);
  int diff = 0;

  if (len > 0) {
    do {
      diff = vscp_lowercase(s1++) - vscp_lowercase(s2++);
    } while (diff == 0 && s1[-1] != '\0' && --len > 0);
  }

  return diff;
}


////////////////////////////////////////////////////////////////////////////////
// vscp_strlcpy
//

void
vscp_strlcpy(char *dst, const char *src, size_t n)
{
  helperLogEntry(__func__);
  for (; *src != '\0' && n > 1; n--) {
    *dst++ = *src++;
  }

  *dst = '\0';
}

////////////////////////////////////////////////////////////////////////////////
// vscp_strndup
//

char *
vscp_strndup(const char *ptr, size_t len)
{
  helperLogEntry(__func__);
  char *p;

  if ((p = (char *) malloc(len + 1)) != nullptr) {
    vscp_strlcpy(p, ptr, len + 1);
  }
  else {
    helperLogFailure(__func__);
  }

  return p;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_strdup
//

char *
vscp_strdup(const char *str)
{
  helperLogEntry(__func__);
  return vscp_strndup(str, strlen(str));
}

////////////////////////////////////////////////////////////////////////////////
// vscp_strcasestr
//

const char *
vscp_strcasestr(const char *big_str, const char *small_str)
{
  helperLogEntry(__func__);
  size_t i, big_len = strlen(big_str), small_len = strlen(small_str);

  if (big_len >= small_len) {

    for (i = 0; i <= (big_len - small_len); i++) {

      if (0 == vscp_strncasecmp(big_str + i, small_str, small_len)) {
        return big_str + i;
      }
    }
  }

  return nullptr;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_stristr
//

char *
vscp_stristr(char *str1, const char *str2)
{
  helperLogEntry(__func__);
  char *p1       = str1;
  const char *p2 = str2;
  char *r        = *p2 == 0 ? str1 : 0;

  while (*p1 != 0 && *p2 != 0) {
    if (tolower((unsigned char) *p1) == tolower((unsigned char) *p2)) {
      if (r == 0) {
        r = p1;
      }

      p2++;
    }
    else {
      p2 = str2;
      if (tolower((unsigned char) *p1) == tolower((unsigned char) *p2)) {
        r = p1;
        p2++;
      }
      else {
        r = 0;
      }
    }

    p1++;
  }

  return *p2 == 0 ? r : 0;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_trimWhiteSpace
//

char *
vscp_trimWhiteSpace(char *str)
{
  helperLogEntry(__func__);
  char *end;

  // Trim leading space
  while (isspace((unsigned char) *str)) {
    str++;
  }

  if (0 == *str) { // All spaces?
    return str;
  }

  // Trim trailing space
  end = str + strlen(str) - 1;
  while (end > str && isspace((unsigned char) *end)) {
    end--;
  }

  // Write new null terminator
  *(end + 1) = 0;

  return str;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_reverse
//

char *
vscp_reverse(const char *const s)
{
  helperLogEntry(__func__);
  if (nullptr == s) {
    helperLogFailure(__func__);
    return nullptr;
  }

  size_t i, len = strlen(s);
  char *r = (char *) malloc(len + 1);
  if (nullptr == r) {
    helperLogFailure(__func__);
    return nullptr;
  }

  for (i = 0; i < len; ++i) {
    r[i] = s[len - i - 1];
  }

  r[len] = 0;
  return r;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_rstrstr
//

char *
vscp_rstrstr(const char *s1, const char *s2)
{
  helperLogEntry(__func__);
  size_t s1len = strlen(s1);
  size_t s2len = strlen(s2);
  char *s;

  if (s2len > s1len) {
    return nullptr;
  }

  for (s = (char *) s1 + s1len - s2len; s >= s1; --s) {
    if (0 == strncmp(s, s2, s2len)) {
      return s;
    }
  }

  return nullptr;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_str_format
//

std::string
vscp_str_format(std::string fstr, ...)
{
  helperLogEntry(__func__);
  // Start with twice the format length but never with an empty buffer
  // (an empty format gave a zero sized buffer that strcpy wrote past).
  int final_n, n = std::max<int>(64, ((int) fstr.size()) * 2);
  std::unique_ptr<char[]> formatted;
  va_list ap;
  while (1) {
    formatted.reset(new char[n]); /* Wrap the plain char array into the unique_ptr */
    va_start(ap, fstr);
    final_n = vsnprintf(&formatted[0], n, fstr.c_str(), ap);
    va_end(ap);
    if (final_n < 0) {
      // Encoding error. Retrying would loop forever.
      helperLogFailure(__func__, errno);
      return std::string();
    }
    if (final_n >= n) {
      n = final_n + 1; // Exact size needed including the terminator
    }
    else {
      break;
    }
  }

  return std::string(formatted.get());
}

///////////////////////////////////////////////////////////////////////////////
// vscp_startsWith
//

bool
vscp_startsWith(const std::string &origstr, const std::string &searchstr, std::string *rest)
{
  helperLogEntry(__func__);
  if (0 != origstr.find(searchstr)) {
    if (nullptr != rest) {
      *rest = origstr;
    }
    return false;
  }

  if (nullptr != rest) {
    *rest = origstr.substr(searchstr.length());
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_dirExists
//

int
vscp_dirExists(const char *const path)
{
  helperLogEntry(__func__);
  struct stat info;

  int statRC = stat(path, &info);
  if (statRC != 0) {
    if (errno == ENOENT) {
      return 0;
    } // something along the path does not exist
    if (errno == ENOTDIR) {
      return 0;
    } // something in path prefix is not a dir
    helperLogFailure(__func__, errno);
    return -1;
  }

  return (info.st_mode & S_IFDIR) ? 1 : 0;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getTimeString
//

bool
vscp_getTimeString(char *buf, size_t buf_len, time_t *t)
{
  helperLogEntry(__func__);
  // Check pointers
  if ((nullptr == buf) || (0 == buf_len)) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == t) {
    return helperLogBoolResult(__func__, false);
  }

#if !defined(REENTRANT_TIME)
  struct tm *tm;

#ifdef WIN32
  tm = ((t != nullptr) ? gmtime(t) : nullptr);
#else
  struct tm tbuf;
  tm = ((t != nullptr) ? gmtime_r(t, &tbuf) : nullptr);
#endif
  if (tm != nullptr) {
#else
  struct tm _tm;
  struct tm *tm = &_tm;

  if (t != nullptr) {
    tm = gmtime_r(t, &tbuf);
#endif
    strftime(buf, buf_len, "%a, %d %b %Y %H:%M:%S GMT", tm);
  }
  else {
    vscp_strlcpy(buf, "Thu, 01 Jan 1970 00:00:00 GMT", buf_len);
    buf[buf_len - 1] = '\0';
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getISOTimeString
//

bool
vscp_getISOTimeString(char *buf, size_t buf_len, time_t *t)
{
  helperLogEntry(__func__);
  // Check pointers
  if (nullptr == buf) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == t) {
    return helperLogBoolResult(__func__, false);
  }

#ifdef WIN32
  strftime(buf, buf_len, "%Y-%m-%dT%H:%M:%SZ", gmtime(t));
#else
  struct tm tbuf;
  strftime(buf, buf_len, "%Y-%m-%dT%H:%M:%SZ", gmtime_r(t, &tbuf));
#endif

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_parseISOCombined
//

bool
vscp_parseISOCombined(struct tm *ptm, std::string &dt)
{
  helperLogEntry(__func__);
  size_t pos;
  std::string isodt = dt.c_str();

  // If date is nilled no date/time to parse
  vscp_trim(dt);
  if (!dt.length()) {
    return helperLogBoolResult(__func__, false);
  }

  // Check pointer
  if (nullptr == ptm) {
    return helperLogBoolResult(__func__, false);
  }

  try {
    // year
    ptm->tm_year = stoi(isodt.c_str(), &pos) - 1900;
    pos++; // Move past '-'
    isodt = isodt.substr(pos);

    // month (struct tm counts months from 0)
    ptm->tm_mon = stoi(isodt.c_str(), &pos) - 1;
    pos++; // Move past '-'
    isodt = isodt.substr(pos);

    // day
    ptm->tm_mday = stoi(isodt.c_str(), &pos);
    pos++; // Move past 'T' or ' '
    isodt = isodt.substr(pos);

    // hour
    ptm->tm_hour = stoi(isodt.c_str(), &pos);
    pos++; // Move past ':'
    isodt = isodt.substr(pos);

    // minute
    ptm->tm_min = stoi(isodt.c_str(), &pos);
    pos++; // Move past ':'
    isodt = isodt.substr(pos);

    // second
    ptm->tm_sec = stoi(isodt.c_str(), &pos);
  }
  catch (...) {
    return helperLogBoolResult(__func__, false);
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////

#define NS_PER_SEC   1000000000LL
#define SECS_PER_DAY 86400LL

// Convert civil date to days since 1970-01-01 (Unix epoch)
////////////////////////////////////////////////////////////////
// days_from_civil
//
static int64_t
days_from_civil(int year, int month, int day)
{
  helperLogEntry(__func__);
  year -= (month <= 2);
  int era      = (year >= 0 ? year : year - 399) / 400;
  unsigned yoe = (unsigned) (year - era * 400);                            // [0, 399]
  unsigned doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1; // [0, 365]
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;                    // [0,146096]
  return era * 146097LL + (int64_t) doe - 719468LL;
}

////////////////////////////////////////////////////////////////
// to_unix_ns_embedded
//
int64_t
to_unix_ns_embedded(int year, int month, int day, int hour, int minute, int second, uint32_t timestamp)
{
  helperLogEntry(__func__);
  int64_t days = days_from_civil(year, month, day);
  int64_t sec  = days * SECS_PER_DAY + hour * 3600LL + minute * 60LL + second;

  return sec * NS_PER_SEC + (int64_t) timestamp * 1000LL;
}

////////////////////////////////////////////////////////////////
// vscp_to_unix_ns
//
int64_t
vscp_to_unix_ns(int year, int month, int day, int hour, int minute, int second, uint32_t timestamp)
{
  helperLogEntry(__func__);
  // Convert date to days since epoch
  int64_t days = days_from_civil(year, month, day);

  // Convert everything to seconds
  int64_t total_seconds = days * SECS_PER_DAY + hour * 3600LL + minute * 60LL + second;

  // Convert to nanoseconds
  return total_seconds * NS_PER_SEC + (int64_t) timestamp * 1000LL;
}

///////////////////////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////////
// civil_from_days
//
static void
civil_from_days(int64_t z, int *y, int *m, int *d)
{
  helperLogEntry(__func__);
  // z = days since 1970-01-01
  z += 719468; // shift to civil 0000-03-01 base

  int64_t era     = (z >= 0 ? z : z - 146096) / 146097;
  unsigned doe    = (unsigned) (z - era * 146097); // [0, 146096]
  unsigned yoe    = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t y_full  = (int64_t) yoe + era * 400;
  unsigned doy    = doe - (365 * yoe + yoe / 4 - yoe / 100);
  unsigned mp     = (5 * doy + 2) / 153;
  unsigned d_full = doy - (153 * mp + 2) / 5 + 1;
  unsigned m_full = mp + (mp < 10 ? 3 : -9);

  *y = (int) (y_full + (m_full <= 2));
  *m = (int) m_full;
  *d = (int) d_full;
}

////////////////////////////////////////////////////////////////
// vscp_from_unix_ns
//
void
vscp_from_unix_ns(int *year,
                  int *month,
                  int *day,
                  int *hour,
                  int *minute,
                  int *second,
                  uint32_t *timestamp,
                  int64_t unix_ns)
{
  helperLogEntry(__func__);
  // --- Split seconds and nanoseconds safely ---
  int64_t sec  = unix_ns / NS_PER_SEC;
  int64_t nsec = unix_ns % NS_PER_SEC;

  if (nsec < 0) {
    sec--;
    nsec += NS_PER_SEC;
  }

  // --- Split days and time-of-day ---
  int64_t days = sec / SECS_PER_DAY;
  int64_t rem  = sec % SECS_PER_DAY;

  if (rem < 0) {
    rem += SECS_PER_DAY;
    days--;
  }

  // --- Convert days → Y/M/D ---
  civil_from_days(days, year, month, day);

  // --- Convert remainder → H:M:S ---
  *hour = (int) (rem / 3600);
  rem %= 3600;
  *minute = (int) (rem / 60);
  *second = (int) (rem % 60);

  *timestamp = (uint32_t) (nsec / 1000);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_safe_encode_str
//
//

std::string
vscp_safe_encode_str(const std::string &str)
{
  helperLogEntry(__func__);
  std::string retstr = "";

  for (auto it = str.cbegin(); it != str.cend(); ++it) {
    // Escape backslash and quote (they were emitted unchanged) and
    // control characters. Bytes >= 0x80 (UTF-8) pass through.
    if ('\\' == *it) {
      retstr += "\\\\";
    }
    else if ('\"' == *it) {
      retstr += "\\\"";
    }
    else if ((unsigned char) *it < 32) {
      retstr += vscp_str_format("\\x%x", (unsigned int) (unsigned char) *it);
    }
    else {
      retstr += *it;
    }
  }

  return retstr;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_XML_Escape
//
// Escape "invalid" XML characters for insert in XML file.
// Note: Must be room in original buffer for result
//

bool
vscp_XML_Escape(char * /*dst*/, size_t /*dst_len*/, const char * /*src*/)
{
  helperLogEntry(__func__);
  /*const char escapeCharTbl[6]      = { '&', '\'', '\"', '>', '<', '\0' };
  const char *const escapeSeqTbl[] = {
      "&amp;", "&apos;", "&quot;", "&gt;", "&lt;",
  };


  unsigned int i, j, k;
  unsigned int nRef = 0;
  unsigned int nEscapeChars = strlen( escapeCharTbl );
  unsigned int str_len = strlen( src );
  int nShifts = 0;

  // ******  TODO TODP TODO TODO


  // Go through string
  for ( i = 0; i<str_len; i++ ) {

      // Go through escape chars
      for ( nRef = 0; nRef < nEscapeChars; nRef++ ) {

          // Check if char needing to be escaped on this pos
          if ( temp_str[ i ] == escapeChar[ nRef ] ) {

              if ( ( nShifts = strlen( escapeTable[ nRef ] ) - 1 ) > 0 ) {

                  memmove( temp_str + i + nShifts,
                              temp_str + i,
                              str_len - i + nShifts );

                  for ( j=i, k=0; j<=i+nShifts, k<=nShifts; j++,k++ ) {
                      temp_str[ j ] = escapeTable[ nRef ][ k ];
                  }

                  str_len += nShifts;
              }
          }
      }
  }

  dst[ str_len ] = '\0'; */

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_base64_std_decode
//

bool
vscp_base64_std_decode(std::string &str)
{
  helperLogEntry(__func__);
  size_t dest_len   = 0;
  size_t bufferSize = 2 * str.length();
  if (0 == str.length()) {
    return true; // Nothing to do if empty
  }

  char *pbuf = new char[bufferSize];
  if (nullptr == pbuf) {
    return helperLogBoolResult(__func__, false);
  }
  memset(pbuf, 0, bufferSize);

  vscp_base64_decode((const unsigned char *) ((const char *) str.c_str()), (int) str.length(), pbuf, &dest_len);
  str = pbuf;
  delete[] pbuf;

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_base64_std_encode
//

bool
vscp_base64_std_encode(std::string &str)
{
  helperLogEntry(__func__);
  // Base64 needs 4 characters per started 3 input bytes + terminator.
  // (2 * length was too small for 0, 1, 2 and 4 byte input.)
  const size_t inLen = strlen((const char *) str.c_str());
  if (inLen > (size_t) INT_MAX) {
    return helperLogBoolResult(__func__, false);
  }
  size_t bufferSize = 4 * ((inLen + 2) / 3) + 1;
  char *pbuf        = new char[bufferSize];

  if (nullptr == pbuf) {
    return helperLogBoolResult(__func__, false);
  }

  memset(pbuf, 0, bufferSize);

  vscp_base64_encode((const unsigned char *) ((const char *) str.c_str()), (int) inLen, pbuf);

  str = pbuf;
  delete[] pbuf;

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_std_decodeBase64IfNeeded
//

bool
vscp_std_decodeBase64IfNeeded(const std::string &str, std::string &strResult)
{
  helperLogEntry(__func__);
  // If BASE64 encoded then decode
  strResult = str;
  vscp_trim(strResult);

  // A zero length string is accepted
  if (0 == strResult.length()) {
    return true;
  }

  if (0 == strResult.find("BASE64:")) {
    strResult = strResult.substr(7, strResult.length() - 7);
    vscp_base64_std_decode(strResult);
  }
  else {
    strResult = str;
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_convertToBase64
//

std::string
vscp_convertToBase64(std::string str)
{
  helperLogEntry(__func__);
  if (!vscp_base64_std_encode(str)) {
    helperLogFailure(__func__);
    return std::string("");
  }
  return str;
}

////////////////////////////////////////////////////////////////////////////////
// isbyte
//

static int
isbyte(int n)
{
  helperLogEntry(__func__);
  return (n >= 0) && (n <= 255);
}

////////////////////////////////////////////////////////////////////////////////
// vscp_hostname_to_ip
//

int
vscp_hostname_to_ip(char *ip, const char *hostname)
{
  helperLogEntry(__func__);

  if ((nullptr == ip) || (nullptr == hostname)) {
    return helperLogStatusResult(__func__, VSCP_ERROR_ERROR);
  }

  // getaddrinfo/inet_ntop are thread safe (gethostbyname/inet_ntoa use
  // static buffers). Result is an IPv4 dotted address as before, so the
  // caller's buffer needs INET_ADDRSTRLEN (16) bytes.
  struct addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family   = AF_INET;
  hints.ai_socktype = SOCK_STREAM;

  struct addrinfo *result = nullptr;
  if ((0 != getaddrinfo(hostname, nullptr, &hints, &result)) || (nullptr == result)) {
    return helperLogStatusResult(__func__, VSCP_ERROR_ERROR);
  }

  char buf[INET_ADDRSTRLEN];
  const struct sockaddr_in *addr = (const struct sockaddr_in *) result->ai_addr;
  const bool ok = (nullptr != inet_ntop(AF_INET, &addr->sin_addr, buf, sizeof(buf)));
  freeaddrinfo(result);
  if (!ok) {
    return helperLogStatusResult(__func__, VSCP_ERROR_ERROR);
  }

  memcpy(ip, buf, strlen(buf) + 1);
  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getPortFromInterface
//

int
vscp_getPortFromInterface(const std::string &iface)
{
  helperLogEntry(__func__);
  int port = 0;
  size_t pos;
  std::string str = iface;
  vscp_trim(str);

  if (std::string::npos != (pos = str.rfind(":"))) {
    str = str.substr(pos + 1);
  }

  port = atoi(str.c_str());

  return port;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_parse_ipv4_addr
//

int
vscp_parse_ipv4_addr(const char *addr, uint32_t *net, uint32_t *mask)
{
  helperLogEntry(__func__);
  int n, a, b, c, d, slash = 32, len = 0;

  if (((5 == sscanf(addr, "%d.%d.%d.%d/%d%n", &a, &b, &c, &d, &slash, &n)) ||
       (4 == sscanf(addr, "%d.%d.%d.%d%n", &a, &b, &c, &d, &n))) &&
      isbyte(a) && isbyte(b) && isbyte(c) && isbyte(d) && (slash >= 0) && (slash < 33)) {

    len   = n;
    *net  = ((uint32_t) a << 24) | ((uint32_t) b << 16) | ((uint32_t) c << 8) | (uint32_t) d;
    *mask = slash ? (0xffffffffU << (32 - slash)) : 0;
  }

  if (!len) {
    helperLogFailure(__func__);
  }
  return len;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_parse_match_net
//

int
vscp_parse_match_net(const char *addr, const union usa *sa, int no_strict)
{
  helperLogEntry(__func__);
  int n;
  unsigned int a, b, c, d, slash;

  if (sscanf(addr, "%u.%u.%u.%u/%u%n", &a, &b, &c, &d, &slash, &n) != 5) {
    slash = 32;
    if (sscanf(addr, "%u.%u.%u.%u%n", &a, &b, &c, &d, &n) != 4) {
      n = 0;
    }
  }

  if ((n > 0) && ((size_t) n == strlen(addr))) {
    if ((a < 256) && (b < 256) && (c < 256) && (d < 256) && (slash < 33)) {
      // IPv4 format
      if (sa->sa.sa_family == AF_INET) {
        uint32_t ip   = (uint32_t) ntohl(sa->sin.sin_addr.s_addr);
        uint32_t net  = ((uint32_t) a << 24) | ((uint32_t) b << 16) | ((uint32_t) c << 8) | (uint32_t) d;
        uint32_t mask = slash ? (0xFFFFFFFFu << (32 - slash)) : 0;
        return (ip & mask) == net;
      }
      return 0;
    }
  }
  else {
    char ad[50];
    const char *p;

    if (sscanf(addr, "[%49[^]]]/%u%n", ad, &slash, &n) != 2) {
      slash = 128;
      if (sscanf(addr, "[%49[^]]]%n", ad, &n) != 1) {
        n = 0;
      }
    }

    if ((n <= 0) && no_strict) {
      // no square brackets?
      p = strchr(addr, '/');
      if (p && (p < (addr + strlen(addr)))) {
        if (((size_t) (p - addr) < sizeof(ad)) && (sscanf(p, "/%u%n", &slash, &n) == 1)) {
          n += (int) (p - addr);
          vscp_strlcpy(ad, addr, (size_t) (p - addr) + 1);
        }
        else {
          n = 0;
        }
      }
      else if (strlen(addr) < sizeof(ad)) {
        n     = (int) strlen(addr);
        slash = 128;
        vscp_strlcpy(ad, addr, strlen(addr) + 1);
      }
    }

    if ((n > 0) && ((size_t) n == strlen(addr)) && (slash < 129)) {
      p = ad;
      c = 0;
      /* zone indexes are unsupported, at least two colons are needed */
      while (isxdigit((unsigned char) *p) || (*p == '.') || (*p == ':')) {
        if (*(p++) == ':') {
          c++;
        }
      }
      if ((*p == '\0') && (c >= 2)) {
        struct sockaddr_in6 sin6;
        unsigned int i;

        // for strict validation, an actual IPv6 argument is needed
        if (sa->sa.sa_family != AF_INET6) {
          return 0;
        }

        if (inet_pton(AF_INET6, ad, &sin6.sin6_addr)) {
          // IPv6 format
          for (i = 0; i < 16; i++) {
            uint8_t ip   = sa->sin6.sin6_addr.s6_addr[i];
            uint8_t net  = sin6.sin6_addr.s6_addr[i];
            uint8_t mask = 0;

            if (8 * i + 8 < slash) {
              mask = 0xFFu;
            }
            else if (8 * i < slash) {
              mask = (uint8_t) (0xFFu << (8 * i + 8 - slash));
            }

            if ((ip & mask) != net) {
              return 0;
            }
          }
          return 1;
        }
      }
    }
  }

  /* malformed */
  helperLogFailure(__func__);
  return -1;
}

// ***************************************************************************
//                              Data Coding Helpers
// ***************************************************************************

////////////////////////////////////////////////////////////////
// vscp_getMeasurementDataCoding
//
uint8_t
vscp_getMeasurementDataCoding(const vscpEvent *pev)
{
  helperLogEntry(__func__);
  uint8_t datacoding_byte = -1;

  // Check pointers
  if (nullptr == pev) {
    helperLogFailure(__func__);
    return -1;
  }

  if (nullptr == pev->pdata) {
    helperLogFailure(__func__);
    return -1;
  }

  // Check datasize
  if (pev->sizeData < 1) {
    helperLogFailure(__func__);
    return -1;
  }

  if (VSCP_CLASS1_MEASUREMENT == pev->vscp_class) {
    datacoding_byte = pev->pdata[0];
  }
  else if (VSCP_CLASS2_LEVEL1_MEASUREMENT == pev->vscp_class) {
    if (pev->sizeData > 16) {
      datacoding_byte = pev->pdata[16];
    }
  }
  else if (VSCP_CLASS2_MEASUREMENT_STR == pev->vscp_class) {
    datacoding_byte = 0x40; // string
  }
  else if (VSCP_CLASS2_MEASUREMENT_FLOAT == pev->vscp_class) {
    datacoding_byte = 0xC0; // float
  }

  return datacoding_byte;
}

//////////////////////////////////////////////////////////////////////////////
// getDataCodingBitArray
//

uint64_t
vscp_getDataCodingBitArray(const uint8_t *pCode, const uint8_t length)
{
  helperLogEntry(__func__);
  uint64_t bitArray = 0;

  // Check pointer
  if (nullptr == pCode) {
    helperLogFailure(__func__);
    return 0;
  }

  if ((length > 7) || (length <= 1)) {
    helperLogFailure(__func__);
    return 0;
  }

  for (int i = 0; i < length - 1; i++) {
    bitArray = bitArray << 8;
    bitArray |= *(pCode + 1 + i);
  }

  return bitArray;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_getDataCodingInteger
//

int64_t
vscp_getDataCodingInteger(const uint8_t *pCode, uint8_t length)
{
  helperLogEntry(__func__);
  int64_t value64 = 0;

  // Check pointer
  if (nullptr == pCode) {
    helperLogFailure(__func__);
    return 0;
  }

  if (length < 2) {
    helperLogFailure(__func__);
    return 0;
  }

  // Check if this is a negative number
  if ((*(pCode + 1)) & 0x80) {
    memset((uint8_t *) &value64, 0xff, 8);
  }
  else {
    memset((uint8_t *) &value64, 0, 8);
  }

  for (int i = 1; i < length; i++) {
    value64 = (value64 << 8) + pCode[i];
  }

  return value64;
}

//////////////////////////////////////////////////////////////////////////////
// getDataCodingNormalizedInteger
//

double
vscp_getDataCodingNormalizedInteger(const uint8_t *pCode, uint8_t length)
{
  helperLogEntry(__func__);
  uint8_t valarray[8];
  uint8_t normbyte;
  uint8_t decibyte;
#ifndef __BIG_ENDIAN__
  int64_t value64;
#endif
  double value   = 0;
  bool bNegative = false; // set for negative number

  // Check pointer
  if (nullptr == pCode) {
    helperLogFailure(__func__);
    return 0;
  }

  // Check character count
  if ((length > 8) || (length < 2)) {
    helperLogFailure(__func__);
    return 0;
  }

  memset(valarray, 0, sizeof(valarray));
  normbyte = *pCode;
  UNUSED(normbyte);
  decibyte = *(pCode + 1);

  // Check if this is a negative number
  if ((*(pCode + 2)) & 0x80) {
    bNegative = true;
  }

  switch (length - 2) {

    case 1: // 8-bit
      memcpy((char *) &valarray, (pCode + 2), (length - 2));
      value = *((int8_t *) valarray);
      break;

    case 2: // 16-bit
      memcpy((char *) &valarray, (pCode + 2), (length - 2));
      value = VSCP_INT16_SWAP_ON_LE(*((uint16_t *) valarray));
      break;

    case 3: // 24-bit
      memcpy(((char *) &valarray + 1), (pCode + 2), (length - 2));
      if (bNegative)
        *valarray = 0xff; // First byte must be 0xff
      value = VSCP_INT32_SWAP_ON_LE(*((int32_t *) valarray));
      break;

    case 4: // 32-bit
      memcpy((char *) &valarray, (pCode + 2), (length - 2));
      value = VSCP_INT32_SWAP_ON_LE(*((int32_t *) valarray));
      break;

    case 5: // 40-bit
      memcpy(((char *) &valarray + 3), (pCode + 2), (length - 2));
      if (bNegative) {
        *valarray       = 0xff; // First byte must be 0xff
        *(valarray + 1) = 0xff;
        *(valarray + 2) = 0xff;
      }

#ifdef __BIG_ENDIAN__
      value = *((int64_t *) valarray);
#else
      value64 = Swap8Bytes(*((int64_t *) valarray));
      value   = (double) value64;
#endif
      break;

    case 6: // 48-bit
      memcpy(((char *) &valarray + 2), (pCode + 2), (length - 2));
      if (bNegative) {
        *valarray       = 0xff; // First byte must be 0xff
        *(valarray + 1) = 0xff;
      }

#ifdef __BIG_ENDIAN__
      value = *((int64_t *) valarray);
#else
      value64 = Swap8Bytes(*((int64_t *) valarray));
      value   = (double) value64;
#endif
      break;
  }

    // Bring back decimal points
#ifdef WIN32
  if (decibyte & 0x80) {
    decibyte &= 0x7f;
    value = value / (pow(10.0, decibyte));
  }
  else {
    decibyte &= 0x7f;
    value = value * (pow(10.0, decibyte));
  }
#else
  if (decibyte & 0x80) {
    decibyte &= 0x7f;
    value = value / (pow(10, decibyte));
  }
  else {
    decibyte &= 0x7f;
    value = value * (pow(10, decibyte));
  }
#endif
  return value;
}

//////////////////////////////////////////////////////////////////////////////
// getDataCodingString
//

std::string &
vscp_getDataCodingString(const unsigned char *pCode, unsigned char length)
{
  helperLogEntry(__func__);

  static std::string str;
  char buf[20];

  str.clear();

  if (nullptr != pCode) {
    // First byte is the coding byte. Copy at most what fits, zero terminated.
    memset(buf, 0, sizeof(buf));
    if (length > 1) {
      memcpy(buf, pCode + 1, std::min<size_t>(length - 1, sizeof(buf) - 1));
    }
    str = std::string(buf);
  }
  else {
    helperLogFailure(__func__);
  }

  return str;
}

//////////////////////////////////////////////////////////////////////////////
// getDataCodingString
//

bool
vscp_getDataCodingString(std::string &strResult, const unsigned char *pCode, unsigned char dataSize)
{
  helperLogEntry(__func__);
  char buf[20];

  // Check pointer
  if (nullptr == pCode) {
    return helperLogBoolResult(__func__, false);
  }

  strResult.clear();
  if (nullptr != pCode) {
    // First byte is the coding byte. Copy at most what fits, zero terminated.
    memset(buf, 0, sizeof(buf));
    if (dataSize > 1) {
      memcpy(buf, pCode + 1, std::min<size_t>(dataSize - 1, sizeof(buf) - 1));
    }

    strResult = std::string(buf);
  }

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// getMeasurementAsFloat
//

float
vscp_getMeasurementAsFloat(const unsigned char *pNorm, unsigned char length)
{
  helperLogEntry(__func__);
  float *pfloat = nullptr;
  float value   = 0.0f;

  // Check pointer
  if (nullptr == pNorm) {
    helperLogFailure(__func__);
    return false;
  }

  // Floating point value will be received big endian

  if (length >= 5) {
    uint32_t n = *((uint32_t *) (pNorm + 1));
    n          = VSCP_UINT32_SWAP_ON_LE(n);
    uint8_t *p = (uint8_t *) &n;
    pfloat     = (float *) p;
    value      = *pfloat;

    // NaN and infinity are not valid measurements
    if (!std::isfinite(value)) {
      helperLogFailure(__func__);
      value = 0.0f;
    }
  }
  else {
    helperLogFailure(__func__);
  }

  return value;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getMeasurementAsString
//
//

//////////////////////////////////////////////////////////////////////////////
// Double in CLASS2.MEASUREMENT_FLOAT data
//
// The VSCP specification stores the 64-bit double MSB first. These helpers
// do that independent of the byte order of the host.
//

static void
vscp_writeDoubleMsbFirst(uint8_t *p, double value)
{
  uint64_t bits;
  memcpy(&bits, &value, sizeof(bits));
  for (int i = 0; i < 8; i++) {
    p[i] = (uint8_t) (bits >> (56 - 8 * i));
  }
}

static double
vscp_readDoubleMsbFirst(const uint8_t *p)
{
  uint64_t bits = 0;
  for (int i = 0; i < 8; i++) {
    bits = (bits << 8) | p[i];
  }
  double value;
  memcpy(&value, &bits, sizeof(value));
  return value;
}

// 32-bit float, MSB first (VSCP specification: all numbers are big endian)
static void
vscp_writeFloatMsbFirst(uint8_t *p, float value)
{
  uint32_t bits;
  memcpy(&bits, &value, sizeof(bits));
  for (int i = 0; i < 4; i++) {
    p[i] = (uint8_t) (bits >> (24 - 8 * i));
  }
}

static float
vscp_readFloatMsbFirst(const uint8_t *p)
{
  uint32_t bits = 0;
  for (int i = 0; i < 4; i++) {
    bits = (bits << 8) | p[i];
  }
  float value;
  memcpy(&value, &bits, sizeof(value));
  return value;
}

bool
vscp_getMeasurementAsString(std::string &strValue, const vscpEvent *pev)
{
  helperLogEntry(__func__);
  int i, j;
  int offset = 0;

  // Check pointers
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == pev->pdata) {
    return helperLogBoolResult(__func__, false);
  }

  strValue.clear();

  if (VSCP_CLASS2_MEASUREMENT_STR == pev->vscp_class) {

    // Index, zone, subzone, unit followed by the string
    if (pev->sizeData < 4) {
      return helperLogBoolResult(__func__, false);
    }

    char buf[512];

    memset(buf, 0, sizeof(buf));
    memcpy(buf, pev->pdata + 4, std::min<size_t>(pev->sizeData - 4, sizeof(buf) - 1));
    strValue = std::string(buf);
  }
  else if (VSCP_CLASS2_MEASUREMENT_FLOAT == pev->vscp_class) {

    // Must be correct data
    if (12 != pev->sizeData) {
      return helperLogBoolResult(__func__, false);
    }

    // Double, MSB first (VSCP specification)
    strValue = vscp_str_format("%f", vscp_readDoubleMsbFirst(pev->pdata + 4));
  }
  else if (VSCP_CLASS1_MEASUREMENT32 == pev->vscp_class) {

    uint8_t buf[4];

    // Must be correct data
    if (4 != pev->sizeData)
      return helperLogBoolResult(__func__, false);

    memset(buf, 0, sizeof(buf));
    memcpy(buf, pev->pdata, 4); // float, MSB first (VSCP specification)

    strValue = vscp_str_format("%f", vscp_readFloatMsbFirst(buf));
  }
  else if (VSCP_CLASS2_LEVEL1_MEASUREMENT32 == pev->vscp_class) {
    uint8_t buf[4];

    // Must be correct data
    if ((16 + 4) != pev->sizeData) {
      return helperLogBoolResult(__func__, false);
    }

    memset(buf, 0, sizeof(buf));
    memcpy(buf, pev->pdata + 16, 4); // float, MSB first (VSCP specification)

    strValue = vscp_str_format("%f", vscp_readFloatMsbFirst(buf));
  }
  else if (VSCP_CLASS1_MEASUREMENT64 == pev->vscp_class) {
    uint8_t buf[8];

    // Must be correct data
    if (8 != pev->sizeData) {
      return helperLogBoolResult(__func__, false);
    }

    memset(buf, 0, sizeof(buf));
    memcpy(buf, pev->pdata, 8); // Double, MSB first (VSCP specification)

    strValue = vscp_str_format("%f", vscp_readDoubleMsbFirst(buf));
  }
  else if (VSCP_CLASS2_LEVEL1_MEASUREMENT64 == pev->vscp_class) {

    uint8_t buf[8];

    // Must be correct data
    if ((16 + 8) != pev->sizeData) {
      return helperLogBoolResult(__func__, false);
    }

    memset(buf, 0, sizeof(buf));
    memcpy(buf, pev->pdata + 16, 8); // Double, MSB first (VSCP specification)

    strValue = vscp_str_format("%f", vscp_readDoubleMsbFirst(buf));
  }

  else if ((VSCP_CLASS1_MEASUREMENT == pev->vscp_class) || (VSCP_CLASS1_MEASUREZONE == pev->vscp_class) ||
           (VSCP_CLASS1_SETVALUEZONE == pev->vscp_class) || (VSCP_CLASS1_DATA == pev->vscp_class) ||
           (VSCP_CLASS2_LEVEL1_MEASUREMENT == pev->vscp_class) ||
           (VSCP_CLASS2_LEVEL1_MEASUREZONE == pev->vscp_class) ||
           (VSCP_CLASS2_LEVEL1_SETVALUEZONE == pev->vscp_class)) {

    // If class >= 512 and class < 1024 we
    // have GUID in front of data.
    if ((pev->vscp_class >= VSCP_CLASS2_LEVEL1_PROTOCOL)) {
      offset = 16;
    }

    // Point past index,zone,subzone
    if ((VSCP_CLASS1_MEASUREZONE == pev->vscp_class) || (VSCP_CLASS1_SETVALUEZONE == pev->vscp_class) ||
        (VSCP_CLASS2_LEVEL1_MEASUREZONE == pev->vscp_class) ||
        (VSCP_CLASS2_LEVEL1_SETVALUEZONE == pev->vscp_class)) {

      offset += 3;
    }

    // Must be at least two data bytes (coding byte + value) after the offset
    if (pev->sizeData < offset + 2) {
      return helperLogBoolResult(__func__, false);
    }

    unsigned short type = (0x07 & (pev->pdata[0 + offset] >> 5));

    switch (type) {

      case 0: // series of bits
        for (i = 1; i < (pev->sizeData - offset); i++) {

          for (j = 7; j >= 0; j--) {

            if (pev->pdata[i + offset] & (1 << j)) {
              strValue += "1";
            }
            else {
              strValue += "0";
            }
          }
          strValue += " ";
        }
        break;

      case 1: // series of bytes
        for (i = 1; i < (pev->sizeData - offset); i++) {

          strValue += vscp_str_format("%d", pev->pdata[i + offset]);

          if (i != (pev->sizeData - 1 - offset)) {
            strValue += ",";
          }
        }
        break;

      case 2: // string
      {
        // A Level I string holds at most seven characters. Never write
        // past the buffer whatever size the (received) event has.
        char strData[9];
        memset(strData, 0, sizeof(strData));
        for (i = 1; (i < (pev->sizeData - offset)) && (i < (int) sizeof(strData)); i++) {
          strData[i - 1] = pev->pdata[i + offset];
        }

        strValue = std::string(strData);

      } break;

      case 3: // integer
      {
        double value = (double) vscp_getDataCodingInteger(pev->pdata + offset, pev->sizeData - offset);
        strValue     = vscp_str_format("%.0lf", value);
      } break;

      case 4: // normalized integer
      {
        double value = vscp_getDataCodingNormalizedInteger(pev->pdata + offset, pev->sizeData - offset);
        strValue     = vscp_str_format("%lf", value);
      } break;

      case 5: // Floating point value
      {
        float val = vscp_getMeasurementAsFloat(pev->pdata + offset,
                                               (uint8_t) std::min<int>(pev->sizeData - offset, 255));
        strValue  = vscp_str_format("%g", val);
      } break;

      case 6: // Not defined yet
        break;

      case 7: // Not defined yet
        break;
    }
  }
  else {
    return helperLogBoolResult(__func__, false); // Measurement type is not supported
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getMeasurementAsDouble
//
//

bool
vscp_getMeasurementAsDouble(double *pvalue, const vscpEvent *pev)
{
  helperLogEntry(__func__);
  std::string str;

  // Check pointers
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == pvalue) {
    return helperLogBoolResult(__func__, false);
  }

  if ((VSCP_CLASS1_MEASUREMENT == pev->vscp_class) || (VSCP_CLASS1_DATA == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENT == pev->vscp_class) || (VSCP_CLASS1_MEASUREZONE == pev->vscp_class) ||
      (VSCP_CLASS1_SETVALUEZONE == pev->vscp_class)) {

    if (!vscp_getMeasurementAsString(str, pev)) {
      return helperLogBoolResult(__func__, false);
    }

    try {
      *pvalue = std::stod(str);
    }
    catch (...) {
      return helperLogBoolResult(__func__, false);
    }
  }
  else if (VSCP_CLASS1_MEASUREMENT64 == pev->vscp_class) {

    if (!vscp_getMeasurementFloat64AsString(str, pev)) {
      return helperLogBoolResult(__func__, false);
    }
    try {
      *pvalue = stod(str);
    }
    catch (...) {
      return helperLogBoolResult(__func__, false);
    }
  }
  else if (VSCP_CLASS2_MEASUREMENT_STR == pev->vscp_class) {

    char buf[512];

    // Index, zone, subzone, unit followed by the string
    if ((pev->sizeData < 4) || (nullptr == pev->pdata)) {
      return helperLogBoolResult(__func__, false);
    }
    memset(buf, 0, sizeof(buf));
    memcpy(buf, pev->pdata + 4, std::min<size_t>(pev->sizeData - 4, sizeof(buf) - 1));

    try {
      *pvalue = std::stod(std::string(buf));
    }
    catch (...) {
      return helperLogBoolResult(__func__, false);
    }
  }
  else if (VSCP_CLASS2_MEASUREMENT_FLOAT == pev->vscp_class) {

    // Index, zone, subzone, unit followed by an 8 byte double
    if ((12 != pev->sizeData) || (nullptr == pev->pdata)) {
      return helperLogBoolResult(__func__, false);
    }
    *pvalue = vscp_readDoubleMsbFirst(pev->pdata + 4); // MSB first (VSCP specification)
  }
  else {
    return helperLogBoolResult(__func__, false);
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getMeasurementAsDoubleEx
//
//

bool
vscp_getMeasurementAsDoubleEx(double *pvalue, const vscpEventEx *pex)
{
  helperLogEntry(__func__);
  vscpEvent *pev = nullptr;
  if (!vscp_newEvent(&pev)) { return helperLogBoolResult(__func__, false); }
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  pev->pdata    = nullptr;
  pev->sizeData = 0;

  if (!vscp_convertEventExToEvent(pev, pex)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  int rv = vscp_getMeasurementAsDouble(pvalue, pev);
  vscp_deleteEvent_v2(&pev);

  return helperLogBoolResult(__func__, rv);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getMeasurementFloat64AsString
//
//

bool
vscp_getMeasurementFloat64AsString(std::string &strValue, const vscpEvent *pev)
{
  helperLogEntry(__func__);
  int offset = 0;

  if ((nullptr == pev) || (nullptr == pev->pdata)) {
    return helperLogBoolResult(__func__, false);
  }

  // If class >= 512 and class <1024 we
  // have GUID in front of data.
  if ((pev->vscp_class >= VSCP_CLASS2_LEVEL1_PROTOCOL)) {
    offset = 16;
  }

  if (pev->sizeData - offset != 8) {
    return helperLogBoolResult(__func__, false);
  }

  strValue = vscp_str_format("%lf", vscp_readDoubleMsbFirst(pev->pdata + offset)); // MSB first (VSCP specification)

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getMeasurementWithZoneAsString
//
//

bool
vscp_getMeasurementWithZoneAsString(const vscpEvent *pev, std::string &strValue)
{
  helperLogEntry(__func__);
  int offset = 0;

  if ((nullptr == pev) || (nullptr == pev->pdata)) {
    return helperLogBoolResult(__func__, false);
  }

  // If class >= 512 and class <1024 we
  // have GUID in front of data.
  if ((pev->vscp_class >= VSCP_CLASS2_LEVEL1_PROTOCOL) && (pev->vscp_class < VSCP_CLASS2_PROTOCOL)) {
    offset = 16;
  }

  // Must at least have index, zone, subzone, normaliser byte, one data byte
  if (pev->sizeData - offset < 5) {
    return helperLogBoolResult(__func__, false);
  }

  // We mimic a standard measurement: drop GUID (if any) and
  // index, zone, subzone and decode the rest as a CLASS1.MEASUREMENT.
  // (Before this only allocated the mimic and leaked it.)
  vscpEvent eventMimic;
  memset(&eventMimic, 0, sizeof(eventMimic));

  eventMimic.sizeData   = (uint16_t) (pev->sizeData - offset - 3);
  eventMimic.pdata      = new uint8_t[eventMimic.sizeData];
  eventMimic.vscp_class = VSCP_CLASS1_MEASUREMENT;
  eventMimic.vscp_type  = pev->vscp_type;
  memcpy(eventMimic.pdata, pev->pdata + offset + 3, eventMimic.sizeData);

  bool rv = vscp_getMeasurementAsString(strValue, &eventMimic);
  vscp_deleteEvent(&eventMimic);

  return helperLogBoolResult(__func__, rv);
}

//////////////////////////////////////////////////////////////////////////////
// vscp_getMeasurementUnit
//

int
vscp_getMeasurementUnit(const vscpEvent *pev)
{
  helperLogEntry(__func__);
  int offset = 0;

  if (nullptr == pev) {
    return helperLogNegativeResult(__func__, VSCP_ERROR_ERROR);
  }

  // If class >= 512 and class < 1024 we
  // have GUID in front of data.
  if ((pev->vscp_class >= VSCP_CLASS2_LEVEL1_PROTOCOL) && (pev->vscp_class < VSCP_CLASS2_PROTOCOL)) {
    offset = 16;
  }

  if ((VSCP_CLASS1_MEASUREMENT == pev->vscp_class) || (VSCP_CLASS2_LEVEL1_MEASUREMENT == pev->vscp_class) ||
      (VSCP_CLASS1_DATA == pev->vscp_class) || (VSCP_CLASS1_MEASUREZONE == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREZONE == pev->vscp_class) || (VSCP_CLASS1_SETVALUEZONE == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_SETVALUEZONE == pev->vscp_class)) {

    if ((nullptr == pev->pdata) || (pev->sizeData < (offset + 1))) {
      return helperLogNegativeResult(__func__, VSCP_ERROR_ERROR);
    }

    return VSCP_DATACODING_UNIT(pev->pdata[offset + 0]);
  }
  else if ((VSCP_CLASS1_MEASUREMENT32 == pev->vscp_class) ||
           (VSCP_CLASS2_LEVEL1_MEASUREMENT32 == pev->vscp_class)) {
    return 0; // Always default unit
  }
  else if ((VSCP_CLASS1_MEASUREMENT64 == pev->vscp_class) ||
           (VSCP_CLASS2_LEVEL1_MEASUREMENT64 == pev->vscp_class)) {
    return 0; // Always default unit
  }
  else if ((VSCP_CLASS2_MEASUREMENT_STR == pev->vscp_class)) {

    // Check if data length is valid
    if ((nullptr == pev->pdata) || (pev->sizeData < 4)) {
      return helperLogNegativeResult(__func__, VSCP_ERROR_ERROR);
    }

    return pev->pdata[3];
  }
  else if ((VSCP_CLASS2_MEASUREMENT_FLOAT == pev->vscp_class)) {

    // Check if data length is valid
    if ((nullptr == pev->pdata) || (12 != pev->sizeData)) {
      return helperLogNegativeResult(__func__, VSCP_ERROR_ERROR);
    }

    return pev->pdata[3];
  }

  return helperLogNegativeResult(__func__, VSCP_ERROR_ERROR);
}

//////////////////////////////////////////////////////////////////////////////
// vscp_getMeasurementUnitEx
//

int
vscp_getMeasurementUnitEx(const vscpEventEx *pex)
{
  helperLogEntry(__func__);
  vscpEvent *pev = nullptr;
  if (!vscp_newEvent(&pev)) { return helperLogBoolResult(__func__, false); }
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  pev->pdata    = nullptr;
  pev->sizeData = 0;

  if (!vscp_convertEventExToEvent(pev, pex)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  int rv = vscp_getMeasurementUnit(pev);
  vscp_deleteEvent_v2(&pev);

  return helperLogNegativeResult(__func__, rv);
}

//////////////////////////////////////////////////////////////////////////////
// Measurement unit conversion
//

static const vscp_unit_def_t *
findMeasurementUnit(uint16_t vscp_type, uint8_t unit)
{
  // The table is sorted on type and unit
  size_t lo = 0;
  size_t hi = VSCP_UNIT_TABLE_SIZE;
  const uint32_t key = (static_cast<uint32_t>(vscp_type) << 8) | unit;
  while (lo < hi) {
    size_t mid       = lo + (hi - lo) / 2;
    const uint32_t k = (static_cast<uint32_t>(vscp_unit_table[mid].vscp_type) << 8) | vscp_unit_table[mid].unit;
    if (k == key) {
      return &vscp_unit_table[mid];
    }
    if (k < key) {
      lo = mid + 1;
    }
    else {
      hi = mid;
    }
  }
  return nullptr;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_getMeasurementUnitInfo
//

int
vscp_getMeasurementUnitInfo(uint16_t vscp_type,
                            uint8_t unit,
                            std::string &name,
                            std::string &symbol_ascii,
                            std::string &symbol_utf8,
                            bool *pconvertible)
{
  helperLogEntry(__func__);
  const vscp_unit_def_t *pdef = findMeasurementUnit(vscp_type, unit);
  if (nullptr == pdef) {
    return VSCP_ERROR_UNKNOWN_ITEM; // An answer, not a failure
  }
  name         = pdef->name;
  symbol_ascii = pdef->symbol_ascii;
  symbol_utf8  = pdef->symbol_utf8;
  if (nullptr != pconvertible) {
    *pconvertible = (0 != pdef->convertible);
  }
  return VSCP_ERROR_SUCCESS;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_convertMeasurementUnit
//

int
vscp_convertMeasurementUnit(double *presult, uint16_t vscp_type, uint8_t from_unit, uint8_t to_unit, double value)
{
  helperLogEntry(__func__);
  if (nullptr == presult) {
    return helperLogStatusResult(__func__, VSCP_ERROR_INVALID_POINTER);
  }
  const vscp_unit_def_t *pfrom = findMeasurementUnit(vscp_type, from_unit);
  const vscp_unit_def_t *pto   = findMeasurementUnit(vscp_type, to_unit);
  if ((nullptr == pfrom) || (nullptr == pto)) {
    return VSCP_ERROR_UNKNOWN_ITEM; // An answer, not a failure
  }
  if (from_unit == to_unit) {
    *presult = value;
    return VSCP_ERROR_SUCCESS;
  }
  if (!pfrom->convertible || !pto->convertible) {
    return VSCP_ERROR_NOT_SUPPORTED; // An answer, not a failure
  }
  // Through unit 0: value0 = value * scale + offset
  const double value0 = value * pfrom->scale + pfrom->offset;
  *presult            = (value0 - pto->offset) / pto->scale;
  return VSCP_ERROR_SUCCESS;
}

//////////////////////////////////////////////////////////////////////////////
// measurementBaseClass
//
// X1-X4 classes have the same types and units as their base class; the
// existing value and unit decoders know the base classes.
//

static uint16_t
measurementBaseClass(uint16_t vscp_class)
{
  static const uint16_t bases[] = { VSCP_CLASS1_MEASUREMENT,          VSCP_CLASS1_MEASUREMENT64,
                                    VSCP_CLASS1_MEASUREZONE,          VSCP_CLASS1_MEASUREMENT32,
                                    VSCP_CLASS1_SETVALUEZONE,         VSCP_CLASS2_LEVEL1_MEASUREMENT,
                                    VSCP_CLASS2_LEVEL1_MEASUREMENT64, VSCP_CLASS2_LEVEL1_MEASUREZONE,
                                    VSCP_CLASS2_LEVEL1_MEASUREMENT32, VSCP_CLASS2_LEVEL1_SETVALUEZONE };
  for (uint16_t base : bases) {
    if ((vscp_class > base) && (vscp_class <= base + 4)) {
      return base;
    }
  }
  return vscp_class;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_convertMeasurement
//

int
vscp_convertMeasurement(double *presult, const vscpEvent *pev, uint8_t to_unit)
{
  helperLogEntry(__func__);
  if ((nullptr == presult) || (nullptr == pev)) {
    return helperLogStatusResult(__func__, VSCP_ERROR_INVALID_POINTER);
  }
  if (!vscp_isMeasurement(pev) || (VSCP_CLASS1_DATA == pev->vscp_class)) {
    return helperLogStatusResult(__func__, VSCP_ERROR_PARAMETER);
  }

  // Same event with the base class (the data is only read)
  vscpEvent ev  = *pev;
  ev.vscp_class = measurementBaseClass(pev->vscp_class);

  int unit = vscp_getMeasurementUnit(&ev);
  if (unit < 0) {
    return helperLogStatusResult(__func__, VSCP_ERROR_INVALID_FORMAT);
  }

  double value = 0;
  const int guid = (ev.vscp_class >= VSCP_CLASS2_LEVEL1_PROTOCOL) && (ev.vscp_class < VSCP_CLASS2_PROTOCOL) ? 16 : 0;
  if ((VSCP_CLASS1_MEASUREMENT32 == ev.vscp_class) || (VSCP_CLASS2_LEVEL1_MEASUREMENT32 == ev.vscp_class)) {
    if ((nullptr == ev.pdata) || (ev.sizeData != guid + 4)) {
      return helperLogStatusResult(__func__, VSCP_ERROR_INVALID_FORMAT);
    }
    value = vscp_readFloatMsbFirst(ev.pdata + guid);
  }
  else if ((VSCP_CLASS1_MEASUREMENT64 == ev.vscp_class) || (VSCP_CLASS2_LEVEL1_MEASUREMENT64 == ev.vscp_class)) {
    if ((nullptr == ev.pdata) || (ev.sizeData != guid + 8)) {
      return helperLogStatusResult(__func__, VSCP_ERROR_INVALID_FORMAT);
    }
    value = vscp_readDoubleMsbFirst(ev.pdata + guid);
  }
  else if (!vscp_getMeasurementAsDouble(&value, &ev)) {
    // Classes the double reader does not handle (MEASUREMENT32, Level II
    // variants) are read through the string form
    std::string str;
    if (!vscp_getMeasurementAsString(str, &ev)) {
      return helperLogStatusResult(__func__, VSCP_ERROR_INVALID_FORMAT);
    }
    std::istringstream iss(str);
    iss.imbue(std::locale::classic());
    if (!(iss >> value)) {
      return helperLogStatusResult(__func__, VSCP_ERROR_INVALID_FORMAT);
    }
  }

  return vscp_convertMeasurementUnit(presult, ev.vscp_type, static_cast<uint8_t>(unit), to_unit, value);
}

//////////////////////////////////////////////////////////////////////////////
// vscp_convertMeasurementEx
//

int
vscp_convertMeasurementEx(double *presult, const vscpEventEx *pex, uint8_t to_unit)
{
  helperLogEntry(__func__);
  if ((nullptr == presult) || (nullptr == pex)) {
    return helperLogStatusResult(__func__, VSCP_ERROR_INVALID_POINTER);
  }
  vscpEvent *pev = nullptr;
  if (!vscp_newEvent(&pev) || (nullptr == pev)) {
    return helperLogStatusResult(__func__, VSCP_ERROR_MEMORY);
  }
  if (!vscp_convertEventExToEvent(pev, pex)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogStatusResult(__func__, VSCP_ERROR_PARAMETER);
  }
  int rv = vscp_convertMeasurement(presult, pev, to_unit);
  vscp_deleteEvent_v2(&pev);
  return rv;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_getMeasurementSensorIndex
//

int
vscp_getMeasurementSensorIndex(const vscpEvent *pev)
{
  helperLogEntry(__func__);
  int offset = 0;

  // Must have valid event and data
  if ((nullptr == pev) || (nullptr == pev->pdata) || !pev->sizeData) {
    return helperLogNegativeResult(__func__, -1);
  }

  // If class >= 512 and class < 1024 we
  // have GUID in front of data.
  if ((pev->vscp_class >= VSCP_CLASS2_LEVEL1_PROTOCOL) && (pev->vscp_class < VSCP_CLASS2_PROTOCOL)) {
    offset = 16;
  }

  if ((VSCP_CLASS1_MEASUREMENT == pev->vscp_class) || (VSCP_CLASS1_DATA == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENT == pev->vscp_class)) {

    if (pev->sizeData < (offset + 1)) {
      return helperLogNegativeResult(__func__, -1);
    }
    return VSCP_DATACODING_INDEX(pev->pdata[offset + 0]);
  }
  else if ((VSCP_CLASS1_MEASUREZONE == pev->vscp_class) || (VSCP_CLASS2_LEVEL1_MEASUREZONE == pev->vscp_class) ||
           (VSCP_CLASS1_SETVALUEZONE == pev->vscp_class) ||
           (VSCP_CLASS2_LEVEL1_SETVALUEZONE == pev->vscp_class)) {

    // Index, zone and subzone must be present
    if ((nullptr == pev->pdata) || (pev->sizeData < (offset + 3))) {
      return helperLogNegativeResult(__func__, -1);
    }

    return pev->pdata[offset + 0];
  }
  else if ((VSCP_CLASS1_MEASUREMENT32 == pev->vscp_class) ||
           (VSCP_CLASS2_LEVEL1_MEASUREMENT32 == pev->vscp_class)) {
    return 0; // Sensor index is always zero
  }
  else if ((VSCP_CLASS1_MEASUREMENT64 == pev->vscp_class) ||
           (VSCP_CLASS2_LEVEL1_MEASUREMENT64 == pev->vscp_class)) {
    return 0; // Sensor index is always zero
  }
  else if ((VSCP_CLASS2_MEASUREMENT_STR == pev->vscp_class)) {

    // Check if data length is valid
    if ((nullptr == pev->pdata) || (pev->sizeData < 4)) {
      return helperLogNegativeResult(__func__, VSCP_ERROR_ERROR);
    }

    return pev->pdata[0];
  }
  else if ((VSCP_CLASS2_MEASUREMENT_FLOAT == pev->vscp_class)) {

    // Check if data length is valid
    if ((nullptr == pev->pdata) || (12 != pev->sizeData)) {
      return helperLogNegativeResult(__func__, VSCP_ERROR_ERROR);
    }

    return pev->pdata[0];
  }

  return helperLogNegativeResult(__func__, VSCP_ERROR_ERROR);
}

//////////////////////////////////////////////////////////////////////////////
// vscp_getMeasurementSensorIndexEx
//

int
vscp_getMeasurementSensorIndexEx(const vscpEventEx *pex)
{
  helperLogEntry(__func__);
  vscpEvent *pev = nullptr;
  if (!vscp_newEvent(&pev)) { return helperLogBoolResult(__func__, false); }
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  pev->pdata    = nullptr;
  pev->sizeData = 0;

  if (!vscp_convertEventExToEvent(pev, pex)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  int rv = vscp_getMeasurementSensorIndex(pev);
  vscp_deleteEvent_v2(&pev);

  return helperLogNegativeResult(__func__, rv);
}

//////////////////////////////////////////////////////////////////////////////
// vscp_getMeasurementZone
//

int
vscp_getMeasurementZone(const vscpEvent *pev)
{
  helperLogEntry(__func__);
  int offset = 0;

  // Must have valid event and data
  if ((nullptr == pev) || (nullptr == pev->pdata) || !pev->sizeData) {
    return helperLogNegativeResult(__func__, -1);
  }

  // If class >= 512 and class < 1024 we
  // have GUID in front of data.
  if ((pev->vscp_class >= VSCP_CLASS2_LEVEL1_PROTOCOL) && (pev->vscp_class < VSCP_CLASS2_PROTOCOL)) {
    offset = 16;
  }

  if ((VSCP_CLASS1_MEASUREMENT == pev->vscp_class) || (VSCP_CLASS1_DATA == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENT == pev->vscp_class)) {

    return 0; // Always zero
  }
  else if ((VSCP_CLASS1_MEASUREZONE == pev->vscp_class) || (VSCP_CLASS2_LEVEL1_MEASUREZONE == pev->vscp_class) ||
           (VSCP_CLASS1_SETVALUEZONE == pev->vscp_class) ||
           (VSCP_CLASS2_LEVEL1_SETVALUEZONE == pev->vscp_class)) {

    // Index, zone and subzone must be present
    if ((nullptr == pev->pdata) || (pev->sizeData < (offset + 3))) {
      return 0;
    }

    return pev->pdata[offset + 1];
  }
  else if ((VSCP_CLASS1_MEASUREMENT32 == pev->vscp_class) ||
           (VSCP_CLASS2_LEVEL1_MEASUREMENT32 == pev->vscp_class)) {
    return 0; // Sensor index is always zero
  }
  else if ((VSCP_CLASS1_MEASUREMENT64 == pev->vscp_class) ||
           (VSCP_CLASS2_LEVEL1_MEASUREMENT64 == pev->vscp_class)) {
    return 0; // Sensor index is always zero
  }
  else if ((VSCP_CLASS2_MEASUREMENT_STR == pev->vscp_class)) {

    // Check if data length is valid
    if ((nullptr == pev->pdata) || (pev->sizeData < 4)) {
      return helperLogNegativeResult(__func__, VSCP_ERROR_ERROR);
    }

    // Data is index, zone, subzone, unit, ... - zone is the second byte
    return pev->pdata[1];
  }
  else if ((VSCP_CLASS2_MEASUREMENT_FLOAT == pev->vscp_class)) {

    // Check if data length is valid
    if ((nullptr == pev->pdata) || (12 != pev->sizeData)) {
      return helperLogNegativeResult(__func__, VSCP_ERROR_ERROR);
    }

    // Data is index, zone, subzone, unit, value - zone is the second byte
    return pev->pdata[1];
  }

  return helperLogNegativeResult(__func__, VSCP_ERROR_ERROR);
}

//////////////////////////////////////////////////////////////////////////////
// vscp_getMeasurementZoneEx
//

int
vscp_getMeasurementZoneEx(const vscpEventEx *pex)
{
  helperLogEntry(__func__);
  vscpEvent *pev = nullptr;
  if (!vscp_newEvent(&pev)) { return helperLogBoolResult(__func__, false); }
  if (nullptr == pev) {
    return helperLogNegativeResult(__func__, -1);
  }
  pev->pdata    = nullptr;
  pev->sizeData = 0;

  if (!vscp_convertEventExToEvent(pev, pex)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogNegativeResult(__func__, -1);
  }

  int rv = vscp_getMeasurementZone(pev);
  vscp_deleteEvent_v2(&pev);

  return helperLogNegativeResult(__func__, rv);
}

//////////////////////////////////////////////////////////////////////////////
// vscp_getMeasurementSubZone
//

int
vscp_getMeasurementSubZone(const vscpEvent *pev)
{
  helperLogEntry(__func__);
  int offset = 0;

  // Must have valid event and data
  if ((nullptr == pev) || (nullptr == pev->pdata) || !pev->sizeData) {
    return helperLogNegativeResult(__func__, -1);
  }

  // If class >= 512 and class < 1024 we
  // have GUID in front of data.
  if ((pev->vscp_class >= VSCP_CLASS2_LEVEL1_PROTOCOL) && (pev->vscp_class < VSCP_CLASS2_PROTOCOL)) {
    offset = 16;
  }

  if ((VSCP_CLASS1_MEASUREMENT == pev->vscp_class) || (VSCP_CLASS1_DATA == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENT == pev->vscp_class)) {
    return 0; // No subzone in these classes
  }
  else if ((VSCP_CLASS1_MEASUREZONE == pev->vscp_class) || (VSCP_CLASS2_LEVEL1_MEASUREZONE == pev->vscp_class) ||
           (VSCP_CLASS1_SETVALUEZONE == pev->vscp_class) ||
           (VSCP_CLASS2_LEVEL1_SETVALUEZONE == pev->vscp_class)) {

    // Data is index, zone, subzone, ... - subzone is the third byte.
    // Short events give 0 like vscp_getMeasurementZone.
    if (pev->sizeData < (offset + 3)) {
      return 0;
    }

    return pev->pdata[offset + 2];
  }
  else if ((VSCP_CLASS1_MEASUREMENT32 == pev->vscp_class) ||
           (VSCP_CLASS2_LEVEL1_MEASUREMENT32 == pev->vscp_class)) {
    return 0; // Sensor index is always zero
  }
  else if ((VSCP_CLASS1_MEASUREMENT64 == pev->vscp_class) ||
           (VSCP_CLASS2_LEVEL1_MEASUREMENT64 == pev->vscp_class)) {
    return 0; // Sensor index is always zero
  }
  else if ((VSCP_CLASS2_MEASUREMENT_STR == pev->vscp_class)) {

    // Check if data length is valid
    if ((nullptr == pev->pdata) || (pev->sizeData < 4)) {
      return helperLogNegativeResult(__func__, VSCP_ERROR_ERROR);
    }

    return pev->pdata[2];
  }
  else if ((VSCP_CLASS2_MEASUREMENT_FLOAT == pev->vscp_class)) {

    // Check if data length is valid
    if ((nullptr == pev->pdata) || (12 != pev->sizeData)) {
      return helperLogNegativeResult(__func__, VSCP_ERROR_ERROR);
    }

    return pev->pdata[2];
  }

  return helperLogNegativeResult(__func__, VSCP_ERROR_ERROR);
}

//////////////////////////////////////////////////////////////////////////////
// vscp_getMeasurementSubZoneEx
//

int
vscp_getMeasurementSubZoneEx(const vscpEventEx *pex)
{
  helperLogEntry(__func__);
  vscpEvent *pev = nullptr;
  if (!vscp_newEvent(&pev)) { return helperLogBoolResult(__func__, false); }
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }
  pev->pdata    = nullptr;
  pev->sizeData = 0;

  if (!vscp_convertEventExToEvent(pev, pex)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  int rv = vscp_getMeasurementSubZone(pev);
  vscp_deleteEvent_v2(&pev);

  return helperLogNegativeResult(__func__, rv);
}

//////////////////////////////////////////////////////////////////////////////
// vscp_isMeasurement
//

bool
vscp_isMeasurement(const vscpEvent *pev)
{
  helperLogEntry(__func__);
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }
  if ((VSCP_CLASS1_MEASUREMENT == pev->vscp_class) || (VSCP_CLASS1_MEASUREMENTX1 == pev->vscp_class) ||
      (VSCP_CLASS1_MEASUREMENTX2 == pev->vscp_class) || (VSCP_CLASS1_MEASUREMENTX3 == pev->vscp_class) ||
      (VSCP_CLASS1_MEASUREMENTX4 == pev->vscp_class) || (VSCP_CLASS1_DATA == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENT == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENTX1 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENTX2 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENTX3 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENTX4 == pev->vscp_class) || (VSCP_CLASS1_MEASUREZONE == pev->vscp_class) ||
      (VSCP_CLASS1_MEASUREZONEX1 == pev->vscp_class) || (VSCP_CLASS1_MEASUREZONEX2 == pev->vscp_class) ||
      (VSCP_CLASS1_MEASUREZONEX3 == pev->vscp_class) || (VSCP_CLASS1_MEASUREZONEX4 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREZONE == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREZONEX1 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREZONEX2 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREZONEX3 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREZONEX4 == pev->vscp_class) || (VSCP_CLASS1_SETVALUEZONE == pev->vscp_class) ||
      (VSCP_CLASS1_SETVALUEZONEX1 == pev->vscp_class) || (VSCP_CLASS1_SETVALUEZONEX2 == pev->vscp_class) ||
      (VSCP_CLASS1_SETVALUEZONEX3 == pev->vscp_class) || (VSCP_CLASS1_SETVALUEZONEX4 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_SETVALUEZONE == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_SETVALUEZONEX1 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_SETVALUEZONEX2 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_SETVALUEZONEX3 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_SETVALUEZONEX4 == pev->vscp_class) || (VSCP_CLASS1_MEASUREMENT32 == pev->vscp_class) ||
      (VSCP_CLASS1_MEASUREMENT32X1 == pev->vscp_class) || (VSCP_CLASS1_MEASUREMENT32X2 == pev->vscp_class) ||
      (VSCP_CLASS1_MEASUREMENT32X3 == pev->vscp_class) || (VSCP_CLASS1_MEASUREMENT32X4 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENT32 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENT32X1 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENT32X2 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENT32X3 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENT32X4 == pev->vscp_class) || (VSCP_CLASS1_MEASUREMENT64 == pev->vscp_class) ||
      (VSCP_CLASS1_MEASUREMENT64X1 == pev->vscp_class) || (VSCP_CLASS1_MEASUREMENT64X2 == pev->vscp_class) ||
      (VSCP_CLASS1_MEASUREMENT64X3 == pev->vscp_class) || (VSCP_CLASS1_MEASUREMENT64X4 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENT64 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENT64X1 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENT64X2 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENT64X3 == pev->vscp_class) ||
      (VSCP_CLASS2_LEVEL1_MEASUREMENT64X4 == pev->vscp_class) ||
      (VSCP_CLASS2_MEASUREMENT_STR == pev->vscp_class) || (VSCP_CLASS2_MEASUREMENT_FLOAT == pev->vscp_class)) {
    return true;
  }

  return false;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_isMeasurementEx
//

bool
vscp_isMeasurementEx(const vscpEventEx *pex)
{
  helperLogEntry(__func__);
  vscpEvent *pev = nullptr;
  if (!vscp_newEvent(&pev)) { return helperLogBoolResult(__func__, false); }
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }
  pev->pdata    = nullptr;
  pev->sizeData = 0;

  if (!vscp_convertEventExToEvent(pev, pex)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  bool rv = vscp_isMeasurement(pev);
  vscp_deleteEvent_v2(&pev);

  return rv;
}

//////////////////////////////////////////////////////////////////////////////
// convertFloatToNormalizedEventData
//

bool
vscp_convertFloatToNormalizedEventData(uint8_t *pdata, uint16_t *psize, double value, uint8_t unit, uint8_t sensoridx)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pdata) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == psize) {
    return helperLogBoolResult(__func__, false);
  }

  // No data assigned yet
  *psize = 0;

  if (!std::isfinite(value)) {
    return helperLogBoolResult(__func__, false);
  }

  unit &= 3;  // Mask of invalid bits
  unit <<= 3; // Shift to correct position

  sensoridx &= VSCP_MASK_DATACODING_INDEX; // Mask of invalid bits

  // The value is coded as a signed integer (two's complement, MSB first, one
  // to six bytes) and an exponent: the decimal point is moved exp steps to
  // the left (exp > 0, bit 7 of the exponent byte set) or to the right
  // (exp < 0), at most 31 steps (bits 0-4). Up to seven significant digits
  // are kept, fewer if the integer does not fit.
  int exp = (0 == value) ? 0 : 6 - static_cast<int>(floor(log10(fabs(value))));
  if (exp > 31) {
    exp = 31;
  }
  for (; exp >= -31; exp--) {
    double scaled = round(value * pow(10.0, exp));
    if (fabs(scaled) > 1e15) {
      continue;
    }
    int64_t n = static_cast<int64_t>(scaled);
    int e     = exp;
    // Trailing zeros are moved into the exponent
    while ((0 != n) && (e > -31) && (0 == n % 10)) {
      n /= 10;
      e--;
    }
    if (0 == n) {
      e = 0;
    }
    // The fewest bytes that hold n as a signed integer
    int bytes = 1;
    while ((bytes < 6) && ((n < -(INT64_C(1) << (8 * bytes - 1))) || (n > (INT64_C(1) << (8 * bytes - 1)) - 1))) {
      bytes++;
    }
    if ((n < -(INT64_C(1) << 47)) || (n > (INT64_C(1) << 47) - 1)) {
      continue;
    }
    pdata[0] = VSCP_DATACODING_NORMALIZED + unit + sensoridx; // Normalised integer + unit + sensor index
    pdata[1] = (e >= 0) ? static_cast<uint8_t>(0x80 | e) : static_cast<uint8_t>(-e);
    for (int i = 0; i < bytes; i++) {
      pdata[2 + i] = static_cast<uint8_t>(static_cast<uint64_t>(n) >> (8 * (bytes - 1 - i)));
    }
    *psize = static_cast<uint16_t>(2 + bytes);
    return true;
  }

  return helperLogBoolResult(__func__, false);
}

//////////////////////////////////////////////////////////////////////////////
// vscp_convertFloatToFloatEventData
//

bool
vscp_convertFloatToFloatEventData(uint8_t *pdata, uint16_t *psize, float value, uint8_t unit, uint8_t sensoridx)
{
  helperLogEntry(__func__);
  // Max and min for Single-precision floating-point IEEE 754-1985
  double float_max = 3.4e38;
  double float_min = -3.4e38;

  // Check pointer
  if (nullptr == pdata) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == psize) {
    return helperLogBoolResult(__func__, false);
  }

  if (value > float_max) {
    return helperLogBoolResult(__func__, false);
  }

  if (value < float_min) {
    return helperLogBoolResult(__func__, false);
  }

  // We must make sure
  if (4 != sizeof(float)) {
    return helperLogBoolResult(__func__, false);
  }

  *psize   = 5;
  pdata[0] = VSCP_DATACODING_SINGLE + (unit << 3) + sensoridx; // float + unit + sensor index
  vscp_writeFloatMsbFirst(pdata + 1, value);                   // MSB first (VSCP specification)

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_convertIntegerToNormalizedEventData
//

bool
vscp_convertIntegerToNormalizedEventData(uint8_t *pdata,
                                         uint16_t *psize,
                                         uint64_t val64,
                                         uint8_t /*unit*/,
                                         uint8_t /*sensoridx*/)
{
  helperLogEntry(__func__);

  if ((nullptr == pdata) || (nullptr == psize)) {
    return helperLogBoolResult(__func__, false);
  }

  // Value bytes MSB first, independent of host byte order.
  // (The old code read past val64, used the value as a pointer on big
  // endian hosts and only ever wrote pdata[1].)
  uint8_t data[8];
  for (int i = 0; i < 8; i++) {
    data[i] = (uint8_t) (val64 >> (8 * (7 - i)));
  }

  // Skip leading zero bytes but keep at least one byte
  int nZeros = 0;
  while ((nZeros < 7) && (0 == data[nZeros])) {
    nZeros++;
  }

  // pdata[0] is left for the caller (data coding byte)
  *psize = 1;
  for (int i = nZeros; i < 8; i++) {
    pdata[*psize] = data[i];
    (*psize)++;
  }

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_makeIntegerMeasurementEvent
//

bool
vscp_makeIntegerMeasurementEvent(vscpEvent *pev, int64_t value, uint8_t unit, uint8_t sensoridx)
{
  helperLogEntry(__func__);
  uint8_t offset = 0;
  uint8_t data[8];

  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr != pev->pdata) {
    delete[] pev->pdata;
    pev->pdata    = nullptr;
    pev->sizeData = 0;
  }

  memset(data, 0, 8);
  data[0] = VSCP_DATACODING_INTEGER + (unit << 3) + sensoridx;

  if ((uint64_t) value <= 0xff) {
    data[1]          = (uint8_t) value;
    pev->sizeData = 2;
  }
  else if ((uint64_t) value <= 0xffff) {
    pev->sizeData = 3;
#ifdef __BIG_ENDIAN__
    data[2] = *((uint8_t *) &value);
    data[1] = *((uint8_t *) &value + 1);
#else
    data[1] = *((uint8_t *) &value);
    data[2] = *((uint8_t *) &value + 1);
#endif
  }
  else if ((uint64_t) value <= 0xffffff) {
    pev->sizeData = 4;
#ifdef __BIG_ENDIAN__
    data[3] = *((uint8_t *) &value);
    data[2] = *((uint8_t *) &value + 1);
    data[1] = *((uint8_t *) &value + 2);
#else
    data[1] = *((uint8_t *) &value);
    data[2] = *((uint8_t *) &value + 1);
    data[3] = *((uint8_t *) &value + 2);
#endif
  }
  else if ((uint64_t) value <= 0xffffffff) {
    pev->sizeData = 5;
#ifdef __BIG_ENDIAN__
    data[4] = *((uint8_t *) &value);
    data[3] = *((uint8_t *) &value + 1);
    data[2] = *((uint8_t *) &value + 2);
    data[1] = *((uint8_t *)&value + 3;
#else
    data[1] = *((uint8_t *) &value);
    data[2] = *((uint8_t *) &value + 1);
    data[3] = *((uint8_t *) &value + 2);
    data[4] = *((uint8_t *) &value + 3);
#endif
  }
  else if ((uint64_t) value <= 0xffffffffff) {
    pev->sizeData = 6;
#ifdef __BIG_ENDIAN__
    data[5] = *((uint8_t *) &value);
    data[4] = *((uint8_t *) &value + 1);
    data[3] = *((uint8_t *) &value + 2);
    data[2] = *((uint8_t *) &value + 3);
    data[1] = *((uint8_t *) &value + 4);
#else
    data[1] = *((uint8_t *) &value);
    data[2] = *((uint8_t *) &value + 1);
    data[3] = *((uint8_t *) &value + 2);
    data[4] = *((uint8_t *) &value + 3);
    data[5] = *((uint8_t *) &value + 4);
#endif
  }
  else if ((uint64_t) value <= 0xffffffffffff) {
    pev->sizeData = 7;
#ifdef __BIG_ENDIAN__
    data[6] = *((uint8_t *) &value);
    data[5] = *((uint8_t *) &value + 1);
    data[4] = *((uint8_t *) &value + 2);
    data[3] = *((uint8_t *) &value + 3);
    data[2] = *((uint8_t *) &value + 4);
    data[1] = *((uint8_t *) &value + 5);
#else
    data[1] = *((uint8_t *) &value);
    data[2] = *((uint8_t *) &value + 1);
    data[3] = *((uint8_t *) &value + 2);
    data[4] = *((uint8_t *) &value + 3);
    data[5] = *((uint8_t *) &value + 4);
    data[6] = *((uint8_t *) &value + 5);
#endif
  }
  else if ((uint64_t) value <= 0xffffffffffffff) {
    pev->sizeData = 8;
#ifdef __BIG_ENDIAN__
    data[7] = *((uint8_t *) &value);
    data[6] = *((uint8_t *) &value + 1);
    data[5] = *((uint8_t *) &value + 2);
    data[4] = *((uint8_t *) &value + 3);
    data[3] = *((uint8_t *) &value + 4);
    data[2] = *((uint8_t *) &value + 5);
    data[1] = *((uint8_t *) &value + 6);
#else
    data[1] = *((uint8_t *) &value);
    data[2] = *((uint8_t *) &value + 1);
    data[3] = *((uint8_t *) &value + 2);
    data[4] = *((uint8_t *) &value + 3);
    data[5] = *((uint8_t *) &value + 4);
    data[6] = *((uint8_t *) &value + 5);
    data[7] = *((uint8_t *) &value + 6);
#endif
  }
  else {
    return helperLogBoolResult(__func__, false);
  }

  // Allocate data as needed
  if ((nullptr == pev->pdata) && (VSCP_CLASS1_MEASUREMENT == pev->vscp_class)) {
    offset        = 0;
    pev->pdata = new uint8_t[pev->sizeData];
    if (nullptr == pev->pdata) {
      return helperLogBoolResult(__func__, false);
    }
    memcpy(pev->pdata, data, pev->sizeData);
  }
  else if ((nullptr == pev->pdata) && (VSCP_CLASS2_LEVEL1_MEASUREMENT == pev->vscp_class)) {
    offset        = 16;
    pev->pdata = new uint8_t[16 + pev->sizeData];
    if (nullptr == pev->pdata) {
      return helperLogBoolResult(__func__, false);
    }
    memcpy(pev->pdata + 16, data, pev->sizeData);
  }
  else {
    return helperLogBoolResult(__func__, false);
  }

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_makeIntegerMeasurementEventEx
//

bool
vscp_makeIntegerMeasurementEventEx(vscpEventEx *pex, int64_t value, uint8_t unit, uint8_t sensoridx)
{
  helperLogEntry(__func__);
  uint8_t offset = 0;

  // Check pointer
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  if (VSCP_CLASS1_MEASUREMENT == pex->vscp_class) {
    offset = 0;
  }
  else if (VSCP_CLASS2_LEVEL1_MEASUREMENT == pex->vscp_class) {
    offset = 16;
  }
  else {
    return helperLogBoolResult(__func__, false);
  }

  pex->data[0] = VSCP_DATACODING_INTEGER + (unit << 3) + sensoridx;

  if ((uint64_t) value <= 0xff) {
    pex->data[1]  = (uint8_t) value;
    pex->sizeData = 2;
  }
  else if ((uint64_t) value <= 0xffff) {
    pex->sizeData = 3;
#ifdef __BIG_ENDIAN__
    pex->data[2 + offset] = *((uint8_t *) &value);
    pex->data[1 + offset] = *((uint8_t *) &value + 1);
#else
    pex->data[1 + offset] = *((uint8_t *) &value);
    pex->data[2 + offset] = *((uint8_t *) &value + 1);
#endif
  }
  else if ((uint64_t) value <= 0xffffff) {
    pex->sizeData = 4;
#ifdef __BIG_ENDIAN__
    pex->data[3 + offset] = *((uint8_t *) &value);
    pex->data[2 + offset] = *((uint8_t *) &value + 1);
    pex->data[1 + offset] = *((uint8_t *) &value + 2);
#else
    pex->data[1 + offset] = *((uint8_t *) &value);
    pex->data[2 + offset] = *((uint8_t *) &value + 1);
    pex->data[3 + offset] = *((uint8_t *) &value + 2);
#endif
  }
  else if ((uint64_t) value <= 0xffffffff) {
    pex->sizeData = 5;
#ifdef __BIG_ENDIAN__
    pex->data[4 + offset] = *((uint8_t *) &value);
    pex->data[3 + offset] = *((uint8_t *) &value + 1);
    pex->data[2 + offset] = *((uint8_t *) &value + 2);
    pex->data[1+offset] = *((uint8_t *)&value + 3;
#else
    pex->data[1 + offset] = *((uint8_t *) &value);
    pex->data[2 + offset] = *((uint8_t *) &value + 1);
    pex->data[3 + offset] = *((uint8_t *) &value + 2);
    pex->data[4 + offset] = *((uint8_t *) &value + 3);
#endif
  }
  else if ((uint64_t) value <= 0xffffffffff) {
    pex->sizeData = 6;
#ifdef __BIG_ENDIAN__
    pex->data[5 + offset] = *((uint8_t *) &value);
    pex->data[4 + offset] = *((uint8_t *) &value + 1);
    pex->data[3 + offset] = *((uint8_t *) &value + 2);
    pex->data[2 + offset] = *((uint8_t *) &value + 3);
    pex->data[1 + offset] = *((uint8_t *) &value + 4);
#else
    pex->data[1 + offset] = *((uint8_t *) &value);
    pex->data[2 + offset] = *((uint8_t *) &value + 1);
    pex->data[3 + offset] = *((uint8_t *) &value + 2);
    pex->data[4 + offset] = *((uint8_t *) &value + 3);
    pex->data[5 + offset] = *((uint8_t *) &value + 4);
#endif
  }
  else if ((uint64_t) value <= 0xffffffffffff) {
    pex->sizeData = 7;
#ifdef __BIG_ENDIAN__
    pex->data[6 + offset] = *((uint8_t *) &value);
    pex->data[5 + offset] = *((uint8_t *) &value + 1);
    pex->data[4 + offset] = *((uint8_t *) &value + 2);
    pex->data[3 + offset] = *((uint8_t *) &value + 3);
    pex->data[2 + offset] = *((uint8_t *) &value + 4);
    pex->data[1 + offset] = *((uint8_t *) &value + 5);
#else
    pex->data[1 + offset] = *((uint8_t *) &value);
    pex->data[2 + offset] = *((uint8_t *) &value + 1);
    pex->data[3 + offset] = *((uint8_t *) &value + 2);
    pex->data[4 + offset] = *((uint8_t *) &value + 3);
    pex->data[5 + offset] = *((uint8_t *) &value + 4);
    pex->data[6 + offset] = *((uint8_t *) &value + 5);
#endif
  }
  else if ((uint64_t) value <= 0xffffffffffffff) {
    pex->sizeData = 8;
#ifdef __BIG_ENDIAN__
    pex->data[7 + offset] = *((uint8_t *) &value);
    pex->data[6 + offset] = *((uint8_t *) &value + 1);
    pex->data[5 + offset] = *((uint8_t *) &value + 2);
    pex->data[4 + offset] = *((uint8_t *) &value + 3);
    pex->data[3 + offset] = *((uint8_t *) &value + 4);
    pex->data[2 + offset] = *((uint8_t *) &value + 5);
    pex->data[1 + offset] = *((uint8_t *) &value + 6);
#else
    pex->data[1 + offset] = *((uint8_t *) &value);
    pex->data[2 + offset] = *((uint8_t *) &value + 1);
    pex->data[3 + offset] = *((uint8_t *) &value + 2);
    pex->data[4 + offset] = *((uint8_t *) &value + 3);
    pex->data[5 + offset] = *((uint8_t *) &value + 4);
    pex->data[6 + offset] = *((uint8_t *) &value + 5);
    pex->data[7 + offset] = *((uint8_t *) &value + 6);
#endif
  }
  else {
    return helperLogBoolResult(__func__, false);
  }

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_makeFloatMeasurementEvent
//

bool
vscp_makeFloatMeasurementEvent(vscpEvent *pev, float value, uint8_t unit, uint8_t sensoridx)
{
  helperLogEntry(__func__);
  uint8_t offset = 0;

  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  // Allocate data if needed
  if ((nullptr == pev->pdata) && (VSCP_CLASS1_MEASUREMENT == pev->vscp_class)) {
    offset        = 0;
    pev->pdata = new uint8_t[5];
    if (nullptr == pev->pdata) {
      return helperLogBoolResult(__func__, false);
    }
  }
  else if ((nullptr == pev->pdata) && (VSCP_CLASS2_LEVEL1_MEASUREMENT == pev->vscp_class)) {
    offset        = 16;
    pev->pdata = new uint8_t[16 + 5];
    if (nullptr == pev->pdata) {
      return helperLogBoolResult(__func__, false);
    }
  }
  else {
    return helperLogBoolResult(__func__, false);
  }

  return helperLogBoolResult(__func__, vscp_convertFloatToFloatEventData(pev->pdata + offset, &pev->sizeData, value, unit, sensoridx));
}

//////////////////////////////////////////////////////////////////////////////
// vscp_makeFloatMeasurementEventEx
//

bool
vscp_makeFloatMeasurementEventEx(vscpEventEx *pex, float value, uint8_t unit, uint8_t sensoridx)
{
  helperLogEntry(__func__);
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  vscpEvent *pev = nullptr;
  if (!vscp_newEvent(&pev)) { return helperLogBoolResult(__func__, false); }
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }
  pev->pdata = nullptr;

  pev->head       = pex->head;
  pev->vscp_class = pex->vscp_class;
  pev->vscp_type  = pex->vscp_type;
  pev->obid       = pex->obid;
  pev->timestamp  = pex->timestamp;
  pev->year       = pex->year;
  pev->month      = pex->month;
  pev->day        = pex->day;
  pev->hour       = pex->hour;
  pev->minute     = pex->minute;
  pev->second     = pex->second;
  memcpy(pev->GUID, pex->GUID, 16);

  if (!vscp_makeFloatMeasurementEvent(pev, value, unit, sensoridx)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  if (!vscp_convertEventToEventEx(pex, pev)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  vscp_deleteEvent_v2(&pev);

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_makeStringMeasurementEvent
//

bool
vscp_makeStringMeasurementEvent(vscpEvent *pev, double value, uint8_t unit, uint8_t sensoridx)
{
  helperLogEntry(__func__);
  uint8_t offset = 0;
  std::string strValue;

  unit &= 3;  // Mask of invalid bits
  unit <<= 3; // Shift to correct position

  sensoridx &= 7; // Mask of invalid bits

  strValue         = vscp_str_format("%f", value);
  pev->sizeData = (strValue.length() > 7) ? 8 : (uint16_t) (strValue.length() + 1);

  // Allocate data if needed
  if ((nullptr == pev->pdata) && (VSCP_CLASS1_MEASUREMENT == pev->vscp_class)) {
    offset        = 0;
    pev->pdata = new uint8_t[pev->sizeData + 1];
    if (nullptr == pev->pdata) {
      return helperLogBoolResult(__func__, false);
    }
  }
  else if ((nullptr == pev->pdata) && (VSCP_CLASS2_LEVEL1_MEASUREMENT == pev->vscp_class)) {
    offset        = 16;
    pev->pdata = new uint8_t[16 + pev->sizeData + 1];
    if (nullptr == pev->pdata) {
      return helperLogBoolResult(__func__, false);
    }
  }
  else {
    return helperLogBoolResult(__func__, false);
  }

  pev->pdata[offset + 0] = VSCP_DATACODING_STRING + unit + sensoridx; // float + unit + sensorindex
  memcpy(pev->pdata + offset + 1, strValue.c_str(), pev->sizeData - 1);

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_makeStringMeasurementEventEx
//

bool
vscp_makeStringMeasurementEventEx(vscpEventEx *pex, double value, uint8_t unit, uint8_t sensoridx)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  vscpEvent *pev = nullptr;
  if (!vscp_newEvent(&pev)) { return helperLogBoolResult(__func__, false); }
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }
  pev->pdata = nullptr;

  if (!vscp_convertEventExToEvent(pev, pex)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  // The builder allocates new data - free the data copied from pex
  vscp_deleteEvent(pev);
  pev->sizeData = 0;

  if (!vscp_makeStringMeasurementEvent(pev, value, unit, sensoridx)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  if (!vscp_convertEventToEventEx(pex, pev)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  vscp_deleteEvent_v2(&pev);

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_makeLevel2FloatMeasurementEvent
//

bool
vscp_makeLevel2FloatMeasurementEvent(vscpEvent *pev,
                                     uint16_t vscp_type,
                                     double value,
                                     uint8_t unit,
                                     uint8_t sensoridx,
                                     uint8_t zone,
                                     uint8_t subzone)
{
  helperLogEntry(__func__);
  // Event must have been created
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  pev->vscp_class = VSCP_CLASS2_MEASUREMENT_FLOAT;
  pev->vscp_type  = vscp_type;
  pev->obid       = 0;
  pev->timestamp  = 0;

  pev->sizeData = 12;
  pev->pdata    = new uint8_t[pev->sizeData];
  if (nullptr == pev->pdata) {
    // The event belongs to the caller - do not delete it here
    pev->sizeData = 0;
    return helperLogBoolResult(__func__, false);
  }

  // Copy in data
  pev->pdata[0] = sensoridx;
  pev->pdata[1] = zone;
  pev->pdata[2] = subzone;
  pev->pdata[3] = unit;
  vscp_writeDoubleMsbFirst(pev->pdata + 4, value); // MSB first (VSCP specification)

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_makeLevel2FloatMeasurementEventEx
//

bool
vscp_makeLevel2FloatMeasurementEventEx(vscpEventEx *pex,
                                       uint16_t vscp_type,
                                       double value,
                                       uint8_t unit,
                                       uint8_t sensoridx,
                                       uint8_t zone,
                                       uint8_t subzone)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  vscpEvent *pev = nullptr;
  if (!vscp_newEvent(&pev)) { return helperLogBoolResult(__func__, false); }
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }
  pev->pdata = nullptr;

  if (!vscp_convertEventExToEvent(pev, pex)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  // The builder allocates new data - free the data copied from pex
  vscp_deleteEvent(pev);
  pev->sizeData = 0;

  if (!vscp_makeLevel2FloatMeasurementEvent(pev, vscp_type, value, unit, sensoridx, zone, subzone)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  if (!vscp_convertEventToEventEx(pex, pev)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  vscp_deleteEvent_v2(&pev);
  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_makeLevel2StringMeasurementEvent
//

bool
vscp_makeLevel2StringMeasurementEvent(vscpEvent *pev,
                                      uint16_t vscp_type,
                                      double value,
                                      uint8_t unit,
                                      uint8_t sensoridx,
                                      uint8_t zone,
                                      uint8_t subzone)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  std::string strData = vscp_str_format("%f", value);

  pev->vscp_class = VSCP_CLASS2_MEASUREMENT_STR;
  pev->vscp_type  = vscp_type;
  pev->obid       = 0;
  pev->timestamp  = 0;
  memset(pev->GUID, 0, 16);
  pev->sizeData = 4 + (uint16_t) strlen(strData.c_str()) + 1; // Include null termination

  pev->pdata = new uint8_t[pev->sizeData];
  if (nullptr == pev->pdata) {
    // The event belongs to the caller - do not delete it here
    pev->sizeData = 0;
    return helperLogBoolResult(__func__, false);
  }

  // Nill
  memset(pev->pdata, 0, pev->sizeData);

  // Copy in data
  pev->pdata[0] = sensoridx;
  pev->pdata[1] = zone;
  pev->pdata[2] = subzone;
  pev->pdata[3] = unit;
  // String including its terminating zero (sizeData - 4 bytes). Copying
  // sizeData bytes here wrote four bytes past the allocation.
  memcpy((pev->pdata + 4), strData.c_str(), pev->sizeData - 4);

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_makeLevel2StringMeasurementEventEx
//

bool
vscp_makeLevel2StringMeasurementEventEx(vscpEventEx *pex,
                                        uint16_t vscp_type,
                                        double value,
                                        uint8_t unit,
                                        uint8_t sensoridx,
                                        uint8_t zone,
                                        uint8_t subzone)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  vscpEvent *pev = nullptr;
  if (!vscp_newEvent(&pev)) { return helperLogBoolResult(__func__, false); }
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  pev->pdata    = nullptr;
  pev->sizeData = 0;

  if (!vscp_convertEventExToEvent(pev, pex)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  // The data from pex is replaced below - free it first
  vscp_deleteEvent(pev);
  pev->sizeData = 0;

  if (!vscp_makeLevel2StringMeasurementEvent(pev, vscp_type, value, unit, sensoridx, zone, subzone)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  if (!vscp_convertEventToEventEx(pex, pev)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  vscp_deleteEvent_v2(&pev);
  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_convertLevel1MeasurementToLevel2Double
//

bool
vscp_convertLevel1MeasurementToLevel2Double(vscpEvent *pev)
{
  helperLogEntry(__func__);
  double val64;

  // Check pointers
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == pev->pdata) {
    return helperLogBoolResult(__func__, false);
  }

  // Must be a measurement event
  if (!vscp_isMeasurement(pev)) {
    return helperLogBoolResult(__func__, false);
  }

  if (vscp_getMeasurementAsDouble(&val64, pev)) {

    uint8_t *p = new uint8_t[12];
    if (nullptr != p) {

      memset(p, 0, 12);
      /*
          0 	Index for sensor, 0-255.
          1 	Zone, 0-255.
          2 	Sub zone, 0-255.
          3 	Unit from measurements, 0-255.
          4-11 	64-bit double precision floating point value
          stored MSB first.
       */
      if ((VSCP_CLASS1_MEASUREMENT == pev->vscp_class) || (VSCP_CLASS1_MEASUREMENTX1 == pev->vscp_class) ||
          (VSCP_CLASS1_MEASUREMENTX2 == pev->vscp_class) || (VSCP_CLASS1_MEASUREMENTX3 == pev->vscp_class) ||
          (VSCP_CLASS1_MEASUREMENTX4 == pev->vscp_class)) {

        pev->vscp_class = VSCP_CLASS2_MEASUREMENT_FLOAT;
        pev->sizeData   = 4 + 8;

        // Sensor index
        p[0] = pev->pdata[0] & VSCP_MASK_DATACODING_INDEX;

        // Zone + Subzone
        p[1] = p[2] = 0x00;

        // unit
        p[3] = (pev->pdata[0] & VSCP_MASK_DATACODING_UNIT) >> 3;

        // Floating point value
        // Double, MSB first (VSCP specification). The old code converted the
        // value to an integer before swapping and stored garbage.
        vscp_writeDoubleMsbFirst(p + 4, val64);

        delete[] pev->pdata;

        pev->pdata = p;
      }
      else if ((VSCP_CLASS1_MEASUREZONE == pev->vscp_class) || (VSCP_CLASS1_MEASUREZONEX1 == pev->vscp_class) ||
               (VSCP_CLASS1_MEASUREZONEX2 == pev->vscp_class) || (VSCP_CLASS1_MEASUREZONEX3 == pev->vscp_class) ||
               (VSCP_CLASS1_MEASUREZONEX4 == pev->vscp_class)) {

        pev->vscp_class = VSCP_CLASS2_MEASUREMENT_FLOAT;
        pev->sizeData   = 4 + 8;

        // Index = 0, Unit = 0, Zone = 0, Subzone = 0
        // Floating point value
        // Double, MSB first (VSCP specification). The old code converted the
        // value to an integer before swapping and stored garbage.
        vscp_writeDoubleMsbFirst(p + 4, val64);

        delete[] pev->pdata;

        pev->pdata = p;
      }
      else if ((VSCP_CLASS1_MEASUREMENT32 == pev->vscp_class) ||
               (VSCP_CLASS1_MEASUREMENT32X1 == pev->vscp_class) ||
               (VSCP_CLASS1_MEASUREMENT32X2 == pev->vscp_class) ||
               (VSCP_CLASS1_MEASUREMENT32X3 == pev->vscp_class) ||
               (VSCP_CLASS1_MEASUREMENT32X4 == pev->vscp_class)) {

        pev->vscp_class = VSCP_CLASS2_MEASUREMENT_FLOAT;
        pev->sizeData   = 4 + 8;

        // Index = 0, Unit = 0, Zone = 0, Subzone = 0
        // Floating point value
        // Double, MSB first (VSCP specification). The old code converted the
        // value to an integer before swapping and stored garbage.
        vscp_writeDoubleMsbFirst(p + 4, val64);

        delete[] pev->pdata;

        pev->pdata = p;
      }
      else if ((VSCP_CLASS1_MEASUREZONE == pev->vscp_class) || (VSCP_CLASS1_MEASUREZONEX1 == pev->vscp_class) ||
               (VSCP_CLASS1_MEASUREZONEX2 == pev->vscp_class) || (VSCP_CLASS1_MEASUREZONEX3 == pev->vscp_class) ||
               (VSCP_CLASS1_MEASUREZONEX4 == pev->vscp_class)) {

        pev->vscp_class = VSCP_CLASS2_MEASUREMENT_FLOAT;
        pev->sizeData   = 4 + 8;

        // Sensor index
        p[0] = pev->pdata[0];

        // Zone
        p[1] = pev->pdata[1];

        // Subzone
        p[2] = pev->pdata[2];

        // Double, MSB first (VSCP specification). The old code converted the
        // value to an integer before swapping and stored garbage.
        vscp_writeDoubleMsbFirst(p + 4, val64);

        delete[] pev->pdata;

        pev->pdata = p;
      }
      else if ((VSCP_CLASS1_SETVALUEZONE == pev->vscp_class) || (VSCP_CLASS1_SETVALUEZONEX1 == pev->vscp_class) ||
               (VSCP_CLASS1_SETVALUEZONEX2 == pev->vscp_class) ||
               (VSCP_CLASS1_SETVALUEZONEX3 == pev->vscp_class) ||
               (VSCP_CLASS1_SETVALUEZONEX4 == pev->vscp_class)) {

        pev->vscp_class = VSCP_CLASS2_MEASUREMENT_FLOAT;
        pev->sizeData   = 4 + 8;

        // Sensor index
        p[0] = pev->pdata[0];

        // Zone
        p[1] = pev->pdata[1];

        // Subzone
        p[2] = pev->pdata[2];

        // Double, MSB first (VSCP specification). The old code converted the
        // value to an integer before swapping and stored garbage.
        vscp_writeDoubleMsbFirst(p + 4, val64);

        delete[] pev->pdata;

        pev->pdata = p;
      }
      else {
        delete[] p;
        p = nullptr;
        return helperLogBoolResult(__func__, false); // Not a measurement event, hmmmm.... strange
      }
    }
    else {
      return helperLogBoolResult(__func__, false); // Unable to allocate data
    }
  }
  else {
    return helperLogBoolResult(__func__, false); // Could not get value
  }

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_convertLevel1MeasurementToLevel2DoubleEx
//

bool
vscp_convertLevel1MeasurementToLevel2DoubleEx(vscpEventEx *pex)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  vscpEvent *pev = nullptr;
  if (!vscp_newEvent(&pev)) { return helperLogBoolResult(__func__, false); }
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }
  pev->pdata    = nullptr;
  pev->sizeData = 0;

  if (!vscp_convertEventExToEvent(pev, pex)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }
  if (!vscp_convertLevel1MeasurementToLevel2Double(pev)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }
  if (!vscp_convertEventToEventEx(pex, pev)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  vscp_deleteEvent_v2(&pev);
  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_convertLevel1MeasurementToLevel2String
//

bool
vscp_convertLevel1MeasurementToLevel2String(vscpEvent *pev)
{
  helperLogEntry(__func__);
  std::string strval;

  // Check pointers
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == pev->pdata) {
    return helperLogBoolResult(__func__, false);
  }

  // Must be a measurement event
  if (!vscp_isMeasurement(pev)) {
    return helperLogBoolResult(__func__, false);
  }

  if (vscp_getMeasurementAsString(strval, pev)) {

    // Must be room for the number
    if ((4 + strval.length() + 1) > VSCP_MAX_DATA) {
      return helperLogBoolResult(__func__, false);
    }

    char *p = new char[4 + strval.length() + 1];
    if (nullptr == p) {
      return helperLogBoolResult(__func__, false); // Unable to allocate data
    }

    memset(p, 0, 4 + strval.length() + 1);

    if ((VSCP_CLASS1_MEASUREMENT == pev->vscp_class) || (VSCP_CLASS1_MEASUREMENTX1 == pev->vscp_class) ||
        (VSCP_CLASS1_MEASUREMENTX2 == pev->vscp_class) || (VSCP_CLASS1_MEASUREMENTX3 == pev->vscp_class) ||
        (VSCP_CLASS1_MEASUREMENTX4 == pev->vscp_class)) {

      pev->vscp_class = VSCP_CLASS2_MEASUREMENT_STR;
      pev->sizeData   = 4 + (uint16_t) strval.length();

      // Sensor index
      p[0] = pev->pdata[0] & VSCP_MASK_DATACODING_INDEX;

      // Zone + Subzone
      p[1] = p[2] = 0x00;

      // unit
      p[3] = (pev->pdata[0] & VSCP_MASK_DATACODING_UNIT) >> 3;

      // Copy in the value string (without terminating zero)
      memcpy(p + 4, (const char *) strval.c_str(), strval.length());

      delete[] pev->pdata; // Delete old data

      pev->pdata = (uint8_t *) p;
    }
    else if ((VSCP_CLASS1_MEASUREMENT64 == pev->vscp_class) || (VSCP_CLASS1_MEASUREMENT64X1 == pev->vscp_class) ||
             (VSCP_CLASS1_MEASUREMENT64X2 == pev->vscp_class) ||
             (VSCP_CLASS1_MEASUREMENT64X3 == pev->vscp_class) ||
             (VSCP_CLASS1_MEASUREMENT64X4 == pev->vscp_class)) {

      pev->vscp_class = VSCP_CLASS2_MEASUREMENT_STR;
      pev->sizeData   = 4 + (uint16_t) strval.length();

      // Index = 0, Unit = 0, Zone = 0, Subzone = 0
      // Floating point value
      // Copy in the value string
      strcpy(p + 4, (const char *) strval.c_str());
      delete[] pev->pdata;
      pev->pdata = (uint8_t *) p;
    }
    else if ((VSCP_CLASS1_MEASUREMENT32 == pev->vscp_class) || (VSCP_CLASS1_MEASUREMENT32X1 == pev->vscp_class) ||
             (VSCP_CLASS1_MEASUREMENT32X2 == pev->vscp_class) ||
             (VSCP_CLASS1_MEASUREMENT32X3 == pev->vscp_class) ||
             (VSCP_CLASS1_MEASUREMENT32X4 == pev->vscp_class)) {

      pev->vscp_class = VSCP_CLASS2_MEASUREMENT_STR;
      pev->sizeData   = 4 + (uint16_t) strval.length();

      // Index = 0, Unit = 0, Zone = 0, Subzone = 0
      // Floating point value
      // Copy in the value string
      strcpy(p + 4, (const char *) strval.c_str());
      delete[] pev->pdata;
      pev->pdata = (uint8_t *) p;
    }
    else if ((VSCP_CLASS1_MEASUREZONE == pev->vscp_class) || (VSCP_CLASS1_MEASUREZONEX1 == pev->vscp_class) ||
             (VSCP_CLASS1_MEASUREZONEX2 == pev->vscp_class) || (VSCP_CLASS1_MEASUREZONEX3 == pev->vscp_class) ||
             (VSCP_CLASS1_MEASUREZONEX4 == pev->vscp_class)) {

      pev->vscp_class = VSCP_CLASS2_MEASUREMENT_STR;
      pev->sizeData   = 4 + (uint16_t) strval.length();

      // Sensor index
      p[0] = pev->pdata[0];

      // Zone
      p[1] = pev->pdata[1];

      // Subzone
      p[2] = pev->pdata[2];

      // Copy in the value string
      strcpy(p + 4, (const char *) strval.c_str());
      delete[] pev->pdata;
      pev->pdata = (uint8_t *) p;
    }
    else if ((VSCP_CLASS1_SETVALUEZONE == pev->vscp_class) || (VSCP_CLASS1_SETVALUEZONEX1 == pev->vscp_class) ||
             (VSCP_CLASS1_SETVALUEZONEX2 == pev->vscp_class) || (VSCP_CLASS1_SETVALUEZONEX3 == pev->vscp_class) ||
             (VSCP_CLASS1_SETVALUEZONEX4 == pev->vscp_class)) {

      pev->vscp_class = VSCP_CLASS2_MEASUREMENT_STR;
      pev->sizeData   = 4 + (uint16_t) strval.length();

      // Sensor index
      p[0] = pev->pdata[0];

      // Zone
      p[1] = pev->pdata[1];

      // Subzone
      p[2] = pev->pdata[2];

      // Copy in the value string
      strcpy(p + 4, (const char *) strval.c_str());
      delete[] pev->pdata;
      pev->pdata = (uint8_t *) p;
    }
    else {
      delete[] p;
      p = nullptr;
      return helperLogBoolResult(__func__, false); // Not a measurement.... hmm.... strange
    }
  }
  else {
    return helperLogBoolResult(__func__, false); // Could not get value
  }

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_convertLevel1MeasurementToLevel2StringEx
//

bool
vscp_convertLevel1MeasurementToLevel2StringEx(vscpEventEx *pex)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  vscpEvent *pev = nullptr;
  if (!vscp_newEvent(&pev)) { return helperLogBoolResult(__func__, false); }
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }
  pev->pdata = nullptr;

  if (!vscp_convertEventExToEvent(pev, pex)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  if (!vscp_convertLevel1MeasurementToLevel2String(pev)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  if (!vscp_convertEventToEventEx(pex, pev)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  vscp_deleteEvent_v2(&pev);
  return true;
}

////////////////////////////////////////////////////////////////////////////////
// replaceBackslash
//

std::string &
vscp_replaceBackslash(std::string &str)
{
  helperLogEntry(__func__);
  size_t pos;
  while (str.npos != (pos = str.find('\\'))) {
    str[pos] = '/';
  }

  return str;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getEventPriority

unsigned char
vscp_getEventPriority(const vscpEvent *pev)
{
  helperLogEntry(__func__);
  // Must be a valid message pointer
  if (nullptr == pev) {
    helperLogFailure(__func__);
    return 0;
  }

  return ((pev->head >> 5) & 0x07);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getEventExPriority

unsigned char
vscp_getEventExPriority(const vscpEventEx *pev)
{
  helperLogEntry(__func__);
  // Must be a valid message pointer
  if (nullptr == pev) {
    helperLogFailure(__func__);
    return 0;
  }

  return ((pev->head >> 5) & 0x07);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_setEventPriority

void
vscp_setEventPriority(vscpEvent *pev, unsigned char priority)
{
  helperLogEntry(__func__);
  // Must be a valid message pointer
  if (nullptr == pev) {
    helperLogFailure(__func__);
    return;
  }

  pev->head &= ~VSCP_HEADER_PRIORITY_MASK;
  pev->head |= (priority << 5);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_setEventExPriority

void
vscp_setEventExPriority(vscpEventEx *pev, unsigned char priority)
{
  helperLogEntry(__func__);
  // Must be a valid message pointer
  if (nullptr == pev) {
    helperLogFailure(__func__);
    return;
  }

  pev->head &= ~VSCP_HEADER_PRIORITY_MASK;
  pev->head |= (priority << 5);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getHeadFromCANALid
//

unsigned char
vscp_getHeadFromCANALid(uint32_t id)
{
  helperLogEntry(__func__);
  uint8_t hardcoded = 0;
  uint8_t priority  = (0x07 & (id >> 26));
  if (id & (1 << 25)) {
    hardcoded = VSCP_HEADER_HARD_CODED;
  }

  return ((priority << 5) | hardcoded);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getVscpClassFromCANALid
//

uint16_t
vscp_getVscpClassFromCANALid(uint32_t id)
{
  helperLogEntry(__func__);
  return (uint16_t) (0x1ff & (id >> 16));
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getVscpTypeFromCANALid
//

uint16_t
vscp_getVscpTypeFromCANALid(uint32_t id)
{
  helperLogEntry(__func__);
  return (uint16_t) (0xff & (id >> 8));
}

///////////////////////////////////////////////////////////////////////////////
// getNicknameFromCANALid
//

uint8_t
vscp_getNicknameFromCANALid(uint32_t id)
{
  helperLogEntry(__func__);
  return (id & 0xff);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getCANALidFromData
//

uint32_t
vscp_getCANALidFromData(unsigned char priority, const uint16_t vscp_class, const uint16_t vscp_type)
{
  helperLogEntry(__func__);
  // unsigned long t1 = (unsigned long)priority << 20;
  // unsigned long t2 = (unsigned long)pvscpMsg->vscp_class << 16;
  // unsigned long t3 = (unsigned long)pvscpMsg->vscp_type << 8;
  return (((unsigned long) priority << 26) | ((unsigned long) vscp_class << 16) | ((unsigned long) vscp_type << 8) | 0);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getCANALidFromEvent
//

uint32_t
vscp_getCANALidFromEvent(const vscpEvent *pev)
{
  helperLogEntry(__func__);
  return (((unsigned long) vscp_getEventPriority(pev) << 26) | ((unsigned long) pev->vscp_class << 16) |
          ((unsigned long) pev->vscp_type << 8) | 0);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getCANALidFromEventEx
//

uint32_t
vscp_getCANALidFromEventEx(const vscpEventEx *pev)
{
  helperLogEntry(__func__);
  return (((unsigned long) vscp_getEventExPriority(pev) << 26) | ((unsigned long) pev->vscp_class << 16) |
          ((unsigned long) pev->vscp_type << 8) | 0);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_calc_crc_Event
//
// Calculate CRC for Level 2 package. If bSet is true also write the
// crc into the packet.
//

unsigned short
vscp_calc_crc_Event(vscpEvent *pev, short bSet)
{
  helperLogEntry(__func__);
  unsigned short crc = 0;
  unsigned char *p;
  unsigned char *pbuf;

  // Must be a valid message pointer
  if (nullptr == pev) {
    helperLogFailure(__func__);
    return 0;
  }

  crcInit();

  pbuf = (unsigned char *) malloc(23 + pev->sizeData);

  if (nullptr != pbuf) {
    p = pbuf;
    memcpy(p, (unsigned char *) &pev->head, 1);
    p++;

    memcpy(p, (unsigned char *) &pev->vscp_class, 2);
    p += 2;

    memcpy(p, (unsigned char *) &pev->vscp_type, 2);
    p += 2;

    memcpy(p, (unsigned char *) &pev->GUID, 16);
    p += 16;

    memcpy(p, pev->pdata, pev->sizeData);
    p += pev->sizeData;

    memcpy(p, (unsigned char *) &pev->sizeData, 2);
    p += 2;

    crc = crcFast(pbuf, sizeof(pbuf));

    if (bSet)
      pev->crc = crc;

    free(pbuf);
  }
  else {
    helperLogFailure(__func__);
  }

  return crc;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_calc_crc_EventEx
//
// Calculate CRC for Level 2 package. If bSet is true also write the
// crc into the packet.
//

unsigned short
vscp_calc_crc_EventEx(vscpEventEx *pev, short bSet)
{
  helperLogEntry(__func__);
  unsigned short crc = 0;
  unsigned char *p;
  unsigned char *pbuf;

  // Must be a valid message pointer
  if (nullptr == pev) {
    helperLogFailure(__func__);
    return 0;
  }

  crcInit();

  pbuf = (unsigned char *) malloc(23 + pev->sizeData);

  if (nullptr != pbuf) {
    p = pbuf;
    memcpy(p, (unsigned char *) &pev->head, 1);
    p++;

    memcpy(p, (unsigned char *) &pev->vscp_class, 2);
    p += 2;

    memcpy(p, (unsigned char *) &pev->vscp_type, 2);
    p += 2;

    memcpy(p, (unsigned char *) &pev->GUID, 16);
    p += 16;

    memcpy(p, pev->data, pev->sizeData);
    p += pev->sizeData;

    memcpy(p, (unsigned char *) &pev->sizeData, 2);
    p += 2;

    crc = crcFast(pbuf, sizeof(pbuf));

    if (bSet) {
      pev->crc = crc;
    }

    free(pbuf);
  }
  else {
    helperLogFailure(__func__);
  }

  return crc;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_calcCRC4GUIDArray
//

uint8_t
vscp_calcCRC4GUIDArray(const uint8_t *pguid)
{
  helperLogEntry(__func__);
  uint8_t crc = 0;

  init_crc8();
  for (int i = 0; i < 16; i++) {
    crc8(&crc, pguid[i]);
  }

  return crc;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_calcCRC4GUIDString
//

uint8_t
vscp_calcCRC4GUIDString(const std::string &strguid)
{
  helperLogEntry(__func__);
  uint8_t crc = 0;
  uint8_t guid[16];

  memset(guid, 0, 16);
  vscp_getGuidFromStringToArray(guid, strguid);

  init_crc8();
  for (int i = 0; i < 16; i++) {
    crc8(&crc, guid[i]);
  }

  return crc;
}

///////////////////////////////////////////////////////////////////////////////
// setEventGuidFromString
//

bool
vscp_setEventGuidFromString(vscpEvent *pev, const std::string &strGUID)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  std::string str = strGUID;
  vscp_trim(str);
  if ((0 == str.length()) || (str == "-")) {
    memset(pev->GUID, 0, 16);
  }
  else {
    std::deque<std::string> tokens;
    vscp_split(tokens, strGUID, ":");
    size_t cnt = tokens.size();
    for (int i = 0; i < (int) MIN(16, cnt); i++) {
      try {
        pev->GUID[i] = (uint8_t) stol(tokens.front().c_str(), nullptr, 16);
      }
      catch (...) {
        pev->GUID[i] = 0;
      }
      tokens.pop_front();
    }
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_setEventExGuidFromString
//

bool
vscp_setEventExGuidFromString(vscpEventEx *pev, const std::string &strGUID)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  memset(pev->GUID, 0, 16);

  if (strGUID == "-") {
    return true;
  }
  else {
    // Same rules as vscp_setEventGuidFromString. This used to stop after
    // the first byte, read an empty list and let exceptions escape.
    std::deque<std::string> tokens;
    vscp_split(tokens, strGUID, ":");
    for (int i = 0; (i < 16) && !tokens.empty(); i++) {
      try {
        pev->GUID[i] = (uint8_t) std::stol(tokens.front(), nullptr, 16);
      }
      catch (...) {
        pev->GUID[i] = 0;
      }
      tokens.pop_front();
    }
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getGuidFromStringToArray
//
// Accepts all GUID string formats:
// - Standard colon-separated: "FF:AA:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE"
// - UUID format: "FFAA1122-3344-5566-7788-99AABBCCDDEE"
// - Compact format with :: for leading 0xFF: "::11:22:33" -> FF:FF:...:11:22:33
// - "-" for all zeros
// - "-:" for leading zeros: "-:11:22:33" -> 00:00:...:11:22:33
// - With braces: "{FF:AA:11:...}"
// - Various separators: colon, dash, comma
//

bool
vscp_getGuidFromStringToArray(unsigned char *pGUID, const std::string &strGUID)
{
  helperLogEntry(__func__);
  if (nullptr == pGUID) {
    return helperLogBoolResult(__func__, false);
  }

  // Use cguid class which handles all GUID string formats
  cguid guid;
  guid.getFromString(strGUID);
  memcpy(pGUID, guid.getGUID(), 16);

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_parseGuid
//

bool
vscp_parseGuid(uint8_t *pGUID, const std::string &strGUID)
{
  helperLogEntry(__func__);
  if (nullptr == pGUID) {
    return helperLogBoolResult(__func__, false);
  }

  return helperLogBoolResult(__func__, VSCP_ERROR_SUCCESS == cguid::vscp_guid_parse(pGUID, strGUID.c_str(), nullptr));
}

///////////////////////////////////////////////////////////////////////////////
// vscp_writeGuidToString
//

bool
vscp_writeGuidToString(std::string &strGUID, const vscpEvent *pev, vscp_guid_str_format format)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  switch (format) {
    case VSCP_GUID_STR_FORMAT_COMPACT: {
      // Count leading 0xFF bytes
      int ffCount = 0;
      while (ffCount < 16 && pev->GUID[ffCount] == 0xFF) {
        ffCount++;
      }
      // All 0xFF
      if (ffCount == 16) {
        strGUID = "::";
        return true;
      }
      // No leading 0xFF bytes - use standard format
      if (ffCount == 0) {
        strGUID = vscp_str_format("%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:"
                                  "%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X",
                                  pev->GUID[0],
                                  pev->GUID[1],
                                  pev->GUID[2],
                                  pev->GUID[3],
                                  pev->GUID[4],
                                  pev->GUID[5],
                                  pev->GUID[6],
                                  pev->GUID[7],
                                  pev->GUID[8],
                                  pev->GUID[9],
                                  pev->GUID[10],
                                  pev->GUID[11],
                                  pev->GUID[12],
                                  pev->GUID[13],
                                  pev->GUID[14],
                                  pev->GUID[15]);
        return true;
      }
      // Some leading 0xFF bytes - use :: notation
      strGUID = "::";
      for (int i = ffCount; i < 16; i++) {
        if (i > ffCount) {
          strGUID += ":";
        }
        strGUID += vscp_str_format("%02X", pev->GUID[i]);
      }
      return true;
    }

    case VSCP_GUID_STR_FORMAT_UUID:
      // Format: 8-4-4-4-12 hex digits with dashes
      strGUID = vscp_str_format("%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                                pev->GUID[0],
                                pev->GUID[1],
                                pev->GUID[2],
                                pev->GUID[3],
                                pev->GUID[4],
                                pev->GUID[5],
                                pev->GUID[6],
                                pev->GUID[7],
                                pev->GUID[8],
                                pev->GUID[9],
                                pev->GUID[10],
                                pev->GUID[11],
                                pev->GUID[12],
                                pev->GUID[13],
                                pev->GUID[14],
                                pev->GUID[15]);
      return true;

    case VSCP_GUID_STR_FORMAT_NORMAL:
    default:
      strGUID = vscp_str_format("%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:"
                                "%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X",
                                pev->GUID[0],
                                pev->GUID[1],
                                pev->GUID[2],
                                pev->GUID[3],
                                pev->GUID[4],
                                pev->GUID[5],
                                pev->GUID[6],
                                pev->GUID[7],
                                pev->GUID[8],
                                pev->GUID[9],
                                pev->GUID[10],
                                pev->GUID[11],
                                pev->GUID[12],
                                pev->GUID[13],
                                pev->GUID[14],
                                pev->GUID[15]);
      return true;
  }
}

///////////////////////////////////////////////////////////////////////////////
// writeGuidToStringEx
//

bool
vscp_writeGuidToStringEx(std::string &strGUID, const vscpEventEx *pev, vscp_guid_str_format format)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  switch (format) {
    case VSCP_GUID_STR_FORMAT_COMPACT: {
      // Count leading 0xFF bytes
      int ffCount = 0;
      while (ffCount < 16 && pev->GUID[ffCount] == 0xFF) {
        ffCount++;
      }
      // All 0xFF
      if (ffCount == 16) {
        strGUID = "::";
        return true;
      }
      // No leading 0xFF bytes - use standard format
      if (ffCount == 0) {
        strGUID = vscp_str_format("%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:"
                                  "%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X",
                                  pev->GUID[0],
                                  pev->GUID[1],
                                  pev->GUID[2],
                                  pev->GUID[3],
                                  pev->GUID[4],
                                  pev->GUID[5],
                                  pev->GUID[6],
                                  pev->GUID[7],
                                  pev->GUID[8],
                                  pev->GUID[9],
                                  pev->GUID[10],
                                  pev->GUID[11],
                                  pev->GUID[12],
                                  pev->GUID[13],
                                  pev->GUID[14],
                                  pev->GUID[15]);
        return true;
      }
      // Some leading 0xFF bytes - use :: notation
      strGUID = "::";
      for (int i = ffCount; i < 16; i++) {
        if (i > ffCount) {
          strGUID += ":";
        }
        strGUID += vscp_str_format("%02X", pev->GUID[i]);
      }
      return true;
    }

    case VSCP_GUID_STR_FORMAT_UUID:
      // Format: 8-4-4-4-12 hex digits with dashes
      strGUID = vscp_str_format("%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                                pev->GUID[0],
                                pev->GUID[1],
                                pev->GUID[2],
                                pev->GUID[3],
                                pev->GUID[4],
                                pev->GUID[5],
                                pev->GUID[6],
                                pev->GUID[7],
                                pev->GUID[8],
                                pev->GUID[9],
                                pev->GUID[10],
                                pev->GUID[11],
                                pev->GUID[12],
                                pev->GUID[13],
                                pev->GUID[14],
                                pev->GUID[15]);
      return true;

    case VSCP_GUID_STR_FORMAT_NORMAL:
    default:
      strGUID = vscp_str_format("%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:"
                                "%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X",
                                pev->GUID[0],
                                pev->GUID[1],
                                pev->GUID[2],
                                pev->GUID[3],
                                pev->GUID[4],
                                pev->GUID[5],
                                pev->GUID[6],
                                pev->GUID[7],
                                pev->GUID[8],
                                pev->GUID[9],
                                pev->GUID[10],
                                pev->GUID[11],
                                pev->GUID[12],
                                pev->GUID[13],
                                pev->GUID[14],
                                pev->GUID[15]);
      return true;
  }
}

///////////////////////////////////////////////////////////////////////////////
// writeGuidToString4Rows
//

bool
vscp_writeGuidToString4Rows(std::string &strGUID, const vscpEvent *pev)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  strGUID = vscp_str_format("%02X:%02X:%02X:%02X\n%02X:%02X:%02X:%02X\n%"
                            "02X:%02X:%02X:%02X\n%02X:%02X:%02X:%02X",
                            pev->GUID[0],
                            pev->GUID[1],
                            pev->GUID[2],
                            pev->GUID[3],
                            pev->GUID[4],
                            pev->GUID[5],
                            pev->GUID[6],
                            pev->GUID[7],
                            pev->GUID[8],
                            pev->GUID[9],
                            pev->GUID[10],
                            pev->GUID[11],
                            pev->GUID[12],
                            pev->GUID[13],
                            pev->GUID[14],
                            pev->GUID[15]);

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// writeGuidToString4RowsEx
//

bool
vscp_writeGuidToString4RowsEx(std::string &strGUID, const vscpEventEx *pev)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  strGUID = vscp_str_format("%02X:%02X:%02X:%02X\n%02X:%02X:%02X:%02X\n%"
                            "02X:%02X:%02X:%02X\n%02X:%02X:%02X:%02X",
                            pev->GUID[0],
                            pev->GUID[1],
                            pev->GUID[2],
                            pev->GUID[3],
                            pev->GUID[4],
                            pev->GUID[5],
                            pev->GUID[6],
                            pev->GUID[7],
                            pev->GUID[8],
                            pev->GUID[9],
                            pev->GUID[10],
                            pev->GUID[11],
                            pev->GUID[12],
                            pev->GUID[13],
                            pev->GUID[14],
                            pev->GUID[15]);

  return true;
}

////////////////////////////////////////////////////////////////
// vscp_writeGuidArrayToString
//

bool
vscp_writeGuidArrayToString(std::string &strGUID,
                            const unsigned char *pGUID,
                            bool bUseComma,
                            vscp_guid_str_format format)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pGUID) {
    return helperLogBoolResult(__func__, false);
  }

  switch (format) {
    case VSCP_GUID_STR_FORMAT_COMPACT: {
      // Count leading 0xFF bytes
      int ffCount = 0;
      while (ffCount < 16 && pGUID[ffCount] == 0xFF) {
        ffCount++;
      }
      // All 0xFF
      if (ffCount == 16) {
        strGUID = "::";
        return true;
      }
      // No leading 0xFF bytes - use standard format
      if (ffCount == 0) {
        strGUID = vscp_str_format("%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:"
                                  "%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X",
                                  pGUID[0],
                                  pGUID[1],
                                  pGUID[2],
                                  pGUID[3],
                                  pGUID[4],
                                  pGUID[5],
                                  pGUID[6],
                                  pGUID[7],
                                  pGUID[8],
                                  pGUID[9],
                                  pGUID[10],
                                  pGUID[11],
                                  pGUID[12],
                                  pGUID[13],
                                  pGUID[14],
                                  pGUID[15]);
        return true;
      }
      // Some leading 0xFF bytes - use :: notation
      strGUID = "::";
      for (int i = ffCount; i < 16; i++) {
        if (i > ffCount) {
          strGUID += ":";
        }
        strGUID += vscp_str_format("%02X", pGUID[i]);
      }
      return true;
    }

    case VSCP_GUID_STR_FORMAT_UUID:
      // Format: 8-4-4-4-12 hex digits with dashes
      strGUID = vscp_str_format("%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                                pGUID[0],
                                pGUID[1],
                                pGUID[2],
                                pGUID[3],
                                pGUID[4],
                                pGUID[5],
                                pGUID[6],
                                pGUID[7],
                                pGUID[8],
                                pGUID[9],
                                pGUID[10],
                                pGUID[11],
                                pGUID[12],
                                pGUID[13],
                                pGUID[14],
                                pGUID[15]);
      return true;

    case VSCP_GUID_STR_FORMAT_NORMAL:
    default:
      if (bUseComma) {
        strGUID = vscp_str_format("%d,%d,%d,%d,%d,%d,%d,%d,"
                                  "%d,%d,%d,%d,%d,%d,%d,%d",
                                  pGUID[0],
                                  pGUID[1],
                                  pGUID[2],
                                  pGUID[3],
                                  pGUID[4],
                                  pGUID[5],
                                  pGUID[6],
                                  pGUID[7],
                                  pGUID[8],
                                  pGUID[9],
                                  pGUID[10],
                                  pGUID[11],
                                  pGUID[12],
                                  pGUID[13],
                                  pGUID[14],
                                  pGUID[15]);
      }
      else {
        strGUID = vscp_str_format("%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:"
                                  "%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X",
                                  pGUID[0],
                                  pGUID[1],
                                  pGUID[2],
                                  pGUID[3],
                                  pGUID[4],
                                  pGUID[5],
                                  pGUID[6],
                                  pGUID[7],
                                  pGUID[8],
                                  pGUID[9],
                                  pGUID[10],
                                  pGUID[11],
                                  pGUID[12],
                                  pGUID[13],
                                  pGUID[14],
                                  pGUID[15]);
      }
      return true;
  }
}

///////////////////////////////////////////////////////////////////////////////
// isGUIDEmpty
//

bool
vscp_isGUIDEmpty(const unsigned char *pGUID)
{
  helperLogEntry(__func__);
  // Check pointers
  if (nullptr == pGUID) {
    helperLogFailure(__func__);
    return false;
  }

  return !(pGUID[0] + pGUID[1] + pGUID[2] + pGUID[3] + pGUID[4] + pGUID[5] + pGUID[6] + pGUID[7] + pGUID[8] + pGUID[9] +
           pGUID[10] + pGUID[11] + pGUID[12] + pGUID[13] + pGUID[14] + pGUID[15]);
}

//////////////////////////////////////////////////////////////////////////////
// isSameGUID
//

bool
vscp_isSameGUID(const unsigned char *pGUID1, const unsigned char *pGUID2)
{
  helperLogEntry(__func__);
  // First check pointers
  if (nullptr == pGUID1) {
    helperLogFailure(__func__);
    return false;
  }

  if (nullptr == pGUID2) {
    helperLogFailure(__func__);
    return false;
  }

  if (0 != memcmp(pGUID1, pGUID2, 16)) {
    return false;
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// reverseGUID
//

bool
vscp_reverseGUID(unsigned char *pGUID)
{
  helperLogEntry(__func__);
  uint8_t copyGUID[16];

  // First check pointers
  if (nullptr == pGUID) {
    return helperLogBoolResult(__func__, false);
  }

  for (int i = 0; i < 16; i++) {
    copyGUID[i] = pGUID[15 - i];
  }

  memcpy(pGUID, copyGUID, 16);

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_convertEventToEventEx

bool
vscp_convertEventToEventEx(vscpEventEx *pex, const vscpEvent *pev)
{
  helperLogEntry(__func__);
  // Check pointers
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  if (pev->sizeData > VSCP_LEVEL2_MAXDATA || (pev->sizeData && nullptr == pev->pdata)) {
    return helperLogBoolResult(__func__, false);
  }

  // Convert
  pex->head = pev->head;
  pex->crc  = pev->crc;
  pex->obid = pev->obid;
  if ((pex->head & VSCP_HEADER16_FRAME_VERSION_MASK) == VSCP_HEADER16_FRAME_VERSION_UNIX_NS) {
    pex->timestamp_ns = pev->timestamp_ns;
    pex->year         = 0xffff;
    pex->month        = 0xff;
  }
  else {
    pex->year      = pev->year;
    pex->month     = pev->month;
    pex->day       = pev->day;
    pex->hour      = pev->hour;
    pex->minute    = pev->minute;
    pex->second    = pev->second;
    pex->timestamp = pev->timestamp;
  }

  pex->obid       = pev->obid;
  pex->vscp_class = pev->vscp_class;
  pex->vscp_type  = pev->vscp_type;
  pex->sizeData   = pev->sizeData;

  memcpy(pex->GUID, pev->GUID, 16);
  if (pev->sizeData) {
    memcpy(pex->data, pev->pdata, pev->sizeData);
  }

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_convertEventExToEvent
//

bool
vscp_convertEventExToEvent(vscpEvent *pev, const vscpEventEx *pex)
{
  helperLogEntry(__func__);
  // Check pointers
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  if (pex->sizeData > VSCP_LEVEL2_MAXDATA) {
    return helperLogBoolResult(__func__, false);
  }

  if (pex->sizeData) {
    // Allocate memory for data
    if (nullptr == (pev->pdata = new uint8_t[pex->sizeData])) {
      return helperLogBoolResult(__func__, false);
    }
    memcpy(pev->pdata, pex->data, pex->sizeData);
  }
  else {
    // No data
    pev->pdata = nullptr;
  }

  // Convert
  pev->head = pex->head;
  pev->crc  = pex->crc;
  pev->obid = pex->obid;

  if ((pex->head & VSCP_HEADER16_FRAME_VERSION_MASK) == VSCP_HEADER16_FRAME_VERSION_UNIX_NS) {
    pev->year         = 0xffff;
    pev->month        = 0xff;
    pev->timestamp_ns = pex->timestamp_ns;
  }
  else {
    pev->year      = pex->year;
    pev->month     = pex->month;
    pev->day       = pex->day;
    pev->hour      = pex->hour;
    pev->minute    = pex->minute;
    pev->second    = pex->second;
    pev->timestamp = pex->timestamp;
  }

  pev->obid       = pex->obid;
  pev->vscp_class = pex->vscp_class;
  pev->vscp_type  = pex->vscp_type;
  pev->sizeData   = pex->sizeData;
  memcpy(pev->GUID, pex->GUID, 16);

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// copyEvent

bool
vscp_copyEvent(vscpEvent *pevTo, const vscpEvent *pevFrom)
{
  helperLogEntry(__func__);
  // Check pointers
  if (nullptr == pevTo) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == pevFrom) {
    return helperLogBoolResult(__func__, false);
  }

  if (pevFrom->sizeData > VSCP_LEVEL2_MAXDATA) {
    return helperLogBoolResult(__func__, false);
  }

  if (pevFrom->sizeData && (nullptr == pevFrom->pdata)) {
    return helperLogBoolResult(__func__, false);
  }

  // Copy in data from old to new and take care of new frame format
  if ((pevFrom->head & VSCP_HEADER16_FRAME_VERSION_MASK) == VSCP_HEADER16_FRAME_VERSION_UNIX_NS) {
    pevTo->year         = 0xffff;
    pevTo->month        = 0xff;
    pevTo->timestamp_ns = pevFrom->timestamp_ns;
  }
  else {
    pevTo->year      = pevFrom->year;
    pevTo->month     = pevFrom->month;
    pevTo->day       = pevFrom->day;
    pevTo->hour      = pevFrom->hour;
    pevTo->minute    = pevFrom->minute;
    pevTo->second    = pevFrom->second;
    pevTo->timestamp = pevFrom->timestamp;
  }

  pevTo->head       = pevFrom->head;
  pevTo->crc        = pevFrom->crc;
  pevTo->obid       = pevFrom->obid;
  pevTo->vscp_class = pevFrom->vscp_class;
  pevTo->vscp_type  = pevFrom->vscp_type;
  pevTo->sizeData   = pevFrom->sizeData;

  memcpy(pevTo->GUID, pevFrom->GUID, 16);

  if (pevFrom->sizeData) {

    pevTo->pdata = new unsigned char[pevFrom->sizeData];
    if (nullptr == pevTo->pdata) {
      return helperLogBoolResult(__func__, false);
    }

    memcpy(pevTo->pdata, pevFrom->pdata, pevFrom->sizeData);
  }
  else {
    pevTo->pdata = nullptr;
  }

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// copyEventEx

bool
vscp_copyEventEx(vscpEventEx *pexTo, const vscpEventEx *pexFrom)
{
  helperLogEntry(__func__);
  // Check pointers
  if (nullptr == pexTo) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == pexFrom) {
    return helperLogBoolResult(__func__, false);
  }

  if (pexFrom->sizeData > VSCP_LEVEL2_MAXDATA) {
    return helperLogBoolResult(__func__, false);
  }

  // Convert
  pexTo->head = pexFrom->head;
  pexTo->crc  = pexFrom->crc;
  pexTo->obid = pexFrom->obid;

  if ((pexFrom->head & VSCP_HEADER16_FRAME_VERSION_MASK) == VSCP_HEADER16_FRAME_VERSION_UNIX_NS) {
    pexTo->year         = 0xffff;
    pexTo->month        = 0xff;
    pexTo->timestamp_ns = pexFrom->timestamp_ns;
  }
  else {
    pexTo->year      = pexFrom->year;
    pexTo->month     = pexFrom->month;
    pexTo->day       = pexFrom->day;
    pexTo->hour      = pexFrom->hour;
    pexTo->minute    = pexFrom->minute;
    pexTo->second    = pexFrom->second;
    pexTo->timestamp = pexFrom->timestamp;
  }

  pexTo->obid       = pexFrom->obid;
  pexTo->vscp_class = pexFrom->vscp_class;
  pexTo->vscp_type  = pexFrom->vscp_type;
  pexTo->sizeData   = pexFrom->sizeData;

  memcpy(pexTo->GUID, pexFrom->GUID, 16);
  memcpy(pexTo->data, pexFrom->data, pexFrom->sizeData);

  if (pexFrom->sizeData) {
    memcpy(pexTo->data, pexFrom->data, pexFrom->sizeData);
  }

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_newEvent
//

bool
vscp_newEvent(vscpEvent **ppev, uint16_t version)
{
  helperLogEntry(__func__);
  *ppev = new vscpEvent;
  if (nullptr == *ppev) {
    return helperLogBoolResult(__func__, false);
  }

  // No data allocated yet
  (*ppev)->head     = version;
  (*ppev)->sizeData = 0;
  (*ppev)->pdata    = nullptr;

  // Default is to use unix 64-bit nanosecond timestamp,
  // set year to 0xffff and to flag it
  if ((version & VSCP_HEADER16_FRAME_VERSION_MASK) == VSCP_HEADER16_FRAME_VERSION_UNIX_NS) {
    (*ppev)->year  = 0xffff;
    (*ppev)->month = 0xff;
  }

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_newEventEx
//

bool
vscp_newEventEx(vscpEventEx **ppex, uint16_t version)
{
  helperLogEntry(__func__);
  *ppex = new vscpEventEx;
  if (nullptr == *ppex) {
    return helperLogBoolResult(__func__, false);
  }

  // No data allocated yet
  (*ppex)->head     = version;
  (*ppex)->sizeData = 0;

  // Default is to use unix 64-bit nanosecond timestamp,
  // set year to 0xffff and to flag it
  if ((version & VSCP_HEADER16_FRAME_VERSION_MASK) == VSCP_HEADER16_FRAME_VERSION_UNIX_NS) {
    (*ppex)->year  = 0xffff;
    (*ppex)->month = 0xff;
  }

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_deleteEvent
//

void
vscp_deleteEvent(vscpEvent *pev)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pev) {
    return;
  }

  if (nullptr != pev->pdata) {
    delete[] pev->pdata;
    pev->pdata = nullptr;
  }
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_deleteEventEx
//

void
vscp_deleteEventEx(vscpEventEx **ppex)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == *ppex) {
    return;
  }

  // Delete the event and mark it as unused.
  delete *ppex;
  *ppex = nullptr;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_deleteEvent_v2
//

void
vscp_deleteEvent_v2(vscpEvent **ppEvent)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == *ppEvent) {
    return;
  }

  vscp_deleteEvent(*ppEvent);

  // Delete the event and mark it as unused.
  delete *ppEvent;
  *ppEvent = nullptr;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_deleteEventEx
//

void
vscp_deleteEventEx(vscpEventEx *pex)
{
  helperLogEntry(__func__);
  delete pex;
}

////////////////////////////////////////////////////////////////////////////////////
// setFrameVersion
//

bool
setFrameVersion(vscpEvent *pev, uint16_t version)
{
  helperLogEntry(__func__);
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  // Clear existing frame version bits
  pev->head &= ~VSCP_HEADER16_FRAME_VERSION_MASK;

  // Set new frame version
  pev->head |= (version & VSCP_HEADER16_FRAME_VERSION_MASK);

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// setFrameVersion
//

bool
setFrameVersion(vscpEventEx *pex, uint16_t version)
{
  helperLogEntry(__func__);
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  // Clear existing frame version bits
  pex->head &= ~VSCP_HEADER16_FRAME_VERSION_MASK;

  // Set new frame version
  pex->head |= (version & VSCP_HEADER16_FRAME_VERSION_MASK);

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_getDateStringFromEvent
//

bool
vscp_getDateStringFromEvent(std::string &dt, const vscpEvent *pev)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  // Return empty string if all date/time values is zero
  dt.clear();

  // Check frame version
  uint16_t frameVersion = pev->head & VSCP_HEADER16_FRAME_VERSION_MASK;

  if (VSCP_HEADER16_FRAME_VERSION_UNIX_NS == frameVersion) {
    // UNIX_NS frame: convert nanoseconds since epoch to ISO 8601 string
    if (pev->timestamp_ns > 0) {
      time_t secs        = static_cast<time_t>(pev->timestamp_ns / 1000000000ULL);
      uint32_t nanos     = static_cast<uint32_t>(pev->timestamp_ns % 1000000000ULL);
      struct tm *tm_info = gmtime(&secs);
      if (tm_info != nullptr) {
        dt = vscp_str_format("%04d-%02d-%02dT%02d:%02d:%02d.%09uZ",
                             tm_info->tm_year + 1900,
                             tm_info->tm_mon + 1,
                             tm_info->tm_mday,
                             tm_info->tm_hour,
                             tm_info->tm_min,
                             tm_info->tm_sec,
                             nanos);
      }
    }
  }
  else {
    // ORIGINAL frame: use year/month/day/hour/minute/second fields
    if (pev->year || pev->month || pev->day || pev->hour || pev->minute || pev->second) {
      dt = vscp_str_format("%04d-%02d-%02dT%02d:%02d:%02dZ",
                           (int) pev->year,
                           (int) pev->month,
                           (int) pev->day,
                           (int) pev->hour,
                           (int) pev->minute,
                           (int) pev->second);
    }
  }

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_getDateStringFromEventEx
//

bool
vscp_getDateStringFromEventEx(std::string &dt, const vscpEventEx *pex)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  dt.clear();

  // Check frame version
  uint16_t frameVersion = pex->head & VSCP_HEADER16_FRAME_VERSION_MASK;

  if (VSCP_HEADER16_FRAME_VERSION_UNIX_NS == frameVersion) {
    // UNIX_NS frame: convert nanoseconds since epoch to ISO 8601 string
    if (pex->timestamp_ns > 0) {
      time_t secs        = static_cast<time_t>(pex->timestamp_ns / 1000000000ULL);
      uint32_t nanos     = static_cast<uint32_t>(pex->timestamp_ns % 1000000000ULL);
      struct tm *tm_info = gmtime(&secs);
      if (tm_info != nullptr) {
        dt = vscp_str_format("%04d-%02d-%02dT%02d:%02d:%02d.%09uZ",
                             tm_info->tm_year + 1900,
                             tm_info->tm_mon + 1,
                             tm_info->tm_mday,
                             tm_info->tm_hour,
                             tm_info->tm_min,
                             tm_info->tm_sec,
                             nanos);
      }
    }
  }
  else {
    // ORIGINAL frame: use year/month/day/hour/minute/second fields
    if (pex->year || pex->month || pex->day || pex->hour || pex->minute || pex->second) {
      dt = vscp_str_format("%04d-%02d-%02dT%02d:%02d:%02dZ",
                           (int) pex->year,
                           (int) pex->month,
                           (int) pex->day,
                           (int) pex->hour,
                           (int) pex->minute,
                           (int) pex->second);
    }
  }

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_convertEventToJSON
//
// Always outputs frame with timestamp_ns as hex string.
// For original frame format, converts date/time fields to nanoseconds first.
//

bool
vscp_convertEventToJSON(std::string &strJSON, const vscpEvent *pev)
{
  helperLogEntry(__func__);
  std::string strguid;
  std::string strdata;

  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  vscp_writeGuidArrayToString(strguid, pev->GUID); // GUID to string
  vscp_writeDataWithSizeToString(strdata, pev->pdata, pev->sizeData, false, false, true);

  std::string dt;
  vscp_getDateStringFromEvent(dt, pev);

  // Determine the nanosecond timestamp to use
  uint64_t timestamp_ns;
  uint16_t frameVersion = pev->head & VSCP_HEADER16_FRAME_VERSION_MASK;

  if (VSCP_HEADER16_FRAME_VERSION_UNIX_NS == frameVersion) {
    // Already has nanosecond timestamp
    timestamp_ns = pev->timestamp_ns;
  }
  else {
    // Original frame format - convert date/time fields to nanoseconds
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = pev->year - 1900;
    tm.tm_mon  = pev->month - 1;
    tm.tm_mday = pev->day;
    tm.tm_hour = pev->hour;
    tm.tm_min  = pev->minute;
    tm.tm_sec  = pev->second;
    time_t t   = timegm(&tm);
    // Convert to nanoseconds and add microsecond timestamp as microseconds
    timestamp_ns = (uint64_t) t * 1000000000ULL + (uint64_t) pev->timestamp * 1000ULL;
  }

  // Set head with UNIX_NS frame version
  uint16_t head = (pev->head & ~VSCP_HEADER16_FRAME_VERSION_MASK) | VSCP_HEADER16_FRAME_VERSION_UNIX_NS;

  // Always output with timestamp_ns as hex string
  strJSON = vscp_str_format("{\n"
                            "\"head\": %d,\n"
                            "\"obid\": %lu,\n"
                            "\"datetime\": \"%s\",\n"
                            "\"timestamp_ns\": \"0x%016llx\",\n"
                            "\"class\": %d,\n"
                            "\"type\": %d,\n"
                            "\"guid\": \"%s\",\n"
                            "\"data\": [%s],\n"
                            "\"note\": \"%s\"\n"
                            "}",
                            (unsigned short int) head,
                            (unsigned long) pev->obid,
                            (const char *) dt.c_str(),
                            (unsigned long long) timestamp_ns,
                            (unsigned short int) pev->vscp_class,
                            (unsigned short int) pev->vscp_type,
                            (const char *) strguid.c_str(),
                            (const char *) strdata.c_str(),
                            "");

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// parseTimestampNs
//
// Nanosecond timestamps use the full unsigned 64-bit range and are written
// as hex strings, which vscp_readStringValue (signed) can not hold.
//

static uint64_t
parseTimestampNs(const std::string &str)
{
  try {
    return std::stoull(str, nullptr, 0); // 0x prefix -> hex, else decimal
  }
  catch (...) {
    return 0;
  }
}

///////////////////////////////////////////////////////////////////////////////
// vscp_convertJSONToEvent
//
// {
//    "head": 2,
//    "obid": 123,
//    "datetime": "2017-01-13T10:16:02Z", (not used anymore)
//    "timestamp_ns":50817, (64-bit)
//    "class": 10,
//    "type": 8,
//    "guid": "00:00:00:00:00:00:00:00:00:00:00:00:00:01:00:02",
//    "data": [1,2,3,4,5,6,7],
//    "note": "This is some text"
// }
//
// All fields must exist except note which is ignored.
// Always produces frame type 1 (UNIX_NS) with nanosecond timestamp.
//

////////////////////////////////////////////////////////////////
// vscp_convertJSONToEvent
//
bool
vscp_convertJSONToEvent(vscpEvent *pev, std::string &strJSON)
{
  helperLogEntry(__func__);
  std::string strguid;

  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  // Initialize event
  memset(pev, 0, sizeof(vscpEvent));

  try {
    auto j = json::parse(strJSON);

    auto get_numeric_key = [&j](const char *primary, const char *legacy) -> const char * {
      if (j.contains(primary)) {
        return primary;
      }
      if (j.contains(legacy)) {
        return legacy;
      }
      return nullptr;
    };

    auto get_string_key = [&j](const char *primary, const char *legacy) -> const char * {
      if (j.contains(primary)) {
        return primary;
      }
      if (j.contains(legacy)) {
        return legacy;
      }
      return nullptr;
    };

    auto get_array_key = [&j](const char *primary, const char *legacy) -> const char * {
      if (j.contains(primary)) {
        return primary;
      }
      if (j.contains(legacy)) {
        return legacy;
      }
      return nullptr;
    };

    // head - read from JSON but we'll set frame version to UNIX_NS
    pev->head = 0;
    const char *head_key = get_numeric_key("head", "vscpHead");
    if ((nullptr != head_key) && j[head_key].is_number_unsigned()) {
      pev->head = j.at(head_key).get<uint16_t>();
    }
    // Always set frame version to UNIX_NS
    pev->head = (pev->head & ~VSCP_HEADER16_FRAME_VERSION_MASK) | VSCP_HEADER16_FRAME_VERSION_UNIX_NS;

    // obid
    pev->obid = 0;
    const char *obid_key = get_numeric_key("obid", "vscpObId");
    if ((nullptr != obid_key) && j[obid_key].is_number_unsigned()) {
      pev->obid = j.at(obid_key).get<uint32_t>();
    }

    // Always use nanosecond timestamp (frame type 1)
    pev->timestamp_ns = 0;

    // First check for timestamp_ns (preferred)
    if (j.contains("timestamp_ns")) {
      if (j["timestamp_ns"].is_string()) {
        // Parse hex string (preferred format)
        std::string tsStr    = j.at("timestamp_ns").get<std::string>();
        pev->timestamp_ns = parseTimestampNs(tsStr);
      }
      else if (j["timestamp_ns"].is_number_unsigned()) {
        pev->timestamp_ns = j.at("timestamp_ns").get<uint64_t>();
      }
    }
    // If no timestamp_ns, check for datetime + timestamp (old format) and convert
    else {
      const char *datetime_key  = get_string_key("datetime", "vscpDateTime");
      const char *timestamp_key = get_numeric_key("timestamp", "vscpTimeStamp");

      if ((nullptr != datetime_key) && j[datetime_key].is_string()) {
        std::string dtStr = j.at(datetime_key).get<std::string>();
        struct tm tm;
        memset(&tm, 0, sizeof(tm));
        if (vscp_parseISOCombined(&tm, dtStr)) {
          time_t t             = timegm(&tm);
          if (t < 0) {
            // timegm failed or the date is before 1970: no unsigned timestamp
            return helperLogBoolResult(__func__, false);
          }
          pev->timestamp_ns = (uint64_t) t * 1000000000ULL;
          // Add microsecond timestamp if present
          if ((nullptr != timestamp_key) && j[timestamp_key].is_number_unsigned()) {
            uint32_t usTimestamp = j.at(timestamp_key).get<uint32_t>();
            pev->timestamp_ns += (uint64_t) usTimestamp * 1000ULL;
          }
        }
      }
      // Fallback: use timestamp field as nanoseconds if it looks like one
      else if ((nullptr != timestamp_key) && j[timestamp_key].is_number_unsigned()) {
        uint64_t ts = j.at(timestamp_key).get<uint64_t>();
        // If > 10^12, assume it's nanoseconds; otherwise assume microseconds
        if (ts > 1000000000000ULL) {
          pev->timestamp_ns = ts;
        }
        else {
          pev->timestamp_ns = ts * 1000ULL;
        }
      }
    }

    // If timestamp_ns is still zero, set current time in nanoseconds
    if (!pev->timestamp_ns) {
      struct timespec ts;
      clock_gettime(CLOCK_REALTIME, &ts);
      pev->timestamp_ns = (uint64_t) ts.tv_sec * 1000000000ULL + ts.tv_nsec;
    }

    // Mark as UNIX_NS frame
    pev->year  = 0xffff;
    pev->month = 0xff;

    // VSCP class
    pev->vscp_class = 0;
    const char *class_key = get_numeric_key("class", "vscpClass");
    if ((nullptr != class_key) && j[class_key].is_number_unsigned()) {
      pev->vscp_class = j.at(class_key).get<uint16_t>();
    }

    // VSCP type
    pev->vscp_type = 0;
    const char *type_key = get_numeric_key("type", "vscpType");
    if ((nullptr != type_key) && j[type_key].is_number_unsigned()) {
      pev->vscp_type = j.at(type_key).get<uint16_t>();
    }

    // GUID
    memset(pev->GUID, 0, 16);
    const char *guid_key = get_string_key("guid", "vscpGuid");
    if ((nullptr != guid_key) && j[guid_key].is_string()) {
      std::string guidStr = j.at(guid_key).get<std::string>();
      cguid guid;
      guid.getFromString(guidStr);
      guid.writeGUID(pev->GUID);
    }

    pev->sizeData = 0;
    pev->pdata    = nullptr;
    const char *data_key = get_array_key("data", "vscpData");
    if ((nullptr != data_key) && j[data_key].is_array()) {
      std::vector<std::uint8_t> data_array;
      if (!jsonArrayToBytes(j.at(data_key), data_array)) {
        return helperLogBoolResult(__func__, false);
      }
      // Check size
      if (data_array.size() > VSCP_MAX_DATA) {
        return helperLogBoolResult(__func__, false);
      }

      pev->sizeData = (uint16_t) data_array.size();
      if (0 == pev->sizeData) {
        pev->pdata = nullptr;
      }
      else {
        pev->pdata = new uint8_t[data_array.size()];
        if (nullptr == pev->pdata) {
          return helperLogBoolResult(__func__, false);
        }
        memcpy(pev->pdata, data_array.data(), data_array.size());
      }
    }
  }
  catch (const json::parse_error &) {
    // Not valid JSON - must not be reported as a (zeroed) event
    return helperLogBoolResult(__func__, false);
  }
  catch (...) {
    return helperLogBoolResult(__func__, false);
  }

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_convertEventExToJSON
//
// Always outputs frame with timestamp_ns as hex string.
// For original frame format, converts date/time fields to nanoseconds first.
//

bool
vscp_convertEventExToJSON(std::string &strJSON, const vscpEventEx *pex)
{
  helperLogEntry(__func__);
  std::string strguid;
  std::string strdata;

  // Check pointer
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  vscp_writeGuidArrayToString(strguid, pex->GUID); // GUID to string
  vscp_writeDataWithSizeToString(strdata, pex->data, pex->sizeData, false, false, true);

  std::string dt;
  vscp_getDateStringFromEventEx(dt, pex);

  // Determine the nanosecond timestamp to use
  uint64_t timestamp_ns;
  uint16_t frameVersion = pex->head & VSCP_HEADER16_FRAME_VERSION_MASK;

  if (VSCP_HEADER16_FRAME_VERSION_UNIX_NS == frameVersion) {
    // Already has nanosecond timestamp
    timestamp_ns = pex->timestamp_ns;
  }
  else {
    // Original frame format - convert date/time fields to nanoseconds
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = pex->year - 1900;
    tm.tm_mon  = pex->month - 1;
    tm.tm_mday = pex->day;
    tm.tm_hour = pex->hour;
    tm.tm_min  = pex->minute;
    tm.tm_sec  = pex->second;
    time_t t   = timegm(&tm);
    // Convert to nanoseconds and add microsecond timestamp as microseconds
    timestamp_ns = (uint64_t) t * 1000000000ULL + (uint64_t) pex->timestamp * 1000ULL;
  }

  // Set head with UNIX_NS frame version
  uint16_t head = (pex->head & ~VSCP_HEADER16_FRAME_VERSION_MASK) | VSCP_HEADER16_FRAME_VERSION_UNIX_NS;

  // Always output with timestamp_ns as hex string
  strJSON = vscp_str_format("{\n"
                            "\"head\": %d,\n"
                            "\"obid\": %lu,\n"
                            "\"datetime\": \"%s\",\n"
                            "\"timestamp_ns\": \"0x%016llx\",\n"
                            "\"class\": %d,\n"
                            "\"type\": %d,\n"
                            "\"guid\": \"%s\",\n"
                            "\"data\": [%s],\n"
                            "\"note\": \"%s\"\n"
                            "}",
                            (unsigned short int) head,
                            (unsigned long) pex->obid,
                            (const char *) dt.c_str(),
                            (unsigned long long) timestamp_ns,
                            (unsigned short int) pex->vscp_class,
                            (unsigned short int) pex->vscp_type,
                            (const char *) strguid.c_str(),
                            (const char *) strdata.c_str(),
                            "");

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_convertJSONToEventEx
//
// {
//    "head": 2,
//    "obid"; 123,
//    "datetime": "2017-01-13T10:16:02Z", (not used anymore)
//    "timestamp_ns":50817, (64-bit)
//    "class": 10,
//    "type": 8,
//    "guid": "00:00:00:00:00:00:00:00:00:00:00:00:00:01:00:02",
//    "data": [1,2,3,4,5,6,7]
// }

////////////////////////////////////////////////////////////////
// vscp_convertJSONToEventEx
//
bool
vscp_convertJSONToEventEx(vscpEventEx *pex, std::string &strJSON)
{
  helperLogEntry(__func__);
  std::string strguid;

  // Check pointer
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  // Initialize event
  memset(pex, 0, sizeof(vscpEventEx));

  try {

    auto j = json::parse(strJSON);

    auto get_numeric_key = [&j](const char *primary, const char *legacy) -> const char * {
      if (j.contains(primary)) {
        return primary;
      }
      if (j.contains(legacy)) {
        return legacy;
      }
      return nullptr;
    };

    auto get_string_key = [&j](const char *primary, const char *legacy) -> const char * {
      if (j.contains(primary)) {
        return primary;
      }
      if (j.contains(legacy)) {
        return legacy;
      }
      return nullptr;
    };

    auto get_array_key = [&j](const char *primary, const char *legacy) -> const char * {
      if (j.contains(primary)) {
        return primary;
      }
      if (j.contains(legacy)) {
        return legacy;
      }
      return nullptr;
    };

    // Head - read from JSON but we'll set frame version to UNIX_NS
    pex->head = 0;
    const char *head_key = get_numeric_key("head", "vscpHead");
    if ((nullptr != head_key) && j[head_key].is_number_unsigned()) {
      pex->head = j.at(head_key).get<uint16_t>();
    }
    // Always set frame version to UNIX_NS
    pex->head = (pex->head & ~VSCP_HEADER16_FRAME_VERSION_MASK) | VSCP_HEADER16_FRAME_VERSION_UNIX_NS;

    // obid
    pex->obid = 0;
    const char *obid_key = get_numeric_key("obid", "vscpObId");
    if ((nullptr != obid_key) && j[obid_key].is_number_unsigned()) {
      pex->obid = j.at(obid_key).get<uint32_t>();
    }

    // Always use nanosecond timestamp (frame type 1)
    pex->timestamp_ns = 0;

    // First check for timestamp_ns (preferred)
    if (j.contains("timestamp_ns")) {
      if (j["timestamp_ns"].is_string()) {
        // Parse hex string (preferred format)
        std::string tsStr      = j.at("timestamp_ns").get<std::string>();
        pex->timestamp_ns = parseTimestampNs(tsStr);
      }
      else if (j["timestamp_ns"].is_number_unsigned()) {
        pex->timestamp_ns = j.at("timestamp_ns").get<uint64_t>();
      }
    }
    // If no timestamp_ns, check for datetime + timestamp (old format) and convert
    else {
      const char *datetime_key  = get_string_key("datetime", "vscpDateTime");
      const char *timestamp_key = get_numeric_key("timestamp", "vscpTimeStamp");

      if ((nullptr != datetime_key) && j[datetime_key].is_string()) {
        std::string dtStr = j.at(datetime_key).get<std::string>();
        struct tm tm;
        memset(&tm, 0, sizeof(tm));
        if (vscp_parseISOCombined(&tm, dtStr)) {
          time_t t               = timegm(&tm);
          if (t < 0) {
            // timegm failed or the date is before 1970: no unsigned timestamp
            return helperLogBoolResult(__func__, false);
          }
          pex->timestamp_ns = (uint64_t) t * 1000000000ULL;
          // Add microsecond timestamp if present
          if ((nullptr != timestamp_key) && j[timestamp_key].is_number_unsigned()) {
            uint32_t usTimestamp = j.at(timestamp_key).get<uint32_t>();
            pex->timestamp_ns += (uint64_t) usTimestamp * 1000ULL;
          }
        }
      }
      // Fallback: use timestamp field as nanoseconds if it looks like one
      else if ((nullptr != timestamp_key) && j[timestamp_key].is_number_unsigned()) {
        uint64_t ts = j.at(timestamp_key).get<uint64_t>();
        // If > 10^12, assume it's nanoseconds; otherwise assume microseconds
        if (ts > 1000000000000ULL) {
          pex->timestamp_ns = ts;
        }
        else {
          pex->timestamp_ns = ts * 1000ULL;
        }
      }
    }

    // If timestamp_ns is still zero, set current time in nanoseconds
    if (!pex->timestamp_ns) {
      struct timespec ts;
      clock_gettime(CLOCK_REALTIME, &ts);
      pex->timestamp_ns = (uint64_t) ts.tv_sec * 1000000000ULL + ts.tv_nsec;
    }

    // Mark as UNIX_NS frame
    pex->year  = 0xffff;
    pex->month = 0xff;

    // VSCP class
    pex->vscp_class = 0;
    const char *class_key = get_numeric_key("class", "vscpClass");
    if ((nullptr != class_key) && j[class_key].is_number_unsigned()) {
      pex->vscp_class = j.at(class_key).get<uint16_t>();
    }

    // VSCP type
    pex->vscp_type = 0;
    const char *type_key = get_numeric_key("type", "vscpType");
    if ((nullptr != type_key) && j[type_key].is_number_unsigned()) {
      pex->vscp_type = j.at(type_key).get<uint16_t>();
    }

    // GUID
    memset(pex->GUID, 0, 16);
    const char *guid_key = get_string_key("guid", "vscpGuid");
    if ((nullptr != guid_key) && j[guid_key].is_string()) {
      std::string guidStr = j.at(guid_key).get<std::string>();
      cguid guid;
      guid.getFromString(guidStr);
      guid.writeGUID(pex->GUID);
    }

    pex->sizeData = 0;
    const char *data_key = get_array_key("data", "vscpData");
    if ((nullptr != data_key) && j[data_key].is_array()) {
      std::vector<std::uint8_t> data_array;
      if (!jsonArrayToBytes(j.at(data_key), data_array)) {
        return helperLogBoolResult(__func__, false);
      }

      // Check size
      if (data_array.size() > VSCP_MAX_DATA) {
        return helperLogBoolResult(__func__, false);
      }

      pex->sizeData = (uint16_t) data_array.size();
      if (0 == pex->sizeData) {
        memset(pex->data, 0, sizeof(pex->data));
      }
      else {
        memcpy(pex->data, data_array.data(), data_array.size());
      }
    }
  }
  catch (const json::parse_error &) {
    return helperLogBoolResult(__func__, false);
  }
  catch (...) {
    return helperLogBoolResult(__func__, false);
  }

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_convertEventToXML
//
// Always outputs frame version 1 (UNIX_NS) with nanosecond timestamp.
// For original frame format, converts date/time fields to nanoseconds first.
//

bool
vscp_convertEventToXML(std::string &strXML, vscpEvent *pev)
{
  helperLogEntry(__func__);
  std::string strguid;
  std::string strdata;

  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  vscp_writeGuidArrayToString(strguid, pev->GUID); // GUID to string
  vscp_writeDataWithSizeToString(strdata, pev->pdata, pev->sizeData, false,
                                 false); // Event data to string

  std::string dt;
  vscp_getDateStringFromEvent(dt, pev);

  // Determine the nanosecond timestamp to use
  uint64_t timestamp_ns;
  uint16_t frameVersion = pev->head & VSCP_HEADER16_FRAME_VERSION_MASK;

  if (VSCP_HEADER16_FRAME_VERSION_UNIX_NS == frameVersion) {
    // Already has nanosecond timestamp
    timestamp_ns = pev->timestamp_ns;
  }
  else {
    // Original frame format - convert date/time fields to nanoseconds
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = pev->year - 1900;
    tm.tm_mon  = pev->month - 1;
    tm.tm_mday = pev->day;
    tm.tm_hour = pev->hour;
    tm.tm_min  = pev->minute;
    tm.tm_sec  = pev->second;
    time_t t   = timegm(&tm);
    // Convert to nanoseconds and add microsecond timestamp as microseconds
    timestamp_ns = (uint64_t) t * 1000000000ULL + (uint64_t) pev->timestamp * 1000ULL;
  }

  // Set head with UNIX_NS frame version
  uint16_t head = (pev->head & ~VSCP_HEADER16_FRAME_VERSION_MASK) | VSCP_HEADER16_FRAME_VERSION_UNIX_NS;

  // Always output with nanosecond timestamp
  strXML = vscp_str_format("<event "
                           "head=\"%d\" "
                           "obid=\"%lu\" "
                           "datetime=\"%s\" "
                           "timestamp=\"%llu\" "
                           "class=\"%d\" "
                           "type=\"%d\" "
                           "guid=\"%s\" "
                           "data=\"%s\" "
                           "/>",
                           (unsigned short int) head,
                           (unsigned long) pev->obid,
                           (const char *) dt.c_str(),
                           (unsigned long long) timestamp_ns,
                           (unsigned short int) pev->vscp_class,
                           (unsigned short int) pev->vscp_type,
                           (const char *) strguid.c_str(),
                           (const char *) strdata.c_str());

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_convertXMLToEvent
//
// <event
//     head = "2"
//     obid = "123"
//     datetime = "2017-01-13T10:16:02", (not used anymore)
//     timestamp = "50817" (64-bit)
//     class = "10"
//     type = "8"
//     guid = "00:00:00:00:00:00:00:00:00:00:00:00:00:01:00:02"
//     data = 1,2,3,4,5,6,7"
// />

// ----------------------------------------------------------------------------

// Element depth while parsing. Per thread so parsers in different threads
// do not disturb each other. Reset at the start of every parse.
static thread_local int depth_event_parser = 0;

// Always produces frame type 1 (UNIX_NS) with nanosecond timestamp.
// For original frame input, converts datetime + timestamp to nanoseconds.
////////////////////////////////////////////////////////////////
// startEventXMLParser
//
static void
startEventXMLParser(void *data, const char *name, const char **attr)
{
  helperLogEntry(__func__);
  vscpEvent *pev = (vscpEvent *) data;
  if (nullptr == pev) {
    return;
  }

  if ((0 == strcmp(name, "event")) && (0 == depth_event_parser)) {

    // Init event with defaults. Free data from an earlier <event> element
    // in the same document (the caller's event is cleared before parsing).
    vscp_deleteEvent(pev);
    memset(pev, 0, sizeof(vscpEvent));
    vscp_setEventToNow(pev);
    pev->timestamp = vscp_makeTimeStamp();

    // Store values for later processing
    std::string timestampStr;
    bool hasTimestamp = false;
    struct tm parsedTm;
    bool hasDatetime = false;
    memset(&parsedTm, 0, sizeof(parsedTm));

    for (int i = 0; attr[i]; i += 2) {

      std::string attribute = attr[i + 1];
      if (0 == strcmp(attr[i], "head")) {
        pev->head = vscp_readStringValue(attribute);
      }
      else if (0 == strcmp(attr[i], "obid")) {
        pev->obid = vscp_readStringValue(attribute);
      }
      else if (0 == strcmp(attr[i], "datetime")) {
        std::string dt = attribute;
        if (vscp_parseISOCombined(&parsedTm, dt)) {
          hasDatetime = true;
        }
      }
      else if (0 == strcmp(attr[i], "timestamp")) {
        timestampStr = attribute;
        hasTimestamp = true;
      }
      else if (0 == strcmp(attr[i], "class")) {
        pev->vscp_class = vscp_readStringValue(attribute);
      }
      else if (0 == strcmp(attr[i], "type")) {
        pev->vscp_type = vscp_readStringValue(attribute);
      }
      else if (0 == strcmp(attr[i], "guid")) {
        std::string strGUID = attribute;
        vscp_setEventGuidFromString(pev, strGUID);
      }
      else if (0 == strcmp(attr[i], "data")) {
        std::string str = attribute;
        vscp_setEventDataFromString(pev, str);
      }
    }

    // Always set frame version to UNIX_NS
    pev->head  = (pev->head & ~VSCP_HEADER16_FRAME_VERSION_MASK) | VSCP_HEADER16_FRAME_VERSION_UNIX_NS;
    pev->year  = 0xffff;
    pev->month = 0xff;

    // Process timestamp - always produce nanosecond timestamp
    uint16_t inputFrameVersion = pev->head & VSCP_HEADER16_FRAME_VERSION_MASK;

    if (hasTimestamp) {
      // Check if input was UNIX_NS frame (large timestamp value indicates nanoseconds)
      uint64_t tsValue = (uint64_t) vscp_readStringValue(timestampStr);
      // If timestamp is larger than plausible microseconds (> year 2100 in us), treat as nanoseconds
      if (tsValue > 4102444800000000ULL) {
        // Already nanoseconds
        pev->timestamp_ns = tsValue;
      }
      else if (hasDatetime) {
        // Original frame: convert datetime + microsecond timestamp to nanoseconds
        time_t t          = timegm(&parsedTm);
        pev->timestamp_ns = (uint64_t) t * 1000000000ULL + tsValue * 1000ULL;
      }
      else {
        // No datetime, treat timestamp as microseconds from epoch (unlikely but handle it)
        pev->timestamp_ns = tsValue * 1000ULL;
      }
    }
    else if (hasDatetime) {
      // No timestamp, just datetime
      time_t t          = timegm(&parsedTm);
      pev->timestamp_ns = (uint64_t) t * 1000000000ULL;
    }
    // else: keep default timestamp_ns from vscp_setEventToNow
  }

  depth_event_parser++;
}

////////////////////////////////////////////////////////////////
// endEventXMLParser
//
static void
endEventXMLParser(void * /*data*/, const char * /*name*/)
{
  helperLogEntry(__func__);
  depth_event_parser--;
}

////////////////////////////////////////////////////////////////
// vscp_convertXMLToEvent
//
bool
vscp_convertXMLToEvent(vscpEvent *pev, std::string &strXML)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  // Must have some XML data
  if (0 == strXML.length()) {
    return helperLogBoolResult(__func__, false);
  }

  if (strXML.length() > INT_MAX) {
    return helperLogBoolResult(__func__, false);
  }

  // Start from a cleared event (as the element handler did before)
  memset(pev, 0, sizeof(vscpEvent));
  vscp_setEventToNow(pev);
  pev->timestamp = vscp_makeTimeStamp();

  XML_Parser xmlParser = XML_ParserCreate("UTF-8");
  if (nullptr == xmlParser) {
    return helperLogBoolResult(__func__, false);
  }
  XML_SetUserData(xmlParser, pev);
  XML_SetElementHandler(xmlParser, startEventXMLParser, endEventXMLParser);

  // Parse the string directly. (Copying it into a fixed 64 KiB parser
  // buffer overflowed the heap for longer input.)
  depth_event_parser = 0;
  const bool parsed = (XML_STATUS_OK == XML_Parse(xmlParser, strXML.data(), (int) strXML.length(), 1));
  XML_ParserFree(xmlParser);
  depth_event_parser = 0;
  if (!parsed) {
    return helperLogBoolResult(__func__, false);
  }

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_convertEventExToXML
//
// Always outputs frame version 1 (UNIX_NS) with nanosecond timestamp.
// For original frame format, converts date/time fields to nanoseconds first.
//

bool
vscp_convertEventExToXML(std::string &strXML, vscpEventEx *pex)
{
  helperLogEntry(__func__);
  std::string strguid;
  std::string strdata;

  // Check pointer
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  vscp_writeGuidArrayToString(strguid, pex->GUID); // GUID to string
  vscp_writeDataWithSizeToString(strdata, pex->data, pex->sizeData, false,
                                 false); // Event data to string

  std::string dt;
  vscp_getDateStringFromEventEx(dt, pex);

  // Determine the nanosecond timestamp to use
  uint64_t timestamp_ns;
  uint16_t frameVersion = pex->head & VSCP_HEADER16_FRAME_VERSION_MASK;

  if (VSCP_HEADER16_FRAME_VERSION_UNIX_NS == frameVersion) {
    // Already has nanosecond timestamp
    timestamp_ns = pex->timestamp_ns;
  }
  else {
    // Original frame format - convert date/time fields to nanoseconds
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = pex->year - 1900;
    tm.tm_mon  = pex->month - 1;
    tm.tm_mday = pex->day;
    tm.tm_hour = pex->hour;
    tm.tm_min  = pex->minute;
    tm.tm_sec  = pex->second;
    time_t t   = timegm(&tm);
    // Convert to nanoseconds and add microsecond timestamp as microseconds
    timestamp_ns = (uint64_t) t * 1000000000ULL + (uint64_t) pex->timestamp * 1000ULL;
  }

  // Set head with UNIX_NS frame version
  uint16_t head = (pex->head & ~VSCP_HEADER16_FRAME_VERSION_MASK) | VSCP_HEADER16_FRAME_VERSION_UNIX_NS;

  // Always output with nanosecond timestamp
  strXML = vscp_str_format("<event "
                           "head=\"%d\" "
                           "obid=\"%lu\" "
                           "datetime=\"%s\" "
                           "timestamp=\"%llu\" "
                           "class=\"%d\" "
                           "type=\"%d\" "
                           "guid=\"%s\" "
                           "data=\"%s\" "
                           "/>",
                           (unsigned short int) head,
                           (unsigned long) pex->obid,
                           (const char *) dt.c_str(),
                           (unsigned long long) timestamp_ns,
                           (unsigned short int) pex->vscp_class,
                           (unsigned short int) pex->vscp_type,
                           (const char *) strguid.c_str(),
                           (const char *) strdata.c_str());

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_convertXMLToEventEx
//
// <event
//     head = "2"
//     obid = "123"
//     datetime = "2017-01-13T10:16:02"
//     timestamp = "50817"
//     class = "10"
//     type = "8"
//     guid = "00:00:00:00:00:00:00:00:00:00:00:00:00:01:00:02"
//     data = 1,2,3,4,5,6,7"
// />

// ----------------------------------------------------------------------------

// Element depth while parsing. Per thread so parsers in different threads
// do not disturb each other. Reset at the start of every parse.
static thread_local int depth_eventex_parser = 0;

// Always produces frame type 1 (UNIX_NS) with nanosecond timestamp.
// For original frame input, converts datetime + timestamp to nanoseconds.
////////////////////////////////////////////////////////////////
// startEventExXMLParser
//
static void
startEventExXMLParser(void *data, const char *name, const char **attr)
{
  helperLogEntry(__func__);
  vscpEventEx *pex = (vscpEventEx *) data;
  if (nullptr == pex) {
    return;
  }

  if ((0 == strcmp(name, "event")) && (0 == depth_eventex_parser)) {

    // Init event with defaults
    memset(pex, 0, sizeof(vscpEventEx));
    vscp_setEventExToNow(pex);
    pex->timestamp = vscp_makeTimeStamp();

    // Store values for later processing
    std::string timestampStr;
    bool hasTimestamp = false;
    struct tm parsedTm;
    bool hasDatetime = false;
    memset(&parsedTm, 0, sizeof(parsedTm));

    for (int i = 0; attr[i]; i += 2) {

      std::string attribute = attr[i + 1];
      if (0 == strcmp(attr[i], "head")) {
        pex->head = vscp_readStringValue(attribute);
      }
      else if (0 == strcmp(attr[i], "obid")) {
        pex->obid = vscp_readStringValue(attribute);
      }
      else if (0 == strcmp(attr[i], "datetime")) {
        std::string dt = attribute;
        if (vscp_parseISOCombined(&parsedTm, dt)) {
          hasDatetime = true;
        }
      }
      else if (0 == strcmp(attr[i], "timestamp")) {
        timestampStr = attribute;
        hasTimestamp = true;
      }
      else if (0 == strcmp(attr[i], "class")) {
        pex->vscp_class = vscp_readStringValue(attribute);
      }
      else if (0 == strcmp(attr[i], "type")) {
        pex->vscp_type = vscp_readStringValue(attribute);
      }
      else if (0 == strcmp(attr[i], "guid")) {
        std::string strGUID = attribute;
        vscp_setEventExGuidFromString(pex, strGUID);
      }
      else if (0 == strcmp(attr[i], "data")) {
        std::string str = attribute;
        vscp_setEventExDataFromString(pex, str);
      }
    }

    // Always set frame version to UNIX_NS
    pex->head  = (pex->head & ~VSCP_HEADER16_FRAME_VERSION_MASK) | VSCP_HEADER16_FRAME_VERSION_UNIX_NS;
    pex->year  = 0xffff;
    pex->month = 0xff;

    // Process timestamp - always produce nanosecond timestamp
    if (hasTimestamp) {
      // Check if input was UNIX_NS frame (large timestamp value indicates nanoseconds)
      uint64_t tsValue = (uint64_t) vscp_readStringValue(timestampStr);
      // If timestamp is larger than plausible microseconds (> year 2100 in us), treat as nanoseconds
      if (tsValue > 4102444800000000ULL) {
        // Already nanoseconds
        pex->timestamp_ns = tsValue;
      }
      else if (hasDatetime) {
        // Original frame: convert datetime + microsecond timestamp to nanoseconds
        time_t t          = timegm(&parsedTm);
        pex->timestamp_ns = (uint64_t) t * 1000000000ULL + tsValue * 1000ULL;
      }
      else {
        // No datetime, treat timestamp as microseconds from epoch (unlikely but handle it)
        pex->timestamp_ns = tsValue * 1000ULL;
      }
    }
    else if (hasDatetime) {
      // No timestamp, just datetime
      time_t t          = timegm(&parsedTm);
      pex->timestamp_ns = (uint64_t) t * 1000000000ULL;
    }
    // else: keep default timestamp_ns from vscp_setEventExToNow
  }

  depth_eventex_parser++;
}

////////////////////////////////////////////////////////////////
// endEventExXMLParser
//
static void
endEventExXMLParser(void * /*data*/, const char * /*name*/)
{
  helperLogEntry(__func__);
  depth_eventex_parser--;
}

////////////////////////////////////////////////////////////////
// vscp_convertXMLToEventEx
//
bool
vscp_convertXMLToEventEx(vscpEventEx *pex, std::string &strXML)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  // Must have some XML data
  if (0 == strXML.length()) {
    return helperLogBoolResult(__func__, false);
  }

  if (strXML.length() > INT_MAX) {
    return helperLogBoolResult(__func__, false);
  }

  // Start from a cleared event (as the element handler did before)
  memset(pex, 0, sizeof(vscpEventEx));
  vscp_setEventExToNow(pex);
  pex->timestamp = vscp_makeTimeStamp();

  XML_Parser xmlParser = XML_ParserCreate("UTF-8");
  if (nullptr == xmlParser) {
    return helperLogBoolResult(__func__, false);
  }
  XML_SetUserData(xmlParser, pex);
  XML_SetElementHandler(xmlParser, startEventExXMLParser, endEventExXMLParser);

  // Parse the string directly. (Copying it into a fixed 64 KiB parser
  // buffer overflowed the heap for longer input.)
  depth_eventex_parser = 0;
  const bool parsed = (XML_STATUS_OK == XML_Parse(xmlParser, strXML.data(), (int) strXML.length(), 1));
  XML_ParserFree(xmlParser);
  depth_eventex_parser = 0;
  if (!parsed) {
    return helperLogBoolResult(__func__, false);
  }

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_convertEventToHTML
//

bool
vscp_convertEventToHTML(std::string &strHTML, vscpEvent *pev)
{
  helperLogEntry(__func__);
  std::string strguid;
  std::string strdata;

  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  vscp_writeGuidArrayToString(strguid, pev->GUID); // GUID to string
  vscp_writeDataWithSizeToString(strdata, pev->pdata, pev->sizeData, false,
                                 false); // Event data to string

  std::string dt;
  vscp_getDateStringFromEvent(dt, pev);

  // Check frame version for timestamp handling
  uint16_t frameVersion = pev->head & VSCP_HEADER16_FRAME_VERSION_MASK;

  if (VSCP_HEADER16_FRAME_VERSION_UNIX_NS == frameVersion) {
    // UNIX_NS frame: use 64-bit nanosecond timestamp
    strHTML = vscp_str_format("<h2>VSCP Event</h2> "
                              "<p>"
                              "class: %d <br>"
                              "type: %d <br>"
                              "</p>"
                              "<p>"
                              "data size: %d<br>"
                              "data: %s<br>"
                              "</p>"
                              "<p>"
                              "guid: %s<br>"
                              "</p>"
                              "<p>"
                              "head: %d <br>"
                              "<p>"
                              "datetime: %s <br>"
                              "</p>"
                              "timestamp: %llu <br>"
                              "obid: %lu <br>"
                              "note: %s <br>"
                              "</p>",
                              (unsigned short int) pev->vscp_class,
                              (unsigned short int) pev->vscp_type,
                              (unsigned short int) pev->sizeData,
                              (const char *) strdata.c_str(),
                              (const char *) strguid.c_str(),
                              (unsigned short int) pev->head,
                              (const char *) dt.c_str(),
                              (unsigned long long) pev->timestamp_ns,
                              (unsigned long) pev->obid,
                              "");
  }
  else {
    // ORIGINAL frame: use 32-bit timestamp
    strHTML = vscp_str_format(VSCP_HTML_EVENT_TEMPLATE,
                              (unsigned short int) pev->vscp_class,
                              (unsigned short int) pev->vscp_type,
                              (unsigned short int) pev->sizeData,
                              (const char *) strdata.c_str(),
                              (const char *) strguid.c_str(),
                              (unsigned short int) pev->head,
                              (const char *) dt.c_str(),
                              (unsigned long) pev->timestamp,
                              (unsigned long) pev->obid,
                              "");
  }

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_convertEventExToHTML
//

bool
vscp_convertEventExToHTML(std::string &strHTML, vscpEventEx *pex)
{
  helperLogEntry(__func__);
  std::string strguid;
  std::string strdata;

  // Check pointer
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  vscp_writeGuidArrayToString(strguid, pex->GUID); // GUID to string
  vscp_writeDataWithSizeToString(strdata, pex->data, pex->sizeData, false,
                                 false); // Event data to string

  std::string dt;
  vscp_getDateStringFromEventEx(dt, pex);

  // Check frame version for timestamp handling
  uint16_t frameVersion = pex->head & VSCP_HEADER16_FRAME_VERSION_MASK;

  if (VSCP_HEADER16_FRAME_VERSION_UNIX_NS == frameVersion) {
    // UNIX_NS frame: use 64-bit nanosecond timestamp
    strHTML = vscp_str_format("<h2>VSCP Event</h2> "
                              "<p>"
                              "class: %d <br>"
                              "type: %d <br>"
                              "</p>"
                              "<p>"
                              "data size: %d<br>"
                              "data: %s<br>"
                              "</p>"
                              "<p>"
                              "guid: %s<br>"
                              "</p>"
                              "<p>"
                              "head: %d <br>"
                              "<p>"
                              "datetime: %s <br>"
                              "</p>"
                              "timestamp: %llu <br>"
                              "obid: %lu <br>"
                              "note: %s <br>"
                              "</p>",
                              (unsigned short int) pex->vscp_class,
                              (unsigned short int) pex->vscp_type,
                              (unsigned short int) pex->sizeData,
                              (const char *) strdata.c_str(),
                              (const char *) strguid.c_str(),
                              (unsigned short int) pex->head,
                              (const char *) dt.c_str(),
                              (unsigned long long) pex->timestamp_ns,
                              (unsigned long) pex->obid,
                              "");
  }
  else {
    // ORIGINAL frame: use 32-bit timestamp
    strHTML = vscp_str_format(VSCP_HTML_EVENT_TEMPLATE,
                              (unsigned short int) pex->vscp_class,
                              (unsigned short int) pex->vscp_type,
                              (unsigned short int) pex->sizeData,
                              (const char *) strdata.c_str(),
                              (const char *) strguid.c_str(),
                              (unsigned short int) pex->head,
                              (const char *) dt.c_str(),
                              (unsigned long) pex->timestamp,
                              (unsigned long) pex->obid,
                              "");
  }

  return true;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_parse_topic
//

int
vscp_parse_topic(const char *topic, uint8_t *pGuid, uint16_t *pVscpClass, uint16_t *pVscpType)
{
  helperLogEntry(__func__);
  // Check pointers
  if (nullptr == topic) {
    return helperLogStatusResult(__func__, -1);
  }

  if (nullptr == pGuid) {
    return helperLogStatusResult(__func__, -1);
  }

  if (nullptr == pVscpClass) {
    return helperLogStatusResult(__func__, -1);
  }

  if (nullptr == pVscpType) {
    return helperLogStatusResult(__func__, -1);
  }

  // Topic format is:
  // vscp/class/type/guid

  std::deque<std::string> tokens;
  std::string topicStr = topic;

  vscp_split(tokens, topicStr, "/");
  if (tokens.size() != 4) {
    return helperLogStatusResult(__func__, -1);
  }

  *pVscpClass = (uint16_t) vscp_readStringValue(tokens[1]);
  *pVscpType  = (uint16_t) vscp_readStringValue(tokens[2]);

  cguid guid;
  guid.getFromString(tokens[3]);
  guid.writeGUID(pGuid); // pGuid points to 16 bytes

  return 0;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_set_event_info_from_topic
//

int
vscp_set_event_info_from_topic(vscpEvent *pev, const char *topic)
{
  helperLogEntry(__func__);
  uint8_t guid[16];
  uint16_t vscpClass;
  uint16_t vscpType;

  if (nullptr == pev) {
    return helperLogStatusResult(__func__, -1);
  }

  if (vscp_parse_topic(topic, guid, &vscpClass, &vscpType)) {
    return helperLogStatusResult(__func__, -1);
  }

  pev->vscp_class = vscpClass;
  pev->vscp_type  = vscpType;
  memcpy(pev->GUID, guid, 16);

  return 0;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_set_eventex_info_from_topic
//

int
vscp_set_eventex_info_from_topic(vscpEventEx *pex, const char *topic)
{
  helperLogEntry(__func__);
  uint8_t guid[16];
  uint16_t vscpClass;
  uint16_t vscpType;

  if (nullptr == pex) {
    return helperLogStatusResult(__func__, -1);
  }

  if (vscp_parse_topic(topic, guid, &vscpClass, &vscpType)) {
    return helperLogStatusResult(__func__, -1);
  }

  pex->vscp_class = vscpClass;
  pex->vscp_type  = vscpType;
  memcpy(pex->GUID, guid, 16);

  return 0;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_setEventDateTime
//

bool
vscp_setEventDateTime(vscpEvent *pev, struct tm *ptm, uint32_t ns)
{
  helperLogEntry(__func__);
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == ptm) {
    return helperLogBoolResult(__func__, false);
  }

  // Clamp nanoseconds to valid range (0-999999999)
  if (ns > 999999999) {
    ns = 999999999;
  }

  // Check frame version
  uint16_t frameVersion = pev->head & VSCP_HEADER16_FRAME_VERSION_MASK;

  if (VSCP_HEADER16_FRAME_VERSION_UNIX_NS == frameVersion) {
    // UNIX_NS frame: convert struct tm to nanoseconds since epoch + subsecond ns
    time_t t             = timegm(ptm);
    pev->timestamp_ns = (uint64_t) t * 1000000000ULL + ns;
    pev->year         = 0xffff;
    pev->month        = 0xff;
  }
  else {
    // ORIGINAL frame: set individual date/time fields (no subsecond precision)
    pev->year   = ptm->tm_year + 1900;
    pev->month  = ptm->tm_mon + 1;
    pev->day    = ptm->tm_mday;
    pev->hour   = ptm->tm_hour;
    pev->minute = ptm->tm_min;
    pev->second = ptm->tm_sec;
  }

  return true;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_setEventExDateTime
//

bool
vscp_setEventExDateTime(vscpEventEx *pex, struct tm *ptm, uint32_t ns)
{
  helperLogEntry(__func__);
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == ptm) {
    return helperLogBoolResult(__func__, false);
  }

  // Clamp nanoseconds to valid range (0-999999999)
  if (ns > 999999999) {
    ns = 999999999;
  }

  // Check frame version
  uint16_t frameVersion = pex->head & VSCP_HEADER16_FRAME_VERSION_MASK;

  if (VSCP_HEADER16_FRAME_VERSION_UNIX_NS == frameVersion) {
    // UNIX_NS frame: convert struct tm to nanoseconds since epoch + subsecond ns
    time_t t               = timegm(ptm);
    pex->timestamp_ns = (uint64_t) t * 1000000000ULL + ns;
    pex->year         = 0xffff;
    pex->month        = 0xff;
  }
  else {
    // ORIGINAL frame: set individual date/time fields (no subsecond precision)
    pex->year   = ptm->tm_year + 1900;
    pex->month  = ptm->tm_mon + 1;
    pex->day    = ptm->tm_mday;
    pex->hour   = ptm->tm_hour;
    pex->minute = ptm->tm_min;
    pex->second = ptm->tm_sec;
  }

  return true;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_setEventToNow
//

bool
vscp_setEventToNow(vscpEvent *pev)
{
  helperLogEntry(__func__);
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  time_t rawtime;
  struct tm *ptm;

  time(&rawtime);
#ifdef WIN32
  ptm = gmtime(&rawtime);
#else
  struct tm tbuf;
  ptm = gmtime_r(&rawtime, &tbuf);
#endif

  // Check frame version
  uint16_t frameVersion = pev->head & VSCP_HEADER16_FRAME_VERSION_MASK;

  if (VSCP_HEADER16_FRAME_VERSION_UNIX_NS == frameVersion) {
    // UNIX_NS frame: set timestamp_ns (second precision only)
    pev->timestamp_ns = (uint64_t) rawtime * 1000000000ULL;
    pev->year         = 0xffff;
    pev->month        = 0xff;
  }
  else {
    // ORIGINAL frame: set individual date/time fields
    pev->year   = ptm->tm_year + 1900;
    pev->month  = ptm->tm_mon + 1;
    pev->day    = ptm->tm_mday;
    pev->hour   = ptm->tm_hour;
    pev->minute = ptm->tm_min;
    pev->second = ptm->tm_sec;
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_setEventExToNow
//

bool
vscp_setEventExToNow(vscpEventEx *pex)
{
  helperLogEntry(__func__);
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  time_t rawtime;
  struct tm *ptm;

  time(&rawtime);
#ifdef WIN32
  ptm = gmtime(&rawtime);
#else
  struct tm tbuf;
  ptm = gmtime_r(&rawtime, &tbuf);
#endif

  // Check frame version
  uint16_t frameVersion = pex->head & VSCP_HEADER16_FRAME_VERSION_MASK;

  if (VSCP_HEADER16_FRAME_VERSION_UNIX_NS == frameVersion) {
    // UNIX_NS frame: set timestamp_ns (second precision only)
    pex->timestamp_ns = (uint64_t) rawtime * 1000000000ULL;
    pex->year         = 0xffff;
    pex->month        = 0xff;
  }
  else {
    // ORIGINAL frame: set individual date/time fields
    pex->year   = ptm->tm_year + 1900;
    pex->month  = ptm->tm_mon + 1;
    pex->day    = ptm->tm_mday;
    pex->hour   = ptm->tm_hour;
    pex->minute = ptm->tm_min;
    pex->second = ptm->tm_sec;
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// doLevel2Filter
//
//  filter ^ bit    mask    out
//  ============================
//        0          0       1    filter == bit, mask=don't care result = true
//        0          1       1    filter == bit, mask=valid, result = true
//        1          0       1    filter != bit, makse=don't care, result = true
//        1          1       0    filter != bit, mask=valid, result = false
//
// Mask tells *which* bits that are of interest means
// it always returns true if bit set to zero (0=don't care).
//
// Filter tells the value for valid bits. If filter bit is == 1 the bits
// must be equal to get a true filter return.
//
// So a nill mask will let everything through
//

////////////////////////////////////////////////////////////////
// vscp_doLevel2Filter
//
bool
vscp_doLevel2Filter(const vscpEvent *pev, const vscpEventFilter *pFilter)
{
  helperLogEntry(__func__);
  // A nullptr filter is wildcard
  if (nullptr == pFilter) {
    return true;
  }

  // Must be a valid message
  if (nullptr == pev) {
    helperLogFailure(__func__);
    return false;
  }

  // Test vscp_class
  if (0xffff != (uint16_t) (~(pFilter->filter_class ^ pev->vscp_class) | ~pFilter->mask_class)) {
    return false;
  }

  // Test vscp_type
  if (0xffff != (uint16_t) (~(pFilter->filter_type ^ pev->vscp_type) | ~pFilter->mask_type)) {
    return false;
  }

  // GUID
  for (int i = 0; i < 16; i++) {
    if (0xff != (uint8_t) (~(pFilter->filter_GUID[i] ^ pev->GUID[i]) | ~pFilter->mask_GUID[i]))
      return false;
  }

  // Test priority
  if (0xff != (uint8_t) (~(pFilter->filter_priority ^ vscp_getEventPriority(pev)) | ~pFilter->mask_priority)) {
    return false;
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_doLevel2FilterEx
//

bool
vscp_doLevel2FilterEx(const vscpEventEx *pex, const vscpEventFilter *pFilter)
{
  helperLogEntry(__func__);
  // Must be a valid client
  if (nullptr == pFilter) {
    helperLogFailure(__func__);
    return false;
  }

  // Must be a valid message
  if (nullptr == pex) {
    helperLogFailure(__func__);
    return false;
  }

  // Test vscp_class
  if (0xffff != (uint16_t) (~(pFilter->filter_class ^ pex->vscp_class) | ~pFilter->mask_class)) {
    return false;
  }

  // Test vscp_type
  if (0xffff != (uint16_t) (~(pFilter->filter_type ^ pex->vscp_type) | ~pFilter->mask_type)) {
    return false;
  }

  // GUID
  for (int i = 0; i < 16; i++) {
    if (0xff != (uint8_t) (~(pFilter->filter_GUID[i] ^ pex->GUID[i]) | ~pFilter->mask_GUID[i])) {
      return false;
    }
  }

  // Test priority
  if (0xff != (uint8_t) (~(pFilter->filter_priority ^ vscp_getEventExPriority(pex)) | ~pFilter->mask_priority)) {
    return false;
  }

  return true;
}

////////////////////////////////////////////////////////////////////////////////////
// vscp_clearVSCPFilter
//

void
vscp_clearVSCPFilter(vscpEventFilter *pFilter)
{
  helperLogEntry(__func__);
  // Validate pointer
  if (nullptr == pFilter) {
    helperLogFailure(__func__);
    return;
  }

  memset(pFilter, 0, sizeof(vscpEventFilter));
}

//////////////////////////////////////////////////////////////////////////////
// vscp_copyVSCPFilter
//

void
vscp_copyVSCPFilter(vscpEventFilter *pToFilter, const vscpEventFilter *pFromFilter)
{
  helperLogEntry(__func__);
  // Validate pointers
  if (nullptr == pToFilter) {
    helperLogFailure(__func__);
    return;
  }

  if (nullptr == pFromFilter) {
    helperLogFailure(__func__);
    return;
  }

  pToFilter->filter_priority = pFromFilter->filter_priority;
  pToFilter->mask_priority   = pFromFilter->mask_priority;
  pToFilter->filter_class    = pFromFilter->filter_class;
  pToFilter->mask_class      = pFromFilter->mask_class;
  pToFilter->filter_type     = pFromFilter->filter_type;
  pToFilter->mask_type       = pFromFilter->mask_type;
  memcpy(pToFilter->filter_GUID, pFromFilter->filter_GUID, 16);
  memcpy(pToFilter->mask_GUID, pFromFilter->mask_GUID, 16);
}

//////////////////////////////////////////////////////////////////////////////
// readFilterFromString
//

bool
vscp_readFilterFromString(vscpEventFilter *pFilter, const std::string &strFilter)
{
  helperLogEntry(__func__);
  std::deque<std::string> tokens;

  // Check pointer
  if (nullptr == pFilter) {
    return helperLogBoolResult(__func__, false);
  }

  pFilter->filter_priority = 0;
  pFilter->filter_class    = 0;
  pFilter->filter_type     = 0;
  memset(pFilter->filter_GUID, 0, 16);

  vscp_split(tokens, strFilter, ",");

  // Get filter priority
  if (!tokens.empty()) {
    pFilter->filter_priority = vscp_readStringValue(tokens.front());
    tokens.pop_front();
  }
  else {
    return true;
  }

  // Get filter class
  if (!tokens.empty()) {
    pFilter->filter_class = vscp_readStringValue(tokens.front());
    tokens.pop_front();
  }
  else {
    return true;
  }

  // Get filter type
  if (!tokens.empty()) {
    pFilter->filter_type = vscp_readStringValue(tokens.front());
    tokens.pop_front();
  }
  else {
    return true;
  }

  // Get filter GUID
  if (!tokens.empty()) {
    vscp_getGuidFromStringToArray(pFilter->filter_GUID, tokens.front());
    tokens.pop_front();
  }

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_writeFilterToString
//

bool
vscp_writeFilterToString(std::string &strFilter, const vscpEventFilter *pFilter)
{
  helperLogEntry(__func__);
  cguid guid;

  // Check pointer
  if (nullptr == pFilter) {
    return helperLogBoolResult(__func__, false);
  }

  guid.getFromArray(pFilter->filter_GUID);

  strFilter = vscp_str_format("%d,%d,%d,%s",
                              pFilter->filter_priority,
                              pFilter->filter_class,
                              pFilter->filter_type,
                              guid.getAsString().c_str());

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// readMaskFromString
//

bool
vscp_readMaskFromString(vscpEventFilter *pFilter, const std::string &strMask)
{
  helperLogEntry(__func__);
  std::deque<std::string> tokens;

  // Check pointer
  if (nullptr == pFilter) {
    return helperLogBoolResult(__func__, false);
  }

  pFilter->mask_priority = 0;
  pFilter->mask_class    = 0;
  pFilter->mask_type     = 0;
  memset(pFilter->mask_GUID, 0, 16);

  vscp_split(tokens, strMask, ",");

  // Get mask priority
  if (!tokens.empty()) {
    pFilter->mask_priority = vscp_readStringValue(tokens.front());
    tokens.pop_front();
  }
  else {
    return true;
  }

  // Get mask class
  if (!tokens.empty()) {
    pFilter->mask_class = vscp_readStringValue(tokens.front());
    tokens.pop_front();
  }
  else {
    return true;
  }

  // Get mask type
  if (!tokens.empty()) {
    pFilter->mask_type = vscp_readStringValue(tokens.front());
    tokens.pop_front();
  }
  else {
    return true;
  }

  // Get mask GUID
  if (!tokens.empty()) {
    vscp_getGuidFromStringToArray(pFilter->mask_GUID, tokens.front());
    tokens.pop_front();
  }

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_writeMaskToString
//

bool
vscp_writeMaskToString(std::string &strFilter, const vscpEventFilter *pFilter)
{
  helperLogEntry(__func__);
  cguid guid;

  // Check pointer
  if (nullptr == pFilter) {
    return helperLogBoolResult(__func__, false);
  }

  guid.getFromArray(pFilter->mask_GUID);

  strFilter = vscp_str_format("%d,%d,%d,%s",
                              pFilter->mask_priority,
                              pFilter->mask_class,
                              pFilter->mask_type,
                              guid.getAsString().c_str());

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_readFilterMaskFromString
//

bool
vscp_readFilterMaskFromString(vscpEventFilter *pFilter, const std::string &strFilterMask)
{
  helperLogEntry(__func__);
  std::string strTok;

  // Check pointer
  if (nullptr == pFilter) {
    return helperLogBoolResult(__func__, false);
  }

  // Clear filter and mask
  vscp_clearVSCPFilter(pFilter);

  std::deque<std::string> tokens;
  vscp_split(tokens, strFilterMask, ",");

  // Get filter priority
  if (!tokens.empty()) {
    strTok = tokens.front();
    tokens.pop_front();
    pFilter->filter_priority = vscp_readStringValue(strTok);
  }
  else {
    return true;
  }

  // Get filter class
  if (!tokens.empty()) {
    strTok = tokens.front();
    tokens.pop_front();
    pFilter->filter_class = vscp_readStringValue(strTok);
  }
  else {
    return true;
  }

  // Get filter type
  if (!tokens.empty()) {
    strTok = tokens.front();
    tokens.pop_front();
    pFilter->filter_type = vscp_readStringValue(strTok);
  }
  else {
    return true;
  }

  // Get filter GUID
  if (!tokens.empty()) {
    strTok = tokens.front();
    tokens.pop_front();
    vscp_getGuidFromStringToArray(pFilter->filter_GUID, strTok);
  }

  // Get mask priority
  if (!tokens.empty()) {
    strTok = tokens.front();
    tokens.pop_front();
    pFilter->mask_priority = vscp_readStringValue(strTok);
  }
  else {
    return true;
  }

  // Get mask class
  if (!tokens.empty()) {
    strTok = tokens.front();
    tokens.pop_front();
    pFilter->mask_class = vscp_readStringValue(strTok);
  }
  else {
    return true;
  }

  // Get mask type
  if (!tokens.empty()) {
    strTok = tokens.front();
    tokens.pop_front();
    pFilter->mask_type = vscp_readStringValue(strTok);
  }
  else {
    return true;
  }

  // Get mask GUID
  if (!tokens.empty()) {
    strTok = tokens.front();
    tokens.pop_front();
    vscp_getGuidFromStringToArray(pFilter->mask_GUID, strTok);
  }

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_readFilterMaskFromXML
//
// <filter
//      mask_priority = "n"
//      mask_class = "n"
//      mask_type = "n"
//      mask_guid = "xx:xx:xx:xx:xx:xx:xx:xx:xx:xx:xx:xx:xx:xx:xx:xx"
//      filter_priority = "n"
//      filter_class = "n"
//      filter_type = "n"
//      filter_guid = "xx:xx:xx:xx:xx:xx:xx:xx:xx:xx:xx:xx:xx:xx:xx:xx""
// />"
//

// Element depth while parsing. Per thread so parsers in different threads
// do not disturb each other. Reset at the start of every parse.
static thread_local int depth_filtermask_parser = 0;

////////////////////////////////////////////////////////////////
// startFilterMaskXMLParser
//
static void
startFilterMaskXMLParser(void *data, const char *name, const char **attr)
{
  helperLogEntry(__func__);
  vscpEventFilter *pFilter = (vscpEventFilter *) data;
  if (nullptr == pFilter) {
    return;
  }

  if ((0 == strcmp(name, "filter")) && (0 == depth_filtermask_parser)) {

    for (int i = 0; attr[i]; i += 2) {

      std::string attribute = attr[i + 1];
      if (0 == strcmp(attr[i], "mask_priority")) {
        pFilter->mask_priority = vscp_readStringValue(attribute);
      }
      else if (0 == strcmp(attr[i], "mask_class")) {
        pFilter->mask_class = vscp_readStringValue(attribute);
      }
      else if (0 == strcmp(attr[i], "mask_type")) {
        pFilter->mask_type = vscp_readStringValue(attribute);
      }
      else if (0 == strcmp(attr[i], "mask_guid")) {
        std::string str = attribute;
        vscp_getGuidFromStringToArray(pFilter->mask_GUID, str);
      }
      else if (0 == strcmp(attr[i], "filter_priority")) {
        pFilter->filter_priority = vscp_readStringValue(attribute);
      }
      else if (0 == strcmp(attr[i], "filter_class")) {
        pFilter->filter_class = vscp_readStringValue(attribute);
      }
      else if (0 == strcmp(attr[i], "filter_type")) {
        pFilter->filter_type = vscp_readStringValue(attribute);
      }
      else if (0 == strcmp(attr[i], "filter_guid")) {
        std::string str = attribute;
        vscp_getGuidFromStringToArray(pFilter->filter_GUID, str);
      }
    }
  }

  depth_filtermask_parser++;
}

////////////////////////////////////////////////////////////////
// endFilterMaskXMLParser
//
static void
endFilterMaskXMLParser(void * /*data*/, const char * /*name*/)
{
  helperLogEntry(__func__);
  depth_filtermask_parser--;
}

// ----------------------------------------------------------------------------

////////////////////////////////////////////////////////////////
// vscp_readFilterMaskFromXML
//
bool
vscp_readFilterMaskFromXML(vscpEventFilter *pFilter, const std::string &strFilter)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pFilter) {
    return helperLogBoolResult(__func__, false);
  }

  // Must be some XML to parse
  if (0 == strFilter.length()) {
    return helperLogBoolResult(__func__, false);
  }

  if (strFilter.length() > INT_MAX) {
    return helperLogBoolResult(__func__, false);
  }

  XML_Parser xmlParser = XML_ParserCreate("UTF-8");
  if (nullptr == xmlParser) {
    return helperLogBoolResult(__func__, false);
  }
  XML_SetUserData(xmlParser, pFilter);
  XML_SetElementHandler(xmlParser, startFilterMaskXMLParser, endFilterMaskXMLParser);

  // Parse the string directly. (Copying it into a fixed 64 KiB parser
  // buffer overflowed the heap for longer input.)
  depth_filtermask_parser = 0;
  const bool parsed = (XML_STATUS_OK == XML_Parse(xmlParser, strFilter.data(), (int) strFilter.length(), 1));
  XML_ParserFree(xmlParser);
  depth_filtermask_parser = 0;
  if (!parsed) {
    return helperLogBoolResult(__func__, false);
  }

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_writeFilterMaskToXML
//

bool
vscp_writeFilterMaskToXML(std::string &strFilter, vscpEventFilter *pFilter)
{
  helperLogEntry(__func__);
  std::string strmaskguid;
  std::string strfilterguid;

  // Check pointer
  if (nullptr == pFilter) {
    return helperLogBoolResult(__func__, false);
  }

  vscp_writeGuidArrayToString(strmaskguid, pFilter->mask_GUID);
  vscp_writeGuidArrayToString(strfilterguid, pFilter->filter_GUID);

  strFilter = vscp_str_format(VSCP_XML_FILTER_TEMPLATE,
                              (int) pFilter->mask_priority,
                              (int) pFilter->mask_class,
                              (int) pFilter->mask_type,
                              (const char *) strmaskguid.c_str(),
                              (int) pFilter->filter_priority,
                              (int) pFilter->filter_class,
                              (int) pFilter->filter_type,
                              (const char *) strfilterguid.c_str());
  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_readFilterMaskFromJSON
//

bool
vscp_readFilterMaskFromJSON(vscpEventFilter *pFilter, const std::string &strFilter)
{
  helperLogEntry(__func__);
  std::string strguid;

  // Check pointer
  if (nullptr == pFilter) {
    return helperLogBoolResult(__func__, false);
  }

  try {

    auto j = json::parse(strFilter);

    // mask priority
    if (j.find("mask_priority") != j.end()) {
      pFilter->mask_priority = j.at("mask_priority").get<uint8_t>();
    }

    // mask_class
    if (j.find("mask_class") != j.end()) {
      pFilter->mask_class = j.at("mask_class").get<uint16_t>();
    }

    // mask_type
    if (j.find("mask_type") != j.end()) {
      pFilter->mask_type = j.at("mask_type").get<uint16_t>();
    }

    // mask GUID
    if (j.find("mask_guid") != j.end()) {
      std::string guidStr = j.at("mask_guid").get<std::string>();
      cguid guid;
      guid.getFromString(guidStr);
      guid.writeGUID(pFilter->mask_GUID);
    }

    // filter priority
    if (j.find("filter_priority") != j.end()) {
      pFilter->filter_priority = j.at("filter_priority").get<uint8_t>();
    }

    // filter_class
    if (j.find("filter_class") != j.end()) {
      pFilter->filter_class = j.at("filter_class").get<uint16_t>();
    }

    // filter_type
    if (j.find("filter_type") != j.end()) {
      pFilter->filter_type = j.at("filter_type").get<uint16_t>();
    }

    // filter GUID
    if (j.find("filter_guid") != j.end()) {
      std::string guidStr = j.at("filter_guid").get<std::string>();
      cguid guid;
      guid.getFromString(guidStr);
      guid.writeGUID(pFilter->filter_GUID);
    }
  }
  catch (...) {
    return helperLogBoolResult(__func__, false);
  }

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_writeFilterMaskToJSON
//

bool
vscp_writeFilterMaskToJSON(vscpEventFilter *pFilter, std::string &strFilter)
{
  helperLogEntry(__func__);
  std::string strmaskguid;
  std::string strfilterguid;

  // Check pointer
  if (nullptr == pFilter) {
    return helperLogBoolResult(__func__, false);
  }

  vscp_writeGuidArrayToString(strmaskguid, pFilter->mask_GUID);
  vscp_writeGuidArrayToString(strfilterguid, pFilter->filter_GUID);

  strFilter = vscp_str_format(VSCP_JSON_FILTER_TEMPLATE,
                              (int) pFilter->mask_priority,
                              (int) pFilter->mask_class,
                              (int) pFilter->mask_type,
                              (const char *) strmaskguid.c_str(),
                              (int) pFilter->filter_priority,
                              (int) pFilter->filter_class,
                              (int) pFilter->filter_type,
                              (const char *) strfilterguid.c_str());

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// convertCanalToEvent
//

bool
vscp_convertCanalToEvent(vscpEvent *pev, const canalMsg *pcanalMsg, unsigned char *pGUID)
{
  helperLogEntry(__func__);
  // Must be valid pointers
  if (nullptr == pGUID) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == pcanalMsg) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  // Copy in i/f GUID
  memcpy(pev->GUID, pGUID, 16);

  pev->head = 0;

  if (pcanalMsg->sizeData > 8) {
    return helperLogBoolResult(__func__, false);
  }

  if (pcanalMsg->sizeData > 0) {

    // Allocate storage for data
    pev->pdata = new uint8_t[pcanalMsg->sizeData];

    if (nullptr != pev->pdata) {
      // Assign size (max 8 bytes it's CAN... )
      pev->sizeData = pcanalMsg->sizeData;
      memcpy(pev->pdata, pcanalMsg->data, pcanalMsg->sizeData);
    }
    else {
      pev->sizeData = 0;
    }
  }
  else {
    pev->pdata    = nullptr;
    pev->sizeData = 0;
  }

  // Build ID
  pev->head = vscp_getHeadFromCANALid(pcanalMsg->id);
  if (pcanalMsg->id & 0x02000000) {
    pev->head |= VSCP_HEADER_HARD_CODED;
  }
  pev->head |= VSCP_HEADER16_FRAME_VERSION_UNIX_NS; // Set frame type 2 (UNIX_NS)
  pev->vscp_class = vscp_getVscpClassFromCANALid(pcanalMsg->id);
  pev->vscp_type  = vscp_getVscpTypeFromCANALid(pcanalMsg->id);

  // Timestamp
  vscp_setEventDateTimeBlockToNow(pev);
  pev->timestamp = pcanalMsg->timestamp;

  // Date/time block
  vscp_setEventToNow(pev);

  // Set nickname id
  pev->GUID[15] = (unsigned char) (0xff & pcanalMsg->id);

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// convertCanalToEventEx
//

bool
vscp_convertCanalToEventEx(vscpEventEx *pex, const canalMsg *pcanalMsg, unsigned char *pGUID)
{
  helperLogEntry(__func__);
  vscpEvent *pev = nullptr;
  if (!vscp_newEvent(&pev)) { return helperLogBoolResult(__func__, false); }
  bool rv           = vscp_convertCanalToEvent(pev, pcanalMsg, pGUID);

  if (rv) {
    vscp_convertEventToEventEx(pex, pev);
    vscp_deleteEvent_v2(&pev);
  }

  return helperLogBoolResult(__func__, rv);
}

//////////////////////////////////////////////////////////////////////////////
// convertEventToCanal
//

bool
vscp_convertEventToCanal(canalMsg *pcanalMsg, const vscpEvent *pev, uint8_t /*mode*/)
{
  helperLogEntry(__func__);
  unsigned char nodeid = 0;
  short sizeData       = 0;
  uint16_t vscp_class  = 0;

  // Check pointers
  if (nullptr == pcanalMsg) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  if (pev->sizeData && nullptr == pev->pdata) {
    return helperLogBoolResult(__func__, false);
  }

  sizeData   = pev->sizeData;
  vscp_class = pev->vscp_class;
  nodeid     = pev->GUID[15]; // Event hold node id

  pcanalMsg->obid  = pev->obid;
  pcanalMsg->flags = 0;

  // Level II events with class == 512-1023 is recognized by the daemon and
  // sent to the correct interface as Level I events if the interface
  // is addressed by the client.
  // Start of the Level I data in the event
  size_t dataOffset = 0;

  if ((pev->vscp_class >= 512) && (pev->vscp_class < 1024) && (pev->sizeData >= 16)) {

    // Destination guid (interface) is not needed anymore. Skip it instead
    // of moving the data inside the caller's (const) event.
    sizeData   = pev->sizeData - 16;
    dataOffset = 16;

    // Make level I class
    vscp_class = pev->vscp_class - 512;
  }

  // Always extended
  pcanalMsg->flags = CANAL_IDFLAG_EXTENDED;

  if (sizeData <= 8) {
    pcanalMsg->sizeData = (unsigned char) sizeData;
  }
  else {
    pcanalMsg->sizeData = 8;
  }

  unsigned char priority = ((pev->head & VSCP_MASK_PRIORITY) >> 5);

  // unsigned long t1 = (unsigned long)priority << 20;
  // unsigned long t2 = (unsigned long)pvscpMsg->vscp_class << 16;
  // unsigned long t3 = (unsigned long)pvscpMsg->vscp_type << 8;
  pcanalMsg->id = ((unsigned long) priority << 26) | ((unsigned long) vscp_class << 16) |
                  ((unsigned long) pev->vscp_type << 8) | nodeid;

  // Normally we are the host of hosts (nodeid = 0)
  // but for class=512-1023 events nodeid
  // is present in event GUID LSB

  if (pev->head & VSCP_HEADER_HARD_CODED) {
    pcanalMsg->id |= VSCP_CAN_ID_HARD_CODED;
  }

  if ((nullptr != pev->pdata) && pcanalMsg->sizeData) {
    memcpy(pcanalMsg->data, pev->pdata + dataOffset, pcanalMsg->sizeData);
  }

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// convertEventExToCanal
//

bool
vscp_convertEventExToCanal(canalMsg *pcanalMsg, const vscpEventEx *pex, uint8_t /*mode*/)
{
  helperLogEntry(__func__);
  bool rv;

  if (nullptr == pcanalMsg) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  vscpEvent *pev = nullptr;
  if (!vscp_newEvent(&pev)) { return helperLogBoolResult(__func__, false); }
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  if (!vscp_convertEventExToEvent(pev, pex)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  rv = vscp_convertEventToCanal(pcanalMsg, pev);
  vscp_deleteEvent_v2(&pev);

  return helperLogBoolResult(__func__, rv);
}

//////////////////////////////////////////////////////////////////////////////
// writeDataToString
//

bool
vscp_writeDataToString(std::string &str, const vscpEvent *pev, bool bUseHtmlBreak, bool bBreak)
{
  helperLogEntry(__func__);
  std::string wrk, strBreak;

  // Check pointers
  if ((nullptr == pev) || (nullptr == pev->pdata)) {
    return helperLogBoolResult(__func__, false);
  }

  str.clear();

  if (bUseHtmlBreak) {
    strBreak = "<br>";
  }
  else {
    strBreak = "\r\n";
  }

  for (int i = 0; i < pev->sizeData; i++) {

    wrk = vscp_str_format("0x%02X", pev->pdata[i]);

    if (i < (pev->sizeData - 1)) {
      wrk += ",";
    }

    if (bBreak) {
      if (!((i + 1) % 8)) {
        wrk += strBreak;
      }
    }
    str += wrk;
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// writeDataWithSizeToString
//

bool
vscp_writeDataWithSizeToString(std::string &str,
                               const unsigned char *pData,
                               const uint16_t sizeData,
                               bool bUseHtmlBreak,
                               bool bBreak,
                               bool bDecimal)
{
  helperLogEntry(__func__);
  std::string wrk, strBreak;

  // Check pointers
  if (nullptr == pData) {
    return helperLogBoolResult(__func__, false);
  }

  str.clear();

  if (bUseHtmlBreak) {
    strBreak = "<br>";
  }
  else {
    strBreak = "\r\n";
  }

  for (int i = 0; i < sizeData; i++) {

    if (bDecimal) {
      wrk = vscp_str_format("%d", pData[i]);
    }
    else {
      wrk = vscp_str_format("0x%02X", pData[i]);
    }

    if (i < (sizeData - 1)) {
      wrk += ",";
    }

    if (bBreak) {
      if (!((i + 1) % 8)) {
        wrk += strBreak;
      }
    }
    str += wrk;
  }

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// setEventDataFromString
//

bool
vscp_setEventDataFromString(vscpEvent *pev, const std::string &str)
{
  helperLogEntry(__func__);
  std::deque<std::string> tokens;

  // Check pointers
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  vscp_split(tokens, str, ",");

  uint8_t data[VSCP_MAX_DATA];
  pev->sizeData = 0;

  while (!tokens.empty()) {
    std::string token = tokens.front();
    tokens.pop_front();
    data[pev->sizeData++] = vscp_readStringValue(token);
    if (pev->sizeData >= VSCP_MAX_DATA) {
      break;
    }
  }

  if (pev->sizeData > 0) {
    pev->pdata = new uint8_t[pev->sizeData];
    if (nullptr != pev->pdata) {
      memcpy(pev->pdata, &data, pev->sizeData);
    }
  }
  else {
    pev->pdata = nullptr;
  }

  return true;
}

//////////////////////////////////////////////////////////////////////////////
// vscp_setEventExDataFromString
//

bool
vscp_setEventExDataFromString(vscpEventEx *pex, const std::string &str)
{
  helperLogEntry(__func__);
  std::deque<std::string> tokens;

  // Check pointers
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  vscp_split(tokens, str, ",");

  pex->sizeData = 0;
  while (!tokens.empty()) {
    std::string token = tokens.front();
    tokens.pop_front();
    pex->data[pex->sizeData] = vscp_readStringValue(token);
    pex->sizeData++;
    if (pex->sizeData >= VSCP_MAX_DATA) {
      break;
    }
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// setDataArrayFromString
//

bool
vscp_setDataArrayFromString(uint8_t *pData, uint16_t *psizeData, const std::string &str)
{
  helperLogEntry(__func__);
  // Check pointers
  if (nullptr == pData) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == psizeData) {
    return helperLogBoolResult(__func__, false);
  }

  *psizeData = 0;
  std::deque<std::string> tokens;
  vscp_split(tokens, str, ",");

  while (!tokens.empty()) {
    std::string token = tokens.front();
    tokens.pop_front();
    pData[*psizeData] = vscp_readStringValue(token);
    (*psizeData)++;
    if (*psizeData >= VSCP_MAX_DATA) {
      break;
    }
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// makeTimeStamp
//
// Linux: Clock
// Windows: GetTickCount()
// http://www.decompile.com/cpp/faq/windows_timer_api.htm
// https://docs.microsoft.com/en-us/windows/desktop/sysinfo/acquiring-high-resolution-time-stamps
//

unsigned long
vscp_makeTimeStamp(void)
{
  helperLogEntry(__func__);
  // Microseconds since the epoch, kept to the low 32 bits: the VSCP event
  // timestamp is a free running microsecond counter that wraps about every
  // 71.6 minutes (the unsigned conversion wraps, it is well defined).
  uint64_t us;

#ifdef WIN32
  us = (uint64_t) std::chrono::duration_cast<std::chrono::microseconds>(
         std::chrono::system_clock::now().time_since_epoch())
         .count();
#else
  struct timespec spec;

  if (clock_gettime(CLOCK_REALTIME, &spec) != 0) {
    helperLogFailure(__func__, errno);
    return 0;
  }

  us = (uint64_t) spec.tv_sec * 1000000ULL + (uint64_t) (spec.tv_nsec / 1000);
#endif
  return (uint32_t) us;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getMsTimeStamp
//

uint32_t
vscp_getMsTimeStamp(void)
{
  helperLogEntry(__func__);
#ifdef WIN32
  return GetTickCount();
#else
  // --- marked obsolete ---
  // timeval curTime;
  // gettimeofday( &curTime, nullptr );
  // return  ( 1000 * curTime.tv_sec + curTime.tv_usec / 1000 );
  // --- marked obsolite ---
  uint32_t ms; // Milliseconds
  time_t s;    // Seconds
  struct timespec spec;

  if (clock_gettime(CLOCK_REALTIME, &spec) != 0) {
    helperLogFailure(__func__, errno);
  }

  s  = spec.tv_sec;
  // Wrap modulo 2^32 in integer math; converting the out of range double
  // to uint32_t is undefined and saturates on arm64 (macOS), which froze
  // the clock and made every timeout loop spin forever.
  ms = (uint32_t) ((uint64_t) s * 1000u + (uint64_t) spec.tv_nsec / 1000000u);
  return ms;
#endif
}

///////////////////////////////////////////////////////////////////////////////
// vscp_makeTimeStampNs
//
// Return nanosecond timestamp since Unix epoch
//

uint64_t
vscp_makeTimeStampNs(void)
{
  helperLogEntry(__func__);
#ifdef WIN32
  // Windows: Use high-resolution timer
  auto now      = std::chrono::system_clock::now();
  auto duration = now.time_since_epoch();
  return (uint64_t) std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count();
#else
  struct timespec spec;
  if (clock_gettime(CLOCK_REALTIME, &spec) != 0) {
    helperLogFailure(__func__, errno);
  }
  return (uint64_t) spec.tv_sec * 1000000000ULL + (uint64_t) spec.tv_nsec;
#endif
}

///////////////////////////////////////////////////////////////////////////////
// vscp_setEventDateTimeBlockToNow
//

bool
vscp_setEventDateTimeBlockToNow(vscpEvent *pev)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  // Check frame version
  uint16_t frameVersion = pev->head & VSCP_HEADER16_FRAME_VERSION_MASK;

  if (VSCP_HEADER16_FRAME_VERSION_UNIX_NS == frameVersion) {
    // UNIX_NS frame: set timestamp_ns to current time
    pev->timestamp_ns = vscp_makeTimeStampNs();
    pev->year         = 0xffff;
    pev->month        = 0xff;
  }
  else {
    // ORIGINAL frame: set individual date/time fields
    time_t rawtime;
    struct tm *ptm;

    time(&rawtime);
#ifdef WIN32
    ptm = gmtime(&rawtime);
#else
    struct tm tbuf;
    ptm = gmtime_r(&rawtime, &tbuf);
#endif

    pev->year   = ptm->tm_year + 1900;
    pev->month  = ptm->tm_mon + 1;
    pev->day    = ptm->tm_mday;
    pev->hour   = ptm->tm_hour;
    pev->minute = ptm->tm_min;
    pev->second = ptm->tm_sec;
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_setEventExDateTimeBlockToNow
//

bool
vscp_setEventExDateTimeBlockToNow(vscpEventEx *pex)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  // Check frame version
  uint16_t frameVersion = pex->head & VSCP_HEADER16_FRAME_VERSION_MASK;

  if (VSCP_HEADER16_FRAME_VERSION_UNIX_NS == frameVersion) {
    // UNIX_NS frame: set timestamp_ns to current time
    pex->timestamp_ns = vscp_makeTimeStampNs();
    pex->year         = 0xffff;
    pex->month        = 0xff;
  }
  else {
    // ORIGINAL frame: set individual date/time fields
    time_t rawtime;
    struct tm *ptm;

    time(&rawtime);
#ifdef WIN32
    ptm = gmtime(&rawtime);
#else
    struct tm tbuf;
    ptm = gmtime_r(&rawtime, &tbuf);
#endif

    pex->year   = ptm->tm_year + 1900;
    pex->month  = ptm->tm_mon + 1;
    pex->day    = ptm->tm_mday;
    pex->hour   = ptm->tm_hour;
    pex->minute = ptm->tm_min;
    pex->second = ptm->tm_sec;
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// convertEventToString
//
// head,class,type,obid,timestamp_ns,GUID,data1,data2,data3....
//
// Always outputs frame version 1 (UNIX_NS) with nanosecond timestamp.
// For original frame format, converts date/time fields to nanoseconds first.
//

bool
vscp_convertEventToString(std::string &str, const vscpEvent *pev)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  // Determine the nanosecond timestamp to use
  uint64_t timestamp_ns;
  uint16_t frameVersion = pev->head & VSCP_HEADER16_FRAME_VERSION_MASK;

  if (VSCP_HEADER16_FRAME_VERSION_UNIX_NS == frameVersion) {
    // Already has nanosecond timestamp
    timestamp_ns = pev->timestamp_ns;
  }
  else {
    // Original frame format - convert date/time fields to nanoseconds
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = pev->year - 1900;
    tm.tm_mon  = pev->month - 1;
    tm.tm_mday = pev->day;
    tm.tm_hour = pev->hour;
    tm.tm_min  = pev->minute;
    tm.tm_sec  = pev->second;
    time_t t   = timegm(&tm);
    // Convert to nanoseconds and add microsecond timestamp as microseconds
    timestamp_ns = (uint64_t) t * 1000000000ULL + (uint64_t) pev->timestamp * 1000ULL;
  }

  // Set head with UNIX_NS frame version
  uint16_t head = (pev->head & ~VSCP_HEADER16_FRAME_VERSION_MASK) | VSCP_HEADER16_FRAME_VERSION_UNIX_NS;

  // Always output with nanosecond timestamp
  str = vscp_str_format("%hu,%hu,%hu,%lu,,%llu,",
                        (unsigned short) head,
                        (unsigned short) pev->vscp_class,
                        (unsigned short) pev->vscp_type,
                        (unsigned long) pev->obid,
                        (unsigned long long) timestamp_ns);

  std::string strGUID;
  vscp_writeGuidToString(strGUID, pev);
  str += strGUID;
  if (pev->sizeData) {
    str += ",";

    std::string strData;
    vscp_writeDataToString(strData, pev);
    str += strData;
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getEventAsString
//

std::string
vscp_getEventAsString(const vscpEvent *pev)
{
  helperLogEntry(__func__);
  std::string str;
  if (!vscp_convertEventToString(str, pev)) {
    helperLogFailure(__func__);
  }
  return str;
}

///////////////////////////////////////////////////////////////////////////////
// convertEventExToString
//
// head,class,type,obid,datetime,timestamp,GUID,data1,data2,data3....
//

bool
vscp_convertEventExToString(std::string &str, const vscpEventEx *pex)
{
  helperLogEntry(__func__);
  vscpEvent event;
  event.pdata = nullptr;

  // Check pointer
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  vscp_convertEventExToEvent(&event, pex);
  vscp_convertEventToString(str, &event);
  if (nullptr != event.pdata) {
    delete[] event.pdata;
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getEventExAsString
//

std::string
vscp_getEventExAsString(const vscpEventEx *pex)
{
  helperLogEntry(__func__);
  std::string str;
  if (!vscp_convertEventExToString(str, pex)) {
    helperLogFailure(__func__);
  }
  return str;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_convertStringToEvent
//
// Format:
//      head,class,type,obid,datetime,timestamp,GUID,data1,data2,data3....
//
// Always converts to UNIX_NS frame format with nanosecond precision.
// If datetime is empty, the timestamp field is treated as nanoseconds since epoch.
// If datetime is present, it is converted to nanoseconds.
//

bool
vscp_convertStringToEvent(vscpEvent *pev, const std::string &strEvent)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  std::string str = strEvent;

  std::deque<std::string> tokens;
  vscp_split(tokens, str, ",");

  // Get head
  if (!tokens.empty()) {
    str = tokens.front();
    tokens.pop_front();
    pev->head = vscp_readStringValue(str);
  }
  else {
    return helperLogBoolResult(__func__, false);
  }

  // Always set UNIX_NS frame version (clear old frame version bits, set UNIX_NS)
  pev->head = (pev->head & ~VSCP_HEADER16_FRAME_VERSION_MASK) | VSCP_HEADER16_FRAME_VERSION_UNIX_NS;

  // Get Class
  if (!tokens.empty()) {
    str = tokens.front();
    tokens.pop_front();
    pev->vscp_class = vscp_readStringValue(str);
  }
  else {
    return helperLogBoolResult(__func__, false);
  }

  // Get Type
  if (!tokens.empty()) {
    str = tokens.front();
    tokens.pop_front();
    pev->vscp_type = vscp_readStringValue(str);
  }
  else {
    return helperLogBoolResult(__func__, false);
  }

  // Get OBID  -  Kept here to be compatible with receive
  if (!tokens.empty()) {
    str = tokens.front();
    tokens.pop_front();
    pev->obid = vscp_readStringValue(str);
  }
  else {
    return helperLogBoolResult(__func__, false);
  }

  // Get datetime
  std::string strDatetime;
  if (!tokens.empty()) {
    strDatetime = tokens.front();
    tokens.pop_front();
    vscp_trim(strDatetime);
  }

  // Get Timestamp
  uint64_t timestampValue = 0;
  if (!tokens.empty()) {
    str = tokens.front();
    tokens.pop_front();
    vscp_trim(str);
    if (str.length()) {
      timestampValue = strtoull(str.c_str(), nullptr, 0);
    }
  }
  else {
    return helperLogBoolResult(__func__, false);
  }

  // Process datetime and timestamp for UNIX_NS frame
  if (strDatetime.length()) {
    // Datetime present: parse it and convert to nanoseconds
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    vscp_parseISOCombined(&tm, strDatetime);
    time_t t             = timegm(&tm);
    pev->timestamp_ns = (uint64_t) t * 1000000000ULL;
    // If timestamp field has a value, it may contain subsecond info
    // (microseconds from old format) - add it as nanoseconds
    if (timestampValue > 0 && timestampValue < 1000000000ULL) {
      // Looks like microseconds or less - treat as microseconds
      pev->timestamp_ns += timestampValue * 1000ULL;
    }
  }
  else {
    // No datetime: timestamp field is the nanosecond timestamp
    if (timestampValue > 0) {
      pev->timestamp_ns = timestampValue;
    }
    else {
      // Generate current timestamp
      pev->timestamp_ns = vscp_makeTimeStampNs();
    }
  }

  // Set UNIX_NS markers
  pev->year  = 0xffff;
  pev->month = 0xff;

  // Get GUID
  std::string strGUID;
  if (!tokens.empty()) {
    strGUID = tokens.front();
    tokens.pop_front();
    vscp_setEventGuidFromString(pev, strGUID);
  }
  else {
    return helperLogBoolResult(__func__, false);
  }

  // Handle data
  pev->sizeData = 0;
  if (tokens.size() > VSCP_MAX_DATA) {
    return helperLogBoolResult(__func__, false);
  }

  char data[VSCP_MAX_DATA];
  while (!tokens.empty()) {
    str = tokens.front();
    tokens.pop_front();
    data[pev->sizeData] = vscp_readStringValue(str);
    pev->sizeData++;
  }

  // OK add in the data
  if (pev->sizeData) {
    uint8_t *pData = new uint8_t[pev->sizeData];
    if (nullptr != pData) {
      memcpy(pData, data, pev->sizeData);
      pev->pdata = pData;
    }
    else {
      return helperLogBoolResult(__func__, false);
    }
  }
  else {
    pev->pdata = nullptr;
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_convertStringToEventEx
//
// Format:
//      head,class,type,obid,timestamp,GUID,data1,data2,data3....
//

bool
vscp_convertStringToEventEx(vscpEventEx *pex, const std::string &strEvent)
{
  helperLogEntry(__func__);
  vscpEvent event = {};

  // Parse the string data
  bool rv = vscp_convertStringToEvent(&event, strEvent);
  if (rv) {
    rv = vscp_convertEventToEventEx(pex, &event);
  }

  vscp_deleteEvent(&event);

  return helperLogBoolResult(__func__, rv);
}

///////////////////////////////////////////////////////////////////////////////
// makeHtml
//
//

void
vscp_makeHtml(std::string &str)
{
  helperLogEntry(__func__);
  std::string strOriginal = str;

  str.clear();
  for (uint32_t i = 0; i < strOriginal.length(); i++) {
    if (0x0a == (unsigned char) strOriginal.at(i)) {
      str += "<br>";
    }
    else if (' ' == (unsigned char) strOriginal.at(i)) {
      str += "&nbsp;";
    }
    else if ('<' == (unsigned char) strOriginal.at(i)) {
      str += "&lt;";
    }
    else if ('>' == (unsigned char) strOriginal.at(i)) {
      str += "&gt;";
    }
    else if ('&' == (unsigned char) strOriginal.at(i)) {
      str += "&amp;";
    }
    else if ('"' == (unsigned char) strOriginal.at(i)) {
      str += "&quot;";
    }
    else if ('\'' == (unsigned char) strOriginal.at(i)) {
      str += "&apos;";
    }
    else {
      str += strOriginal.at(i);
    }
  }
}

// -----------------------------------------------------------------------------

////////////////////////////////////////////////////////////////////////////////
// vscp_getEncryptionCodeFromToken
//

uint8_t
vscp_getEncryptionCodeFromToken(std::string &token)
{
  helperLogEntry(__func__);
  uint8_t code    = 0;
  std::string str = token;
  vscp_makeUpper(str);
  vscp_trim(str);

  if (0 == vscp_strcasecmp(str.c_str(), VSCP_ENCRYPTION_TOKEN_1)) {
    code = VSCP_ENCRYPTION_AES128;
  }
  else if (0 == vscp_strcasecmp(str.c_str(), VSCP_ENCRYPTION_TOKEN_2)) {
    code = VSCP_ENCRYPTION_AES192;
  }
  else if (0 == vscp_strcasecmp(str.c_str(), VSCP_ENCRYPTION_TOKEN_3)) {
    code = VSCP_ENCRYPTION_AES256;
  }
  else {
    code = 0;
  }

  return code;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_getEncryptionTokenFromCode
//

void
vscp_getEncryptionTokenFromCode(uint8_t code, std::string &token)
{
  helperLogEntry(__func__);
  switch (code) {

    case VSCP_ENCRYPTION_NONE:
      token = VSCP_ENCRYPTION_TOKEN_0;
      break;

    case VSCP_ENCRYPTION_AES128:
      token = VSCP_ENCRYPTION_TOKEN_1;
      break;

    case VSCP_ENCRYPTION_AES192:
      token = VSCP_ENCRYPTION_TOKEN_2;
      break;

    case VSCP_ENCRYPTION_AES256:
      token = VSCP_ENCRYPTION_TOKEN_3;
      break;

    default:
      /* No encryption */
      token = VSCP_ENCRYPTION_TOKEN_0;
      break;
  }
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getFrameSizeFromEvent
//

size_t
vscp_getFrameSizeFromEvent(vscpEvent *pev)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pev) {
    return helperLogSizeResult(__func__, false);
  }

  size_t size = 1 +                                                             // Packet type
                VSCP_BINARY_PACKET_FRAME0_HEADER_LENGTH + pev->sizeData + 2; // CRC
  return helperLogSizeResult(__func__, size);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getFrameSizeFromEventEx
//

size_t
vscp_getFrameSizeFromEventEx(vscpEventEx *pex)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pex) {
    return helperLogSizeResult(__func__, false);
  }

  size_t size = 1 +                                                               // Packet type
                VSCP_BINARY_PACKET_FRAME0_HEADER_LENGTH + pex->sizeData + 2; // CRC
  return helperLogSizeResult(__func__, size);
}

////////////////////////////////////////////////////////////////////////////////
// vscp_writeEventToFrame
//
// Always writes packet format 1 (UNIX_NS frame version) with nanosecond timestamp.
// If event has original frame format (version 0), converts date/time fields to nanoseconds first.
//

bool
vscp_writeEventToFrame(uint8_t *frame, size_t len, uint8_t pkttype, const vscpEvent *pev)
{
  helperLogEntry(__func__);
  // Check pointers
  if (nullptr == frame) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  // Can't have data size with invalid data pointer
  if (pev->sizeData && (nullptr == pev->pdata)) {
    return helperLogBoolResult(__func__, false);
  }

  // Always write packet format 1 - UNIX_NS nanosecond timestamp
  size_t calcSize = 1 +                                                             // Packet type
                    VSCP_BINARY_PACKET_FRAME0_HEADER_LENGTH + pev->sizeData + 2; // CRC

  if (len < calcSize) {
    return helperLogBoolResult(__func__, false);
  }

  // Determine the nanosecond timestamp to use
  uint64_t timestamp_ns;
  uint16_t frameVersion = pev->head & VSCP_HEADER16_FRAME_VERSION_MASK;

  if (VSCP_HEADER16_FRAME_VERSION_UNIX_NS == frameVersion) {
    // Already has nanosecond timestamp
    timestamp_ns = pev->timestamp_ns;
  }
  else {
    // Original frame format - convert date/time fields to nanoseconds
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = pev->year - 1900;
    tm.tm_mon  = pev->month - 1;
    tm.tm_mday = pev->day;
    tm.tm_hour = pev->hour;
    tm.tm_min  = pev->minute;
    tm.tm_sec  = pev->second;
    time_t t   = timegm(&tm);
    // Convert to nanoseconds and add microsecond timestamp as microseconds
    timestamp_ns = (uint64_t) t * 1000000000ULL + (uint64_t) pev->timestamp * 1000ULL;
  }

  // Frame type - set packet type 1 in upper nibble
  frame[VSCP_BINARY_PACKET_FRAME0_POS_PKTTYPE] = (pkttype & 0x0f) | (VSCP_MULTICAST_TYPE_EVENT1 << 4);

  // Header - set frame version bit to UNIX_NS
  uint16_t head = (pev->head & ~VSCP_HEADER16_FRAME_VERSION_MASK) | VSCP_HEADER16_FRAME_VERSION_UNIX_NS;
  frame[VSCP_BINARY_PACKET_FRAME0_POS_HEAD_MSB] = (head >> 8) & 0xff;
  frame[VSCP_BINARY_PACKET_FRAME0_POS_HEAD_LSB] = head & 0xff;

  // 8-byte nanosecond timestamp
  frame[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP]     = (timestamp_ns >> 56) & 0xff;
  frame[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP + 1] = (timestamp_ns >> 48) & 0xff;
  frame[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP + 2] = (timestamp_ns >> 40) & 0xff;
  frame[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP + 3] = (timestamp_ns >> 32) & 0xff;
  frame[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP + 4] = (timestamp_ns >> 24) & 0xff;
  frame[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP + 5] = (timestamp_ns >> 16) & 0xff;
  frame[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP + 6] = (timestamp_ns >> 8) & 0xff;
  frame[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP + 7] = timestamp_ns & 0xff;

  // Reserved bytes (set to 0)
  frame[VSCP_BINARY_PACKET_FRAME1_POS_RESERVED1] = 0;
  frame[VSCP_BINARY_PACKET_FRAME1_POS_RESERVED2] = 0;
  frame[VSCP_BINARY_PACKET_FRAME1_POS_RESERVED3] = 0;

  // Class
  frame[VSCP_BINARY_PACKET_FRAME0_POS_CLASS_MSB] = (pev->vscp_class >> 8) & 0xff;
  frame[VSCP_BINARY_PACKET_FRAME0_POS_CLASS_LSB] = pev->vscp_class & 0xff;

  // Type
  frame[VSCP_BINARY_PACKET_FRAME0_POS_TYPE_MSB] = (pev->vscp_type >> 8) & 0xff;
  frame[VSCP_BINARY_PACKET_FRAME0_POS_TYPE_LSB] = pev->vscp_type & 0xff;

  // GUID
  memcpy(frame + VSCP_BINARY_PACKET_FRAME0_POS_GUID, pev->GUID, 16);

  // Size
  frame[VSCP_BINARY_PACKET_FRAME0_POS_SIZE_MSB] = (pev->sizeData >> 8) & 0xff;
  frame[VSCP_BINARY_PACKET_FRAME0_POS_SIZE_LSB] = pev->sizeData & 0xff;

  // Data
  if (pev->sizeData) {
    memcpy(frame + VSCP_BINARY_PACKET_FRAME0_POS_DATA, pev->pdata, pev->sizeData);
  }

  // Calculate CRC
  crc framecrc = crcFast((unsigned char const *) frame + 1, VSCP_BINARY_PACKET_FRAME0_HEADER_LENGTH + pev->sizeData);

  // CRC
  frame[1 + VSCP_BINARY_PACKET_FRAME0_HEADER_LENGTH + pev->sizeData]     = (framecrc >> 8) & 0xff;
  frame[1 + VSCP_BINARY_PACKET_FRAME0_HEADER_LENGTH + pev->sizeData + 1] = framecrc & 0xff;

#if 0
    printf("CRC1 %02X %02X\n",
                frame[ 1 + VSCP_BINARY_PACKET_FRAME0_HEADER_LENGTH + pev->sizeData ],
                frame[ 1 + VSCP_BINARY_PACKET_FRAME0_HEADER_LENGTH + pev->sizeData + 1 ] );
    printf("CRC2 %02X %02X\n",
                ( framecrc >> 8 ) & 0xff,
                framecrc & 0xff );
    crc nnnn = crcFast( frame+1,
                            VSCP_BINARY_PACKET_FRAME0_HEADER_LENGTH +
                            pev->sizeData );
    printf("CRC3 %02X %02X\n",
                ( nnnn >> 8 ) & 0xff,
                nnnn & 0xff );
    printf("--------------------------------\n");
#endif

  return true;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_writeEventExToFrame
//

bool
vscp_writeEventExToFrame(uint8_t *frame, size_t len, uint8_t pkttype, const vscpEventEx *pex)
{
  helperLogEntry(__func__);
  vscpEvent *pev;

  if (!vscp_newEvent(&pev)) { return helperLogBoolResult(__func__, false); }
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  pev->pdata = nullptr;

  // Check pointer (rest is checked in vscp_convertEventExToEvent)
  if (nullptr == pex) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  // Convert eventEx to event
  if (!vscp_convertEventExToEvent(pev, pex)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  if (!vscp_writeEventToFrame(frame, len, pkttype, pev)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }
  vscp_deleteEvent_v2(&pev);

  return true;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_getEventFromFrame
//
// Handles both packet format 0 (original) and packet format 1 (UNIX_NS nanosecond timestamp).
//

bool
vscp_getEventFromFrame(vscpEvent *pev, const uint8_t *buf, size_t len)
{
  helperLogEntry(__func__);
  // Check pointers
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == buf) {
    return helperLogBoolResult(__func__, false);
  }

  // Get packet type from upper nibble
  // The whole header (incl. the size field) and the CRC must be present
  // before any of it is read. Received frames come from the network.
  if (len < (size_t) (1 + VSCP_BINARY_PACKET_FRAME0_HEADER_LENGTH + 2)) {
    return helperLogBoolResult(__func__, false);
  }

  // Never accept more data than an event can hold
  if (((((uint16_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_SIZE_MSB] << 8) + buf[VSCP_BINARY_PACKET_FRAME0_POS_SIZE_LSB])) >
      VSCP_LEVEL2_MAXDATA) {
    return helperLogBoolResult(__func__, false);
  }

  uint8_t pktType = GET_VSCP_BINARY_PACKET_TYPE(buf[0]);

  if (VSCP_MULTICAST_TYPE_EVENT1 == pktType) {
    // Packet format 1 - UNIX_NS nanosecond timestamp
    //  0           Packet type & encryption settings
    //  1           HEAD MSB
    //  2           HEAD LSB
    //  3-10        Timestamp nanoseconds (8 bytes)
    //  11-13       Reserved
    //  14          CLASS MSB
    //  15          CLASS LSB
    //  16          TYPE MSB
    //  17          TYPE LSB
    //  18 - 33     ORIGINATING GUID
    //  34          DATA SIZE MSB
    //  35          DATA SIZE LSB
    //  36 - n      data limited to max 512 - 25 = 487 bytes
    //  len - 2     CRC MSB
    //  len - 1     CRC LSB

    size_t calcFrameSize = 1 +                                       // packet type & encryption
                           VSCP_BINARY_PACKET_FRAME0_HEADER_LENGTH + // header
                           2 +                                       // CRC
                           ((uint16_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_SIZE_MSB] << 8) +
                           buf[VSCP_BINARY_PACKET_FRAME0_POS_SIZE_LSB];

    // The buffer must hold a frame
    if (len < calcFrameSize)
      return helperLogBoolResult(__func__, false);

    crc crcFrame = ((uint16_t) buf[calcFrameSize - 2] << 8) + buf[calcFrameSize - 1];

    // CRC check (only if not disabled)
    crc crcnew;
    if (!((buf[VSCP_BINARY_PACKET_FRAME0_POS_HEAD_LSB] & VSCP_HEADER_NO_CRC) &&
          (VSCP_NOCRC_CALC_DUMMY_CRC == crcFrame))) {
      // Calculate & check CRC
      crcnew = crcFast((unsigned char const *) buf + 1, (int) calcFrameSize - 1);
      // CRC is zero if calculated over itself
      if (crcnew) {
        return helperLogBoolResult(__func__, false);
      }
    }

    pev->sizeData =
      ((uint16_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_SIZE_MSB] << 8) + buf[VSCP_BINARY_PACKET_FRAME0_POS_SIZE_LSB];

    // Allocate data
    if (pev->sizeData) {
      if (nullptr == (pev->pdata = new uint8_t[pev->sizeData])) {
        return helperLogBoolResult(__func__, false);
      }
      // copy in data
      memcpy(pev->pdata, buf + VSCP_BINARY_PACKET_FRAME0_POS_DATA, pev->sizeData);
    }
    else {
      pev->pdata = nullptr;
    }

    // Head
    pev->head =
      ((uint16_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_HEAD_MSB] << 8) + buf[VSCP_BINARY_PACKET_FRAME0_POS_HEAD_LSB];

    // Copy in GUID
    memcpy(pev->GUID, buf + VSCP_BINARY_PACKET_FRAME0_POS_GUID, 16);

    // Set CRC
    pev->crc = crcFrame;

    // Set nanosecond timestamp
    pev->timestamp_ns = ((uint64_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP] << 56) +
                           ((uint64_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP + 1] << 48) +
                           ((uint64_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP + 2] << 40) +
                           ((uint64_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP + 3] << 32) +
                           ((uint64_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP + 4] << 24) +
                           ((uint64_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP + 5] << 16) +
                           ((uint64_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP + 6] << 8) +
                           buf[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP + 7];

    // If timestamp is zero, set it
    if (0 == pev->timestamp_ns) {
      pev->timestamp_ns = vscp_makeTimeStampNs();
    }

    // Set UNIX_NS markers for year/month
    pev->year  = 0xffff;
    pev->month = 0xff;

    // VSCP Class
    pev->vscp_class =
      ((uint16_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_CLASS_MSB] << 8) + buf[VSCP_BINARY_PACKET_FRAME0_POS_CLASS_LSB];

    // VSCP Type
    pev->vscp_type =
      ((uint16_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_TYPE_MSB] << 8) + buf[VSCP_BINARY_PACKET_FRAME0_POS_TYPE_LSB];
  }
  else {
    // Packet format 0 - Original with microsecond timestamp and datetime fields
    //  0           Packet type & encryption settings
    //  1           HEAD MSB
    //  2           HEAD LSB
    //  3           Timestamp microseconds MSB
    //  4           Timestamp microseconds
    //  5           Timestamp microseconds
    //  6           Timestamp microseconds LSB
    //  7           Year MSB
    //  8           Year LSB
    //  9           Month
    //  10          Day
    //  11          Hour
    //  12          Minute
    //  13          Second
    //  14          CLASS MSB
    //  15          CLASS LSB
    //  16          TYPE MSB
    //  17          TYPE LSB
    //  18 - 33     ORIGINATING GUID
    //  34          DATA SIZE MSB
    //  35          DATA SIZE LSB
    //  36 - n      data limited to max 512 - 25 = 487 bytes
    //  len - 2     CRC MSB
    //  len - 1     CRC LSB
    // if encrypted with AES128/192/256 16.bytes IV here.

    size_t calcFrameSize = 1 +                                       // packet type & encryption
                           VSCP_BINARY_PACKET_FRAME0_HEADER_LENGTH + // header
                           2 +                                       // CRC
                           ((uint16_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_SIZE_MSB] << 8) +
                           buf[VSCP_BINARY_PACKET_FRAME0_POS_SIZE_LSB];

    // The buffer must hold a frame
    if (len < calcFrameSize)
      return helperLogBoolResult(__func__, false);

    crc crcFrame = ((uint16_t) buf[calcFrameSize - 2] << 8) + buf[calcFrameSize - 1];

    // CRC check (only if not disabled)
    crc crcnew;
    if (!((buf[VSCP_BINARY_PACKET_FRAME0_POS_HEAD_LSB] & VSCP_HEADER_NO_CRC) &&
          (VSCP_NOCRC_CALC_DUMMY_CRC == crcFrame))) {
      // Calculate & check CRC
      crcnew = crcFast((unsigned char const *) buf + 1, (int) calcFrameSize - 1);
      // CRC is zero if calculated over itself
      if (crcnew) {
        return helperLogBoolResult(__func__, false);
      }
    }

    pev->sizeData =
      ((uint16_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_SIZE_MSB] << 8) + buf[VSCP_BINARY_PACKET_FRAME0_POS_SIZE_LSB];

    // Allocate data
    if (pev->sizeData) {
      if (nullptr == (pev->pdata = new uint8_t[pev->sizeData])) {
        return helperLogBoolResult(__func__, false);
      }
      // copy in data
      memcpy(pev->pdata, buf + VSCP_BINARY_PACKET_FRAME0_POS_DATA, pev->sizeData);
    }
    else {
      pev->pdata = nullptr;
    }

    // Head
    pev->head =
      ((uint16_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_HEAD_MSB] << 8) + buf[VSCP_BINARY_PACKET_FRAME0_POS_HEAD_LSB];

    // Copy in GUID
    memcpy(pev->GUID, buf + VSCP_BINARY_PACKET_FRAME0_POS_GUID, 16);

    // Set CRC
    pev->crc = crcFrame;

    // Set timestamp
    pev->timestamp = ((uint32_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP] << 24) +
                        ((uint32_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP + 1] << 16) +
                        ((uint32_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP + 2] << 8) +
                        buf[VSCP_BINARY_PACKET_FRAME0_POS_TIMESTAMP + 3];

    // If timestamp is zero, set it
    if (0 == pev->timestamp) {
      pev->timestamp = vscp_makeTimeStamp();
    }

    // Date/time
    pev->year =
      ((uint16_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_YEAR_MSB] << 8) + buf[VSCP_BINARY_PACKET_FRAME0_POS_YEAR_LSB];
    pev->month  = buf[VSCP_BINARY_PACKET_FRAME0_POS_MONTH];
    pev->day    = buf[VSCP_BINARY_PACKET_FRAME0_POS_DAY];
    pev->hour   = buf[VSCP_BINARY_PACKET_FRAME0_POS_HOUR];
    pev->minute = buf[VSCP_BINARY_PACKET_FRAME0_POS_MINUTE];
    pev->second = buf[VSCP_BINARY_PACKET_FRAME0_POS_SECOND];

    // If date/time field is zero set GMT now
    if ((0 == pev->year) && (0 == pev->month) && (0 == pev->day) && (0 == pev->hour) &&
        (0 == pev->minute) && (0 == pev->second)) {

      time_t rawtime;
      struct tm *ptm;

      time(&rawtime);
#ifdef WIN32
      ptm = gmtime(&rawtime);
#else
      struct tm tbuf;
      ptm = gmtime_r(&rawtime, &tbuf);
#endif

      pev->year   = ptm->tm_year + 1900;
      pev->month  = ptm->tm_mon + 1;
      pev->day    = ptm->tm_mday;
      pev->hour   = ptm->tm_hour;
      pev->minute = ptm->tm_min;
      pev->second = ptm->tm_sec;
    }

    // VSCP Class
    pev->vscp_class =
      ((uint16_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_CLASS_MSB] << 8) + buf[VSCP_BINARY_PACKET_FRAME0_POS_CLASS_LSB];

    // VSCP Type
    pev->vscp_type =
      ((uint16_t) buf[VSCP_BINARY_PACKET_FRAME0_POS_TYPE_MSB] << 8) + buf[VSCP_BINARY_PACKET_FRAME0_POS_TYPE_LSB];
  }

  // obid - set to zero so interface fill it in
  pev->obid = 0;

  return true;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_getEventExFromFrame
//
// Handles both packet format 0 (original) and packet format 1 (UNIX_NS nanosecond timestamp).
//

bool
vscp_getEventExFromFrame(vscpEventEx *pex, const uint8_t *frame, size_t len)
{
  helperLogEntry(__func__);
  // Check pointer
  if (nullptr == pex) {
    return helperLogBoolResult(__func__, false);
  }

  vscpEvent *pev = nullptr;
  if (!vscp_newEvent(&pev)) { return helperLogBoolResult(__func__, false); }
  if (nullptr == pev) {
    return helperLogBoolResult(__func__, false);
  }
  pev->pdata = nullptr;

  if (!vscp_getEventFromFrame(pev, frame, len)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  // Convert event to eventEx
  if (!vscp_convertEventToEventEx(pex, pev)) {
    vscp_deleteEvent_v2(&pev);
    return helperLogBoolResult(__func__, false);
  }

  vscp_deleteEvent_v2(&pev);
  return true;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_writeCommandToFrame
//
// This function writes a command to a frame
//

int
vscp_writeCommandToFrame(uint8_t *frame, size_t len, uint16_t command, const uint8_t *arg, size_t arg_len)
{
  helperLogEntry(__func__);
  // Check pointers
  if (NULL == frame) {
    return helperLogStatusResult(__func__, VSCP_ERROR_PARAMETER);
  }

  if (NULL == arg && arg_len) {
    return helperLogStatusResult(__func__, VSCP_ERROR_PARAMETER);
  }

  size_t calcSize = 1 +       // Packet type
                    2 +       // Command
                    arg_len + // Arguments
                    2;        // CRC

  if (len < calcSize) {
    return helperLogStatusResult(__func__, VSCP_ERROR_BUFFER_TO_SMALL);
  }

  // Set packet type for command
  frame[0] = VSCP_BINARY_PACKET_TYPE_COMMAND | VSCP_ENCRYPTION_NONE;

  // Command
  frame[1] = (command >> 8) & 0xff;
  frame[2] = command & 0xff;

  // Arguments
  if (arg_len) {
    memcpy(frame + 3, arg, arg_len);
  }

  // Calculate CRC
  crc framecrc = crcFast((unsigned char const *) frame + 1, (int) calcSize - 3);

  // CRC
  frame[calcSize - 2] = (framecrc >> 8) & 0xff;
  frame[calcSize - 1] = framecrc & 0xff;

  return VSCP_ERROR_SUCCESS;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_writeReplyToFrame
//
// This function writes a reply to a frame
//

int
vscp_writeReplyToFrame(uint8_t *frame,
                             size_t len,
                             uint16_t command,
                             uint16_t error,
                             const uint8_t *arg,
                             size_t arg_len)
{
  helperLogEntry(__func__);
  // Check pointers
  if (NULL == frame) {
    return helperLogStatusResult(__func__, VSCP_ERROR_PARAMETER);
  }

  if (NULL == arg && arg_len) {
    return helperLogStatusResult(__func__, VSCP_ERROR_PARAMETER);
  }

  size_t calcSize = 1 +       // Packet type
                    2 +       // Command
                    2 +       // Error
                    arg_len + // Arguments
                    2;        // CRC

  if (len < calcSize) {
    return helperLogStatusResult(__func__, VSCP_ERROR_BUFFER_TO_SMALL);
  }

  // Set packet type for reply
  frame[0] = VSCP_BINARY_PACKET_TYPE_RESPONSE | VSCP_ENCRYPTION_NONE;

  // Command
  frame[1] = (command >> 8) & 0xff;
  frame[2] = command & 0xff;

  // Error
  frame[3] = (error >> 8) & 0xff;
  frame[4] = error & 0xff;

  // Arguments
  if (arg_len) {
    memcpy(frame + 5, arg, arg_len);
  }

  // Calculate CRC
  crc framecrc = crcFast((unsigned char const *) frame + 1, (int) calcSize - 3);

  // CRC
  frame[calcSize - 2] = (framecrc >> 8) & 0xff;
  frame[calcSize - 1] = framecrc & 0xff;

  return VSCP_ERROR_SUCCESS;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_getBootLoaderDescription
//

const char *
vscp_getBootLoaderDescription(uint8_t code)
{
  helperLogEntry(__func__);
  switch (code) {
    case VSCP_BOOTLOADER_VSCP:
      return "VSCP boot loader algorithm";
    case VSCP_BOOTLOADER_PIC1:
      return "PIC algorithm 0";
    case VSCP_BOOTLOADER_AVR1:
      return "AVR algorithm 0";
    case VSCP_BOOTLOADER_NXP1:
      return "NXP/Philips/Freescale algorithm 0";
    case VSCP_BOOTLOADER_ST:
      return "ST STR algorithm 0";
    case VSCP_BOOTLOADER_FREESCALE:
      return "Freescale Kinetics algorithm 0";
    case VSCP_BOOTLOADER_ESP:
      return "Espressif algorithm 0";
    case VSCP_BOOTLOADER_USER0:
      return "Used defined bootloader 0";
    case VSCP_BOOTLOADER_USER1:
      return "Used defined bootloader 1";
    case VSCP_BOOTLOADER_USER2:
      return "Used defined bootloader 2";
    case VSCP_BOOTLOADER_USER3:
      return "Used defined bootloader 3";
    case VSCP_BOOTLOADER_USER4:
      return "Used defined bootloader 4";
    case VSCP_BOOTLOADER_USER5:
      return "Used defined bootloader 5";
    case VSCP_BOOTLOADER_USER6:
      return "Used defined bootloader 6";
    case VSCP_BOOTLOADER_USER7:
      return "Used defined bootloader 7";
    case VSCP_BOOTLOADER_USER8:
      return "Used defined bootloader 8";
    case VSCP_BOOTLOADER_USER9:
      return "Used defined bootloader 9";
    case VSCP_BOOTLOADER_USER10:
      return "Used defined bootloader 10";
    case VSCP_BOOTLOADER_USER11:
      return "Used defined bootloader 11";
    case VSCP_BOOTLOADER_USER12:
      return "Used defined bootloader 12";
    case VSCP_BOOTLOADER_USER13:
      return "Used defined bootloader 13";
    case VSCP_BOOTLOADER_USER14:
      return "Used defined bootloader 14";
    case VSCP_BOOTLOADER_USER15:
      return "No bootloader available";
    default:
      return "Unknown.";
  }
}

///////////////////////////////////////////////////////////////////////////////
// vscp_setFrameEncryptionUseOpenSSL
//

void
vscp_setFrameEncryptionUseOpenSSL(bool bEnable)
{
  helperLogEntry(__func__);
  g_vscp_use_openssl_frame_crypto.store(bEnable);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getFrameEncryptionUseOpenSSL
//

bool
vscp_getFrameEncryptionUseOpenSSL(void)
{
  helperLogEntry(__func__);
  return g_vscp_use_openssl_frame_crypto.load();
}

///////////////////////////////////////////////////////////////////////////////
// vscp_encryptFrame
//

size_t
vscp_encryptFrame(uint8_t *output,
                  uint8_t *input,
                  size_t len,
                  const uint8_t *key,
                  const uint8_t *iv,
                  uint8_t nAlgorithm)
{
  helperLogEntry(__func__);
  if (vscp_getFrameEncryptionUseOpenSSL()) {
    return helperLogSizeResult(__func__, vscp_encryptFrameOpenSSL(output, input, len, key, iv, nAlgorithm));
  }

  uint8_t generated_iv[16];

  // Check pointers
  if (nullptr == output) {
    return helperLogSizeResult(__func__, 0);
  }

  if (nullptr == input) {
    return helperLogSizeResult(__func__, 0);
  }

  if (!len) {
    return helperLogSizeResult(__func__, 0);
  }

  nAlgorithm = vscp_resolveFrameCryptoAlgorithm(nAlgorithm, input);
  // If no encryption needed - return
  if (VSCP_ENCRYPTION_NONE == nAlgorithm) {
    memmove(output, input, len);
    output[0] &= 0xf0;
    return len;
  }

  if (nullptr == key || nullptr == vscp_getOpenSslCipherFromAlgorithm(nAlgorithm)) {
    return helperLogSizeResult(__func__, 0);
  }

  std::vector<uint8_t> plaintext;
  if (!vscp_pkcs7Pad(input + 1, len - 1, plaintext)) {
    return helperLogSizeResult(__func__, 0);
  }
  size_t padlen = plaintext.size();

  // The packet type is always unencrypted.
  output[0] = (input[0] & 0xf0) | nAlgorithm;

  // If iv is not give it should be generated
  if (nullptr == iv) {
    // OpenSSL CSPRNG (see vscp_getEncryptionIv)
    if (1 != RAND_bytes(generated_iv, 16)) {
      return helperLogSizeResult(__func__, 0);
    }
  }
  else {
    memcpy(generated_iv, iv, 16);
  }

  switch (nAlgorithm) {

    case VSCP_ENCRYPTION_AES192:
      AES_CBC_encrypt_buffer(AES192,
                             output + 1,
                             plaintext.data(),
                             (uint32_t) padlen,
                             key,
                             (const uint8_t *) generated_iv);
      // Append iv
      memcpy(output + 1 + padlen, generated_iv, 16);
      padlen += 16;
      break;

    case VSCP_ENCRYPTION_AES256:
      AES_CBC_encrypt_buffer(AES256,
                             output + 1,
                             plaintext.data(),
                             (uint32_t) padlen,
                             key,
                             (const uint8_t *) generated_iv);
      // Append iv
      memcpy(output + 1 + padlen, generated_iv, 16);
      padlen += 16;
      break;

    case VSCP_ENCRYPTION_AES128:
      AES_CBC_encrypt_buffer(AES128,
                             output + 1,
                             plaintext.data(),
                             (uint32_t) padlen,
                             key,
                             (const uint8_t *) generated_iv);
      // Append iv
      memcpy(output + 1 + padlen, generated_iv, 16);
      padlen += 16;
      break;

    default:
      return helperLogSizeResult(__func__, 0);
  }

  padlen++; // Count packet type byte

  return padlen;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_decryptFrame
//

bool
vscp_decryptFrame(uint8_t *output,
                  uint8_t *input,
                  size_t len,
                  const uint8_t *key,
                  const uint8_t *iv,
                  uint8_t nAlgorithm)
{
  helperLogEntry(__func__);
  if (vscp_getFrameEncryptionUseOpenSSL()) {
    return helperLogBoolResult(__func__, vscp_decryptFrameOpenSSL(output, input, len, key, iv, nAlgorithm));
  }

  uint8_t appended_iv[16];
  size_t real_len = len;

  // Check pointers
  if (nullptr == output) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == input) {
    return helperLogBoolResult(__func__, false);
  }

  if (!len) {
    return helperLogBoolResult(__func__, false);
  }

  nAlgorithm = vscp_resolveFrameCryptoAlgorithm(nAlgorithm, input);
  if (VSCP_ENCRYPTION_NONE == nAlgorithm) {
    if (!vscp_validFrameCrc(input, len)) {
      return helperLogBoolResult(__func__, false);
    }
    memmove(output, input, len);
    return true;
  }
  if (nullptr == key) {
    return helperLogBoolResult(__func__, false);
  }

  // If iv is not given it should be fetched from the end of input (last 16
  // bytes)
  if (nullptr == iv) {
    if (len < 1 + 16 + 16) {
      return helperLogBoolResult(__func__, false);
    }
    memcpy(appended_iv, (input + len - 16), 16);
    real_len -= 16; // Adjust frame length accordingly
  }
  else {
    memcpy(appended_iv, iv, 16);
  }

  if ((real_len < 1 + 16) || ((real_len - 1) % 16)) {
    return helperLogBoolResult(__func__, false);
  }

  // Preserve packet type which always is un-encrypted
  output[0] = input[0];

  // The internal CBC implementation needs the previous ciphertext block intact.
  std::vector<uint8_t> ciphertext;
  uint8_t *encrypted = input + 1;
  if (output == input) {
    ciphertext.assign(input + 1, input + real_len);
    encrypted = ciphertext.data();
  }

  switch (nAlgorithm) {

    case VSCP_ENCRYPTION_AES256:
      AES_CBC_decrypt_buffer(AES256,
                             output + 1,
                             encrypted,
                             (uint32_t) real_len - 1,
                             key,
                             (const uint8_t *) appended_iv);
      break;

    case VSCP_ENCRYPTION_AES192:
      AES_CBC_decrypt_buffer(AES192,
                             output + 1,
                             encrypted,
                             (uint32_t) real_len - 1,
                             key,
                             (const uint8_t *) appended_iv);
      break;

    case VSCP_ENCRYPTION_AES128:
      AES_CBC_decrypt_buffer(AES128,
                             output + 1,
                             encrypted,
                             (uint32_t) real_len - 1,
                             key,
                             (const uint8_t *) appended_iv);
      break;

    default:
      return helperLogBoolResult(__func__, false);
  }

  return helperLogBoolResult(__func__, vscp_validateDecryptedFrame(output, real_len));
}

////////////////////////////////////////////////////////////////
// vscp_frameHmac
//
static bool
vscp_frameHmac(uint8_t *digest, const uint8_t *frame, size_t len, const uint8_t *key)
{
  helperLogEntry(__func__);
  // Reconstruct the unique version 1 prefix; its length includes the tag.
  const uint16_t word = 0x2000 | static_cast<uint16_t>(len + 16);
  std::vector<uint8_t> authenticated = {0x55, static_cast<uint8_t>(word >> 8), static_cast<uint8_t>(word)};
  authenticated.insert(authenticated.end(), frame, frame + len);
  unsigned int digest_len = 0;
  return helperLogBoolResult(__func__, HMAC(EVP_sha256(), key, 32, authenticated.data(), authenticated.size(), digest, &digest_len) &&
         digest_len == 32);
}

////////////////////////////////////////////////////////////////
// vscp_encryptFrameV1
//
size_t
vscp_encryptFrameV1(uint8_t *output,
                    size_t capacity,
                    const uint8_t *input,
                    size_t len,
                    const uint8_t *key,
                    const uint8_t *hmacKey,
                    const uint8_t *iv,
                    uint8_t nAlgorithm)
{
  helperLogEntry(__func__);
  if (!output || !input || !key || !hmacKey || len < 5 || len > 0x1fff) {
    return helperLogSizeResult(__func__, 0);
  }
  nAlgorithm = vscp_resolveFrameCryptoAlgorithm(nAlgorithm, input);
  const EVP_CIPHER *cipher = vscp_getOpenSslCipherFromAlgorithm(nAlgorithm);
  if (!cipher) {
    return helperLogSizeResult(__func__, 0);
  }
  const size_t ciphertext_len = ((len - 1) / 16 + 1) * 16;
  const size_t wire_len = 1 + ciphertext_len + 32;
  if (capacity < wire_len || wire_len > 0x1fff) {
    return helperLogSizeResult(__func__, 0);
  }
  uint8_t generated_iv[16];
  if (iv) {
    memcpy(generated_iv, iv, sizeof(generated_iv));
  }
  else if (RAND_bytes(generated_iv, sizeof(generated_iv)) != 1) {
    return helperLogSizeResult(__func__, 0);
  }
  std::vector<uint8_t> padded;
  if (!vscp_pkcs7Pad(input + 1, len - 1, padded)) {
    return helperLogSizeResult(__func__, 0);
  }
  std::vector<uint8_t> frame(wire_len);
  frame[0] = (input[0] & 0xf0) | nAlgorithm;
  if (!vscp_evpEncryptBuffer(cipher, frame.data() + 1, padded.data(), padded.size(), key, generated_iv)) {
    return helperLogSizeResult(__func__, 0);
  }
  memcpy(frame.data() + 1 + ciphertext_len, generated_iv, 16);
  uint8_t digest[32];
  if (!vscp_frameHmac(digest, frame.data(), wire_len - 16, hmacKey)) {
    return helperLogSizeResult(__func__, 0);
  }
  memcpy(frame.data() + wire_len - 16, digest, 16);
  memmove(output, frame.data(), wire_len);
  return wire_len;
}

////////////////////////////////////////////////////////////////
// vscp_decryptFrameV1
//
size_t
vscp_decryptFrameV1(uint8_t *output,
                    size_t capacity,
                    const uint8_t *input,
                    size_t len,
                    const uint8_t *key,
                    const uint8_t *hmacKey)
{
  helperLogEntry(__func__);
  if (!output || !input || !key || !hmacKey || len < 49 || len > 0x1fff || (len - 33) % 16) {
    return helperLogSizeResult(__func__, 0);
  }
  const EVP_CIPHER *cipher = vscp_getOpenSslCipherFromAlgorithm(input[0] & 0x0f);
  if (!cipher) {
    return helperLogSizeResult(__func__, 0);
  }
  uint8_t digest[32];
  if (!vscp_frameHmac(digest, input, len - 16, hmacKey) ||
      CRYPTO_memcmp(digest, input + len - 16, 16) != 0) {
    return helperLogSizeResult(__func__, 0);
  }
  size_t payload_len = len - 33;
  std::vector<uint8_t> plaintext(1 + payload_len);
  plaintext[0] = input[0];
  if (!vscp_evpDecryptBuffer(cipher, plaintext.data() + 1, input + 1, payload_len, key, input + len - 32) ||
      !vscp_pkcs7Unpad(plaintext.data() + 1, payload_len) ||
      !vscp_validFrameCrc(plaintext.data(), payload_len + 1) || capacity < payload_len + 1) {
    OPENSSL_cleanse(plaintext.data(), plaintext.size());
    return helperLogSizeResult(__func__, 0);
  }
  memmove(output, plaintext.data(), payload_len + 1);
  OPENSSL_cleanse(plaintext.data(), plaintext.size());
  return payload_len + 1;
}

///////////////////////////////////////////////////////////////////////////
//                           Password/key handling
///////////////////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////////////////////////
// vscp_md5
//

void
vscp_md5(char *digest, const unsigned char *buf, size_t len)
{
  helperLogEntry(__func__);
  unsigned char hash[16];

  md5_state_s pms;

  vscpmd5_init(&pms);
  vscpmd5_append(&pms, buf, len);
  vscpmd5_finish(&pms, hash);
  vscp_byteArray2HexStr(digest, hash, sizeof(hash));
}

///////////////////////////////////////////////////////////////////////////////
// vscp_byteArray2HexStr
//
// Stringify binary data. Output buffer must be twice as big as input,
// because each byte takes 2 bytes in string representation
//

void
vscp_byteArray2HexStr(char *to, const unsigned char *p, size_t len)
{
  helperLogEntry(__func__);
  static const char *hex = "0123456789abcdef";

  for (; len--; p++) {
    *to++ = hex[p[0] >> 4];
    *to++ = hex[p[0] & 0x0f];
  }

  *to = '\0';
}

// ----------------------------------------------------------------------------

////////////////////////////////////////////////////////////////
// readHexChar
//
static bool
readHexChar(char input, uint8_t &value)
{
  helperLogEntry(__func__);
  if (input >= '0' && input <= '9') {
    value = input - '0';
    return true;
  }
  if (input >= 'A' && input <= 'F') {
    value = input - 'A' + 10;
    return true;
  }
  if (input >= 'a' && input <= 'f') {
    value = input - 'a' + 10;
    return true;
  }
  helperLogFailure(__func__);
  return false;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_hexStr2ByteArray
//

size_t
vscp_hexStr2ByteArray(uint8_t *array, size_t size, const char *hexstr)
{
  helperLogEntry(__func__);
  size_t cnt       = 0;
  const char *phex = hexstr;

  if ((nullptr == array) || (nullptr == hexstr)) {
    return 0;
  }

  // Stops at the first non hex character (this used to throw an exception
  // that most callers did not catch). The return value tells how many
  // bytes were converted.
  while ((cnt < size) && *(phex + 2 * cnt) && *(phex + 2 * cnt + 1)) {
    uint8_t high, low;
    if (!readHexChar(*(phex + 2 * cnt), high) || !readHexChar(*(phex + 2 * cnt + 1), low)) {
      break;
    }
    *(array + cnt) = (uint8_t) ((high << 4) + low);
    cnt++;
  }

  return cnt;
}

////////////////////////////////////////////////////////////////////////////////
// vscp_getHashPasswordComponents
//

bool
vscp_getHashPasswordComponents(uint8_t *pSalt, uint8_t *pHash, const std::string &stored_pw)
{
  helperLogEntry(__func__);
  std::string strSalt;
  std::string strHash;

  // Check pointers
  if (nullptr == pSalt) {
    return helperLogBoolResult(__func__, false);
  }

  if (nullptr == pHash) {
    return helperLogBoolResult(__func__, false);
  }

  std::deque<std::string> tokens;
  vscp_split(tokens, stored_pw, ";");
  if (2 != tokens.size()) {
    return helperLogBoolResult(__func__, false);
  }

  strSalt = tokens.front();
  tokens.pop_front();
  vscp_trim(strSalt);
  if ((32 != strSalt.length()) || (16 != vscp_hexStr2ByteArray(pSalt, 16, strSalt.c_str()))) {
    return helperLogBoolResult(__func__, false);
  }

  strHash = tokens.front();
  tokens.pop_front();
  vscp_trim(strHash);
  if ((64 != strHash.length()) || (32 != vscp_hexStr2ByteArray(pHash, 32, strHash.c_str()))) {
    return helperLogBoolResult(__func__, false);
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getSalt
//

bool
vscp_getSalt(uint8_t *buf, size_t len)
{
  helperLogEntry(__func__);
  // All bytes must come from the CSPRNG (a partial read used to pass)
  if ((nullptr == buf) || (len > (size_t) INT_MAX) || (1 != RAND_bytes(buf, (int) len))) {
    return helperLogBoolResult(__func__, false);
  }
  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getSaltHex
//

bool
vscp_getSaltHex(std::string &strSalt, size_t len)
{
  helperLogEntry(__func__);
  if (len) {
    uint8_t *pbuf = new uint8_t[len];
    if ((len > (size_t) INT_MAX) || (1 != RAND_bytes(pbuf, (int) len))) {
      delete[] pbuf;
      return helperLogBoolResult(__func__, false);
    }

    strSalt.clear();
    for (size_t i = 0; i < len; i++) {
      strSalt += vscp_str_format("%02X", pbuf[i]);
    }

    delete[] pbuf;
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_getHostFromInterface
//

std::string
vscp_getHostFromInterface(const std::string &iface)
{
  helperLogEntry(__func__);
  size_t pos;
  std::string str = iface;
  vscp_trim(str);

  // tcp:// stcp:// udp:// sudp:// ....
  if (std::string::npos != (pos = str.find("://"))) {
    str = str.substr(pos + 3);
  }

  // Remove port if set
  if (std::string::npos != (pos = str.find(":"))) {
    str = str.substr(0, pos);
  }

  return str;
}

// ----------------------------------------------------------------------------

// https://rosettacode.org/wiki/Parse_an_IP_Address#C.2B.2B

typedef struct ip_address_tag {
  union {
    uint8_t address_v6[16];
    uint32_t address_v4;
  } address;
  uint16_t family;
  uint16_t port;
} ip_address_t;

////////////////////////////////////////////////////////////////
// parse_ipv4_address
//
bool
parse_ipv4_address(const char *input, ip_address_t *result)
{
  helperLogEntry(__func__);
  struct in_addr addr;
  if (inet_pton(AF_INET, input, &addr) == 1) {
    result->family             = AF_INET;
    result->address.address_v4 = ntohl(addr.s_addr);
    result->port               = 0;
    return true;
  }
  return false;
}

////////////////////////////////////////////////////////////////
// parse_ipv6_address
//
bool
parse_ipv6_address(const char *input, ip_address_t *result)
{
  helperLogEntry(__func__);
  struct in6_addr addr;
  if (inet_pton(AF_INET6, input, &addr) == 1) {
    result->family = AF_INET6;
    memcpy(result->address.address_v6, addr.s6_addr, 16);
    result->port = 0;
    return true;
  }
  return false;
}

////////////////////////////////////////////////////////////////
// parse_port_number
//
uint16_t
parse_port_number(const char *str)
{
  helperLogEntry(__func__);
  char *eptr;
  unsigned long port = strtoul(str, &eptr, 10);
  if (port > 0 && *eptr == '\0' && port <= UINT16_MAX) {
    return (uint16_t) port;
  }
  return 0;
}

//
// Parse an IP address and port from the given input string.
// Returns false if the input is not valid.
//
// Valid formats are:
// [ipv6_address]:port
// ipv4_address:port
// ipv4_address
// ipv6_address
//
////////////////////////////////////////////////////////////////
// parse_address
//
bool
parse_address(const char *input, ip_address_t *result)
{
  helperLogEntry(__func__);
  const char *ptr = strrchr(input, ':');
  if (ptr != nullptr && ptr > input) {
    uint16_t port = parse_port_number(ptr + 1);
    if (port > 0) {
      bool success = false;
#ifdef WIN32
      char *copy = _strdup(input);
#else
      char *copy = strdup(input);
#endif
      if (copy == nullptr) {
        return helperLogBoolResult(__func__, false);
      }
      int index   = (int) (ptr - input);
      copy[index] = '\0';
      if (copy[index - 1] == ']' && copy[0] == '[') {
        copy[index - 1] = '\0';
        if (parse_ipv6_address(copy + 1, result)) {
          success = true;
        }
      }
      else if (parse_ipv4_address(copy, result)) {
        success = true;
      }
      free(copy);
      if (success) {
        result->port = port;
        return true;
      }
    }
  }
  return helperLogBoolResult(__func__, parse_ipv6_address(input, result) || parse_ipv4_address(input, result));
}

// Test code
/*
Output:
input: 127.0.0.1
address family: IPv4
address: 7F000001
port not specified

input: 127.0.0.1:80
address family: IPv4
address: 7F000001
port: 80

input: ::ffff:127.0.0.1
address family: IPv6
address: 00000000000000000000FFFF7F000001
port not specified

input: ::1
address family: IPv6
address: 00000000000000000000000000000001
port not specified

input: [::1]:80
address family: IPv6
address: 00000000000000000000000000000001
port: 80

input: 1::80
address family: IPv6
address: 00010000000000000000000000000080
port not specified

input: 2605:2700:0:3::4713:93e3
address family: IPv6
address: 260527000000000300000000471393E3
port not specified

input: [2605:2700:0:3::4713:93e3]:80
address family: IPv6
address: 260527000000000300000000471393E3
port: 80
*/
// if (0) {
//     void test_parse_address(const char* input) {
//         printf("input: %s\n", input);
//         ip_address_t result;
//         if (parse_address(input, &result)) {
//             printf("address family: %s\n",
//                 result.family == AF_INET ? "IPv4" : "IPv6");
//             if (result.family == AF_INET)
//                 printf("address: %X", result.address.address_v4);
//             else if (result.family == AF_INET6) {
//                 printf("address: ");
//                 for (int i = 0; i < 16; ++i)
//                     printf("%02X", (unsigned int)result.address.address_v6[i]);
//             }
//             printf("\n");
//             if (result.port > 0)
//                 printf("port: %hu\n", result.port);
//             else
//                 printf("port not specified\n");
//         } else {
//             printf("Parsing failed.\n");
//         }
//         printf("\n");
//     }

//     int main() {
//         test_parse_address("127.0.0.1");
//         test_parse_address("127.0.0.1:80");
//         test_parse_address("::ffff:127.0.0.1");
//         test_parse_address("::1");
//         test_parse_address("[::1]:80");
//         test_parse_address("1::80");
//         test_parse_address("2605:2700:0:3::4713:93e3");
//         test_parse_address("[2605:2700:0:3::4713:93e3]:80");
//         return 0;
//     }
// }
