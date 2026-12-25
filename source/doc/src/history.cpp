#include "ie/doc/history.h"

#include <algorithm>

namespace ie::doc {
namespace {

enum Kind { kAdd, kRemove, kSetBake, kRename };

class AddAsset final : public Command {
 public:
  explicit AddAsset(Asset a) : a_(std::move(a)) {}
  void apply(Project& p) override { p.assets.push_back(a_); }
  void revert(Project& p) override {
    if (const int i = p.find(a_.id); i >= 0) p.assets.erase(p.assets.begin() + i);
  }
  std::string label() const override { return "Import " + a_.name; }
  int kind() const override { return kAdd; }

 private:
  Asset a_;
};

class RemoveAsset final : public Command {
 public:
  RemoveAsset(Asset a, int index) : a_(std::move(a)), index_(index) {}
  void apply(Project& p) override {
    if (const int i = p.find(a_.id); i >= 0) p.assets.erase(p.assets.begin() + i);
  }
  void revert(Project& p) override { p.assets.insert(p.assets.begin() + std::min<size_t>(size_t(index_), p.assets.size()), a_); }
  std::string label() const override { return "Remove " + a_.name; }
  int kind() const override { return kRemove; }

 private:
  Asset a_;
  int index_;
};

class SetBake final : public Command {
 public:
  SetBake(std::string id, BakeParams before, BakeParams after) : id_(std::move(id)), before_(std::move(before)), after_(std::move(after)) {}
  void apply(Project& p) override {
    if (const int i = p.find(id_); i >= 0) p.assets[size_t(i)].bake = after_;
  }
  void revert(Project& p) override {
    if (const int i = p.find(id_); i >= 0) p.assets[size_t(i)].bake = before_;
  }
  std::string label() const override { return "Change bake settings"; }
  int kind() const override { return kSetBake; }
  bool merge(const Command& next) override {
    if (next.kind() != kSetBake) return false;
    const auto* n = static_cast<const SetBake*>(&next);
    if (n->id_ != id_) return false;
    after_ = n->after_;
    return true;
  }

 private:
  std::string id_;
  BakeParams before_, after_;
};

class Rename final : public Command {
 public:
  Rename(std::string id, std::string before, std::string after) : id_(std::move(id)), before_(std::move(before)), after_(std::move(after)) {}
  void apply(Project& p) override {
    if (const int i = p.find(id_); i >= 0) p.assets[size_t(i)].name = after_;
  }
  void revert(Project& p) override {
    if (const int i = p.find(id_); i >= 0) p.assets[size_t(i)].name = before_;
  }
  std::string label() const override { return "Rename " + before_; }
  int kind() const override { return kRename; }
  bool merge(const Command& next) override {
    if (next.kind() != kRename) return false;
    const auto* n = static_cast<const Rename*>(&next);
    if (n->id_ != id_) return false;
    after_ = n->after_;
    return true;
  }

 private:
  std::string id_, before_, after_;
};

}  // namespace

std::unique_ptr<Command> addAsset(Asset a) { return std::make_unique<AddAsset>(std::move(a)); }

std::unique_ptr<Command> removeAsset(const Project& p, const std::string& id) {
  const int i = p.find(id);
  if (i < 0) return nullptr;
  return std::make_unique<RemoveAsset>(p.assets[size_t(i)], i);
}

std::unique_ptr<Command> setBakeParams(const Project& p, const std::string& id, BakeParams next) {
  const int i = p.find(id);
  if (i < 0 || p.assets[size_t(i)].bake == next) return nullptr;
  return std::make_unique<SetBake>(id, p.assets[size_t(i)].bake, std::move(next));
}

std::unique_ptr<Command> renameAsset(const Project& p, const std::string& id, std::string name) {
  const int i = p.find(id);
  if (i < 0 || p.assets[size_t(i)].name == name) return nullptr;
  return std::make_unique<Rename>(id, p.assets[size_t(i)].name, std::move(name));
}

void History::execute(Project& p, std::unique_ptr<Command> c) {
  if (!c) return;
  c->apply(p);
  // A new command discards the redo tail; if the saved state was in it, it can no longer be reached.
  if (cursor_ < done_.size()) {
    if (saved_ > cursor_) savedValid_ = false;
    done_.resize(cursor_);
  }
  if (gesture_ && cursor_ > gestureStart_ && done_.back()->merge(*c)) return;
  done_.push_back(std::move(c));
  ++cursor_;
}

bool History::undo(Project& p) {
  if (!canUndo()) return false;
  done_[--cursor_]->revert(p);
  return true;
}

bool History::redo(Project& p) {
  if (!canRedo()) return false;
  done_[cursor_++]->apply(p);
  return true;
}

std::string History::undoLabel() const { return canUndo() ? done_[cursor_ - 1]->label() : std::string(); }
std::string History::redoLabel() const { return canRedo() ? done_[cursor_]->label() : std::string(); }

}  // namespace ie::doc
