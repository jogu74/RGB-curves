#pragma once

#include <algorithm>
#include <cstddef>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace color_studio {

template<typename State, typename Equal = std::equal_to<State>>
class EditHistory {
public:
  explicit EditHistory(size_t limit = 100, Equal equal = Equal())
    : limit_(std::max<size_t>(1, limit)), equal_(std::move(equal))
  {
  }

  void begin(const State &state)
  {
    if (!transaction_start_) {
      transaction_start_ = state;
    }
  }

  bool commit(const State &state)
  {
    if (!transaction_start_) {
      return false;
    }

    State before = std::move(*transaction_start_);
    transaction_start_.reset();
    return record(before, state);
  }

  void cancel_transaction() { transaction_start_.reset(); }

  bool record(const State &before, const State &after)
  {
    if (equal_(before, after)) {
      return false;
    }

    push_limited(undo_, before);
    redo_.clear();
    return true;
  }

  bool undo(const State &current, State &restored)
  {
    if (undo_.empty() || transaction_start_) {
      return false;
    }

    push_limited(redo_, current);
    restored = std::move(undo_.back());
    undo_.pop_back();
    return true;
  }

  bool redo(const State &current, State &restored)
  {
    if (redo_.empty() || transaction_start_) {
      return false;
    }

    push_limited(undo_, current);
    restored = std::move(redo_.back());
    redo_.pop_back();
    return true;
  }

  [[nodiscard]] bool can_undo() const { return !undo_.empty() && !transaction_start_; }
  [[nodiscard]] bool can_redo() const { return !redo_.empty() && !transaction_start_; }
  [[nodiscard]] bool transaction_active() const { return transaction_start_.has_value(); }

private:
  void push_limited(std::vector<State> &stack, const State &state)
  {
    if (stack.size() == limit_) {
      stack.erase(stack.begin());
    }
    stack.push_back(state);
  }

  size_t limit_;
  Equal equal_;
  std::optional<State> transaction_start_;
  std::vector<State> undo_;
  std::vector<State> redo_;
};

} // namespace color_studio
