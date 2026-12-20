#pragma once

/**
 * @file planner.hpp
 * @brief 双车双中心协同调度与三档阶梯路径优化引擎（Greedy / CW+2Opt / ALNS）。
 */

#include <optional>
#include <string>
#include <vector>

#include "courier/campus_map.hpp"
#include "courier/models.hpp"
#include "courier/validator.hpp"

namespace courier {

std::optional<TripPlan> plan_single_vehicle_trip(
    const CampusMap& campus_map,
    const SimConfig& config,
    const VehicleState& vehicle,
    int start_depot,
    int end_depot,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    double start_time_sec,
    double start_battery,
    const std::string& algorithm = "alns",
    int trip_index = 1,
    const std::string& slot_label = "09:00",
    int wave_in_slot = 1,
    bool allow_empty_reposition = false,
    std::vector<AlnsRunStats>* alns_collector = nullptr
);

SimulationResult run_simulation(
    const CampusMap& campus_map,
    const std::vector<Parcel>& parcels,
    const SimConfig& config,
    const std::string& mode = "full_day",
    const std::string& algorithm = "alns",
    int slot_index = 0,
    const std::string& source_name = "custom",
    const std::string& output_dir_utf8 = "",
    bool save_carryover = true
);

ComparisonResult compare_algorithms(
    const CampusMap& campus_map,
    const std::vector<Parcel>& parcels,
    const SimConfig& config,
    const std::string& mode = "full_day",
    int slot_index = 0,
    const std::string& source_name = "custom",
    const std::string& output_dir_utf8 = "",
    bool save_carryover = true
);

}  // namespace courier
