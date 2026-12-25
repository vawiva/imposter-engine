#include "bake_worker.h"

#include <chrono>

namespace ie::editor {

BakeWorker::BakeWorker() : thread_([this] { run(); }) {}

BakeWorker::~BakeWorker() {
  {
    std::lock_guard lock(m_);
    quit_ = true;
    queue_.clear();
  }
  cancel_ = true;
  cv_.notify_all();
  thread_.join();
}

void BakeWorker::enqueue(BakeJob job) {
  {
    std::lock_guard lock(m_);
    for (auto it = queue_.begin(); it != queue_.end();)  // a newer request replaces a queued one
      it = it->assetId == job.assetId ? queue_.erase(it) : it + 1;
    queue_.push_back(std::move(job));
  }
  cv_.notify_all();
}

void BakeWorker::cancel(const std::string& assetId) {
  std::lock_guard lock(m_);
  for (auto it = queue_.begin(); it != queue_.end();) it = assetId.empty() || it->assetId == assetId ? queue_.erase(it) : it + 1;
  if (!running_.empty() && (assetId.empty() || running_ == assetId)) cancel_ = true;
}

std::vector<BakeOutcome> BakeWorker::takeFinished() {
  std::lock_guard lock(m_);
  return std::exchange(finished_, {});
}

BakeWorker::Status BakeWorker::status() const {
  std::lock_guard lock(m_);
  Status s{running_, done_.load(), total_.load(), {}};
  for (const BakeJob& j : queue_) s.queued.push_back(j.assetId);
  return s;
}

bool BakeWorker::idle() const {
  std::lock_guard lock(m_);
  return running_.empty() && queue_.empty();
}

void BakeWorker::run() {
  std::optional<rhi::Device> device;  // created on first job, on this thread
  for (;;) {
    BakeJob job;
    {
      std::unique_lock lock(m_);
      cv_.wait(lock, [&] { return quit_ || !queue_.empty(); });
      if (quit_) return;
      job = std::move(queue_.front());
      queue_.pop_front();
      running_ = job.assetId;
      cancel_ = false;
      done_ = 0;
      total_ = 0;
    }
    BakeOutcome out;
    out.assetId = job.assetId;
    const auto finish = [&] {
      std::lock_guard lock(m_);
      running_.clear();
      finished_.push_back(std::move(out));
    };
    if (!device || device->lost()) {
      auto d = rhi::Device::createHeadless();
      if (!d) {
        out.error = d.error().message;
        finish();
        continue;
      }
      device.emplace(std::move(d).value());
    }
    const auto& gi = device->info();
    out.gpu = gi.device + " | " + gi.driver + " | " + gi.backend + (gi.software ? " (software)" : "");
    auto model = sceneio::importGltf(job.model);
    if (!model) {
      out.error = model.error().message;
      finish();
      continue;
    }
    auto baked = bake::bakeModel(*device, *model, job.settings, [&](const bake::BakeProgress& p) {
      done_ = p.completed;
      total_ = p.total;
    }, &cancel_);
    if (!baked) {
      out.cancelled = cancel_.load();
      out.error = baked.error().message;
      finish();
      continue;
    }
    const auto t0 = std::chrono::steady_clock::now();
    auto pack = format::writePack(std::span<const format::NeutralAsset>(&baked->asset, 1), job.write);
    out.encodeSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (!pack) {
      out.error = pack.error().message;
      finish();
      continue;
    }
    if (auto prep = render::prepareImpostor(baked->asset, gi.maxTextureDimension2D)) out.prepared = std::move(prep).value();
    out.ok = true;
    out.asset = std::move(baked->asset);
    out.pack = std::move(pack->bytes);
    out.warnings = std::move(baked->warnings);
    out.bakeSeconds = baked->bakeSeconds;
    finish();
  }
}

}  // namespace ie::editor
