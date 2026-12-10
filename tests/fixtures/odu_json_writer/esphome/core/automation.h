#pragma once

#include <functional>

namespace esphome {

template <typename Signature>
class CallbackManager;

template <>
class CallbackManager<void()> {
 public:
  void add(std::function<void()>) {}
  void call() {}
};

template <typename... Args>
class Trigger {
 public:
  void trigger(Args...) {}
};

}  // namespace esphome
