/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync, shared by every kind of file: a file sent piece by piece (64 KB), compressed on the fly and
// hashed as it is read, so a file is never whole in memory. The transport pulls from its Read().

#ifndef SOARSYNC_FILESTREAM_H
#define SOARSYNC_FILESTREAM_H

#ifndef UNICODE

#include <sys/stat.h>
#include <zlib.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include "FlightIndex.h"
#include "utils/hmac_sha2.h"

namespace soarsync {

constexpr size_t kPiece = 64 * 1024;

// Compressed when `level` > 0. Memory: two buffers and the deflate state, whatever the file's size.
class FileStream {
 public:
  FileStream(const std::string& path, int level, uint64_t cap) : cap(cap), zip(level > 0) {
    struct stat st = {};
    if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
      return;
    }
    if (static_cast<uint64_t>(st.st_size) > cap) {
      too_large = true;
      return;
    }
    file = std::fopen(path.c_str(), "rb");
    if (file && zip) {
      // 16 + 13: a gzip header and an 8 KB window; memLevel 6 keeps memory small on e-readers
      zip_ready = deflateInit2(&z, level, Z_DEFLATED, 16 + 13, 6, Z_DEFAULT_STRATEGY) == Z_OK;
      if (!zip_ready) {
        std::fclose(file);
        file = nullptr;
      }
    }
    sha256_init(&ctx);
  }
  ~FileStream() {
    if (zip_ready) {
      deflateEnd(&z);
    }
    if (file) {
      std::fclose(file);
    }
  }
  FileStream(const FileStream&) = delete;
  FileStream& operator=(const FileStream&) = delete;

  bool Opened() const { return file != nullptr; }
  bool TooLarge() const { return too_large; }
  uint64_t RawBytes() const { return raw; }
  uint64_t SentBytes() const { return sent; }
  // The whole file was read and sent; only then can its bytes be compared with the hash.
  bool Finished() const { return done && !failed; }
  // Reading failed (a read error, or the file grew past the cap while it went).
  bool Failed() const { return failed; }
  // Whether the whole file went and its bytes are the ones hashed before: false when it changed meanwhile.
  bool Matches(const std::string& sha256) {
    if (!done || failed) {
      return false;
    }
    unsigned char digest[SHA256_DIGEST_SIZE];
    sha256_final(&ctx, digest);
    return ToHex(digest, SHA256_DIGEST_SIZE) == sha256;
  }

  long Read(char* buffer, size_t size) {
    while (out_pos == out_len) {
      if (done) {
        return 0;
      }
      if (!Refill()) {
        failed = true;
        return -1;
      }
    }
    const size_t n = std::min(size, out_len - out_pos);
    std::memcpy(buffer, out + out_pos, n);
    out_pos += n;
    sent += n;
    return static_cast<long>(n);
  }

 private:
  // Reads the next piece of the file and, when compressing, deflates it; false on a read error or a file that grew
  // past the cap.
  bool Refill() {
    out_pos = out_len = 0;
    if (!zip) {
      const size_t n = std::fread(in, 1, kPiece, file);
      if (n == 0) {
        done = true;
        return !std::ferror(file);
      }
      if (!Take(n)) {
        return false;
      }
      std::memcpy(out, in, n);
      out_len = n;
      return true;
    }
    if (z.avail_in == 0 && !in_end) {
      const size_t n = std::fread(in, 1, kPiece, file);
      if (std::ferror(file) || (n > 0 && !Take(n))) {
        return false;
      }
      in_end = n == 0 || std::feof(file);
      z.next_in = in;
      z.avail_in = static_cast<uInt>(n);
    }
    z.next_out = out;
    z.avail_out = static_cast<uInt>(kPiece);
    const int result = deflate(&z, in_end ? Z_FINISH : Z_NO_FLUSH);
    if (result == Z_STREAM_ERROR) {
      return false;
    }
    out_len = kPiece - z.avail_out;
    done = result == Z_STREAM_END;
    return true;
  }

  bool Take(size_t n) {
    raw += n;
    if (raw > cap) {
      return false;
    }
    sha256_update(&ctx, in, static_cast<unsigned int>(n));
    return true;
  }

  const uint64_t cap;
  const bool zip;
  std::FILE* file = nullptr;
  bool too_large = false;
  bool zip_ready = false;
  z_stream z = {};
  sha256_ctx ctx = {};
  unsigned char in[kPiece];
  unsigned char out[kPiece];
  size_t out_pos = 0;
  size_t out_len = 0;
  bool in_end = false;
  bool done = false;
  bool failed = false;
  uint64_t raw = 0;
  uint64_t sent = 0;
};

}  // namespace soarsync

#endif  // UNICODE
#endif  // SOARSYNC_FILESTREAM_H
