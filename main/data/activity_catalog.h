#pragma once

#include <cstddef>

namespace spark::data {

inline constexpr int kActivityCatalogVersion = 2;

struct ActivityDefinition {
    const char* code;
    const char* name;
    const char* focus_label;
};

struct SubjectDefinition {
    const char* code;
    const char* name;
    const ActivityDefinition* activities;
    std::size_t activity_count;
};

const SubjectDefinition* subjects();
std::size_t subject_count();
const SubjectDefinition& subject_at(std::size_t subject_index);
const ActivityDefinition& activity_at(
    std::size_t subject_index,
    std::size_t activity_index);

}  // namespace spark::data
