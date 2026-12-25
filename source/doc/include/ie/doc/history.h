#pragma once
// Commands and undo (ADR-0007): every document change is a Command with apply/revert. A gesture (a
// slider drag, a field scrub) merges its commands into one undo step until endGesture(). History
// tracks the saved position for the dirty flag. Not thread-safe: used on the UI thread only.

#include <memory>
#include <string>
#include <vector>

#include "ie/doc/project.h"

namespace ie::doc {

class Command {
 public:
  virtual ~Command() = default;
  virtual void apply(Project& p) = 0;
  virtual void revert(Project& p) = 0;
  /// Undo menu label, e.g. "Change bake settings".
  virtual std::string label() const = 0;
  /// Absorbs `next` (same target, applied after this one) during a gesture; true when merged.
  virtual bool merge(const Command& next) { (void)next; return false; }
  /// Command type tag, used by merge() instead of RTTI (libraries are built without RTTI use).
  virtual int kind() const = 0;
};

/// Adds an asset at the end.
std::unique_ptr<Command> addAsset(Asset a);
/// Removes the asset with `id` (revert restores it at the same index).
std::unique_ptr<Command> removeAsset(const Project& p, const std::string& id);
/// Replaces the bake settings of asset `id` (merges within a gesture).
std::unique_ptr<Command> setBakeParams(const Project& p, const std::string& id, BakeParams next);
/// Renames asset `id` (display name).
std::unique_ptr<Command> renameAsset(const Project& p, const std::string& id, std::string name);

class History {
 public:
  /// Applies `c` to `p` and records it (merging into the open gesture when possible).
  void execute(Project& p, std::unique_ptr<Command> c);
  bool undo(Project& p);
  bool redo(Project& p);
  bool canUndo() const { return cursor_ > 0; }
  bool canRedo() const { return cursor_ < done_.size(); }
  std::string undoLabel() const;
  std::string redoLabel() const;
  /// Commands until endGesture() merge into one step where the command allows it.
  void beginGesture() { gesture_ = true; gestureStart_ = cursor_; }
  void endGesture() { gesture_ = false; }
  /// Dirty tracking: markSaved() at save; dirty() when the cursor moved since.
  void markSaved() { saved_ = cursor_; savedValid_ = true; }
  bool dirty() const { return !savedValid_ || saved_ != cursor_; }
  void clear() { done_.clear(); cursor_ = 0; saved_ = 0; savedValid_ = true; gesture_ = false; }

 private:
  std::vector<std::unique_ptr<Command>> done_;
  size_t cursor_ = 0;
  size_t saved_ = 0;
  bool savedValid_ = true;
  bool gesture_ = false;
  size_t gestureStart_ = 0;
};

}  // namespace ie::doc
