#pragma once
// Bake queue worker: one background thread with its own GPU device (architecture §5: bake and view
// devices are separate, so losing one never kills the other). The UI thread only enqueues jobs,
// reads progress atomics and polls finished results; it never waits on a bake.

#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "ie/bake/bake.h"
#include "ie/format/pack.h"
#include "ie/render/impostor.h"

namespace ie::editor {

struct BakeJob {
  std::string assetId;
  std::filesystem::path model;
  bake::BakeSettings settings;
  format::WriteOptions write;
};

struct BakeOutcome {
  std::string assetId;
  bool ok = false;
  bool cancelled = false;
  std::string error;
  format::NeutralAsset asset;
  std::vector<uint8_t> pack;  ///< encoded impostors.zip of this asset alone
  std::shared_ptr<const render::PreparedImpostor> prepared;  ///< viewport upload data, built on the bake thread
  std::vector<std::string> warnings;
  double bakeSeconds = 0, encodeSeconds = 0;
  std::string gpu;  ///< "device | driver | backend" of the bake device
};

class BakeWorker {
 public:
  BakeWorker();
  ~BakeWorker();  ///< cancels the running job and joins the thread
  BakeWorker(const BakeWorker&) = delete;
  BakeWorker& operator=(const BakeWorker&) = delete;

  void enqueue(BakeJob job);
  /// Cancels the running job (between frames) and drops queued jobs of `assetId` ("" = all).
  void cancel(const std::string& assetId = "");
  /// Finished jobs since the last call.
  std::vector<BakeOutcome> takeFinished();
  /// Snapshot for the UI.
  struct Status {
    std::string running;  ///< asset id, empty when idle
    int done = 0, total = 0;
    std::vector<std::string> queued;
  };
  Status status() const;
  bool idle() const;

 private:
  void run();
  mutable std::mutex m_;
  std::condition_variable cv_;
  std::deque<BakeJob> queue_;
  std::vector<BakeOutcome> finished_;
  std::string running_;
  std::atomic<int> done_{0}, total_{0};
  std::atomic<bool> cancel_{false};
  bool quit_ = false;
  std::thread thread_;
};

}  // namespace ie::editor
