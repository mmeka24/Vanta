#include "vanta/recording/raw_recorder.hpp"

#include <algorithm>
#include <array>
#include <cctype>

#include <nlohmann/json.hpp>

namespace vanta {

namespace {

// ordered_json keeps fields in insertion order, so every line has the same layout.
using Json = nlohmann::ordered_json;

std::string dumpLine(const Json& line) {
    // "replace" turns invalid UTF-8 into U+FFFD instead of throwing on the writer thread.
    return line.dump(-1, ' ', false, Json::error_handler_t::replace);
}

Json frameHeader(const RawFrame& frame) {
    return Json{
        {"seq", frame.sequence}, {"source", "market_data"}, {"arrival_ns", frame.arrival_ns}};
}

}  // namespace

std::string toNdjsonLine(const RawFrame& frame) {
    Json line = frameHeader(frame);
    line["payload"] = frame.payload;
    return dumpLine(line);
}

bool looksLikeCredentials(std::string_view text) {
    // These appear in Alpaca's login message but never in quotes or trades.
    constexpr std::array<std::string_view, 5> kMarkers = {"key_id", "secret", "authorization",
                                                          "apca-api", "\"action\":\"auth\""};

    std::string lower(text);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    return std::any_of(kMarkers.begin(), kMarkers.end(), [&lower](std::string_view marker) {
        return lower.find(marker) != std::string::npos;
    });
}

RawRecorder::RawRecorder(const std::filesystem::path& path)
    : file_(path, std::ios::out | std::ios::app | std::ios::binary) {}

bool RawRecorder::isOpen() const {
    return file_.is_open();
}

bool RawRecorder::record(const RawFrame& frame) {
    if (!file_.is_open()) {
        return false;
    }

    if (looksLikeCredentials(frame.payload)) {
        Json line = frameHeader(frame);
        line["redacted"] = true;
        file_ << dumpLine(line) << '\n';
    } else {
        file_ << toNdjsonLine(frame) << '\n';
    }

    file_.flush();
    return file_.good();
}

void RawRecorder::close() {
    if (file_.is_open()) {
        file_.close();
    }
}

}  // namespace vanta
