#pragma once

#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/component.h"
#include "esphome/core/log.h"

#include "esphome/components/select/select.h"

#include "../tion_component.h"
#include "../tion_properties.h"
#include "../tion_extension.h"

namespace esphome {
namespace tion {

// C - PropertyController
template<class C>
class TionSelect : public EntityExtension<select::Select>, public Component, public Parented<TionApiComponent> {
  using TionState = dentra::tion::TionState;
  using PC = property_controller::Controller<C>;
  constexpr static const auto *TAG = "tion_select";

 public:
  explicit TionSelect(TionApiComponent *api) : Parented(api) {}

  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  void dump_config() override {
    if (PC::is_unsupported(this)) {
      return;
    }
    LOG_SELECT("", "Tion Select", this);
  }

  void setup() override {
    ESP_LOGD(TAG, "Setting up %s...", this->get_name().c_str());

    if (!PC::is_supported(this)) {
      return;
    }

    const auto options = C::get_options(this->parent_);
    if (options.size() != this->traits.get_options().size()) {
      this->traits.set_options(options);
    }
    if (this->traits.get_options().empty()) {
      PC::mark_unsupported(this);
      return;
    }
    ESP_LOGD(TAG, "Available options are:");
    for (auto &&opt : options) {
      ESP_LOGD(TAG, "  '%s'", opt);
    }

    if constexpr (PC::checker().has_api_only_set()) {
      bool restored = false;
      if (this->restore_value_) {
        // Versioned preference key so v1.5.0 does not collide with legacy template select indices.
        this->pref_ = global_preferences->make_preference<uint8_t>(this->get_object_id_hash() ^ 0x50493135u);
        uint8_t idx{};
        if (this->pref_.load(&idx) && idx < this->traits.get_options().size()) {
          const char *opt = this->traits.get_options()[idx];
          TION_C_LOGI(TAG, "Restored: %s", opt);
          this->control(opt);
          restored = true;
        }
      }
      if (!restored && this->initial_option_ != nullptr) {
        TION_C_LOGD(TAG, "Set initial option: %s", this->initial_option_);
        this->control(this->initial_option_);
      }
    }

    this->parent_->add_on_state_callback([this](const TionState *state) {
      if (state) {
        if constexpr (PC::checker().has_api_get()) {
          this->internal_publish_state_(C::get(this->parent_));
        } else {
          this->internal_publish_state_(C::get(*state, this->traits.get_options()));
        }
      } else {
        this->set_has_state(false);
      }
    });
  }

  void set_restore_value(bool restore_value) { this->restore_value_ = restore_value; }
  void set_initial_option(const char *initial_option) { this->initial_option_ = initial_option; }

 protected:
  bool restore_value_{};
  const char *initial_option_{};
  ESPPreferenceObject pref_;

  void internal_publish_state_(const char *st) {
    if (st) {
      if (this->parent_->get_force_update() || !this->has_state() || this->current_option().empty() ||
          std::strcmp(st, this->current_option().c_str()) != 0) {
        this->publish_state(st);
      }
    }
  }
  void control(const std::string &value) override {
    if (PC::is_unsupported(this)) {
      PC::report_unsupported(this);
      return;
    }
    if constexpr (PC::checker().has_api_only_set()) {
      C::set(this->parent_, value);
      if (this->restore_value_) {
        const auto &opts = this->traits.get_options();
        for (size_t i = 0; i < opts.size(); i++) {
          if (std::strcmp(opts[i], value.c_str()) == 0) {
            uint8_t saved = static_cast<uint8_t>(i);
            this->pref_.save(&saved);
            break;
          }
        }
      }
      if constexpr (PC::checker().has_api_get()) {
        this->internal_publish_state_(C::get(this->parent_));
      }
    } else {
      auto *call = this->parent_->make_call();
      if constexpr (PC::checker().has_api_state_set("")) {
        C::set(this->parent_, call, value);
      } else {
        C::set(call, value, this->traits.get_options());
      }
      call->perform();
    }
  }
};

}  // namespace tion
}  // namespace esphome
