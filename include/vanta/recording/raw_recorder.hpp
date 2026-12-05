#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace vanta {

// One message exactly as it came off the socket, plus when it arrived.
struct RawFrame {
    std::uint64_t sequence = 0;   // 1, 2, 3, ... in the order Vanta received them
    std::int64_t arrival_ns = 0;  // nanoseconds since the Unix epoch (UTC)
    std::string payload;          // never modified
};

// Formats a frame as one line of JSON (no trailing newline):
//   {"seq":1,"source":"market_data","arrival_ns":...,"payload":"<original text>"}
std::string toNdjsonLine(const RawFrame& frame);

// True if the text looks like it contains API credentials.
bool looksLikeCredentials(std::string_view text);

// Appends frames to a file, one JSON line each. The file is opened in append
// mode and earlier lines are never touched.
//
// Every line is flushed immediately so a crash loses at most the line being
// written. If a payload looks like it contains credentials, a
// {"seq":...,"redacted":true} line is written instead, so the gap is visible.
//
// Not thread-safe: exactly one thread should own a RawRecorder.
class RawRecorder {
  public:
    explicit RawRecorder(const std::filesystem::path& path);

    bool isOpen() const;
    bool record(const RawFrame& frame);  // false if the write failed
    void close();

  private:
    std::ofstream file_;
};

}  // namespace vanta
