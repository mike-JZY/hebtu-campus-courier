#pragma once

/**
 * @file alns.hpp
 * @brief 纯手写 ALNS（自适应大邻域搜索）与双车跨路径协同局部搜索模块。
 */

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "courier/campus_map.hpp"
#include "courier/models.hpp"
#include "courier/validator.hpp"

namespace courier {

double trip_cost_scalar(const std::optional<TripPlan>& trip, const SimConfig& config);
double trip_cost_scalar(const TripPlan& trip, const SimConfig& config);

struct AlnsSingleResult {
    std::optional<TripPlan> trip;
    std::optional<AlnsRunStats> stats;
};

AlnsSingleResult run_alns_single_trip(
    const CampusMap& campus_map,
    const SimConfig& config,
    const VehicleState& vehicle,
    int start_depot,
    int end_depot,
    const std::vector<int>& initial_seq,
    const std::vector<int>& all_active_stations,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    double start_time_sec,
    double start_battery,
    int trip_index,
    const std::string& slot_label,
    int wave_in_slot,
    int seed = 2026,
    bool overflow_aware = false
);

struct InterRouteResult {
    TripPlan t0;
    TripPlan t1;
    int improvements = 0;
};

InterRouteResult inter_route_optimize(
    const CampusMap& campus_map,
    const SimConfig& config,
    const VehicleState& v0,
    const VehicleState& v1,
    const TripPlan& t0,
    const TripPlan& t1,
    const std::map<int, StationParcelPool>& full_deliv_pools,
    const std::map<int, StationParcelPool>& full_pick_pools,
    const std::string& slot_label,
    int wave_in_slot,
    const std::string& algorithm
);

}  // namespace courier
