#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gamemate {

inline constexpr int kMaxTurnAttachments = 5;
inline constexpr int kMaxRequestImages = 5;
inline constexpr int kMaxAttachmentLongEdge = 1920;
inline constexpr size_t kMaxEncodedAttachmentBytes = 4 * 1024 * 1024;
inline constexpr size_t kMaxUploadInputBytes = 12 * 1024 * 1024;
inline constexpr int kMinCropDimension = 16;

struct EncodedImage {
  std::vector<uint8_t> jpeg;
  int width = 0;
  int height = 0;
};

struct AiAttachmentMeta {
  std::string id;    // lowercase UUID
  std::string file;  // "<id>.jpg"
  int width = 0;
  int height = 0;
  int bytes = 0;
};

struct DraftAttachment {
  std::string id;
  std::string game_id;
  EncodedImage image;
};

// WIC-based image normalization/encoding (built into Windows; zero external codecs).
EncodedImage EncodeBgraToJpeg(const uint8_t* bgra, int width, int height, int stride,
                              int max_long_edge = kMaxAttachmentLongEdge, float quality = 0.85f);
EncodedImage NormalizeImageBytesToJpeg(std::span<const uint8_t> input,
                                       int max_long_edge = kMaxAttachmentLongEdge, float quality = 0.85f);
EncodedImage CropJpeg(std::span<const uint8_t> jpeg, int x, int y, int width, int height,
                      int max_long_edge = kMaxAttachmentLongEdge, float quality = 0.85f);

std::string Base64Encode(std::span<const uint8_t> bytes);
std::optional<std::vector<uint8_t>> Base64Decode(std::string_view text, size_t max_output_bytes = kMaxUploadInputBytes);

std::vector<AiAttachmentMeta> ParseAttachmentsJson(std::string_view json_text);
std::string SerializeAttachmentsJson(const std::vector<AiAttachmentMeta>& items);
bool IsValidAttachmentFilename(std::string_view filename);

// Pure in-memory transient draft cache (never persisted to disk; cleared on exit).
class DraftAttachmentStore {
 public:
  static constexpr size_t kMaxEntries = 24;

  DraftAttachment Put(const std::string& game_id, EncodedImage image);
  std::optional<DraftAttachment> Get(const std::string& id) const;
  std::optional<DraftAttachment> GetForGame(const std::string& game_id, const std::string& id) const;
  bool Remove(const std::string& game_id, const std::string& id);
  void ClearForGame(const std::string& game_id);

 private:
  mutable std::mutex mutex_;
  std::deque<DraftAttachment> entries_;
};

}  // namespace gamemate
