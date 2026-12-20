#pragma once

/**
 * @file validator.hpp
 * @brief 物理能耗、动态载重与跨中心揽收约束严格校验与独立审计模块。
 */

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "courier/campus_map.hpp"
#include "courier/models.hpp"

namespace courier {

using StationParcelPool = std::map<int, std::vector<Parcel>>;

inline double calc_drive_battery(double dist_m, const SimConfig& config) noexcept {
    return (dist_m / 1000.0) * config.drive_battery_per_km;
}

inline double calc_stop_time(int delivered_cnt, int picked_cnt, const SimConfig& config) noexcept {
    int total = delivered_cnt + picked_cnt;
    if (total <= 0) return 0.0;
    return config.stop_overhead_sec + static_cast<double>(total) * config.handling_sec_per_parcel;
}

inline double calc_idle_battery(double stop_sec, const SimConfig& config) noexcept {
    return (stop_sec / 60.0) * config.idle_battery_per_min;
}

std::optional<TripPlan> simulate_and_trim_trip(
    const CampusMap& campus_map,
    const SimConfig& config,
    const VehicleState& vehicle,
    int start_depot,
    int end_depot,
    const std::vector<int>& visit_sequence,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    double start_time_sec,
    double start_battery,
    int trip_index = 1,
    const std::string& slot_label = "09:00",
    int wave_in_slot = 1,
    const std::string& algorithm = "optimized",
    bool allow_empty_reposition = false
);

std::vector<std::string> audit_trip_plan(
    const TripPlan& trip,
    const std::map<int, Parcel>& parcel_lookup,
    const CampusMap& campus_map,
    const SimConfig& config
);

}  // namespace courier
