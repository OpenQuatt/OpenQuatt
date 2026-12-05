#pragma once

#include "PsramBuffer.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace esphome::openquatt_common {

// HTTPD serializes callbacks for a request. Start at offset zero after an
// interrupted transfer, and commit only from a complete, authenticated body.
class BackupRequestBody {
 public:
  void append(const uint8_t* data, size_t length, size_t index, size_t total, size_t limit, bool allowed) {
    if (index == 0) {
      received_ = 0;
      accepted_ =
          allowed && total > 0 && total <= limit && (buffer_.size() == total || buffer_.allocate_external(total));
    }
    if (!accepted_ || index != received_ || total != buffer_.size() || index > total || length > total - index) {
      accepted_ = false;
      return;
    }
    std::memcpy(buffer_.data() + index, data, length);
    received_ += length;
  }

  bool complete(size_t total) const { return accepted_ && total > 0 && total == received_ && total == buffer_.size(); }

  const uint8_t* data() const { return buffer_.data(); }

  void take(PsramBuffer<uint8_t>& destination) {
    buffer_.swap(destination);
    accepted_ = false;
    received_ = 0;
  }

  void reset() {
    accepted_ = false;
    received_ = 0;
  }

 private:
  PsramBuffer<uint8_t> buffer_;
  size_t received_ = 0;
  bool accepted_ = false;
};

}  // namespace esphome::openquatt_common
