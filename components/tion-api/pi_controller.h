#pragma once

#include <cstdint>
#include <cmath>

#include "utils.h"

namespace dentra {
namespace tion {
namespace auto_co2 {

/// @brief PI Controller.
/// @link https://www.sciencedirect.com/science/article/pii/S0378778823009477
class PIController {
 public:
  /// @param kp proportional gain [m³/(h·ppm)]
  /// @param ti integral time [min]
  /// @param db dead band [ppm]
  /// @param min minimum outdoor airflow rate [m³/h]
  /// @param max maximum outdoor airflow rate [m³/h]
  PIController(float kp, float ti, int db = 0, float min = NAN, float max = NAN)
      : kp_(kp), ti_(ti), db_(db < 0 ? 0 : db), v_oa_min_(min), v_oa_max_(max) {}

  /// @param setpoint CO2 setpoint [ppm]
  /// @param current CO2 concentration [ppm]
  /// @return outdoor airflow rate [m³/h]
  float update(int setpoint, int current);

  void set_min(float min);
  void set_max(float max);

  float get_kp() const { return this->kp_; }
  float get_ti() const { return this->ti_; }
  int get_db() const { return this->db_; }
  float get_ib() const { return this->ib_; }

  /// @brief Bumplessly updates Kp, Ti, db preserving current integral airflow contribution.
  void reconfigure(float kp, float ti, int db);

  /// @brief Resets integral error.
  void reset() {
    this->ib_ = (this->kp_ > 0.0f && this->v_oa_min_ > 0.0f) ? -this->ti_ * (this->v_oa_min_ / this->kp_) : 0.0f;
    this->last_time_ = 0;
    this->interrupted_ = false;
  }
  /// @brief Resets Kp, Ti, db without touching min and max
  void reset(float kp, float ti, int db);
  void reset(float kp, float ti, int db, float min, float max);

 protected:
  /// proportional gain [m³/(h·ppm)]
  float kp_;
  /// integral time [min]
  float ti_;
  /// dead band [ppm]
  int db_;
  /// minimum outdoor airflow rate [m³/h]
  float v_oa_min_;
  /// maximum outdoor airflow rate [m³/h]
  float v_oa_max_;
  /// integral error with anti-integral windup [min·ppm].
  float ib_{};
  bool interrupted_{};
  /// Timestamp of the last valid update.
  uint32_t last_time_{};

  /// time step [ms].
  uint32_t dt_ms_() {
    const uint32_t now = tion::millis();
    const uint32_t res = this->last_time_ == 0 ? 0 : now - this->last_time_;
    this->last_time_ = now;
    return res;
  }
  /// time step [s].
  float dt_s_() { return this->dt_ms_() * 0.001f; }
};

}  // namespace auto_co2
}  // namespace tion
}  // namespace dentra
