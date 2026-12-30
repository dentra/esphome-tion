#include <algorithm>
#include <cmath>
#include "log.h"
#include "pi_controller.h"

namespace dentra {
namespace tion {
namespace auto_co2 {

static const char *const TAG = "pi_controller";
static const char *const PI_CONTROLLER_VERSION = "v1.5.2";

// Normalize IEEE-754 negative zero (-0.0f) to +0.0f for clean logs and deterministic comparisons.
static inline float normalize_zero(float v) { return v == 0.0f ? 0.0f : v; }

void PIController::set_min(float min) {
  const bool raised = std::isnan(this->v_oa_min_) || (!std::isnan(min) && min > this->v_oa_min_);
  this->v_oa_min_ = min;
  if (raised && this->kp_ > 0.0f && this->ti_ > 0.0f && !std::isnan(min)) {
    const float min_ib = -this->ti_ * (min / this->kp_);
    if (this->ib_ > min_ib) {
      this->ib_ = normalize_zero(min_ib);
    }
  }
}

void PIController::set_max(float max) {
  this->v_oa_max_ = max;
  if (this->kp_ > 0.0f && this->ti_ > 0.0f && !std::isnan(max)) {
    const float max_ib = -this->ti_ * (max / this->kp_);
    if (this->ib_ < max_ib) {
      this->ib_ = normalize_zero(max_ib);
    }
  }
}

void PIController::reconfigure(float kp, float ti, int db) {
  if (kp <= 0.0f || ti <= 0.0f) {
    TION_LOGW(TAG, "Incorrect parameters: kp=%f, ti=%f", kp, ti);
    return;
  }
  db = std::max(0, db);
  if (this->kp_ > 0.0f && this->ti_ > 0.0f) {
    this->ib_ = this->ib_ * (ti / this->ti_) * (this->kp_ / kp);
  }
  this->kp_ = kp;
  this->ti_ = ti;
  this->db_ = db;
  if (!std::isnan(this->v_oa_max_)) {
    const float max_ib = -this->ti_ * (this->v_oa_max_ / this->kp_);
    if (this->ib_ < max_ib) {
      this->ib_ = max_ib;
    }
  }
  this->ib_ = normalize_zero(this->ib_);
}

void PIController::reset(float kp, float ti, int db) {
  this->kp_ = kp;
  this->ti_ = ti;
  this->db_ = std::max(0, db);
  this->reset();
}

void PIController::reset(float kp, float ti, int db, float min, float max) {
  this->kp_ = kp;
  this->ti_ = ti;
  this->db_ = std::max(0, db);
  this->v_oa_min_ = min;
  this->v_oa_max_ = max;
  this->reset();
}

float PIController::update(int setpoint, int current) {
  if (this->kp_ <= 0.0f || this->ti_ <= 0.0f || std::isnan(this->v_oa_min_) || std::isnan(this->v_oa_max_)) {
    TION_LOGW(TAG, "Incorrect parameters: kp=%f, ti=%f, min=%f, max=%f", this->kp_, this->ti_, this->v_oa_min_, this->v_oa_max_);
    // Keep the last valid timestamp for gap detection, but skip integration across invalid samples.
    this->interrupted_ = true;
    return 0.0f;
  }

  // 7: error from setpoint [ppm]
  const auto e = setpoint - current;

  // 8: error from setpoint, including dead band [ppm]
  const int db = std::max(0, this->db_);
  const auto e_db =  //
      /**/ current < setpoint - db ? e - db :
      /**/ current > setpoint + db ? e + db
                                   : 0;

  // 9: integral error [min.ppm-CO2]
  const float raw_dt_s = this->dt_s_();
  float dt_s = 0.0f;
  if (raw_dt_s > 600.0f) {
    TION_LOGD(TAG, "CO2 gap %.1fs > 600s, resetting PI state", raw_dt_s);
    const uint32_t now = this->last_time_;
    this->reset();
    this->last_time_ = now;
  } else if (!this->interrupted_) {
    dt_s = std::clamp(raw_dt_s, 0.0f, 120.0f);
  }
  this->interrupted_ = false;
  float i = this->ib_;
  if (e_db != 0) {
    i += (dt_s / 60.0f) * e_db;
  } else {
    const float deadband_target_ib = -this->ti_ * (std::max(0.0f, this->v_oa_min_ - 0.3f) / this->kp_);
    if (i < deadband_target_ib) {
      const float decay_tau = std::max(this->ti_ * 2.0f, 1.0f);
      const float alpha = std::min((dt_s / 60.0f) / decay_tau, 1.0f);
      i += alpha * (deadband_target_ib - i);
      // Линейный «доводчик» (0.6 м³/ч в мин) убирает бесконечный асимптотический хвост
      // при малых расходах (особенно для перехода 1 -> 0 при min_fan_speed = 0)
      const float min_step_ib = (dt_s / 60.0f) * (0.6f * this->ti_ / this->kp_);
      i = std::min(deadband_target_ib, i + min_step_ib);
    }
  }

  // Динамическое ограничение интеграла при e_db < 0:
  // интегральный добавок сверх v_oa_min_ не превышает 2 * kp * |e_db|,
  // чтобы при небольшом превышении CO2 бризер не накручивал максимум скорости
  if (e_db < 0) {
    const float max_i_flow = std::min(this->v_oa_max_, this->v_oa_min_ + 2.0f * this->kp_ * (-e_db));
    const float dynamic_ib_floor = -this->ti_ * (max_i_flow / this->kp_);
    i = std::max(i, dynamic_ib_floor);
  }

  // 10: candidate outdoor airflow rate [m3/h]
  const float v_oa_c = -this->kp_ * (e_db + (i / this->ti_));

  // 11: integral error with anti-integral windup [min.ppm-CO2]
  if (e_db > 0 && v_oa_c < this->v_oa_min_) {
    // Базовый интеграл, соответствующий минимальному притоку v_oa_min_
    this->ib_ = -this->ti_ * (this->v_oa_min_ / this->kp_);
  } else if (v_oa_c > this->v_oa_max_) {
    const float windup_max_ib = -this->ti_ * (e_db + (this->v_oa_max_ / this->kp_));
    this->ib_ = std::min(windup_max_ib, 0.0f);
  } else {
    this->ib_ = i;
  }

  // 12: outdoor airflow rate [m3/h]
  if (this->ib_ == 0.0f) {
    this->ib_ = 0.0f;
  }
  float v_oa = -this->kp_ * (e_db + (this->ib_ / this->ti_));
  if (v_oa == 0.0f) {
    v_oa = 0.0f;
  }
  float v_oa_out = std::clamp(v_oa, this->v_oa_min_, this->v_oa_max_);
  if (v_oa_out == 0.0f) {
    v_oa_out = 0.0f;
  }

  TION_LOGV(TAG,
           "[%s] sp=%dppm, cur=%dppm, e_db=%dppm, dt=%.1fs, ib=%.2fmin*ppm, raw=%.2fm3/h, out=%.2fm3/h [%.0f..%.0fm3/h] (kp=%.4f, ti=%.1f, db=%d)",
           PI_CONTROLLER_VERSION, setpoint, current, e_db, dt_s, this->ib_, v_oa, v_oa_out,
           this->v_oa_min_, this->v_oa_max_, this->kp_, this->ti_, this->db_);

  return v_oa_out;
}

}  // namespace auto_co2
}  // namespace tion
}  // namespace dentra
