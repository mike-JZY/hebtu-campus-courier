#pragma once

/**
 * @file io_manager.hpp
 * @brief 跨平台 UTF-8 路径解析、表 1 中文/数字化双格式包裹解析、循环队列班次筛选、结转与报告导出。
 */

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "courier/campus_map.hpp"
#include "courier/data_structures.hpp"
#include "courier/models.hpp"

namespace courier {

struct ParseResult {
    std::vector<Parcel> parcels;
    std::vector<std::string> warnings;
    std::string description;
};

struct EligibleSplitResult {
    CircularQueue<Parcel> eligible_queue;
    std::vector<Parcel> future_parcels;
    std::vector<Parcel> already_done;
};

struct TestFileEntry {
    std::string filename;
    std::string filepath;
    std::string description;
    int total_count = 0;
    int pending_count = 0;
    int active_stations = 0;
    int guopei_delivery = 0;
    int guopei_pickup = 0;
    int qizhi_delivery = 0;
    int qizhi_pickup = 0;
    std::vector<std::string> warnings;
};

std::filesystem::path resolve_project_root(const char* argv0);
std::string read_file_bytes(const std::filesystem::path& p);

ParseResult parse_parcels_from_text(const std::string& text, const CampusMap& campus_map);
ParseResult load_parcels_from_file(const std::string& filepath_utf8, const CampusMap& campus_map);
EligibleSplitResult enqueue_eligible_parcels(const std::vector<Parcel>& parcels, int depart_time_min);

CarryoverFileMeta write_uncompleted_file(
    const std::vector<Parcel>& uncompleted,
    const std::string& output_dir_utf8,
    const std::string& tag,
    const std::string& header_note = ""
);

std::vector<TestFileEntry> list_test_files(
    const std::string& tests_dir_utf8,
    const CampusMap& campus_map
);

bool export_markdown_report(
    const std::string& filepath_utf8,
    const SimulationResult& result,
    const CampusMap& campus_map,
    const SimConfig& config,
    const std::optional<ComparisonMetrics>& comparison = std::nullopt
);

}  // namespace courier
