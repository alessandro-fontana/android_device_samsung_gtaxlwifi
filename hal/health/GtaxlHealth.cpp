/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include "GtaxlHealth.h"

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <android-base/strings.h>

namespace aidl::android::hardware::health {

namespace {

constexpr const char* kChargerInputCurrentLimit =
        "/sys/class/power_supply/sm5703-charger/input_current_limit";

// Created by the .rc on post-fs-data; the HAL starts with class hal, later.
constexpr const char* kFullLevelFile = "/data/vendor/health/full_level";

constexpr const char* kChargerBehaviour = "/sys/class/power_supply/sm5703-charger/charge_behaviour";

// A termination counts as a full charge only above the stock thresholds
// (battery,full_condition_soc and _vcell in the vendor device tree).
constexpr int kMinFullLevel = 93;
constexpr int kMinFullMillivolts = 4200;

// Longest spurious unplug seen is ~2.4 s
constexpr std::chrono::milliseconds kUnpluggedDebounce{5000};

template <typename D>
long long Ms(D d) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(d).count();
}

// The charging limit of the settings stops the charger through
// charge_behaviour: a stop there is not a full charge.
bool ChargingInhibited() {
    std::string behaviour;
    return ::android::base::ReadFileToString(kChargerBehaviour, &behaviour) &&
           behaviour.find("[inhibit-charge]") != std::string::npos;
}

}  // namespace

GtaxlHealth::GtaxlHealth(std::string_view instance_name,
                         std::unique_ptr<struct healthd_config>&& config, bool persist)
    : Health(instance_name, std::move(config)), persist_(persist) {}

bool GtaxlHealth::DebouncedChargerOnline(bool online) {
    const auto now = Clock::now();
    if (online) {
        if (unplugged_since_) {
            LOG(WARNING) << "power back after " << Ms(now - *unplugged_since_)
                         << " ms: spurious unplug ignored";
            unplugged_since_.reset();
        }
        seen_online_ = true;
        return true;
    }

    if (!seen_online_) return false;
    if (!unplugged_since_) {
        unplugged_since_ = now;
        LOG(WARNING) << "power absent: confirming in " << kUnpluggedDebounce.count()
                     << " ms";
    }
    if (now - *unplugged_since_ < kUnpluggedDebounce) return true;

    LOG(WARNING) << "unplug confirmed after " << Ms(now - *unplugged_since_) << " ms";
    unplugged_since_.reset();
    seen_online_ = false;
    return false;
}

int GtaxlHealth::OnPrepareToWait() {
    int timeout = Health::OnPrepareToWait();
    if (!unplugged_since_) return timeout;

    auto left = Ms(*unplugged_since_ + kUnpluggedDebounce - Clock::now());
    int wait = left > 0 ? static_cast<int>(left) : 0;
    return timeout < 0 ? wait : std::min(timeout, wait);
}

void GtaxlHealth::LoadFullLevel() {
    loaded_ = true;
    if (!persist_) return;

    std::string text;
    int level;
    if (!::android::base::ReadFileToString(kFullLevelFile, &text)) return;
    if (!::android::base::ParseInt(::android::base::Trim(text), &level, kMinFullLevel, 100)) {
        LOG(WARNING) << "ignoring " << kFullLevelFile << ": \"" << text << "\"";
        return;
    }
    full_level_ = level;
    LOG(INFO) << "full level " << full_level_ << " from the last full charge";
}

void GtaxlHealth::SaveFullLevel() {
    LOG(INFO) << "full charge at level " << full_level_;
    if (!persist_) return;

    if (!::android::base::WriteStringToFile(std::to_string(full_level_) + "\n", kFullLevelFile)) {
        PLOG(WARNING) << "cannot write " << kFullLevelFile;
    }
}

int GtaxlHealth::ScaleLevel(int raw, bool full) {
    std::lock_guard<std::mutex> lock(level_lock_);
    if (!loaded_) LoadFullLevel();

    // A new full charge replaces the old level; while full, the highest
    // level seen counts, as the gauge can step down before recharging.
    if (full && raw >= kMinFullLevel && raw <= 100) {
        if (!was_full_ || raw > full_level_) {
            const bool changed = raw != full_level_;
            full_level_ = raw;
            if (changed) SaveFullLevel();
        }
        was_full_ = true;
    } else if (!full) {
        was_full_ = false;
    }

    return ScaledLocked(raw);
}

int GtaxlHealth::ScaledLocked(int raw) {
    if (was_full_) return 100;
    if (raw <= 0) return raw;
    return std::min(100, (raw * 100 + full_level_ / 2) / full_level_);
}

ndk::ScopedAStatus GtaxlHealth::getCapacity(int32_t* out) {
    auto status = Health::getCapacity(out);
    if (!status.isOk()) return status;

    // Only the updates learn; this follows their state.
    std::lock_guard<std::mutex> lock(level_lock_);
    if (!loaded_) LoadFullLevel();
    *out = ScaledLocked(*out);
    return status;
}

void GtaxlHealth::UpdateHealthInfo(HealthInfo* health_info) {
    const bool online = health_info->chargerAcOnline || health_info->chargerUsbOnline;

    const bool full = online && health_info->batteryStatus == BatteryStatus::FULL &&
                      health_info->batteryVoltageMillivolts >= kMinFullMillivolts &&
                      !ChargingInhibited();
    health_info->batteryLevel = ScaleLevel(health_info->batteryLevel, full);

    if (!online || health_info->maxChargingCurrentMicroamps > 0) return;

    std::string limit;
    int microamps;
    if (::android::base::ReadFileToString(kChargerInputCurrentLimit, &limit) &&
        ::android::base::ParseInt(::android::base::Trim(limit), &microamps, 1)) {
        health_info->maxChargingCurrentMicroamps = microamps;
    }
}

bool GtaxlChargerCallback::ChargerIsOnline() {
    return service_->DebouncedChargerOnline(ChargerCallback::ChargerIsOnline());
}

}  // namespace aidl::android::hardware::health
