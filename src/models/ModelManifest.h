#pragma once
#include <map>
#include <string>
#include <vector>
namespace aquatrack::models {
enum class ModelType {
  Detector,
  Tracker,
  ReIdentification,
  Species,
  Behavior,
  Unknown
};
struct ModelManifest {
  std::string id;
  std::string displayName;
  ModelType type = ModelType::Unknown;
  std::string backend;
  std::string precision;
  int inputWidth = 0;
  int inputHeight = 0;
  std::vector<std::string> classes;
  std::map<std::string, double> metrics;
  std::string artifactPath;
  // Detection threshold tuned for this model on held-out footage (best F1,
  // tools/tune_threshold.py); 0 = not tuned, use the app's setting. Models
  // differ a lot here: a YOLO model scoring real fish at 0.15-0.3 finds
  // under a third of them at a one-size 0.35.
  double confidence = 0.0;
};
[[nodiscard]] bool isValid(const ModelManifest &,
                           std::string *reason = nullptr);
[[nodiscard]] ModelType modelTypeFromString(const std::string &);
[[nodiscard]] std::string modelTypeToString(ModelType);
} // namespace aquatrack::models
