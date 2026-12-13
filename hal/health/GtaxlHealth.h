/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <health-impl/ChargerUtils.h>
#include <health-impl/Health.h>

#include <chrono>
#include <mutex>
#include <optional>

namespace aidl::android::hardware::health {

/*
 * The AOSP default health HAL, plus a debounce of spurious cable unplugs in
 * charger mode: "power present" flaps for up to ~2.5 s early in charger
 * mode, which made the charger wake the screen and arm the power-off.
 * Only the charger's view (ChargerIsOnline) is filtered; HealthInfo is not.
 *
 * It also scales the battery level to the last full charge, as the stock
 * software does: the charger terminates at 4.30 V and 375 mA with the gauge
 * at about 97%, so the level is reported as 100 while full and scaled by
 * the level reached at termination afterwards. The scale is a ratio, so 0
 * stays 0 and the low battery shutdown is unchanged.
 */
class GtaxlHealth : public Health {
  public:
    // persist: keep the full level in /data across restarts; off in charger
    // mode, where /data is not mounted.
    GtaxlHealth(std::string_view instance_name, std::unique_ptr<struct healthd_config>&& config,
                bool persist);

    // An unplug counts only after kUnpluggedDebounce without power.
    bool DebouncedChargerOnline(bool online);

    // No event arrives when the debounce expires: wake up for it.
    int OnPrepareToWait() override;

    ndk::ScopedAStatus getCapacity(int32_t* out) override;

  protected:
    // sm5703-charger has no current_max; input_current_limit (set from the
    // port type) is the equivalent. SystemUI uses it for "charging slowly".
    // The battery level is scaled here too.
    void UpdateHealthInfo(HealthInfo* health_info) override;

  private:
    using Clock = std::chrono::steady_clock;

    // Learns the full level while full, returns the level to report.
    int ScaleLevel(int raw, bool full);
    // The level to report for raw; level_lock_ held.
    int ScaledLocked(int raw);
    void LoadFullLevel();
    void SaveFullLevel();

    bool seen_online_ = false;
    std::optional<Clock::time_point> unplugged_since_;

    // getCapacity() runs on binder threads, the updates on the main loop.
    std::mutex level_lock_;
    const bool persist_;
    bool loaded_ = false;
    bool was_full_ = false;
    int full_level_ = 100;
};

class GtaxlChargerCallback : public charger::ChargerCallback {
  public:
    explicit GtaxlChargerCallback(const std::shared_ptr<GtaxlHealth>& service)
        : ChargerCallback(service), service_(service) {}

    bool ChargerIsOnline() override;

  private:
    std::shared_ptr<GtaxlHealth> service_;
};

}  // namespace aidl::android::hardware::health
