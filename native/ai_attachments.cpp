#include "ai_attachments.h"

#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include "json_mini.h"
#include "policy.h"

namespace gamemate {
namespace {

using Microsoft::WRL::ComPtr;

struct ComScope {
  bool uninit = false;
  ComScope() {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    uninit = SUCCEEDED(hr);
  }
  ~ComScope() {
    if (uninit) CoUninitialize();
  }
};

std::string NewLowerUuid() {
  GUID guid{};
  wchar_t buffer[40]{};
  if (FAILED(CoCreateGuid(&guid)) || StringFromGUID2(guid, buffer, 40) < 38) {
    throw std::runtime_error("无法生成图片标识，请重试。");
  }
  std::string out;
  out.reserve(36);
  for (int i = 1; i <= 36; ++i) {
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(buffer[i]))));
  }
  return out;
}

ComPtr<IWICImagingFactory> CreateWicFactory() {
  ComPtr<IWICImagingFactory> factory;
  const HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory2, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
  if (SUCCEEDED(hr)) return factory;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
    throw std::runtime_error("系统图像组件初始化失败，请重试。");
  }
  return factory;
}

std::pair<UINT, UINT> FitWithinLongEdge(UINT w, UINT h, int max_long_edge) {
  if (max_long_edge <= 0) return {w, h};
  const UINT limit = static_cast<UINT>(max_long_edge);
  if (w <= limit && h <= limit) return {w, h};
  const double scale = static_cast<double>(limit) / static_cast<double>(std::max(w, h));
  const UINT nw = std::max<UINT>(1, static_cast<UINT>(std::lround(w * scale)));
  const UINT nh = std::max<UINT>(1, static_cast<UINT>(std::lround(h * scale)));
  return {nw, nh};
}

std::vector<uint8_t> EncodeSourceAsJpegBytes(IWICImagingFactory* factory, IWICBitmapSource* source, float quality) {
  ComPtr<IStream> stream;
  if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) {
    throw std::runtime_error("无法分配图片编码缓冲区。");
  }
  ComPtr<IWICBitmapEncoder> encoder;
  if (FAILED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder)) ||
      FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) {
    throw std::runtime_error("无法初始化 JPEG 编码器。");
  }
  ComPtr<IWICBitmapFrameEncode> frame;
  ComPtr<IPropertyBag2> props;
  if (FAILED(encoder->CreateNewFrame(&frame, &props))) {
    throw std::runtime_error("无法创建 JPEG 图像帧。");
  }
  PROPBAG2 option{};
  option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
  VARIANT value{};
  VariantInit(&value);
  value.vt = VT_R4;
  value.fltVal = std::clamp(quality, 0.35f, 0.95f);
  props->Write(1, &option, &value);
  if (FAILED(frame->Initialize(props.Get()))) {
    throw std::runtime_error("无法应用 JPEG 压缩参数。");
  }

  UINT w = 0, h = 0;
  if (FAILED(source->GetSize(&w, &h)) || w == 0 || h == 0) {
    throw std::runtime_error("无法读取图片尺寸。");
  }
  frame->SetSize(w, h);
  WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
  frame->SetPixelFormat(&format);

  ComPtr<IWICFormatConverter> converter;
  if (FAILED(factory->CreateFormatConverter(&converter)) ||
      FAILED(converter->Initialize(source, GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
    throw std::runtime_error("无法转换图片像素格式。");
  }
  if (FAILED(frame->WriteSource(converter.Get(), nullptr)) ||
      FAILED(frame->Commit()) ||
      FAILED(encoder->Commit())) {
    throw std::runtime_error("图片编码失败，请重试。");
  }

  HGLOBAL hglobal = nullptr;
  if (FAILED(GetHGlobalFromStream(stream.Get(), &hglobal)) || !hglobal) {
    throw std::runtime_error("无法读取编码后的图片数据。");
  }
  STATSTG stat{};
  if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart == 0) {
    throw std::runtime_error("编码后的图片数据为空。");
  }
  const size_t size = static_cast<size_t>(stat.cbSize.QuadPart);
  const void* ptr = GlobalLock(hglobal);
  if (!ptr) throw std::runtime_error("无法锁定图片缓冲区。");
  std::vector<uint8_t> out(size);
  std::memcpy(out.data(), ptr, size);
  GlobalUnlock(hglobal);
  return out;
}

EncodedImage ScaleAndEncodeJpeg(IWICImagingFactory* factory, IWICBitmapSource* source, int max_long_edge, float quality) {
  UINT w = 0, h = 0;
  if (FAILED(source->GetSize(&w, &h)) || w == 0 || h == 0) {
    throw std::runtime_error("图片尺寸无效。");
  }
  if (w > 16384 || h > 16384 || static_cast<uint64_t>(w) * h > 64ULL * 1024 * 1024) {
    throw std::runtime_error("图片分辨率过大，请裁剪或缩小后再粘贴。");
  }
  const auto [tw, th] = FitWithinLongEdge(w, h, max_long_edge);
  ComPtr<IWICBitmapSource> current = source;
  if (tw != w || th != h) {
    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(source, tw, th, WICBitmapInterpolationModeFant))) {
      throw std::runtime_error("无法缩放图片至上传尺寸限制。");
    }
    current = scaler;
  }

  auto bytes = EncodeSourceAsJpegBytes(factory, current.Get(), quality);
  if (bytes.size() > kMaxEncodedAttachmentBytes) {
    bytes = EncodeSourceAsJpegBytes(factory, current.Get(), 0.70f);
  }
  if (bytes.size() > kMaxEncodedAttachmentBytes) {
    bytes = EncodeSourceAsJpegBytes(factory, current.Get(), 0.55f);
  }
  if (bytes.size() > kMaxEncodedAttachmentBytes) {
    throw std::runtime_error("压缩后的图片仍超过 4 MB 上限，请裁剪局部画面后再添加。");
  }
  return {std::move(bytes), static_cast<int>(tw), static_cast<int>(th)};
}

ComPtr<IWICBitmapFrameDecode> DecodeFirstFrame(IWICImagingFactory* factory, std::span<const uint8_t> input) {
  if (input.empty() || input.size() > kMaxUploadInputBytes) {
    throw std::runtime_error("图片体积超出限制（单张原始图片需在 12 MB 以内）。");
  }
  ComPtr<IWICStream> stream;
  if (FAILED(factory->CreateStream(&stream)) ||
      FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(input.data()), static_cast<DWORD>(input.size())))) {
    throw std::runtime_error("无法读取图片数据。");
  }
  ComPtr<IWICBitmapDecoder> decoder;
  if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder))) {
    throw std::runtime_error("不支持的图片格式，请粘贴常见截图（PNG / JPEG / BMP）。");
  }
  ComPtr<IWICBitmapFrameDecode> frame;
  if (FAILED(decoder->GetFrame(0, &frame))) {
    throw std::runtime_error("无法解码图片内容。");
  }
  return frame;
}

}  // namespace

EncodedImage EncodeBgraToJpeg(const uint8_t* bgra, int width, int height, int stride, int max_long_edge, float quality) {
  if (!bgra || width <= 0 || height <= 0 || stride < width * 4) {
    throw std::runtime_error("游戏画面像素数据无效，无法生成截图。");
  }
  ComScope com;
  const auto factory = CreateWicFactory();
  ComPtr<IWICBitmap> bitmap;
  const UINT buffer_size = static_cast<UINT>(static_cast<size_t>(stride) * static_cast<size_t>(height));
  if (FAILED(factory->CreateBitmapFromMemory(static_cast<UINT>(width), static_cast<UINT>(height),
                                             GUID_WICPixelFormat32bppBGR, static_cast<UINT>(stride),
                                             buffer_size, const_cast<BYTE*>(bgra), &bitmap))) {
    throw std::runtime_error("无法构建截图位图对象。");
  }
  return ScaleAndEncodeJpeg(factory.Get(), bitmap.Get(), max_long_edge, quality);
}

EncodedImage NormalizeImageBytesToJpeg(std::span<const uint8_t> input, int max_long_edge, float quality) {
  ComScope com;
  const auto factory = CreateWicFactory();
  const auto frame = DecodeFirstFrame(factory.Get(), input);
  return ScaleAndEncodeJpeg(factory.Get(), frame.Get(), max_long_edge, quality);
}

EncodedImage CropJpeg(std::span<const uint8_t> jpeg, int x, int y, int width, int height, int max_long_edge, float quality) {
  ComScope com;
  const auto factory = CreateWicFactory();
  const auto frame = DecodeFirstFrame(factory.Get(), jpeg);
  UINT src_w = 0, src_h = 0;
  if (FAILED(frame->GetSize(&src_w, &src_h)) || src_w == 0 || src_h == 0) {
    throw std::runtime_error("无法读取原图尺寸。");
  }
  const int clamped_x = std::clamp(x, 0, static_cast<int>(src_w) - 1);
  const int clamped_y = std::clamp(y, 0, static_cast<int>(src_h) - 1);
  const int max_w = static_cast<int>(src_w) - clamped_x;
  const int max_h = static_cast<int>(src_h) - clamped_y;
  const int clamped_w = std::clamp(width, 0, max_w);
  const int clamped_h = std::clamp(height, 0, max_h);
  if (clamped_w < kMinCropDimension || clamped_h < kMinCropDimension) {
    throw std::runtime_error("裁剪区域过小，请框选至少 16×16 像素的区域。");
  }
  ComPtr<IWICBitmapClipper> clipper;
  WICRect rect{clamped_x, clamped_y, clamped_w, clamped_h};
  if (FAILED(factory->CreateBitmapClipper(&clipper)) ||
      FAILED(clipper->Initialize(frame.Get(), &rect))) {
    throw std::runtime_error("图片裁剪失败，请重新框选。");
  }
  return ScaleAndEncodeJpeg(factory.Get(), clipper.Get(), max_long_edge, quality);
}

std::string Base64Encode(std::span<const uint8_t> bytes) {
  static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((bytes.size() + 2) / 3) * 4);
  size_t i = 0;
  while (i + 3 <= bytes.size()) {
    const uint32_t triple = (static_cast<uint32_t>(bytes[i]) << 16) |
                            (static_cast<uint32_t>(bytes[i + 1]) << 8) |
                            static_cast<uint32_t>(bytes[i + 2]);
    out.push_back(kAlphabet[(triple >> 18) & 0x3F]);
    out.push_back(kAlphabet[(triple >> 12) & 0x3F]);
    out.push_back(kAlphabet[(triple >> 6) & 0x3F]);
    out.push_back(kAlphabet[triple & 0x3F]);
    i += 3;
  }
  const size_t rem = bytes.size() - i;
  if (rem == 1) {
    const uint32_t v = static_cast<uint32_t>(bytes[i]) << 16;
    out.push_back(kAlphabet[(v >> 18) & 0x3F]);
    out.push_back(kAlphabet[(v >> 12) & 0x3F]);
    out.push_back('=');
    out.push_back('=');
  } else if (rem == 2) {
    const uint32_t v = (static_cast<uint32_t>(bytes[i]) << 16) | (static_cast<uint32_t>(bytes[i + 1]) << 8);
    out.push_back(kAlphabet[(v >> 18) & 0x3F]);
    out.push_back(kAlphabet[(v >> 12) & 0x3F]);
    out.push_back(kAlphabet[(v >> 6) & 0x3F]);
    out.push_back('=');
  }
  return out;
}

std::optional<std::vector<uint8_t>> Base64Decode(std::string_view text, size_t max_output_bytes) {
  if (text.starts_with("data:")) {
    const auto comma = text.find(',');
    if (comma == std::string_view::npos) return std::nullopt;
    const auto meta = text.substr(0, comma);
    if (meta.find(";base64") == std::string_view::npos) return std::nullopt;
    text = text.substr(comma + 1);
  }
  std::vector<uint8_t> out;
  out.reserve(std::min(max_output_bytes, (text.size() * 3) / 4 + 4));
  auto decode_char = [](unsigned char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  uint32_t buf = 0;
  int bits = 0;
  bool saw_pad = false;
  for (const unsigned char c : text) {
    if (c == ' ' || c == '\r' || c == '\n' || c == '\t') continue;
    if (c == '=') {
      saw_pad = true;
      continue;
    }
    if (saw_pad) return std::nullopt;
    const int val = decode_char(c);
    if (val < 0) return std::nullopt;
    buf = (buf << 6) | static_cast<uint32_t>(val);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      if (out.size() >= max_output_bytes) return std::nullopt;
      out.push_back(static_cast<uint8_t>((buf >> bits) & 0xFF));
    }
  }
  if (out.empty()) return std::nullopt;
  return out;
}

bool IsValidAttachmentFilename(std::string_view filename) {
  return filename.size() == 40 && IsEntryId(filename.substr(0, 36)) && filename.ends_with(".jpg");
}

std::vector<AiAttachmentMeta> ParseAttachmentsJson(std::string_view json_text) {
  std::vector<AiAttachmentMeta> result;
  if (json_text.empty() || json_text == "[]") return result;
  const auto parsed = json::Parse(json_text);
  if (!parsed || !parsed->IsArray()) return result;
  for (const auto& item : *parsed->AsArray()) {
    if (!item.IsObject()) continue;
    AiAttachmentMeta meta;
    meta.id = item.GetString("id");
    meta.file = item.GetString("file");
    if (!IsEntryId(meta.id) || !IsValidAttachmentFilename(meta.file)) continue;
    if (const auto* w = item.Get("width"); w && w->IsNumber()) meta.width = static_cast<int>(w->AsNumber());
    if (const auto* h = item.Get("height"); h && h->IsNumber()) meta.height = static_cast<int>(h->AsNumber());
    if (const auto* b = item.Get("bytes"); b && b->IsNumber()) meta.bytes = static_cast<int>(b->AsNumber());
    result.push_back(std::move(meta));
    if (result.size() >= static_cast<size_t>(kMaxTurnAttachments)) break;
  }
  return result;
}

std::string SerializeAttachmentsJson(const std::vector<AiAttachmentMeta>& items) {
  json::Array arr;
  arr.reserve(items.size());
  for (const auto& item : items) {
    if (!IsEntryId(item.id) || !IsValidAttachmentFilename(item.file)) continue;
    json::Object obj;
    obj["id"] = item.id;
    obj["file"] = item.file;
    obj["width"] = item.width;
    obj["height"] = item.height;
    obj["bytes"] = item.bytes;
    arr.push_back(std::move(obj));
  }
  return json::Dump(arr);
}

DraftAttachment DraftAttachmentStore::Put(const std::string& game_id, EncodedImage image) {
  if (!IsEntryId(game_id) || image.jpeg.empty() || image.width <= 0 || image.height <= 0) {
    throw std::runtime_error("无效的临时截图数据。");
  }
  DraftAttachment item{NewLowerUuid(), game_id, std::move(image)};
  std::lock_guard lock(mutex_);
  while (entries_.size() >= kMaxEntries) entries_.pop_front();
  entries_.push_back(item);
  return item;
}

std::optional<DraftAttachment> DraftAttachmentStore::Get(const std::string& id) const {
  if (!IsEntryId(id)) return std::nullopt;
  std::lock_guard lock(mutex_);
  for (const auto& item : entries_) {
    if (item.id == id) return item;
  }
  return std::nullopt;
}

std::optional<DraftAttachment> DraftAttachmentStore::GetForGame(const std::string& game_id, const std::string& id) const {
  if (!IsEntryId(game_id) || !IsEntryId(id)) return std::nullopt;
  std::lock_guard lock(mutex_);
  for (const auto& item : entries_) {
    if (item.id == id && item.game_id == game_id) return item;
  }
  return std::nullopt;
}

bool DraftAttachmentStore::Remove(const std::string& game_id, const std::string& id) {
  std::lock_guard lock(mutex_);
  const auto before = entries_.size();
  entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [&](const DraftAttachment& item) {
    return item.id == id && (game_id.empty() || item.game_id == game_id);
  }), entries_.end());
  return entries_.size() != before;
}

void DraftAttachmentStore::ClearForGame(const std::string& game_id) {
  std::lock_guard lock(mutex_);
  entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [&](const DraftAttachment& item) {
    return item.game_id == game_id;
  }), entries_.end());
}

}  // namespace gamemate
