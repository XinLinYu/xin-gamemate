#pragma once

#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "local_data.h"

namespace gamemate {

struct ProviderRegionSpec {
  std::string id;
  std::string label;
  std::string base_url;
};

struct ProviderModelPreset {
  std::string id;
  std::string label;
  int context_window = 128000;
  int output_reserve = 4096;
  std::string note;
};

struct ProviderSpec {
  std::string id;
  std::string label;
  std::string default_base_url;
  std::vector<ProviderRegionSpec> regions;
  std::vector<ProviderModelPreset> recommended_models;
  std::string model_placeholder;
  std::string base_url_hint;
  std::string web_search_note;
};

struct SourceCitation {
  std::string title;
  std::string url;
};

struct ModelHttpRequest {
  std::string url;
  std::string body;
};

struct ModelHttpResponse {
  int status_code = 0;
  int transport_error = 0;
  bool cancelled = false;
  bool timed_out = false;
  std::string body;
};

struct ModelProbeResult {
  std::string status;   // "verified" | "no_web_search" | "failed"
  std::string message;
  std::vector<SourceCitation> sources;
};

struct ModelTestOutcome {
  std::optional<ModelConfig> updated;
  ModelProbeResult probe;
  bool stale = false;
};

using ModelHttpTransport = std::function<ModelHttpResponse(
    const ModelHttpRequest& request, std::string_view api_key,
    const std::atomic<bool>& cancelled, bool allow_loopback_http)>;

const std::vector<ProviderSpec>& ProviderCatalog();
const ProviderSpec* FindProviderSpec(std::string_view provider_id);
bool IsOfficialProviderBaseUrl(std::string_view provider_id, std::string_view base_url);
int EstimateTokens(std::string_view utf8_text);
std::string ScrubSecret(std::string text, std::string_view secret);

ModelHttpRequest BuildModelProbeRequest(const ModelConfig& config);
ModelProbeResult EvaluateModelProbeResponse(std::string_view provider_id, const ModelHttpResponse& response,
                                            std::string_view secret_to_scrub);
ModelHttpResponse SendModelHttpPost(const ModelHttpRequest& request, std::string_view api_key,
                                    const std::atomic<bool>& cancelled, bool allow_loopback_http = false);

ModelTestOutcome TestSavedModelConfig(LocalData& data, const std::string& config_id,
                                      const std::atomic<bool>& cancelled, bool allow_loopback_http = false,
                                      const ModelHttpTransport& transport = nullptr);

}  // namespace gamemate
